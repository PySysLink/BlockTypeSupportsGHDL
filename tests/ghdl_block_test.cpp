#include "SimulationBlockGhdl.h"

#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

bool booleanOutput(
    const std::vector<std::shared_ptr<PySysLinkBase::OutputPort>>& outputs,
    std::size_t index)
{
    return outputs.at(index)
        ->GetValue()
        ->TryCastToTyped<bool>()
        ->GetPayload();
}

PySysLinkBase::BoolMatrix vectorOutput(
    const std::vector<std::shared_ptr<PySysLinkBase::OutputPort>>& outputs,
    std::size_t index)
{
    return outputs.at(index)
        ->GetValue()
        ->TryCastToTyped<PySysLinkBase::BoolMatrix>()
        ->GetPayload();
}

bool equalsBits(const PySysLinkBase::BoolMatrix& value, const std::string& bits)
{
    if (value.rows() != 1 ||
        value.cols() != static_cast<Eigen::Index>(bits.size())) {
        return false;
    }
    for (std::size_t index = 0; index < bits.size(); ++index) {
        if (value(0, static_cast<Eigen::Index>(index)) !=
            (bits[index] == '1')) {
            return false;
        }
    }
    return true;
}

std::string toBits(const PySysLinkBase::BoolMatrix& value)
{
    std::string bits;
    if (value.rows() == 1) {
        for (Eigen::Index index = 0; index < value.cols(); ++index) {
            bits.push_back(value(0, index) ? '1' : '0');
        }
    }
    return bits;
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc != 4) {
        std::cerr << "Expected GHDL executable, work directory, and VPI bridge\n";
        return 2;
    }

    std::map<std::string, PySysLinkBase::ConfigurationValue> configuration{
        {"Id", std::string("ghdl-test")},
        {"Name", std::string("ghdl-test")},
        {"InputPortNumber", 2},
        {"OutputPortNumber", 2},
        {"InputPortTypes", std::vector<std::string>{
            "FullySupportedSignalValue.bool",
            "FullySupportedSignalValue.matrix<bool>"}},
        {"OutputPortTypes", std::vector<std::string>{
            "FullySupportedSignalValue.bool",
            "FullySupportedSignalValue.matrix<bool>"}},
        {"SimulationExecutable", std::string(argv[1])},
        {"SimulationArguments", std::vector<std::string>{
            "-r", "--std=08",
            std::string("--workdir=") + argv[2], "ghdl_test_top"}},
        {"TopEntity", std::string("ghdl_test_top")},
        {"ClockPort", std::string("clk")},
        {"ResetPort", std::string("rst")},
        {"ResetActiveLevel", true},
        {"ResetCycles", 1},
        {"BooleanInputs", std::vector<std::string>{"enable"}},
        {"BooleanVectorInputs", std::vector<std::string>{"data_in"}},
        {"BooleanOutputs", std::vector<std::string>{"done"}},
        {"BooleanVectorOutputs", std::vector<std::string>{"data_out"}},
        {"VpiLibraryPath", std::string(argv[3])},
        {"SampleTime", 1e-6},
    };

    try {
        auto missingRunCommand = configuration;
        missingRunCommand["SimulationArguments"] = std::vector<std::string>{};
        try {
            BlockTypeSupports::GHDLSupport::SimulationBlockGhdl invalidBlock(
                std::move(missingRunCommand), nullptr);
            std::cerr << "GHDL command without a run subcommand was accepted\n";
            return 1;
        } catch (const std::invalid_argument& exception) {
            if (std::string(exception.what()).find(
                    "SimulationArguments must include") == std::string::npos) {
                throw;
            }
        }

        BlockTypeSupports::GHDLSupport::SimulationBlockGhdl block(
            std::move(configuration), nullptr);
        if (block.GetInputPortNumber() != 2 || block.GetOutputPortNumber() != 2 ||
            block.GetInputPortTypes().at(1).signalValueType !=
                std::optional<std::string>("matrix<bool>") ||
            block.GetOutputPortTypes().at(1).signalValueType !=
                std::optional<std::string>("matrix<bool>")) {
            std::cerr << "GHDL block did not expose the configured port metadata\n";
            return 1;
        }
        const auto inputs = block.GetInputPorts();
        inputs.at(0)->SetValue(
            std::make_shared<PySysLinkBase::SignalValue<bool>>(false));
        inputs.at(1)->SetValue(
            std::make_shared<PySysLinkBase::SignalValue<
                PySysLinkBase::BoolMatrix>>(
                    (PySysLinkBase::BoolMatrix(1, 4) <<
                     false, false, false, false).finished()));

        auto sampleTime = block.GetSampleTime();
        const auto first = block._ComputeOutputsOfBlock(sampleTime, 0.0);
        if (booleanOutput(first, 0) ||
            !equalsBits(vectorOutput(first, 1), "0000")) {
            std::cerr << "GHDL startup reset was not applied; got done="
                      << booleanOutput(first, 0) << " data="
                      << toBits(vectorOutput(first, 1)) << '\n';
            return 1;
        }

        inputs.at(1)->SetValue(
            std::make_shared<PySysLinkBase::SignalValue<
                PySysLinkBase::BoolMatrix>>(
                    (PySysLinkBase::BoolMatrix(1, 1) << true).finished()));
        try {
            block._ComputeOutputsOfBlock(sampleTime, 1e-6);
            std::cerr << "GHDL accepted a matrix with the wrong vector width\n";
            return 1;
        } catch (const std::invalid_argument& exception) {
            if (std::string(exception.what()).find("1-by-4") ==
                std::string::npos) {
                throw;
            }
        }

        inputs.at(0)->SetValue(
            std::make_shared<PySysLinkBase::SignalValue<bool>>(true));
        inputs.at(1)->SetValue(
            std::make_shared<PySysLinkBase::SignalValue<
                PySysLinkBase::BoolMatrix>>(
                    (PySysLinkBase::BoolMatrix(1, 4) <<
                     true, false, true, false).finished()));
        const auto second = block._ComputeOutputsOfBlock(sampleTime, 1e-6);
        if (!booleanOutput(second, 0) ||
            !equalsBits(vectorOutput(second, 1), "1010")) {
            std::cerr << "GHDL did not capture the next clocked input values; got done="
                      << booleanOutput(second, 0) << " data="
                      << toBits(vectorOutput(second, 1)) << '\n';
            return 1;
        }
    } catch (const std::exception& exception) {
        std::cerr << "GHDL block test failed: " << exception.what() << '\n';
        return 1;
    }

    return 0;
}
