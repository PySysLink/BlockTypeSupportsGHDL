#ifndef BLOCK_TYPE_SUPPORTS_GHDL_SESSION_H
#define BLOCK_TYPE_SUPPORTS_GHDL_SESSION_H

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <PySysLinkBase/Logging.h>

extern char** environ;

namespace BlockTypeSupports::GHDLSupport
{
    struct GhdlSessionConfiguration
    {
        std::string executable; // The ghdl command or an elaborated design
        std::vector<std::string> arguments;
        std::string vpiLibraryPath; // Empty for the one that is next to this library
        std::string topEntity;
        std::string clockPort;
        std::string resetPort; // Empty if there is none
        bool resetActiveLevel = true;
        int resetCycles = 1;
        std::vector<std::string> inputs;
        std::vector<std::string> outputs;
    };

    // A VHDL design running in its own GHDL process. GhdlVpiBridge.cpp is the other side of the socket, and describes the
    // messages. The values of the ports are strings with one character for each bit.
    class GhdlSession
    {
    private:
        GhdlSessionConfiguration configuration;
        pid_t processId = -1;
        int socket = -1;
        int outputPipe = -1; // What the process prints
        std::string partialOutputLine;
        std::deque<std::string> lastOutputLines;
        std::string receivedData;

        int timePrecision = 0; // Exponent of the time unit of the simulator
        std::vector<int> inputWidths;
        std::vector<int> outputWidths;

        static std::vector<std::string> Split(const std::string& value, char delimiter)
        {
            std::vector<std::string> parts;
            std::size_t start = 0;
            while (!value.empty())
            {
                const auto end = value.find(delimiter, start);
                parts.push_back(value.substr(start, end == std::string::npos ? end : end - start));
                if (end == std::string::npos)
                {
                    break;
                }
                start = end + 1;
            }
            return parts;
        }

        static std::string Join(const std::vector<std::string>& values)
        {
            std::string result;
            for (std::size_t i = 0; i < values.size(); i++)
            {
                result += (i == 0 ? "" : ",") + values[i];
            }
            return result;
        }

        static void CheckIdentifier(const std::string& value, const std::string& description)
        {
            static const std::regex identifier("[A-Za-z][A-Za-z0-9_]*");
            if (!std::regex_match(value, identifier))
            {
                throw std::invalid_argument("The " + description + " '" + value + "' is not a basic VHDL identifier");
            }
        }

        void CheckConfiguration() const
        {
            CheckIdentifier(this->configuration.topEntity, "TopEntity");
            std::vector<std::string> ports = {this->configuration.clockPort};
            if (!this->configuration.resetPort.empty())
            {
                ports.push_back(this->configuration.resetPort);
            }
            ports.insert(ports.end(), this->configuration.inputs.begin(), this->configuration.inputs.end());
            ports.insert(ports.end(), this->configuration.outputs.begin(), this->configuration.outputs.end());

            std::set<std::string> uniquePorts;
            for (const auto& port : ports)
            {
                CheckIdentifier(port, "port");
                std::string name = port;
                std::transform(name.begin(), name.end(), name.begin(), [](unsigned char character) { return std::tolower(character); });
                if (!uniquePorts.insert(name).second)
                {
                    throw std::invalid_argument("The VHDL port " + port + " is configured more than once");
                }
            }
            if (this->configuration.resetCycles < 0)
            {
                throw std::invalid_argument("ResetCycles cannot be negative");
            }

            const auto& arguments = this->configuration.arguments;
            const std::string command = std::filesystem::path(this->configuration.executable).filename().string();
            const bool isRunCommand = std::any_of(arguments.begin(), arguments.end(), [](const std::string& argument) {
                return argument == "-r" || argument == "--elab-run";
            });
            if ((command == "ghdl" || command.rfind("ghdl-", 0) == 0) && !isRunCommand)
            {
                throw std::invalid_argument("When SimulationExecutable is the ghdl command, SimulationArguments must include '-r' or '--elab-run', the options used to analyze the design, and the top entity");
            }
        }

        static std::string LocateVpiLibrary()
        {
            static int anchor = 0;
            Dl_info info{};
            if (dladdr(&anchor, &info) == 0 || info.dli_fname == nullptr)
            {
                throw std::runtime_error("Could not locate the GHDL support library");
            }
            return (std::filesystem::absolute(info.dli_fname).parent_path() / "pysyslink_ghdl_bridge.vpi").string();
        }

        void Launch()
        {
            const std::string vpiLibraryPath = this->configuration.vpiLibraryPath.empty() ? LocateVpiLibrary() : std::filesystem::absolute(this->configuration.vpiLibraryPath).string();
            if (!std::filesystem::is_regular_file(vpiLibraryPath))
            {
                throw std::invalid_argument("The VPI library for GHDL does not exist: " + vpiLibraryPath);
            }

            int sockets[2];
            if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) != 0)
            {
                throw std::runtime_error(std::string("Could not create the socket for GHDL: ") + std::strerror(errno));
            }
            int pipes[2];
            if (::pipe2(pipes, O_CLOEXEC) != 0)
            {
                ::close(sockets[0]);
                ::close(sockets[1]);
                throw std::runtime_error(std::string("Could not create the pipe for GHDL: ") + std::strerror(errno));
            }
            ::fcntl(pipes[0], F_SETFL, O_NONBLOCK);

            // Everything is prepared before the fork, as after it memory cannot be allocated safely
            // A name without folders can be a file of the current folder, like in the other paths, or a command
            const bool isFile = std::filesystem::is_regular_file(this->configuration.executable);
            std::vector<std::string> argumentStorage = {isFile ? std::filesystem::absolute(this->configuration.executable).string() : this->configuration.executable};
            argumentStorage.insert(argumentStorage.end(), this->configuration.arguments.begin(), this->configuration.arguments.end());
            argumentStorage.push_back("--vpi=" + vpiLibraryPath);
            std::vector<char*> arguments;
            for (auto& argument : argumentStorage)
            {
                arguments.push_back(argument.data());
            }
            arguments.push_back(nullptr);

            std::string socketVariable = "PYSYSLINK_GHDL_SOCKET=" + std::to_string(sockets[1]);
            std::vector<char*> environment;
            for (char** variable = ::environ; variable != nullptr && *variable != nullptr; variable++)
            {
                if (std::strncmp(*variable, "PYSYSLINK_GHDL_SOCKET=", 22) != 0)
                {
                    environment.push_back(*variable);
                }
            }
            environment.push_back(socketVariable.data());
            environment.push_back(nullptr);

            this->processId = ::fork();
            const int forkError = errno;
            if (this->processId == 0)
            {
                ::fcntl(sockets[1], F_SETFD, 0);
                ::dup2(pipes[1], STDOUT_FILENO);
                ::dup2(pipes[1], STDERR_FILENO);
                ::execvpe(arguments[0], arguments.data(), environment.data());
                const char* message = std::strerror(errno);
                [[maybe_unused]] const auto written = ::write(STDERR_FILENO, message, std::strlen(message));
                ::_exit(127);
            }
            ::close(sockets[1]);
            ::close(pipes[1]);
            this->socket = sockets[0];
            this->outputPipe = pipes[0];
            if (this->processId < 0)
            {
                throw std::runtime_error(std::string("Could not start GHDL: ") + std::strerror(forkError));
            }
        }

        void LogOutputLine(const std::string& line)
        {
            static const std::regex report("\\((report|assertion) (note|warning|error|failure)\\)");
            std::smatch match;
            if (line.empty() || line.find("VPI module") != std::string::npos)
            {
                return;
            }
            const std::string severity = std::regex_search(line, match, report) ? match[2].str() : "note";
            const auto level = severity == "note" ? PSL_LEVEL_DEBUG : severity == "warning" ? PSL_LEVEL_WARNING : PSL_LEVEL_ERROR;
            PSL_LOG(level, "plugin/ghdl", "GHDL: {}", line);

            this->lastOutputLines.push_back(line);
            if (this->lastOutputLines.size() > 5)
            {
                this->lastOutputLines.pop_front();
            }
        }

        // Returns false when the process closed it
        bool ReadProcessOutput()
        {
            char buffer[4096];
            ssize_t size = 0;
            while ((size = ::read(this->outputPipe, buffer, sizeof(buffer))) > 0 || (size < 0 && errno == EINTR))
            {
                this->partialOutputLine.append(buffer, size > 0 ? size : 0);
                std::size_t end = 0;
                while ((end = this->partialOutputLine.find('\n')) != std::string::npos)
                {
                    this->LogOutputLine(this->partialOutputLine.substr(0, end));
                    this->partialOutputLine.erase(0, end + 1);
                }
            }
            if (size == 0)
            {
                this->LogOutputLine(this->partialOutputLine);
                this->partialOutputLine.clear();
            }
            return size < 0;
        }

        // Reads the output of the process until it ends, or the time is over
        void WaitForProcessOutput()
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (this->ReadProcessOutput() && std::chrono::steady_clock::now() < deadline)
            {
                pollfd descriptor{this->outputPipe, POLLIN, 0};
                ::poll(&descriptor, 1, 100);
            }
        }

        [[noreturn]] void ThrowProcessEnded()
        {
            this->WaitForProcessOutput();
            std::string message = "The GHDL simulation of " + this->configuration.topEntity + " (" + this->configuration.executable + ") ended before the PySysLink one";
            for (const auto& line : this->lastOutputLines)
            {
                message += "\n" + line;
            }
            throw std::runtime_error(message);
        }

        void SendLine(const std::string& line)
        {
            const std::string message = line + "\n";
            std::size_t sent = 0;
            while (sent < message.size())
            {
                const auto result = ::send(this->socket, message.data() + sent, message.size() - sent, MSG_NOSIGNAL);
                if (result <= 0 && errno != EINTR)
                {
                    this->ThrowProcessEnded();
                }
                sent += result > 0 ? result : 0;
            }
        }

        std::string ReadLine()
        {
            std::size_t end = 0;
            while ((end = this->receivedData.find('\n')) == std::string::npos)
            {
                // The output is read at the same time, because the process blocks if the pipe is full
                pollfd descriptors[2] = {{this->socket, POLLIN, 0}, {this->outputPipe, POLLIN, 0}};
                if (::poll(descriptors, 2, -1) < 0)
                {
                    continue;
                }
                if (descriptors[1].revents & POLLIN)
                {
                    this->ReadProcessOutput();
                }
                if (descriptors[0].revents != 0)
                {
                    char buffer[4096];
                    const auto size = ::recv(this->socket, buffer, sizeof(buffer), 0);
                    if (size == 0 || (size < 0 && errno != EINTR))
                    {
                        this->ThrowProcessEnded();
                    }
                    this->receivedData.append(buffer, size > 0 ? size : 0);
                }
            }
            const std::string line = this->receivedData.substr(0, end);
            this->receivedData.erase(0, end + 1);
            return line;
        }

        std::vector<std::string> ReadAnswer(const std::string& expectedAnswer, std::size_t fieldNumber)
        {
            const std::string line = this->ReadLine();
            if (line.rfind("ERROR|", 0) == 0)
            {
                throw std::runtime_error("Error in the GHDL simulation of " + this->configuration.topEntity + ": " + line.substr(6));
            }
            const auto fields = Split(line, '|');
            if (fields.size() != fieldNumber || fields[0] != expectedAnswer)
            {
                throw std::runtime_error("Unexpected answer from the GHDL simulation: " + line);
            }
            return fields;
        }

        static std::vector<int> ParseWidths(const std::string& field)
        {
            std::vector<int> widths;
            for (const auto& width : Split(field, ','))
            {
                widths.push_back(std::stoi(width));
            }
            return widths;
        }

        uint64_t ToTicks(double seconds) const
        {
            const long double ticks = static_cast<long double>(seconds) / std::pow(10.0L, static_cast<long double>(this->timePrecision));
            const long double roundedTicks = std::round(ticks);
            // The time of VHDL is a 64 bit signed integer
            if (!std::isfinite(ticks) || roundedTicks < 2.0L || roundedTicks > 9e18L)
            {
                std::ostringstream message;
                message << "The sample time " << seconds << " s cannot be represented with the time resolution of the GHDL simulation";
                throw std::invalid_argument(message.str());
            }
            if (std::abs(ticks - roundedTicks) > 1e-8L * ticks)
            {
                throw std::invalid_argument("The sample time is not a multiple of the time resolution of the GHDL simulation");
            }
            return static_cast<uint64_t>(roundedTicks);
        }

        std::vector<std::string> ReadOutputs(bool areUnresolvedBitsAccepted)
        {
            const auto fields = this->ReadAnswer("OUT", 2);
            auto values = Split(fields[1], ',');
            if (values.size() != this->configuration.outputs.size())
            {
                throw std::runtime_error("Unexpected number of outputs from the GHDL simulation");
            }
            for (std::size_t i = 0; i < values.size(); i++)
            {
                const std::string readValue = values[i];
                for (char& bit : values[i])
                {
                    if (bit == '1' || bit == 'H' || bit == 'h')
                    {
                        bit = '1';
                    }
                    else if (bit == '0' || bit == 'L' || bit == 'l' || areUnresolvedBitsAccepted)
                    {
                        bit = '0';
                    }
                    else
                    {
                        throw std::runtime_error("The output " + this->configuration.outputs[i] + " of the VHDL entity " + this->configuration.topEntity +
                            " has bits that are not 0 or 1: " + readValue + ". Its registers may need a reset or an initial value.");
                    }
                }
            }
            return values;
        }

        std::string GetResetValue(bool isActive) const
        {
            return isActive == this->configuration.resetActiveLevel ? "1" : "0";
        }

        std::vector<std::string> Step(double period, bool isResetActive, const std::vector<std::string>& inputs, bool areUnresolvedBitsAccepted)
        {
            const uint64_t ticks = this->ToTicks(period);
            this->SendLine("STEP|" + std::to_string(ticks / 2) + "|" + std::to_string(ticks - ticks / 2) + "|" + this->GetResetValue(isResetActive) + "|" + Join(inputs));
            return this->ReadOutputs(areUnresolvedBitsAccepted);
        }

        void Stop() noexcept
        {
            try
            {
                if (this->processId > 0)
                {
                    // The process is asked to end so that it can write its files, like the waveforms
                    ::send(this->socket, "QUIT\n", 5, MSG_NOSIGNAL);
                    this->WaitForProcessOutput();
                }
            }
            catch (...)
            {
            }
            if (this->processId > 0)
            {
                ::kill(this->processId, SIGKILL);
                while (::waitpid(this->processId, nullptr, 0) < 0 && errno == EINTR) {}
            }
            for (int descriptor : {this->socket, this->outputPipe})
            {
                if (descriptor >= 0)
                {
                    ::close(descriptor);
                }
            }
        }

    public:
        explicit GhdlSession(const GhdlSessionConfiguration& configuration) : configuration(configuration)
        {
            if (this->configuration.executable.empty())
            {
                throw std::invalid_argument("SimulationExecutable must not be empty");
            }
            this->CheckConfiguration();
            try
            {
                this->Launch();
                this->SendLine("SETUP|" + configuration.topEntity + "|" + configuration.clockPort + "|" + configuration.resetPort + "|" + Join(configuration.inputs) + "|" + Join(configuration.outputs));
                const auto fields = this->ReadAnswer("READY", 4);
                this->timePrecision = std::stoi(fields[1]);
                this->inputWidths = ParseWidths(fields[2]);
                this->outputWidths = ParseWidths(fields[3]);
            }
            catch (...)
            {
                this->Stop();
                throw;
            }
        }

        ~GhdlSession() { this->Stop(); }
        GhdlSession(const GhdlSession&) = delete;
        GhdlSession& operator=(const GhdlSession&) = delete;

        const std::vector<int>& GetInputWidths() const { return this->inputWidths; }
        const std::vector<int>& GetOutputWidths() const { return this->outputWidths; }

        // Resets the design and returns its outputs, before any other rising edge of the clock. Without a reset there can
        // be registers without a value yet, their bits are 0.
        std::vector<std::string> Start(double period)
        {
            std::vector<std::string> inputs;
            for (int width : this->inputWidths)
            {
                inputs.push_back(std::string(width, '0'));
            }
            for (int i = 0; !this->configuration.resetPort.empty() && i < this->configuration.resetCycles; i++)
            {
                this->Step(period, true, inputs, true);
            }
            this->SendLine("READ|" + std::to_string(this->ToTicks(period)) + "|" + this->GetResetValue(false) + "|" + Join(inputs));
            return this->ReadOutputs(true);
        }

        // Simulates one clock cycle and returns the outputs at its end
        std::vector<std::string> Step(double period, const std::vector<std::string>& inputs)
        {
            return this->Step(period, false, inputs, false);
        }
    };
} // namespace BlockTypeSupports::GHDLSupport

#endif /* BLOCK_TYPE_SUPPORTS_GHDL_SESSION_H */
