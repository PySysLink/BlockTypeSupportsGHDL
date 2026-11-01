#ifndef BLOCK_TYPE_SUPPORTS_GHDL_SESSION_H
#define BLOCK_TYPE_SUPPORTS_GHDL_SESSION_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <poll.h>
#include <signal.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <dlfcn.h>

extern char** environ;

namespace BlockTypeSupports::GHDLSupport {

struct GhdlStepValues {
    std::vector<bool> booleanOutputs;
    std::vector<std::vector<bool>> vectorOutputs;
};

class GhdlSession {
public:
    GhdlSession(
        const std::string& simulationExecutable,
        const std::vector<std::string>& simulationArguments,
        const std::string& topEntity,
        const std::string& clockPort,
        const std::string& resetPort,
        bool resetActiveLevel,
        int resetCycles,
        const std::vector<std::string>& booleanInputs,
        const std::vector<std::string>& vectorInputs,
        const std::vector<std::string>& booleanOutputs,
        const std::vector<std::string>& vectorOutputs,
        const std::string& vpiLibraryPath)
        : booleanInputs_(booleanInputs),
          vectorInputs_(vectorInputs),
          booleanOutputs_(booleanOutputs),
          vectorOutputs_(vectorOutputs),
          resetPort_(resetPort),
          resetActiveLevel_(resetActiveLevel),
          resetCycles_(resetCycles)
    {
        validateConfiguration(
            simulationExecutable, topEntity, clockPort, resetPort,
            booleanInputs, vectorInputs, booleanOutputs, vectorOutputs,
            resetCycles);
        launch(simulationExecutable, simulationArguments, topEntity, clockPort, resetPort,
               booleanInputs, vectorInputs, booleanOutputs, vectorOutputs,
               vpiLibraryPath);
    }

    ~GhdlSession()
    {
        stop();
    }

    GhdlSession(const GhdlSession&) = delete;
    GhdlSession& operator=(const GhdlSession&) = delete;

    const std::vector<int>& vectorInputWidths() const
    {
        return vectorInputWidths_;
    }

    const std::vector<int>& vectorOutputWidths() const
    {
        return vectorOutputWidths_;
    }

    GhdlStepValues advance(
        double sampleTime,
        const std::vector<bool>& booleanInputs,
        const std::vector<std::vector<bool>>& vectorInputs)
    {
        if (!std::isfinite(sampleTime) || sampleTime <= 0.0) {
            throw std::invalid_argument(
                "GHDL sample time must be finite and greater than zero");
        }
        if (booleanInputs.size() != booleanInputs_.size() ||
            vectorInputs.size() != vectorInputs_.size()) {
            throw std::invalid_argument(
                "GHDL input value counts do not match configured ports");
        }

        const auto cycleTicks = toTicks(sampleTime);
        const auto lowTicks = cycleTicks / 2;
        const auto highTicks = cycleTicks - lowTicks;

        if (!initialized_) {
            for (int cycle = 0;
                 !resetPort_.empty() && cycle < resetCycles_; ++cycle) {
                exchange(lowTicks, highTicks, resetActiveLevel_,
                         std::vector<bool>(booleanInputs_.size(), false),
                         zeroVectors());
            }
            initialized_ = true;
        }

        return exchange(lowTicks, highTicks, !resetActiveLevel_,
                        booleanInputs, vectorInputs);
    }

private:
    static int nextSocketId()
    {
        static std::atomic<int> value{0};
        return ++value;
    }

    static bool isIdentifier(const std::string& value)
    {
        if (value.empty() ||
            !(std::isalpha(static_cast<unsigned char>(value.front())) ||
              value.front() == '_')) {
            return false;
        }
        return std::all_of(value.begin() + 1, value.end(), [](unsigned char ch) {
            return std::isalnum(ch) || ch == '_';
        });
    }

    static std::string lowercase(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        return value;
    }

    static void validatePortNames(
        const std::vector<std::string>& names, const std::string& kind)
    {
        for (const auto& name : names) {
            if (!isIdentifier(name)) {
                throw std::invalid_argument(
                    "GHDL " + kind + " port is not a basic VHDL identifier: " +
                    name);
            }
        }
    }

    static void validateConfiguration(
        const std::string& simulationExecutable,
        const std::string& topEntity,
        const std::string& clockPort,
        const std::string& resetPort,
        const std::vector<std::string>& booleanInputs,
        const std::vector<std::string>& vectorInputs,
        const std::vector<std::string>& booleanOutputs,
        const std::vector<std::string>& vectorOutputs,
        int resetCycles)
    {
        if (simulationExecutable.empty()) {
            throw std::invalid_argument(
                "GHDL SimulationExecutable must not be empty");
        }
        if (topEntity.empty() || !isIdentifier(topEntity)) {
            throw std::invalid_argument(
                "GHDL TopEntity must be a basic VHDL identifier");
        }
        if (!isIdentifier(clockPort)) {
            throw std::invalid_argument(
                "GHDL ClockPort must be a basic VHDL identifier");
        }
        if (!resetPort.empty() && !isIdentifier(resetPort)) {
            throw std::invalid_argument(
                "GHDL ResetPort must be empty or a basic VHDL identifier");
        }
        if (resetCycles < 0) {
            throw std::invalid_argument("GHDL ResetCycles cannot be negative");
        }
        validatePortNames(booleanInputs, "boolean input");
        validatePortNames(vectorInputs, "boolean vector input");
        validatePortNames(booleanOutputs, "boolean output");
        validatePortNames(vectorOutputs, "boolean vector output");

        std::map<std::string, std::string> configuredPorts;
        const auto addPort = [&configuredPorts](const std::string& name,
                                                const std::string& kind) {
            if (!configuredPorts.emplace(lowercase(name), kind).second) {
                throw std::invalid_argument(
                    "GHDL port is configured more than once: " + name);
            }
        };
        addPort(clockPort, "clock");
        if (!resetPort.empty()) {
            addPort(resetPort, "reset");
        }
        for (const auto& name : booleanInputs) {
            addPort(name, "input");
        }
        for (const auto& name : vectorInputs) {
            addPort(name, "vector input");
        }
        for (const auto& name : booleanOutputs) {
            addPort(name, "output");
        }
        for (const auto& name : vectorOutputs) {
            addPort(name, "vector output");
        }
    }

    static std::string join(const std::vector<std::string>& values)
    {
        std::string result;
        for (std::size_t index = 0; index < values.size(); ++index) {
            if (index != 0) {
                result.push_back(';');
            }
            result += values[index];
        }
        return result;
    }

    static std::vector<std::string> split(
        const std::string& value, char delimiter)
    {
        std::vector<std::string> result;
        if (value.empty()) {
            return result;
        }
        std::size_t start = 0;
        while (true) {
            const auto end = value.find(delimiter, start);
            result.push_back(value.substr(
                start, end == std::string::npos ? std::string::npos : end - start));
            if (end == std::string::npos) {
                return result;
            }
            start = end + 1;
        }
    }

    static std::filesystem::path locateVpiLibrary()
    {
        static int libraryAnchor = 0;
        Dl_info info{};
        if (dladdr(&libraryAnchor, &info) == 0 || info.dli_fname == nullptr) {
            throw std::runtime_error(
                "Could not locate the PySysLink GHDL support library");
        }
        return std::filesystem::absolute(info.dli_fname)
            .parent_path() / "pysyslink_ghdl_bridge.vpi";
    }

    static std::vector<std::string> makeChildEnvironment(
        const std::string& socketPath,
        const std::string& topEntity,
        const std::string& clockPort,
        const std::string& resetPort,
        bool resetActiveLevel,
        const std::vector<std::string>& booleanInputs,
        const std::vector<std::string>& vectorInputs,
        const std::vector<std::string>& booleanOutputs,
        const std::vector<std::string>& vectorOutputs)
    {
        const std::array<std::pair<const char*, std::string>, 9> variables{{
            {"PYSYSLINK_GHDL_SOCKET", socketPath},
            {"PYSYSLINK_GHDL_TOP", topEntity},
            {"PYSYSLINK_GHDL_CLOCK", clockPort},
            {"PYSYSLINK_GHDL_RESET", resetPort},
            {"PYSYSLINK_GHDL_RESET_ACTIVE", resetActiveLevel ? "1" : "0"},
            {"PYSYSLINK_GHDL_BOOLEAN_INPUTS", join(booleanInputs)},
            {"PYSYSLINK_GHDL_BOOLEAN_VECTOR_INPUTS", join(vectorInputs)},
            {"PYSYSLINK_GHDL_BOOLEAN_OUTPUTS", join(booleanOutputs)},
            {"PYSYSLINK_GHDL_BOOLEAN_VECTOR_OUTPUTS", join(vectorOutputs)},
        }};
        std::vector<std::string> result;
        for (char** variable = ::environ; variable != nullptr && *variable != nullptr;
             ++variable) {
            const std::string entry(*variable);
            const auto equals = entry.find('=');
            const std::string name = entry.substr(0, equals);
            const auto isManaged = std::any_of(
                variables.begin(), variables.end(), [&name](const auto& managed) {
                    return name == managed.first;
                });
            if (!isManaged) {
                result.push_back(entry);
            }
        }
        for (const auto& variable : variables) {
            result.push_back(
                std::string(variable.first) + "=" + variable.second);
        }
        return result;
    }

    static std::filesystem::path findExecutable(const std::string& executable)
    {
        const auto isExecutable = [](const std::filesystem::path& path) {
            return std::filesystem::is_regular_file(path) &&
                   ::access(path.c_str(), X_OK) == 0;
        };
        if (executable.find('/') != std::string::npos) {
            const auto path = std::filesystem::absolute(executable);
            if (isExecutable(path)) {
                return path;
            }
        } else if (const char* pathEnvironment = std::getenv("PATH")) {
            std::size_t start = 0;
            const std::string paths(pathEnvironment);
            while (start <= paths.size()) {
                const auto end = paths.find(':', start);
                const auto directory = paths.substr(
                    start, end == std::string::npos ? std::string::npos
                                                    : end - start);
                const auto path =
                    std::filesystem::path(directory.empty() ? "." : directory) /
                    executable;
                if (isExecutable(path)) {
                    return std::filesystem::absolute(path);
                }
                if (end == std::string::npos) {
                    break;
                }
                start = end + 1;
            }
        }
        throw std::invalid_argument(
            "GHDL SimulationExecutable is missing or not executable: " +
            executable);
    }

    static void validateSimulationArguments(
        const std::string& executable,
        const std::vector<std::string>& simulationArguments)
    {
        const auto executableName =
            std::filesystem::path(executable).filename().string();
        const bool isGhdlCommand =
            executableName == "ghdl" ||
            (executableName.compare(0, 5, "ghdl-") == 0);
        const bool hasRunCommand = std::any_of(
            simulationArguments.begin(), simulationArguments.end(),
            [](const std::string& argument) {
                return argument == "-r" || argument == "--elab-run";
            });
        if (isGhdlCommand && !hasRunCommand) {
            throw std::invalid_argument(
                "When SimulationExecutable is the GHDL command, "
                "SimulationArguments must include '-r' or '--elab-run', "
                "the design's work-directory/options, and the top entity");
        }
    }

    void launch(
        const std::string& executable,
        const std::vector<std::string>& simulationArguments,
        const std::string& topEntity,
        const std::string& clockPort,
        const std::string& resetPort,
        const std::vector<std::string>& booleanInputs,
        const std::vector<std::string>& vectorInputs,
        const std::vector<std::string>& booleanOutputs,
        const std::vector<std::string>& vectorOutputs,
        const std::string& vpiLibraryPath)
    {
        validateSimulationArguments(executable, simulationArguments);
        const auto executablePath = findExecutable(executable);
        const auto bridgePath = vpiLibraryPath.empty()
            ? locateVpiLibrary()
            : std::filesystem::absolute(vpiLibraryPath);
        if (!std::filesystem::is_regular_file(bridgePath)) {
            throw std::invalid_argument(
                "GHDL VPI bridge library was not found: " + bridgePath.string());
        }

        serverSocket_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (serverSocket_ < 0) {
            throw std::runtime_error("Could not create the GHDL control socket");
        }
        socketPath_ = "/tmp/pslk-ghdl-" + std::to_string(::getpid()) + "-" +
                      std::to_string(nextSocketId()) + ".sock";
        if (socketPath_.size() >= sizeof(sockaddr_un{}.sun_path)) {
            closeSockets();
            throw std::runtime_error("GHDL control socket path is too long");
        }

        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, socketPath_.c_str(), socketPath_.size() + 1);
        if (::bind(serverSocket_, reinterpret_cast<sockaddr*>(&address),
                   sizeof(address)) != 0 ||
            ::listen(serverSocket_, 1) != 0) {
            const std::string reason = std::strerror(errno);
            closeSockets();
            throw std::runtime_error(
                "Could not prepare GHDL control socket: " + reason);
        }
        if (::chmod(socketPath_.c_str(), S_IRUSR | S_IWUSR) != 0) {
            const std::string reason = std::strerror(errno);
            closeSockets();
            throw std::runtime_error(
                "Could not restrict GHDL control socket permissions: " + reason);
        }

        std::vector<std::string> argumentStorage{executablePath.string()};
        argumentStorage.insert(
            argumentStorage.end(), simulationArguments.begin(),
            simulationArguments.end());
        argumentStorage.push_back("--vpi=" + bridgePath.string());
        std::vector<char*> arguments;
        arguments.reserve(argumentStorage.size() + 1);
        for (auto& argument : argumentStorage) {
            arguments.push_back(argument.data());
        }
        arguments.push_back(nullptr);

        auto environmentStorage = makeChildEnvironment(
            socketPath_, topEntity, clockPort, resetPort, resetActiveLevel_,
            booleanInputs, vectorInputs, booleanOutputs, vectorOutputs);
        std::vector<char*> environment;
        environment.reserve(environmentStorage.size() + 1);
        for (auto& variable : environmentStorage) {
            environment.push_back(variable.data());
        }
        environment.push_back(nullptr);

        childPid_ = ::fork();
        if (childPid_ < 0) {
            const std::string reason = std::strerror(errno);
            closeSockets();
            throw std::runtime_error("Could not start GHDL simulator: " + reason);
        }
        if (childPid_ == 0) {
            ::close(serverSocket_);
            ::execve(executablePath.c_str(), arguments.data(), environment.data());
            _exit(127);
        }

        try {
            acceptBridge();
            const auto message = readLine();
            const auto fields = split(message, '|');
            if (fields.empty() || fields[0] != "READY" || fields.size() != 4) {
                if (!fields.empty() && fields[0] == "ERROR") {
                    throw std::runtime_error(
                        "GHDL VPI bridge startup failed: " +
                        (fields.size() > 1 ? fields[1] : std::string("unknown error")));
                }
                throw std::runtime_error(
                    "GHDL VPI bridge returned an invalid startup message");
            }
            precision_ = std::stoi(fields[1]);
            vectorInputWidths_ = parseWidths(fields[2], vectorInputs_.size());
            vectorOutputWidths_ = parseWidths(fields[3], vectorOutputs_.size());
            closeServerSocket();
        } catch (...) {
            stop();
            throw;
        }
    }

    static std::vector<int> parseWidths(
        const std::string& field, std::size_t expectedCount)
    {
        const auto values = split(field, ',');
        if (values.size() != expectedCount) {
            throw std::runtime_error(
                "GHDL VPI bridge reported an unexpected number of vector ports");
        }
        std::vector<int> widths;
        widths.reserve(values.size());
        for (const auto& value : values) {
            const int width = std::stoi(value);
            if (width <= 0) {
                throw std::runtime_error(
                    "GHDL VPI bridge reported an invalid vector width");
            }
            widths.push_back(width);
        }
        return widths;
    }

    void acceptBridge()
    {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (true) {
            pollfd descriptor{serverSocket_, POLLIN, 0};
            const int result = ::poll(&descriptor, 1, 100);
            if (result < 0 && errno != EINTR) {
                throw std::runtime_error(
                    std::string("Could not wait for GHDL VPI bridge: ") +
                    std::strerror(errno));
            }
            if (result > 0) {
                socket_ = ::accept4(
                    serverSocket_, nullptr, nullptr, SOCK_CLOEXEC);
                if (socket_ < 0) {
                    throw std::runtime_error(
                        std::string("Could not accept GHDL VPI bridge: ") +
                        std::strerror(errno));
                }
                return;
            }

            int status = 0;
            const auto childStatus = ::waitpid(childPid_, &status, WNOHANG);
            if (childStatus == childPid_) {
                childPid_ = -1;
                std::string detail;
                if (WIFEXITED(status)) {
                    detail = " with exit code " +
                             std::to_string(WEXITSTATUS(status));
                } else if (WIFSIGNALED(status)) {
                    detail = " after signal " +
                             std::to_string(WTERMSIG(status));
                }
                throw std::runtime_error(
                    "GHDL simulator exited before its VPI bridge connected" +
                    detail);
            }
            if (childStatus < 0 && errno != EINTR) {
                throw std::runtime_error(
                    std::string("Could not inspect GHDL simulator process: ") +
                    std::strerror(errno));
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                throw std::runtime_error(
                    "Timed out waiting for the GHDL VPI bridge");
            }
        }
    }

    uint64_t toTicks(double seconds) const
    {
        if (precision_ < -15 || precision_ > 2) {
            throw std::runtime_error(
                "GHDL reported an unsupported simulation time precision");
        }
        const long double tickSeconds =
            std::pow(10.0L, static_cast<long double>(precision_));
        const long double exactTicks =
            static_cast<long double>(seconds) / tickSeconds;
        if (!std::isfinite(exactTicks) || exactTicks < 2.0L ||
            exactTicks >
                static_cast<long double>(std::numeric_limits<uint64_t>::max())) {
            throw std::invalid_argument(
                "GHDL sample time is outside the simulator's representable range");
        }
        const long double roundedTicks = std::round(exactTicks);
        const long double tolerance =
            1e-8L * std::max(1.0L, std::abs(exactTicks));
        if (std::abs(exactTicks - roundedTicks) > tolerance) {
            throw std::invalid_argument(
                "GHDL sample time is not an integer multiple of the design's "
                "time precision");
        }
        return static_cast<uint64_t>(roundedTicks);
    }

    static std::string bits(const std::vector<bool>& values)
    {
        std::string result;
        result.reserve(values.size());
        for (const bool value : values) {
            result.push_back(value ? '1' : '0');
        }
        return result;
    }

    static std::vector<std::string> vectorBits(
        const std::vector<std::vector<bool>>& values)
    {
        std::vector<std::string> result;
        result.reserve(values.size());
        for (const auto& value : values) {
            if (value.empty()) {
                throw std::invalid_argument(
                    "GHDL boolean vector values must not be empty");
            }
            result.push_back(bits(value));
        }
        return result;
    }

    std::vector<std::vector<bool>> zeroVectors() const
    {
        std::vector<std::vector<bool>> values;
        values.reserve(vectorInputWidths_.size());
        for (const int width : vectorInputWidths_) {
            values.emplace_back(static_cast<std::size_t>(width), false);
        }
        return values;
    }

    static std::string joinComma(const std::vector<std::string>& values)
    {
        std::string result;
        for (std::size_t index = 0; index < values.size(); ++index) {
            if (index != 0) {
                result.push_back(',');
            }
            result += values[index];
        }
        return result;
    }

    GhdlStepValues exchange(
        uint64_t lowTicks,
        uint64_t highTicks,
        bool resetValue,
        const std::vector<bool>& booleanInputs,
        const std::vector<std::vector<bool>>& vectorInputs)
    {
        if (booleanInputs.size() != booleanInputs_.size() ||
            vectorInputs.size() != vectorInputs_.size()) {
            throw std::invalid_argument(
                "GHDL input values do not match configured VHDL ports");
        }
        for (std::size_t index = 0; index < vectorInputs.size(); ++index) {
            if (vectorInputs[index].size() !=
                static_cast<std::size_t>(vectorInputWidths_[index])) {
                throw std::invalid_argument(
                    "GHDL vector input width does not match VHDL port " +
                    vectorInputs_[index]);
            }
        }

        const auto serializedVectors = vectorBits(vectorInputs);
        const std::string command =
            "STEP|" + std::to_string(lowTicks) + "|" +
            std::to_string(highTicks) + "|" + (resetValue ? "1" : "0") + "|" +
            bits(booleanInputs) + "|" + joinComma(serializedVectors) + "\n";
        sendAll(command);
        const auto response = split(readLine(), '|');
        if (response.empty() || response[0] != "OUT" || response.size() != 3) {
            if (!response.empty() && response[0] == "ERROR") {
                throw std::runtime_error(
                    "GHDL simulation failed: " +
                    (response.size() > 1 ? response[1] : std::string("unknown error")));
            }
            throw std::runtime_error(
                "GHDL VPI bridge returned an invalid output message");
        }
        if (response[1].size() != booleanOutputs_.size()) {
            throw std::runtime_error(
                "GHDL scalar output count does not match configured VHDL ports");
        }
        GhdlStepValues result;
        result.booleanOutputs.reserve(response[1].size());
        for (const char bit : response[1]) {
            if (bit != '0' && bit != '1') {
                throw std::runtime_error(
                    "GHDL VPI bridge returned a non-boolean output");
            }
            result.booleanOutputs.push_back(bit == '1');
        }
        const auto outputVectors = split(response[2], ',');
        if (outputVectors.size() != vectorOutputs_.size()) {
            throw std::runtime_error(
                "GHDL vector output count does not match configured VHDL ports");
        }
        result.vectorOutputs.reserve(outputVectors.size());
        for (std::size_t index = 0; index < outputVectors.size(); ++index) {
            if (outputVectors[index].size() !=
                static_cast<std::size_t>(vectorOutputWidths_[index])) {
                throw std::runtime_error(
                    "GHDL vector output width does not match VHDL port " +
                    vectorOutputs_[index]);
            }
            std::vector<bool> values;
            values.reserve(outputVectors[index].size());
            for (const char bit : outputVectors[index]) {
                if (bit != '0' && bit != '1') {
                    throw std::runtime_error(
                        "GHDL vector outputs must be fully resolved to '0' or '1'");
                }
                values.push_back(bit == '1');
            }
            result.vectorOutputs.push_back(std::move(values));
        }
        return result;
    }

    void sendAll(const std::string& value)
    {
        std::size_t sent = 0;
        while (sent < value.size()) {
            const auto result =
                ::send(socket_, value.data() + sent, value.size() - sent,
                       MSG_NOSIGNAL);
            if (result < 0 && errno == EINTR) {
                continue;
            }
            if (result <= 0) {
                throw std::runtime_error(
                    "Could not write to GHDL simulator: " +
                    std::string(std::strerror(errno)));
            }
            sent += static_cast<std::size_t>(result);
        }
    }

    std::string readLine()
    {
        std::string line;
        while (line.size() <= 1024 * 1024) {
            char character = 0;
            const auto result = ::recv(socket_, &character, 1, 0);
            if (result < 0 && errno == EINTR) {
                continue;
            }
            if (result <= 0) {
                throw std::runtime_error(
                    "GHDL simulator closed its control connection");
            }
            if (character == '\n') {
                return line;
            }
            line.push_back(character);
        }
        throw std::runtime_error(
            "GHDL simulator response exceeded the maximum message size");
    }

    void closeSockets() noexcept
    {
        if (socket_ >= 0) {
            ::close(socket_);
            socket_ = -1;
        }
        closeServerSocket();
        if (!socketPath_.empty()) {
            ::unlink(socketPath_.c_str());
            socketPath_.clear();
        }
    }

    void closeServerSocket() noexcept
    {
        if (serverSocket_ >= 0) {
            ::close(serverSocket_);
            serverSocket_ = -1;
        }
    }

    void stop() noexcept
    {
        if (socket_ >= 0 && childPid_ > 0) {
            const std::string quit = "QUIT\n";
            std::size_t sent = 0;
            while (sent < quit.size()) {
                const auto result =
                    ::send(socket_, quit.data() + sent, quit.size() - sent,
                           MSG_NOSIGNAL);
                if (result < 0 && errno == EINTR) {
                    continue;
                }
                if (result <= 0) {
                    break;
                }
                sent += static_cast<std::size_t>(result);
            }
        }
        if (childPid_ > 0) {
            int status = 0;
            for (int attempt = 0; attempt < 200; ++attempt) {
                const auto result = ::waitpid(childPid_, &status, WNOHANG);
                if (result == childPid_) {
                    childPid_ = -1;
                    break;
                }
                if (result < 0 && errno != EINTR) {
                    childPid_ = -1;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            if (childPid_ > 0) {
                ::kill(childPid_, SIGTERM);
                while (::waitpid(childPid_, &status, 0) < 0 && errno == EINTR) {
                }
                childPid_ = -1;
            }
        }
        closeSockets();
    }

    std::vector<std::string> booleanInputs_;
    std::vector<std::string> vectorInputs_;
    std::vector<std::string> booleanOutputs_;
    std::vector<std::string> vectorOutputs_;
    std::string resetPort_;
    bool resetActiveLevel_;
    int resetCycles_;
    pid_t childPid_ = -1;
    int serverSocket_ = -1;
    int socket_ = -1;
    std::string socketPath_;
    int precision_ = 0;
    std::vector<int> vectorInputWidths_;
    std::vector<int> vectorOutputWidths_;
    bool initialized_ = false;
};

}  // namespace BlockTypeSupports::GHDLSupport

#endif
