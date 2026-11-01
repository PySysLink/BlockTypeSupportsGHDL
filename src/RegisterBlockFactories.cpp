#include <PySysLinkBase/IBlockFactory.h>
#include "spdlog/spdlog.h"
#include "LoggerInstance.h"

#include "BlockFactoryGhdl.h"

extern "C" void RegisterBlockFactories(
    std::map<std::string, std::shared_ptr<PySysLinkBase::IBlockFactory>>& registry, std::map<std::string, PySysLinkBase::ConfigurationValue> pluginConfiguration)
{
    registry["GHDL"] =
        std::make_shared<BlockTypeSupports::GHDLSupport::BlockFactoryGhdl>(pluginConfiguration);
}

extern "C" void RegisterSpdlogLogger(std::shared_ptr<spdlog::logger> logger) {
    BlockTypeSupports::GHDLSupport::LoggerInstance::SetLogger(logger);
    BlockTypeSupports::GHDLSupport::LoggerInstance::GetLogger()->debug("Logger from plugin BlockTypeSupportsGHDLSupport!");
}
