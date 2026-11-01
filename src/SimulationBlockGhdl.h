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

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "GhdlSession.h"

namespace BlockTypeSupports::GHDLSupport {

class SimulationBlockGhdl : public PySysLinkBase::ISimulationBlock {
public:
    SimulationBlockGhdl(
        std::map<std::string, PySysLinkBase::ConfigurationValue> configuration,
        std::shared_ptr<PySysLinkBase::IBlockEventsHandler> eventHandler)
        : ISimulationBlock(withPortMetadata(configuration), std::move(eventHandler)),
          booleanInputNames_(getNames(configuration, "BooleanInputs")),
          vectorInputNames_(getNames(configuration, "BooleanVectorInputs")),
          booleanOutputNames_(getNames(configuration, "BooleanOutputs")),
          vectorOutputNames_(getNames(configuration, "BooleanVectorOutputs"))
    {
        const auto executable =
            PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<
                std::string>("SimulationExecutable", configuration);
        const auto simulationArguments =
            PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<
                std::vector<std::string>>("SimulationArguments", configuration);
        const auto topEntity =
            PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<
                std::string>("TopEntity", configuration);
        const auto clockPort =
            PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<
                std::string>("ClockPort", configuration);
        const auto resetPort =
            PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<
                std::string>("ResetPort", configuration);
        const auto resetActiveLevel =
            PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<
                bool>("ResetActiveLevel", configuration);
        const int resetCycles =
            PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<
                int>("ResetCycles", configuration);
        const auto vpiLibraryPath =
            PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<
                std::string>("VpiLibraryPath", configuration);

        session_ = std::make_unique<GhdlSession>(
            executable, simulationArguments, topEntity, clockPort, resetPort,
            resetActiveLevel, resetCycles, booleanInputNames_, vectorInputNames_,
            booleanOutputNames_, vectorOutputNames_, vpiLibraryPath);

        for (std::size_t index = 0; index < booleanInputNames_.size(); ++index) {
            inputPorts_.push_back(std::make_shared<PySysLinkBase::InputPort>(
                false, std::make_shared<PySysLinkBase::SignalValue<bool>>(false)));
        }
        for (const int width : session_->vectorInputWidths()) {
            PySysLinkBase::BoolMatrix initialValue(
                1, static_cast<Eigen::Index>(width));
            initialValue.setConstant(false);
            inputPorts_.push_back(std::make_shared<PySysLinkBase::InputPort>(
                false,
                std::make_shared<PySysLinkBase::SignalValue<
                    PySysLinkBase::BoolMatrix>>(std::move(initialValue))));
        }
        for (std::size_t index = 0; index < booleanOutputNames_.size(); ++index) {
            outputPorts_.push_back(std::make_shared<PySysLinkBase::OutputPort>(
                std::make_shared<PySysLinkBase::SignalValue<bool>>(false)));
        }
        for (const int width : session_->vectorOutputWidths()) {
            PySysLinkBase::BoolMatrix initialValue(
                1, static_cast<Eigen::Index>(width));
            initialValue.setConstant(false);
            outputPorts_.push_back(std::make_shared<PySysLinkBase::OutputPort>(
                std::make_shared<PySysLinkBase::SignalValue<
                    PySysLinkBase::BoolMatrix>>(std::move(initialValue))));
        }

        const double configuredSampleTime =
            PySysLinkBase::ConfigurationValueManager::TryGetConfigurationValue<
                double>("SampleTime", configuration);
        if (!std::isfinite(configuredSampleTime) ||
            (configuredSampleTime <= 0.0 && configuredSampleTime != -1.0)) {
            throw std::invalid_argument(
                "SampleTime must be greater than 0 or equal to -1 for inherited "
                "sample time");
        }
        if (configuredSampleTime == -1.0) {
            sampleTime_ = std::make_shared<PySysLinkBase::SampleTime>(
                PySysLinkBase::SampleTimeType::inherited,
                std::vector<PySysLinkBase::SampleTimeType>{
                    PySysLinkBase::SampleTimeType::discrete});
        } else {
            sampleTime_ = std::make_shared<PySysLinkBase::SampleTime>(
                PySysLinkBase::SampleTimeType::discrete, configuredSampleTime);
        }
    }

    const std::shared_ptr<PySysLinkBase::SampleTime> GetSampleTime() const override
    {
        return sampleTime_;
    }

    void SetSampleTime(
        std::shared_ptr<PySysLinkBase::SampleTime> sampleTime) override
    {
        sampleTime_ = std::move(sampleTime);
    }

    std::vector<std::shared_ptr<PySysLinkBase::InputPort>> GetInputPorts() const override
    {
        return inputPorts_;
    }

    const std::vector<std::shared_ptr<PySysLinkBase::OutputPort>> GetOutputPorts()
        const override
    {
        return outputPorts_;
    }

    const std::vector<std::shared_ptr<PySysLinkBase::OutputPort>>
    _ComputeOutputsOfBlock(
        const std::shared_ptr<PySysLinkBase::SampleTime> sampleTime,
        double currentTime,
        bool = false) override
    {
        if (sampleTime == nullptr || sampleTime->GetSampleTimeType() != PySysLinkBase::SampleTimeType::discrete) {
            throw std::invalid_argument("GHDL block requires a discrete sample time");
        }
        const double stepSize = sampleTime->GetDiscreteSampleTime();
        if (!std::isfinite(currentTime) || !std::isfinite(stepSize) ||
            stepSize <= 0.0) {
            throw std::invalid_argument("GHDL block requires finite time and a positive sample time");
        }

        if (hasStepped_) {
            const double tolerance =
                std::max(1e-15, 1e-9 * std::max(std::abs(currentTime), stepSize));
            if (std::abs(currentTime - lastStepStartTime_) <= tolerance) {
                return outputPorts_;
            }
            if (std::abs(currentTime - lastStepEndTime_) > tolerance) {
                throw std::runtime_error(
                    "GHDL block does not support time rollback or skipped "
                    "discrete steps");
            }
        }

        std::vector<bool> booleanInputs;
        booleanInputs.reserve(booleanInputNames_.size());
        for (std::size_t index = 0; index < booleanInputNames_.size(); ++index) {
            booleanInputs.push_back(
                inputPorts_[index]
                    ->GetValue()
                    ->TryCastToTyped<bool>()
                    ->GetPayload());
        }

        std::vector<std::vector<bool>> vectorInputs;
        vectorInputs.reserve(vectorInputNames_.size());
        for (std::size_t index = 0; index < vectorInputNames_.size(); ++index) {
            const auto matrix =
                inputPorts_[booleanInputNames_.size() + index]
                    ->GetValue()
                    ->TryCastToTyped<PySysLinkBase::BoolMatrix>()
                    ->GetPayload();
            const auto expectedWidth = static_cast<Eigen::Index>(
                session_->vectorInputWidths()[index]);
            if (matrix.rows() != 1 || matrix.cols() != expectedWidth) {
                throw std::invalid_argument(
                    "GHDL boolean-vector input " + vectorInputNames_[index] +
                    " must be a 1-by-" + std::to_string(expectedWidth) +
                    " matrix<bool>");
            }
            std::vector<bool> values(static_cast<std::size_t>(expectedWidth));
            for (Eigen::Index bit = 0; bit < expectedWidth; ++bit) {
                values[static_cast<std::size_t>(bit)] = matrix(0, bit);
            }
            vectorInputs.push_back(std::move(values));
        }

        const auto values = session_->advance(stepSize, booleanInputs, vectorInputs);

        for (std::size_t index = 0; index < values.booleanOutputs.size(); ++index) {
            outputPorts_[index]->SetValue(
                std::make_shared<PySysLinkBase::SignalValue<bool>>(
                    values.booleanOutputs[index]));
        }
        for (std::size_t index = 0; index < values.vectorOutputs.size(); ++index) {
            const auto& vector = values.vectorOutputs[index];
            PySysLinkBase::BoolMatrix matrix(
                1, static_cast<Eigen::Index>(vector.size()));
            for (std::size_t bit = 0; bit < vector.size(); ++bit) {
                matrix(0, static_cast<Eigen::Index>(bit)) = vector[bit];
            }
            outputPorts_[booleanOutputNames_.size() + index]->SetValue(
                std::make_shared<PySysLinkBase::SignalValue<
                    PySysLinkBase::BoolMatrix>>(std::move(matrix)));
        }

        lastStepStartTime_ = currentTime;
        lastStepEndTime_ = currentTime + stepSize;
        hasStepped_ = true;
        return outputPorts_;
    }

    bool _TryUpdateConfigurationValue(
        std::string, PySysLinkBase::ConfigurationValue) override
    {
        return false;
    }

private:
    static std::vector<std::string> getNames(
        const std::map<std::string, PySysLinkBase::ConfigurationValue>& configuration,
        const std::string& key)
    {
        if (configuration.find(key) == configuration.end()) {
            return {};
        }
        return PySysLinkBase::ConfigurationValueManager::
            TryGetConfigurationValue<std::vector<std::string>>(key, configuration);
    }

    static std::map<std::string, PySysLinkBase::ConfigurationValue> withPortMetadata(std::map<std::string, PySysLinkBase::ConfigurationValue> configuration)
    {
        const auto booleanInputs = getNames(configuration, "BooleanInputs");
        const auto vectorInputs = getNames(configuration, "BooleanVectorInputs");
        const auto booleanOutputs = getNames(configuration, "BooleanOutputs");
        const auto vectorOutputs = getNames(configuration, "BooleanVectorOutputs");

        std::vector<std::string> inputTypes(
            booleanInputs.size(), "FullySupportedSignalValue.bool");
        inputTypes.insert(
            inputTypes.end(), vectorInputs.size(),
            "FullySupportedSignalValue.matrix<bool>");
        std::vector<std::string> outputTypes(
            booleanOutputs.size(), "FullySupportedSignalValue.bool");
        outputTypes.insert(
            outputTypes.end(), vectorOutputs.size(),
            "FullySupportedSignalValue.matrix<bool>");

        configuration["InputPortNumber"] =
            static_cast<int>(inputTypes.size());
        configuration["OutputPortNumber"] =
            static_cast<int>(outputTypes.size());
        configuration["InputPortTypes"] = std::move(inputTypes);
        configuration["OutputPortTypes"] = std::move(outputTypes);
        return configuration;
    }

    std::vector<std::string> booleanInputNames_;
    std::vector<std::string> vectorInputNames_;
    std::vector<std::string> booleanOutputNames_;
    std::vector<std::string> vectorOutputNames_;
    std::vector<std::shared_ptr<PySysLinkBase::InputPort>> inputPorts_;
    std::vector<std::shared_ptr<PySysLinkBase::OutputPort>> outputPorts_;
    std::unique_ptr<GhdlSession> session_;
    std::shared_ptr<PySysLinkBase::SampleTime> sampleTime_;
    double lastStepStartTime_ = 0.0;
    double lastStepEndTime_ = 0.0;
    bool hasStepped_ = false;
};

}  // namespace BlockTypeSupports::GHDLSupport

#endif
