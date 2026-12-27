#include <PySysLinkBase/IBlockFactory.h>
#include <PySysLinkBase/Logging.h>

#include "BlockFactoryGhdl.h"

extern "C" void RegisterBlockFactories(
    std::map<std::string, std::shared_ptr<PySysLinkBase::IBlockFactory>>& registry, std::map<std::string, PySysLinkBase::ConfigurationValue> pluginConfiguration)
{
    registry["GHDL"] =
        std::make_shared<BlockTypeSupports::GHDLSupport::BlockFactoryGhdl>(pluginConfiguration);
}

PSL_DEFINE_PLUGIN_LOGGER("plugin/ghdl");
