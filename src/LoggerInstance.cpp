#include "LoggerInstance.h"

namespace BlockTypeSupports::GHDLSupport
{
    std::shared_ptr<spdlog::logger> LoggerInstance::s_logger = nullptr;
} // namespace BlockTypeSupports::GHDLSupport
