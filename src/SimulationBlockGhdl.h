#ifndef BLOCK_TYPE_SUPPORTS_GHDL_SIMULATION_BLOCK_H
#define BLOCK_TYPE_SUPPORTS_GHDL_SIMULATION_BLOCK_H

#include <PySysLinkBase/ConfigurationValue.h>
#include <PySysLinkBase/FullySupportedSignalValue.h>
#include <PySysLinkBase/IBlockEventsHandler.h>
#include <PySysLinkBase/ISimulationBlock.h>
#include <PySysLinkBase/PortsAndSignalValues/InputPort.h>
#include <PySysLinkBase/PortsAndSignalValues/OutputPort.h>
#include <PySysLinkBase/PortsAndSignalValues/SignalValue.h>
#include <PySysLinkBase/SampleTime.h>

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "GhdlSession.h"

namespace BlockTypeSupports::GHDLSupport
{
    // Discrete block, each sample is a clock cycle. The cycle between two time hits is simulated at the beginning of the
    // second one, with the inputs of the first one held. So the outputs are always the ones for the current time, and an
    // input that is registered appears at the output one sample later, like in a unit delay.
    class SimulationBlockGhdl : public PySysLinkBase::ISimulationBlock
    {
    private:
        enum class PortKind
        {
            Boolean,
            BooleanVector,
            Unsigned,
            Signed
        };

        struct VhdlPort
        {
            std::string name;
            PortKind kind;
            int width = 1;
        };

        std::vector<VhdlPort> inputs;
        std::vector<VhdlPort> outputs;
        std::vector<std::shared_ptr<PySysLinkBase::InputPort>> inputPorts;
        std::vector<std::shared_ptr<PySysLinkBase::OutputPort>> outputPorts;
        std::unique_ptr<GhdlSession> session;
        std::shared_ptr<PySysLinkBase::SampleTime> sampleTime;

        std::vector<std::string> inputValues;
        bool isStarted = false;
        double lastTime = 0.0;

        // The ports are ordered by kind
        static std::vector<VhdlPort> GetPorts(const std::map<std::string, PySysLinkBase::ConfigurationValue>& configuration, const std::string& direction)
        {
            std::vector<VhdlPort> ports;
            for (const auto& [prefix, kind] : std::vector<std::pair<std::string, PortKind>>{
                {"Boolean", PortKind::Boolean}, {"BooleanVector", PortKind::BooleanVector}, {"Unsigned", PortKind::Unsigned}, {"Signed", PortKind::Signed}})
            {
                if (configuration.count(prefix + direction))
                {
                    for (const auto& name : PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<std::vector<std::string>>(prefix + direction, configuration))
                    {
                        ports.push_back({name, kind});
                    }
                }
            }
            return ports;
        }

        static std::vector<std::string> GetNames(const std::vector<VhdlPort>& ports)
        {
            std::vector<std::string> names;
            for (const auto& port : ports)
            {
                names.push_back(port.name);
            }
            return names;
        }

        static std::map<std::string, PySysLinkBase::ConfigurationValue> AddPortTypes(std::map<std::string, PySysLinkBase::ConfigurationValue> configuration)
        {
            for (const std::string direction : {"Input", "Output"})
            {
                std::vector<std::string> types;
                for (const auto& port : GetPorts(configuration, direction + "s"))
                {
                    types.push_back(port.kind == PortKind::Boolean ? "FullySupportedSignalValue.bool" : port.kind == PortKind::BooleanVector ? "FullySupportedSignalValue.matrix<bool>" : "FullySupportedSignalValue.double");
                }
                configuration[direction + "PortNumber"] = static_cast<int>(types.size());
                configuration[direction + "PortTypes"] = types;
            }
            return configuration;
        }

        static std::shared_ptr<PySysLinkBase::SampleTime> CreateSampleTime(double period)
        {
            if (period == -1.0)
            {
                return std::make_shared<PySysLinkBase::SampleTime>(PySysLinkBase::SampleTimeType::inherited, std::vector<PySysLinkBase::SampleTimeType>{PySysLinkBase::SampleTimeType::discrete});
            }
            if (!std::isfinite(period) || period <= 0.0)
            {
                throw std::invalid_argument("SampleTime must be greater than 0 or equal to -1 for inherited sample time.");
            }
            return std::make_shared<PySysLinkBase::SampleTime>(PySysLinkBase::SampleTimeType::discrete, period);
        }

        static void SetWidths(std::vector<VhdlPort>& ports, const std::vector<int>& widths)
        {
            for (std::size_t i = 0; i < ports.size(); i++)
            {
                ports[i].width = widths.at(i);
                if (ports[i].kind == PortKind::Boolean && ports[i].width != 1)
                {
                    throw std::invalid_argument("The VHDL port " + ports[i].name + " has " + std::to_string(ports[i].width) + " bits, so it is not a scalar boolean port");
                }
                // Wider integers do not fit in a double
                if ((ports[i].kind == PortKind::Unsigned || ports[i].kind == PortKind::Signed) && ports[i].width > 53)
                {
                    throw std::invalid_argument("The VHDL port " + ports[i].name + " has " + std::to_string(ports[i].width) + " bits, and the maximum for numeric ports is 53");
                }
            }
        }

        static std::shared_ptr<PySysLinkBase::UnknownTypeSignalValue> ToSignalValue(const VhdlPort& port, const std::string& bits)
        {
            if (port.kind == PortKind::Boolean)
            {
                return std::make_shared<PySysLinkBase::SignalValue<bool>>(bits == "1");
            }
            if (port.kind == PortKind::BooleanVector)
            {
                PySysLinkBase::BoolMatrix matrix(1, static_cast<Eigen::Index>(bits.size()));
                for (std::size_t i = 0; i < bits.size(); i++)
                {
                    matrix(0, static_cast<Eigen::Index>(i)) = bits[i] == '1';
                }
                return std::make_shared<PySysLinkBase::SignalValue<PySysLinkBase::BoolMatrix>>(matrix);
            }
            double value = 0.0;
            for (char bit : bits)
            {
                value = 2.0 * value + (bit == '1' ? 1.0 : 0.0);
            }
            if (port.kind == PortKind::Signed && bits[0] == '1')
            {
                value -= std::ldexp(1.0, port.width);
            }
            return std::make_shared<PySysLinkBase::SignalValue<double>>(value);
        }

        static std::string ToBits(const VhdlPort& port, const std::shared_ptr<PySysLinkBase::UnknownTypeSignalValue>& signalValue)
        {
            std::string bits(port.width, '0');
            if (port.kind == PortKind::Boolean)
            {
                bits[0] = signalValue->TryCastToTyped<bool>()->GetPayload() ? '1' : '0';
            }
            else if (port.kind == PortKind::BooleanVector)
            {
                const auto matrix = signalValue->TryCastToTyped<PySysLinkBase::BoolMatrix>()->GetPayload();
                if (matrix.rows() != 1 || matrix.cols() != port.width)
                {
                    throw std::invalid_argument("The input " + port.name + " of the VHDL entity must be a 1-by-" + std::to_string(port.width) + " matrix, not a " +
                        std::to_string(matrix.rows()) + "-by-" + std::to_string(matrix.cols()) + " one");
                }
                for (int i = 0; i < port.width; i++)
                {
                    bits[i] = matrix(0, i) ? '1' : '0';
                }
            }
            else
            {
                const double value = std::round(signalValue->TryCastToTyped<double>()->GetPayload());
                const double maximum = std::ldexp(1.0, port.kind == PortKind::Signed ? port.width - 1 : port.width) - 1.0;
                const double minimum = port.kind == PortKind::Signed ? -maximum - 1.0 : 0.0;
                if (!(value >= minimum && value <= maximum)) // It is also false for NaN
                {
                    throw std::invalid_argument("The value " + std::to_string(value) + " does not fit in the input " + port.name + " of the VHDL entity, its range is from " +
                        std::to_string(static_cast<int64_t>(minimum)) + " to " + std::to_string(static_cast<int64_t>(maximum)));
                }
                const auto integer = static_cast<int64_t>(value);
                for (int i = 0; i < port.width; i++)
                {
                    bits[port.width - 1 - i] = (integer >> i) & 1 ? '1' : '0';
                }
            }
            return bits;
        }

        void SetOutputs(const std::vector<std::string>& values)
        {
            for (std::size_t i = 0; i < this->outputs.size(); i++)
            {
                this->outputPorts[i]->SetValue(ToSignalValue(this->outputs[i], values[i]));
            }
        }

    public:
        SimulationBlockGhdl(std::map<std::string, PySysLinkBase::ConfigurationValue> configuration, std::shared_ptr<PySysLinkBase::IBlockEventsHandler> eventHandler)
            : ISimulationBlock(AddPortTypes(configuration), eventHandler), inputs(GetPorts(configuration, "Inputs")), outputs(GetPorts(configuration, "Outputs"))
        {
            using PySysLinkBase::ConfigurationValueManager;
            this->sampleTime = CreateSampleTime(ConfigurationValueManager::TryGetConfigurationValue<double>("SampleTime", configuration));

            GhdlSessionConfiguration sessionConfiguration;
            sessionConfiguration.executable = ConfigurationValueManager::TryGetConfigurationValue<std::string>("SimulationExecutable", configuration);
            sessionConfiguration.arguments = ConfigurationValueManager::TryGetConfigurationValue<std::vector<std::string>>("SimulationArguments", configuration);
            sessionConfiguration.vpiLibraryPath = ConfigurationValueManager::TryGetConfigurationValue<std::string>("VpiLibraryPath", configuration);
            sessionConfiguration.topEntity = ConfigurationValueManager::TryGetConfigurationValue<std::string>("TopEntity", configuration);
            sessionConfiguration.clockPort = ConfigurationValueManager::TryGetConfigurationValue<std::string>("ClockPort", configuration);
            sessionConfiguration.resetPort = ConfigurationValueManager::TryGetConfigurationValue<std::string>("ResetPort", configuration);
            sessionConfiguration.resetActiveLevel = ConfigurationValueManager::TryGetConfigurationValue<bool>("ResetActiveLevel", configuration);
            sessionConfiguration.resetCycles = ConfigurationValueManager::TryGetConfigurationValue<int>("ResetCycles", configuration);
            sessionConfiguration.inputs = GetNames(this->inputs);
            sessionConfiguration.outputs = GetNames(this->outputs);
            this->session = std::make_unique<GhdlSession>(sessionConfiguration);

            SetWidths(this->inputs, this->session->GetInputWidths());
            SetWidths(this->outputs, this->session->GetOutputWidths());
            for (const auto& port : this->inputs)
            {
                this->inputValues.push_back(std::string(port.width, '0'));
                this->inputPorts.push_back(std::make_shared<PySysLinkBase::InputPort>(false, ToSignalValue(port, this->inputValues.back())));
            }
            for (const auto& port : this->outputs)
            {
                this->outputPorts.push_back(std::make_shared<PySysLinkBase::OutputPort>(ToSignalValue(port, std::string(port.width, '0'))));
            }
        }

        const std::shared_ptr<PySysLinkBase::SampleTime> GetSampleTime() const override { return this->sampleTime; }
        void SetSampleTime(std::shared_ptr<PySysLinkBase::SampleTime> sampleTime) override { this->sampleTime = sampleTime; }
        std::vector<std::shared_ptr<PySysLinkBase::InputPort>> GetInputPorts() const override { return this->inputPorts; }
        const std::vector<std::shared_ptr<PySysLinkBase::OutputPort>> GetOutputPorts() const override { return this->outputPorts; }

        const std::vector<std::shared_ptr<PySysLinkBase::OutputPort>> _ComputeOutputsOfBlock(const std::shared_ptr<PySysLinkBase::SampleTime> sampleTime, double currentTime, bool isMinorStep) override
        {
            if (!this->isStarted)
            {
                this->isStarted = true;
                this->SetOutputs(this->session->Start(sampleTime->GetDiscreteSampleTime()));
            }
            else if (currentTime > this->lastTime)
            {
                this->SetOutputs(this->session->Step(sampleTime->GetDiscreteSampleTime(), this->inputValues));
            }
            else if (currentTime < this->lastTime)
            {
                throw std::runtime_error("A GHDL block cannot go back in time");
            }
            this->lastTime = currentTime;
            return this->outputPorts;
        }

        void UpdateStates(const std::shared_ptr<PySysLinkBase::SampleTime> sampleTime, double currentTime) override
        {
            for (std::size_t i = 0; i < this->inputs.size(); i++)
            {
                this->inputValues[i] = ToBits(this->inputs[i], this->inputPorts[i]->GetValue());
            }
        }

        bool _TryUpdateConfigurationValue(std::string keyName, PySysLinkBase::ConfigurationValue value) override
        {
            return false;
        }
    };
} // namespace BlockTypeSupports::GHDLSupport

#endif /* BLOCK_TYPE_SUPPORTS_GHDL_SIMULATION_BLOCK_H */
