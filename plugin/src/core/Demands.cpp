// Living Settlements -- core/Demands.cpp
// Quadro de demandas (espelho p/ a GUI). ASCII-only. Main thread only.
#include "core/Demands.h"

namespace ls {
namespace core {

namespace {
std::vector<Demand> g_lines;
} // namespace

void demandsSet(const std::vector<Demand>& lines) {
    g_lines = lines;
}

const std::vector<Demand>& demandsGet() {
    return g_lines;
}

} // namespace core
} // namespace ls
