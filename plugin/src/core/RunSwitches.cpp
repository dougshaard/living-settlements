// Living Settlements -- core/RunSwitches.cpp
#include "core/RunSwitches.h"

namespace ls {
namespace core {

namespace {
RunSwitches g_switches;
}

const RunSwitches& runSwitches() {
    return g_switches;
}

RunSwitches& runSwitchesMutable() {
    return g_switches;
}

} // namespace core
} // namespace ls
