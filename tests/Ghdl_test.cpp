#include <gtest/gtest.h>

#include <PySysLinkBase/Logging.h>

#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "SimulationBlockGhdl.h"

using namespace PySysLinkBase;
using BlockTypeSupports::GHDLSupport::SimulationBlockGhdl;

namespace
{
    using Configuration = std::map<std::string, ConfigurationValue>;
    using Names = std::vector<std::string>;
    using Signal = std::shared_ptr<UnknownTypeSignalValue>;

    Signal Boolean(bool value) { return std::make_shared<SignalValue<bool>>(value); }
    Signal Number(double value) { return std::make_shared<SignalValue<double>>(value); }

    Signal Bits(const std::string& bits)
    {
        BoolMatrix matrix(1, bits.size());
        for (std::size_t i = 0; i < bits.size(); i++)
        {
            matrix(0, i) = bits[i] == '1';
        }
        return std::make_shared<SignalValue<BoolMatrix>>(matrix);
    }

    std::string ToText(const Signal& signal)
    {
        std::ostringstream text;
        if (const auto boolean = std::dynamic_pointer_cast<SignalValue<bool>>(signal))
        {
            text << (boolean->GetPayload() ? "true" : "false");
        }
        else if (const auto matrix = std::dynamic_pointer_cast<SignalValue<BoolMatrix>>(signal))
        {
            for (Eigen::Index i = 0; i < matrix->GetPayload().cols(); i++)
            {
                text << matrix->GetPayload()(0, i);
            }
        }
        else
        {
            text << signal->TryCastToTyped<double>()->GetPayload();
        }
        return text.str();
    }

    std::ostringstream loggedMessages;

    [[maybe_unused]] const PslLogger testLogger = {
        PSL_LEVEL_DEBUG,
        [](int, const char*) { return 1; },
        [](int level, const char* topic, const char* message) { loggedMessages << level << " " << topic << " " << message << "\n"; },
        [](const char*) {}};

    class Ghdl : public testing::Test
    {
        protected:
            static constexpr double period = 1e-6;

            void SetUp() override
            {
                loggedMessages.str("");
#ifndef PYSYSLINK_LOGGING_DISABLED
                PySysLinkBase::Logging::SetLogger(&testLogger);
#endif
            }

            static Configuration GetConfiguration(const std::string& design, const Configuration& changes, const Names& arguments = {})
            {
                const std::string directory = std::string(DESIGNS_DIR) + "/" + design;
                std::string executable = directory + "/" + design;
                Names allArguments;
                if (!std::filesystem::exists(executable))
                {
                    executable = GHDL_EXECUTABLE;
                    allArguments = {"-r", "--std=08", "--workdir=" + directory, design};
                }
                allArguments.insert(allArguments.end(), arguments.begin(), arguments.end());
                Configuration configuration = changes;
                configuration.insert({
                    {"Id", std::string("block")}, {"Name", std::string("block")},
                    {"SimulationExecutable", executable}, {"SimulationArguments", allArguments}, {"VpiLibraryPath", std::string(VPI_LIBRARY_PATH)},
                    {"TopEntity", design}, {"ClockPort", std::string("clk")}, {"ResetPort", std::string("")},
                    {"ResetActiveLevel", true}, {"ResetCycles", 1}, {"SampleTime", period}});
                return configuration;
            }

            static std::shared_ptr<SimulationBlockGhdl> CreateBlock(const Configuration& configuration)
            {
                return std::make_shared<SimulationBlockGhdl>(configuration, nullptr);
            }

            static std::shared_ptr<SimulationBlockGhdl> CreateRegisterBank(Configuration changes = {})
            {
                changes.insert({{"ResetPort", std::string("rst")}, {"BooleanInputs", Names{"enable"}}, {"BooleanVectorInputs", Names{"data_in"}},
                    {"BooleanOutputs", Names{"done", "parity"}}, {"BooleanVectorOutputs", Names{"data_out"}}});
                return CreateBlock(GetConfiguration("register_bank", changes));
            }

            static std::shared_ptr<SimulationBlockGhdl> CreateAccumulator(const Names& arguments = {})
            {
                return CreateBlock(GetConfiguration("accumulator", {{"ResetPort", std::string("rst_n")}, {"ResetActiveLevel", false},
                    {"UnsignedInputs", Names{"gain"}}, {"SignedInputs", Names{"increment", "offset"}},
                    {"UnsignedOutputs", Names{"count"}}, {"SignedOutputs", Names{"total", "shifted"}}}, arguments));
            }

            // What the engine does in one time hit. Returns the outputs for that time.
            static Names Step(SimulationBlockGhdl& block, int sample, const std::vector<Signal>& inputs)
            {
                block.ComputeOutputsOfBlock(block.GetSampleTime(), sample * period);
                for (std::size_t i = 0; i < inputs.size(); i++)
                {
                    block.GetInputPorts()[i]->SetValue(inputs[i]);
                }
                block.UpdateStates(block.GetSampleTime(), sample * period);
                Names outputs;
                for (const auto& port : block.GetOutputPorts())
                {
                    outputs.push_back(ToText(port->GetValue()));
                }
                return outputs;
            }

            static void ExpectError(const std::string& message, const std::function<void()>& function)
            {
                try
                {
                    function();
                    ADD_FAILURE() << "There was no error, expected: " << message;
                }
                catch (const std::exception& e)
                {
                    EXPECT_NE(std::string(e.what()).find(message), std::string::npos) << e.what();
                }
            }
    };
}

TEST_F(Ghdl, RegistersDelayOneSample)
{
    auto block = this->CreateRegisterBank();
    EXPECT_EQ(this->Step(*block, 0, {Boolean(true), Bits("1010")}), (Names{"false", "false", "0000"})); // After the reset
    EXPECT_EQ(this->Step(*block, 1, {Boolean(true), Bits("0111")}), (Names{"true", "false", "1010"}));
    EXPECT_EQ(this->Step(*block, 2, {Boolean(false), Bits("0001")}), (Names{"true", "true", "0111"}));
    EXPECT_EQ(this->Step(*block, 3, {Boolean(true), Bits("0001")}), (Names{"false", "true", "0111"}));
    EXPECT_EQ(this->Step(*block, 4, {}), (Names{"true", "true", "0001"}));
}

TEST_F(Ghdl, InitialValuesWithoutReset)
{
    // The reset is not connected, so its bit is unknown and the design does not use it
    auto block = this->CreateRegisterBank({{"ResetPort", std::string("")}});
    EXPECT_EQ(this->Step(*block, 0, {Boolean(false), Bits("0000")}), (Names{"true", "false", "1111"}));
    EXPECT_EQ(this->Step(*block, 1, {}), (Names{"false", "false", "1111"}));
    auto withoutCycles = this->CreateRegisterBank({{"ResetCycles", 0}});
    EXPECT_EQ(this->Step(*withoutCycles, 0, {Boolean(false), Bits("0000")}), (Names{"true", "false", "1111"}));
}

TEST_F(Ghdl, PortTypes)
{
    auto block = this->CreateRegisterBank();
    EXPECT_EQ(block->GetInputPortNumber(), 2);
    EXPECT_EQ(block->GetOutputPortNumber(), 3);
    EXPECT_EQ(block->GetInputPortTypes()[1].signalValueType, "matrix<bool>");
    EXPECT_EQ(this->CreateAccumulator()->GetOutputPortTypes()[0].signalValueType, "double");
    EXPECT_FALSE(block->GetInputPorts()[0]->HasDirectFeedthrough());
}

TEST_F(Ghdl, NumericPorts)
{
    auto block = this->CreateAccumulator();
    // The inputs are gain, increment and offset, and the outputs count, total and shifted
    EXPECT_EQ(this->Step(*block, 0, {Number(2), Number(-5), Number(-100)}), (Names{"0", "0", "0"}));
    EXPECT_EQ(this->Step(*block, 1, {Number(15), Number(7.6), Number(100)}), (Names{"1", "-10", "-105"}));
    EXPECT_EQ(this->Step(*block, 2, {Number(1), Number(18), Number(0)}), (Names{"2", "110", "108"}));
    EXPECT_EQ(this->Step(*block, 3, {Number(0), Number(-128), Number(0)}), (Names{"3", "0", "18"})); // 128 does not fit, and resize keeps the sign bit
    for (int i = 4; i <= 9; i++)
    {
        EXPECT_EQ(this->Step(*block, i, {Number(0), Number(127), Number(0)})[0], std::to_string(i % 8));
    }
}

TEST_F(Ghdl, NumericValuesOutOfRange)
{
    auto block = this->CreateAccumulator();
    this->Step(*block, 0, {Number(0), Number(0), Number(0)});
    this->ExpectError("The value 16.000000 does not fit in the input gain", [&] { this->Step(*block, 1, {Number(16), Number(0), Number(0)}); });
    this->ExpectError("its range is from -128 to 127", [&] { this->Step(*block, 2, {Number(0), Number(-129), Number(0)}); });
    this->ExpectError("does not fit", [&] { this->Step(*block, 3, {Number(NAN), Number(0), Number(0)}); });
    this->ExpectError("does not fit", [&] { this->Step(*block, 4, {Number(-1), Number(0), Number(0)}); });
}

TEST_F(Ghdl, Generics)
{
    auto block = this->CreateAccumulator({"-gWIDTH=20"});
    this->Step(*block, 0, {Number(10), Number(-50000), Number(0)});
    EXPECT_EQ(this->Step(*block, 1, {})[1], "-500000");
}

TEST_F(Ghdl, RegistersWithoutValue)
{
    const Configuration ports = {{"BooleanInputs", Names{"d"}}, {"BooleanOutputs", Names{"q", "weak_value"}}};
    auto block = this->CreateBlock(this->GetConfiguration("pipeline", ports));
    EXPECT_EQ(this->Step(*block, 0, {Boolean(true)}), (Names{"false", "false"})); // There was no clock edge yet
    EXPECT_EQ(this->Step(*block, 1, {Boolean(false)}), (Names{"true", "true"}));
    EXPECT_EQ(this->Step(*block, 2, {}), (Names{"false", "false"}));

    block = this->CreateBlock(this->GetConfiguration("pipeline", ports, {"-gSTAGES=3"}));
    this->Step(*block, 0, {Boolean(true)});
    this->ExpectError("The output q of the VHDL entity pipeline has bits that are not 0 or 1: U", [&] { this->Step(*block, 1, {}); });
}

TEST_F(Ghdl, SeveralBlocksAreIndependent)
{
    auto first = this->CreateAccumulator();
    auto second = this->CreateAccumulator();
    this->Step(*first, 0, {Number(1), Number(3), Number(0)});
    this->Step(*second, 0, {Number(1), Number(4), Number(0)});
    EXPECT_EQ(this->Step(*first, 1, {})[1], "3");
    first.reset();
    EXPECT_EQ(this->Step(*second, 1, {})[1], "4");
    EXPECT_EQ(this->Step(*second, 2, {})[1], "8");
}

TEST_F(Ghdl, RepeatedStepsDoNotAdvance)
{
    auto block = this->CreateAccumulator();
    this->Step(*block, 0, {Number(1), Number(3), Number(0)});
    this->Step(*block, 1, {});
    EXPECT_EQ(this->Step(*block, 1, {})[0], "1");
    this->ExpectError("cannot go back in time", [&] { this->Step(*block, 0, {}); });
}

TEST_F(Ghdl, MessagesOfTheDesign)
{
    auto block = this->CreateBlock(this->GetConfiguration("messages", {{"BooleanInputs", Names{"verbose", "fail"}}}));
    this->Step(*block, 0, {Boolean(true), Boolean(false)});
    this->Step(*block, 1, {Boolean(false), Boolean(true)}); // More than the pipe can store
    this->ExpectError("the design failed", [&] { this->Step(*block, 2, {}); });
#ifndef PYSYSLINK_LOGGING_DISABLED
    EXPECT_NE(loggedMessages.str().find("message number 5000"), std::string::npos);
    EXPECT_NE(loggedMessages.str().find(std::to_string(PSL_LEVEL_ERROR) + " plugin/ghdl GHDL: "), std::string::npos);
#endif
    this->ExpectError("ended before", [&] { this->Step(*block, 3, {}); });
}

TEST_F(Ghdl, WrongPorts)
{
    const auto expectPortError = [&](const std::string& message, const Configuration& ports) {
        this->ExpectError(message, [&] { this->CreateBlock(this->GetConfiguration("messages", ports)); });
    };
    expectPortError("The entity has no port missing", {{"BooleanInputs", Names{"missing"}}});
    expectPortError("The port fail is not an output", {{"BooleanOutputs", Names{"fail"}}});
    expectPortError("The port number is not an input", {{"ClockPort", std::string("number")}});
    expectPortError("The type of the port number is not supported", {{"SignedOutputs", Names{"number"}}});
    expectPortError("has 64 bits, so it is not a scalar", {{"BooleanInputs", Names{"wide"}}});
    expectPortError("the maximum for numeric ports is 53", {{"UnsignedInputs", Names{"wide"}}});
    expectPortError("must have only one bit", {{"ClockPort", std::string("wide")}});
    expectPortError("FAIL is configured more than once", {{"BooleanInputs", Names{"fail", "FAIL"}}});
    expectPortError("is not a basic VHDL identifier", {{"BooleanInputs", Names{"fail;x"}}});
}

TEST_F(Ghdl, WrongVectorWidth)
{
    auto block = this->CreateRegisterBank();
    this->ExpectError("must be a 1-by-4 matrix, not a 1-by-1 one", [&] { this->Step(*block, 0, {Boolean(true), Bits("1")}); });
}

TEST_F(Ghdl, ExecutableOfTheCurrentFolder)
{
    const auto directory = std::filesystem::path(DESIGNS_DIR) / "pipeline";
    if (!std::filesystem::exists(directory / "pipeline"))
    {
        GTEST_SKIP() << "This backend of GHDL does not create executables";
    }
    const auto previousDirectory = std::filesystem::current_path();
    std::filesystem::current_path(directory);
    auto configuration = GetConfiguration("pipeline", {});
    configuration["SimulationExecutable"] = std::string("pipeline");
    EXPECT_NO_THROW(Step(*CreateBlock(configuration), 0, {}));
    std::filesystem::current_path(previousDirectory);
}

TEST_F(Ghdl, WrongConfiguration)
{
    const auto expectConfigurationError = [&](const std::string& message, const Configuration& changes) {
        this->ExpectError(message, [&] { this->CreateBlock(this->GetConfiguration("messages", changes)); });
    };
    expectConfigurationError("SampleTime must be greater than 0", {{"SampleTime", 0.0}});
    expectConfigurationError("ResetCycles cannot be negative", {{"ResetCycles", -1}});
    expectConfigurationError("SimulationArguments must include", {{"SimulationExecutable", std::string(GHDL_EXECUTABLE)}, {"SimulationArguments", Names{}}});
    expectConfigurationError("SimulationExecutable must not be empty", {{"SimulationExecutable", std::string("")}});
    expectConfigurationError("No such file or directory", {{"SimulationExecutable", std::string("/missing/design")}});
    expectConfigurationError("ended before", {{"SimulationExecutable", std::string("true")}});
    expectConfigurationError("The VPI library for GHDL does not exist", {{"VpiLibraryPath", std::string("/missing.vpi")}});
    expectConfigurationError("is not the entity other", {{"TopEntity", std::string("other")}});
}

TEST_F(Ghdl, SampleTimeMustBeRepresentable)
{
    auto block = this->CreateBlock(this->GetConfiguration("pipeline", {{"SampleTime", 1e-16}}));
    this->ExpectError("cannot be represented", [&] { block->ComputeOutputsOfBlock(block->GetSampleTime(), 0); });
}
