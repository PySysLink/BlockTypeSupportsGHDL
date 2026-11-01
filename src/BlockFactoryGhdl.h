#ifndef BLOCK_TYPE_SUPPORTS_GHDL_BLOCK_FACTORY_H
#define BLOCK_TYPE_SUPPORTS_GHDL_BLOCK_FACTORY_H

#include <PySysLinkBase/IBlockFactory.h>

#include <memory>
#include <utility>

#include "SimulationBlockGhdl.h"

namespace BlockTypeSupports::GHDLSupport {

class BlockFactoryGhdl : public PySysLinkBase::IBlockFactory {
public:
    explicit BlockFactoryGhdl(const std::map<std::string, PySysLinkBase::ConfigurationValue>&)
    {
        
    }

    std::shared_ptr<PySysLinkBase::ISimulationBlock> CreateBlock(
        std::map<std::string, PySysLinkBase::ConfigurationValue> configuration,
        std::shared_ptr<PySysLinkBase::IBlockEventsHandler> eventHandler) override
    {
        return std::make_shared<SimulationBlockGhdl>(
            std::move(configuration), std::move(eventHandler));
    }
};

}  // namespace BlockTypeSupports::GHDLSupport

#endif
