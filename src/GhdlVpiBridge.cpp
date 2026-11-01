#include <vpi_user.h>

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

struct Bridge {
    int socket = -1;
    std::string topName;
    vpiHandle top = nullptr;
    std::string clockName;
    std::string resetName;
    std::string inputNames;
    std::string vectorInputNames;
    std::string outputNames;
    std::string vectorOutputNames;
    vpiHandle clock = nullptr;
    vpiHandle reset = nullptr;
    std::vector<vpiHandle> booleanInputs;
    std::vector<vpiHandle> vectorInputs;
    std::vector<vpiHandle> booleanOutputs;
    std::vector<vpiHandle> vectorOutputs;
    std::vector<vpiHandle> portIterators;
    std::vector<int> vectorInputWidths;
    std::vector<int> vectorOutputWidths;
    std::vector<std::string> inputBits;
    std::vector<std::string> outputBits;
    std::vector<std::string> outputVectorBits;
    uint64_t lowDelay = 1;
    uint64_t highDelay = 1;
    bool resetValue = false;
} bridge;

std::vector<std::string> split(const std::string& value, char delimiter)
{
    std::vector<std::string> parts;
    if (value.empty()) {
        return parts;
    }
    std::size_t start = 0;
    while (true) {
        const auto end = value.find(delimiter, start);
        parts.push_back(value.substr(
            start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) {
            return parts;
        }
        start = end + 1;
    }
}

std::string requiredEnvironment(const char* name)
{
    const char* value = std::getenv(name);
    if (value == nullptr) {
        throw std::runtime_error(std::string("missing environment variable ") + name);
    }
    return value;
}

void sendAll(const std::string& value)
{
    std::size_t sent = 0;
    while (sent < value.size()) {
        const auto result = ::send(
            bridge.socket, value.data() + sent, value.size() - sent, MSG_NOSIGNAL);
        if (result < 0 && errno == EINTR) {
            continue;
        }
        if (result <= 0) {
            throw std::runtime_error("could not write to the PySysLink socket");
        }
        sent += static_cast<std::size_t>(result);
    }
}

std::string readLine()
{
    std::string line;
    while (line.size() <= 1024 * 1024) {
        char character = 0;
        const auto result = ::recv(bridge.socket, &character, 1, 0);
        if (result < 0 && errno == EINTR) {
            continue;
        }
        if (result <= 0) {
            throw std::runtime_error("PySysLink closed the GHDL socket");
        }
        if (character == '\n') {
            return line;
        }
        line.push_back(character);
    }
    throw std::runtime_error("PySysLink command exceeded the maximum message size");
}

void connectToHost()
{
    const std::string path = requiredEnvironment("PYSYSLINK_GHDL_SOCKET");
    sockaddr_un address{};
    if (path.size() >= sizeof(address.sun_path)) {
        throw std::runtime_error("PySysLink socket path is too long");
    }
    bridge.socket = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (bridge.socket < 0) {
        throw std::runtime_error("could not create the PySysLink socket");
    }
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    if (::connect(
            bridge.socket, reinterpret_cast<sockaddr*>(&address),
            sizeof(address)) != 0) {
        throw std::runtime_error("could not connect to the PySysLink socket");
    }
}

std::vector<std::string> namesFromEnvironment(
    const char* variable, std::string& target)
{
    target = requiredEnvironment(variable);
    return split(target, ';');
}

std::string lowercase(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

void findTop()
{
    vpiHandle iterator = vpi_iterate(vpiModule, nullptr);
    if (iterator == nullptr) {
        throw std::runtime_error("could not enumerate GHDL top-level modules");
    }
    bridge.portIterators.push_back(iterator);
    vpiHandle candidate = nullptr;
    while ((candidate = vpi_scan(iterator)) != nullptr) {
        const char* name = reinterpret_cast<const char*>(
            vpi_get_str(vpiName, candidate));
        if (name != nullptr && lowercase(name) == lowercase(bridge.topName)) {
            bridge.top = candidate;
            return;
        }
    }
    throw std::runtime_error(
        "could not find top-level VHDL entity " + bridge.topName);
}

vpiHandle findPort(const std::string& name, int direction, int expectedWidth)
{
    vpiHandle iterator = vpi_iterate(vpiPort, bridge.top);
    if (iterator == nullptr) {
        throw std::runtime_error(
            "could not enumerate ports for VHDL entity " + bridge.topName);
    }
    bridge.portIterators.push_back(iterator);
    vpiHandle handle = nullptr;
    while ((handle = vpi_scan(iterator)) != nullptr) {
        const char* actualName = reinterpret_cast<const char*>(
            vpi_get_str(vpiName, handle));
        if (actualName != nullptr && lowercase(actualName) == lowercase(name)) {
            break;
        }
    }
    if (handle == nullptr) {
        throw std::runtime_error(
            "could not find top-level VHDL port " + bridge.topName + "." + name);
    }
    if (vpi_get(vpiDirection, handle) != direction) {
        throw std::runtime_error(
            "VHDL port has an unexpected direction: " + name);
    }
    const int width = vpi_get(vpiSize, handle);
    if (expectedWidth > 0 && width != expectedWidth) {
        throw std::runtime_error(
            "VHDL port width mismatch for " + name + ": expected " +
            std::to_string(expectedWidth) + ", got " + std::to_string(width));
    }
    if (width <= 0) {
        throw std::runtime_error("VHDL port has an invalid width: " + name);
    }
    return handle;
}

void appendWidths(std::string& output, const std::vector<int>& widths)
{
    for (std::size_t index = 0; index < widths.size(); ++index) {
        if (index != 0) {
            output.push_back(',');
        }
        output += std::to_string(widths[index]);
    }
}

void setup()
{
    bridge.topName = requiredEnvironment("PYSYSLINK_GHDL_TOP");
    bridge.clockName = requiredEnvironment("PYSYSLINK_GHDL_CLOCK");
    bridge.resetName = requiredEnvironment("PYSYSLINK_GHDL_RESET");
    findTop();

    const auto scalarInputNames =
        namesFromEnvironment("PYSYSLINK_GHDL_BOOLEAN_INPUTS", bridge.inputNames);
    const auto vectorInputNames = namesFromEnvironment(
        "PYSYSLINK_GHDL_BOOLEAN_VECTOR_INPUTS", bridge.vectorInputNames);
    const auto scalarOutputNames =
        namesFromEnvironment("PYSYSLINK_GHDL_BOOLEAN_OUTPUTS", bridge.outputNames);
    const auto vectorOutputNames = namesFromEnvironment(
        "PYSYSLINK_GHDL_BOOLEAN_VECTOR_OUTPUTS", bridge.vectorOutputNames);

    bridge.clock = findPort(bridge.clockName, vpiInput, 1);
    if (!bridge.resetName.empty()) {
        bridge.reset = findPort(bridge.resetName, vpiInput, 1);
    }
    for (const auto& name : scalarInputNames) {
        bridge.booleanInputs.push_back(findPort(name, vpiInput, 1));
    }
    for (const auto& name : vectorInputNames) {
        auto handle = findPort(name, vpiInput, -1);
        bridge.vectorInputs.push_back(handle);
        bridge.vectorInputWidths.push_back(vpi_get(vpiSize, handle));
    }
    for (const auto& name : scalarOutputNames) {
        bridge.booleanOutputs.push_back(findPort(name, vpiOutput, 1));
    }
    for (const auto& name : vectorOutputNames) {
        auto handle = findPort(name, vpiOutput, -1);
        bridge.vectorOutputs.push_back(handle);
        bridge.vectorOutputWidths.push_back(vpi_get(vpiSize, handle));
    }

    bridge.inputBits.resize(bridge.booleanInputs.size());
    bridge.outputBits.resize(bridge.booleanOutputs.size());
    bridge.outputVectorBits.resize(bridge.vectorOutputs.size());
}

std::string widths(const std::vector<int>& values)
{
    std::string result;
    appendWidths(result, values);
    return result;
}

void sendReady()
{
    const int precision = vpi_get(vpiTimePrecision, bridge.top);
    sendAll("READY|" + std::to_string(precision) + "|" +
            widths(bridge.vectorInputWidths) + "|" +
            widths(bridge.vectorOutputWidths) + "\n");
}

bool parseBit(char value)
{
    if (value == '0') {
        return false;
    }
    if (value == '1') {
        return true;
    }
    throw std::runtime_error(
        std::string("expected a binary VHDL value, got '") + value + "'");
}

void writeScalar(vpiHandle handle, bool bit)
{
    s_vpi_value value{};
    std::string bits(1, bit ? '1' : '0');
    value.format = vpiBinStrVal;
    value.value.str = const_cast<PLI_BYTE8*>(bits.c_str());
    vpi_put_value(handle, &value, nullptr, vpiForceFlag);
}

void writeVector(vpiHandle handle, const std::string& bits)
{
    s_vpi_value value{};
    value.format = vpiBinStrVal;
    value.value.str = const_cast<PLI_BYTE8*>(bits.c_str());
    vpi_put_value(handle, &value, nullptr, vpiForceFlag);
}

std::string readVector(vpiHandle handle, int expectedWidth)
{
    s_vpi_value value{};
    value.format = vpiBinStrVal;
    vpi_get_value(handle, &value);
    if (value.value.str == nullptr) {
        throw std::runtime_error("GHDL returned an empty VHDL vector");
    }
    std::string result(value.value.str);
    if (static_cast<int>(result.size()) != expectedWidth) {
        throw std::runtime_error(
            "GHDL returned a VHDL vector with an unexpected width");
    }
    for (char& bit : result) {
        bit = static_cast<char>(
            std::tolower(static_cast<unsigned char>(bit)));
        if (bit != '0' && bit != '1') {
            throw std::runtime_error(
                "VHDL outputs must be fully resolved to '0' or '1'");
        }
    }
    return result;
}

void writeOutputs()
{
    std::string scalarBits;
    for (std::size_t index = 0; index < bridge.booleanOutputs.size(); ++index) {
        s_vpi_value value{};
        value.format = vpiBinStrVal;
        vpi_get_value(bridge.booleanOutputs[index], &value);
        if (value.value.str == nullptr ||
            (value.value.str[0] != '0' && value.value.str[0] != '1') ||
            value.value.str[1] != '\0') {
            throw std::runtime_error(
                "VHDL scalar outputs must be fully resolved to FALSE/TRUE or '0'/'1'");
        }
        scalarBits.push_back(value.value.str[0]);
    }

    std::string vectorBits;
    for (std::size_t index = 0; index < bridge.vectorOutputs.size(); ++index) {
        if (index != 0) {
            vectorBits.push_back(',');
        }
        vectorBits += readVector(
            bridge.vectorOutputs[index], bridge.vectorOutputWidths[index]);
    }
    sendAll("OUT|" + scalarBits + "|" + vectorBits + "\n");
}

void schedule(PLI_INT32 (*callback)(p_cb_data), uint64_t delay)
{
    static s_vpi_time time{};
    static s_cb_data data{};
    time.type = vpiSimTime;
    time.high = static_cast<PLI_UINT32>(delay >> 32);
    time.low = static_cast<PLI_UINT32>(delay & 0xffffffffu);
    data = {};
    data.reason = cbAfterDelay;
    data.cb_rtn = callback;
    data.time = &time;
    if (vpi_register_cb(&data) == nullptr) {
        throw std::runtime_error("GHDL could not schedule a clock callback");
    }
}

void scheduleNextCommand();

PLI_INT32 onCapture(p_cb_data)
{
    try {
        writeOutputs();
        scheduleNextCommand();
    } catch (const std::exception& exception) {
        sendAll(std::string("ERROR|") + exception.what() + "\n");
        vpi_control(vpiFinish, 1);
    }
    return 0;
}

PLI_INT32 onRisingEdge(p_cb_data)
{
    try {
        writeScalar(bridge.clock, true);
        schedule(&onCapture, bridge.highDelay);
    } catch (const std::exception& exception) {
        sendAll(std::string("ERROR|") + exception.what() + "\n");
        vpi_control(vpiFinish, 1);
    }
    return 0;
}

void applyStep(const std::vector<std::string>& fields)
{
    if (fields.size() != 6 || fields[0] != "STEP") {
        throw std::runtime_error("invalid PySysLink step command");
    }
    bridge.lowDelay = std::stoull(fields[1]);
    bridge.highDelay = std::stoull(fields[2]);
    bridge.resetValue = parseBit(fields[3].at(0));
    if (fields[3].size() != 1) {
        throw std::runtime_error("invalid reset value");
    }
    if (fields[4].size() != bridge.booleanInputs.size()) {
        throw std::runtime_error("scalar input count does not match VHDL ports");
    }
    for (std::size_t index = 0; index < bridge.booleanInputs.size(); ++index) {
        writeScalar(bridge.booleanInputs[index], parseBit(fields[4][index]));
    }

    const auto vectorValues = split(fields[5], ',');
    if (vectorValues.size() != bridge.vectorInputs.size()) {
        throw std::runtime_error("vector input count does not match VHDL ports");
    }
    for (std::size_t index = 0; index < bridge.vectorInputs.size(); ++index) {
        if (static_cast<int>(vectorValues[index].size()) !=
            bridge.vectorInputWidths[index]) {
            throw std::runtime_error("vector input width does not match VHDL port");
        }
        for (char bit : vectorValues[index]) {
            if (bit != '0' && bit != '1') {
                throw std::runtime_error("vector input contains a non-binary value");
            }
        }
        writeVector(bridge.vectorInputs[index], vectorValues[index]);
    }

    writeScalar(bridge.clock, false);
    if (bridge.reset != nullptr) {
        writeScalar(bridge.reset, bridge.resetValue);
    }
    schedule(&onRisingEdge, bridge.lowDelay);
}

void scheduleNextCommand()
{
    const auto fields = split(readLine(), '|');
    if (fields.size() == 1 && fields[0] == "QUIT") {
        vpi_control(vpiFinish, 0);
        return;
    }
    applyStep(fields);
}

PLI_INT32 onInitialCommand(p_cb_data)
{
    try {
        scheduleNextCommand();
    } catch (const std::exception& exception) {
        if (bridge.socket >= 0) {
            sendAll(std::string("ERROR|") + exception.what() + "\n");
        }
        vpi_printf(
            const_cast<PLI_BYTE8*>("PySysLink GHDL bridge: %s\n"),
            const_cast<PLI_BYTE8*>(exception.what()));
        vpi_control(vpiFinish, 1);
    }
    return 0;
}

PLI_INT32 onStartOfSimulation(p_cb_data)
{
    try {
        connectToHost();
        setup();
        sendReady();
        schedule(&onInitialCommand, 1);
    } catch (const std::exception& exception) {
        if (bridge.socket >= 0) {
            sendAll(std::string("ERROR|") + exception.what() + "\n");
        }
        vpi_printf(
            const_cast<PLI_BYTE8*>("PySysLink GHDL bridge: %s\n"),
            const_cast<PLI_BYTE8*>(exception.what()));
        vpi_control(vpiFinish, 1);
    }
    return 0;
}

void registerBridge()
{
    static s_cb_data callback{};
    callback.reason = cbStartOfSimulation;
    callback.cb_rtn = &onStartOfSimulation;
    if (vpi_register_cb(&callback) == nullptr) {
        vpi_printf(const_cast<PLI_BYTE8*>(
            "PySysLink GHDL bridge: could not register startup callback\n"));
    }
}

}  // namespace

extern "C" {
void (*vlog_startup_routines[])() = {registerBridge, nullptr};
}
