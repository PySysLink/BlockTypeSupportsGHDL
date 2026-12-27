// VPI module that GHDL loads. It connects a VHDL design with the block, that runs in the PySysLink process, through a
// socket. The messages are text lines, with their fields separated by '|':
//
//   SETUP|entity|clock|reset|inputs|outputs  ->  READY|time precision|input widths|output widths
//   READ|low time|reset|inputs               ->  OUT|outputs    Outputs with the clock at low level
//   STEP|low time|high time|reset|inputs     ->  OUT|outputs    Outputs after a rising edge of the clock
//   QUIT
//
// Port names, widths and values are separated by ',' and the values are strings with one character for each bit. When
// something fails, the answer is ERROR|message.

#include <vpi_user.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include <sys/socket.h>

namespace
{
    struct Port
    {
        vpiHandle handle = nullptr;
        int direction = vpiNoDirection;
        int width = 0;
    };

    struct Bridge
    {
        int socket = -1;
        vpiHandle top = nullptr;
        Port clock;
        Port reset;
        std::vector<Port> inputs;
        std::vector<Port> outputs;
        uint64_t highTime = 1;
    } bridge;

    // PySysLink closed the connection, so there is nobody to tell anything
    struct Disconnected {};

    std::vector<std::string> Split(const std::string& value, char delimiter)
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

    std::string Lowercase(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) { return std::tolower(character); });
        return value;
    }

    void SendLine(const std::string& line)
    {
        const std::string message = line + "\n";
        std::size_t sent = 0;
        while (sent < message.size())
        {
            const auto result = ::send(bridge.socket, message.data() + sent, message.size() - sent, MSG_NOSIGNAL);
            if (result <= 0 && errno != EINTR)
            {
                throw Disconnected();
            }
            sent += result > 0 ? result : 0;
        }
    }

    std::string ReadLine()
    {
        std::string line;
        while (true)
        {
            char character = 0;
            const auto result = ::recv(bridge.socket, &character, 1, 0);
            if (result == 0 || (result < 0 && errno != EINTR))
            {
                throw Disconnected();
            }
            if (result > 0)
            {
                if (character == '\n')
                {
                    return line;
                }
                line.push_back(character);
            }
        }
    }

    // The callbacks are called from GHDL, so exceptions cannot leave them
    template <typename Function>
    PLI_INT32 RunCallback(Function function)
    {
        try
        {
            try
            {
                function();
            }
            catch (const std::exception& exception)
            {
                SendLine(std::string("ERROR|") + exception.what());
                vpi_control(vpiFinish, 1);
            }
        }
        catch (const Disconnected&)
        {
            vpi_control(vpiFinish, 1);
        }
        return 0;
    }

    void Schedule(PLI_INT32 (*callback)(p_cb_data), uint64_t delay)
    {
        s_vpi_time time{};
        time.type = vpiSimTime;
        time.high = static_cast<PLI_UINT32>(delay >> 32);
        time.low = static_cast<PLI_UINT32>(delay & 0xffffffffu);
        s_cb_data data{};
        data.reason = cbAfterDelay;
        data.cb_rtn = callback;
        data.time = &time;
        if (vpi_register_cb(&data) == nullptr)
        {
            throw std::runtime_error("GHDL could not schedule a callback");
        }
    }

    void WritePort(const Port& port, const std::string& bits)
    {
        s_vpi_value value{};
        value.format = vpiBinStrVal;
        value.value.str = const_cast<PLI_BYTE8*>(bits.c_str());
        vpi_put_value(port.handle, &value, nullptr, vpiForceFlag);
    }

    std::string ReadPort(const Port& port)
    {
        s_vpi_value value{};
        value.format = vpiBinStrVal;
        vpi_get_value(port.handle, &value);
        return value.value.str == nullptr ? "" : value.value.str;
    }

    void FindTop(const std::string& name)
    {
        vpiHandle iterator = vpi_iterate(vpiModule, nullptr);
        while (vpiHandle module = iterator == nullptr ? nullptr : vpi_scan(iterator))
        {
            if (Lowercase(vpi_get_str(vpiName, module)) == Lowercase(name))
            {
                bridge.top = module;
            }
        }
        if (bridge.top == nullptr)
        {
            throw std::runtime_error("The simulated design is not the entity " + name);
        }
    }

    std::map<std::string, Port> GetPorts()
    {
        std::map<std::string, Port> ports;
        vpiHandle iterator = vpi_iterate(vpiPort, bridge.top);
        while (vpiHandle handle = iterator == nullptr ? nullptr : vpi_scan(iterator))
        {
            ports[Lowercase(vpi_get_str(vpiName, handle))] = Port{handle, vpi_get(vpiDirection, handle), vpi_get(vpiSize, handle)};
        }
        return ports;
    }

    Port FindPort(const std::map<std::string, Port>& ports, const std::string& name, int direction)
    {
        const auto port = ports.find(Lowercase(name));
        if (port == ports.end())
        {
            throw std::runtime_error("The entity has no port " + name);
        }
        if (port->second.direction != direction)
        {
            throw std::runtime_error("The port " + name + " is not an " + (direction == vpiInput ? "input" : "output"));
        }
        if (port->second.width <= 0)
        {
            throw std::runtime_error("The type of the port " + name + " is not supported");
        }
        return port->second;
    }

    std::string GetWidths(const std::vector<Port>& ports)
    {
        std::string widths;
        for (const auto& port : ports)
        {
            widths += (widths.empty() ? "" : ",") + std::to_string(port.width);
        }
        return widths;
    }

    void Setup()
    {
        const auto fields = Split(ReadLine(), '|');
        if (fields.size() != 6 || fields[0] != "SETUP")
        {
            throw std::runtime_error("Invalid setup message");
        }
        FindTop(fields[1]);
        const auto ports = GetPorts();
        bridge.clock = FindPort(ports, fields[2], vpiInput);
        if (!fields[3].empty())
        {
            bridge.reset = FindPort(ports, fields[3], vpiInput);
        }
        if (bridge.clock.width != 1 || (bridge.reset.handle != nullptr && bridge.reset.width != 1))
        {
            throw std::runtime_error("The clock and the reset must have only one bit");
        }
        for (const auto& name : Split(fields[4], ','))
        {
            bridge.inputs.push_back(FindPort(ports, name, vpiInput));
        }
        for (const auto& name : Split(fields[5], ','))
        {
            bridge.outputs.push_back(FindPort(ports, name, vpiOutput));
        }
        SendLine("READY|" + std::to_string(vpi_get(vpiTimePrecision, bridge.top)) + "|" + GetWidths(bridge.inputs) + "|" + GetWidths(bridge.outputs));
    }

    void ReadCommand();

    PLI_INT32 OnCapture(p_cb_data)
    {
        return RunCallback([]() {
            std::string outputs;
            for (std::size_t i = 0; i < bridge.outputs.size(); i++)
            {
                outputs += (i == 0 ? "" : ",") + ReadPort(bridge.outputs[i]);
            }
            SendLine("OUT|" + outputs);
            ReadCommand();
        });
    }

    PLI_INT32 OnRisingEdge(p_cb_data)
    {
        return RunCallback([]() {
            WritePort(bridge.clock, "1");
            Schedule(&OnCapture, bridge.highTime);
        });
    }

    void WriteInputs(const std::string& reset, const std::string& inputs)
    {
        const auto values = Split(inputs, ',');
        if (values.size() != bridge.inputs.size())
        {
            throw std::runtime_error("Unexpected number of input values");
        }
        for (std::size_t i = 0; i < values.size(); i++)
        {
            WritePort(bridge.inputs[i], values[i]);
        }
        WritePort(bridge.clock, "0");
        if (bridge.reset.handle != nullptr)
        {
            WritePort(bridge.reset, reset);
        }
    }

    void ReadCommand()
    {
        const auto fields = Split(ReadLine(), '|');
        if (fields.size() == 4 && fields[0] == "READ")
        {
            WriteInputs(fields[2], fields[3]);
            Schedule(&OnCapture, std::stoull(fields[1]));
        }
        else if (fields.size() == 5 && fields[0] == "STEP")
        {
            WriteInputs(fields[3], fields[4]);
            bridge.highTime = std::stoull(fields[2]);
            Schedule(&OnRisingEdge, std::stoull(fields[1]));
        }
        else if (fields.size() == 1 && fields[0] == "QUIT")
        {
            vpi_control(vpiFinish, 0);
        }
        else
        {
            throw std::runtime_error("Invalid command");
        }
    }

    PLI_INT32 OnFirstCommand(p_cb_data)
    {
        return RunCallback([]() { ReadCommand(); });
    }

    PLI_INT32 OnStartOfSimulation(p_cb_data)
    {
        return RunCallback([]() {
            const char* socket = std::getenv("PYSYSLINK_GHDL_SOCKET");
            if (socket == nullptr)
            {
                throw Disconnected();
            }
            bridge.socket = std::atoi(socket);
            Setup();
            Schedule(&OnFirstCommand, 1); // Ports cannot be written until the design is initialized
        });
    }

    void RegisterBridge()
    {
        s_cb_data callback{};
        callback.reason = cbStartOfSimulation;
        callback.cb_rtn = &OnStartOfSimulation;
        vpi_register_cb(&callback);
    }
} // namespace

extern "C"
{
    void (*vlog_startup_routines[])() = {RegisterBridge, nullptr};
}
