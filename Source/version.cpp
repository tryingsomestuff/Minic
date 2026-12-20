#include "definition.hpp"

#if __has_include("minic_build_info.h")
#   include "minic_build_info.h"
#endif
#ifndef MINIC_GIT_COMMIT
#   define MINIC_GIT_COMMIT "unknown"
#endif
#ifndef MINIC_GIT_DIRTY
#   define MINIC_GIT_DIRTY 0
#endif

const std::string MinicVersion = MinicBaseVersion + "-" + MINIC_GIT_COMMIT + (MINIC_GIT_DIRTY ? "-dirty" : "");

std::string MinicVersionWithProcessCount(const int processCount) {
   if (processCount <= 1) return MinicVersion;
   return MinicVersion + "_" + std::to_string(processCount) + "proc";
}
