// Living Settlements -- core/RunSwitches.h
// (formerly core/PocEnv.h, which read poc.txt; ADR-029: the menu is the only
// place of configuration, so nothing is read from a file any more.)
//
// Which features run in the current round. The four area switches are
// derived every round from the area states kept in the save
// (core::applyAreaStates); the two triggers are armed by a button and
// disarmed by the feature that serves them. Main thread only.
#ifndef LS_CORE_RUNSWITCHES_H
#define LS_CORE_RUNSWITCHES_H

namespace ls {
namespace core {

struct RunSwitches {
    bool orchestrator; // Work area on (Observando or Agindo)
    bool garrison;     // Defense area on
    bool medicRole;    // Health area on
    bool haul;         // Logistics area on
    bool haulOnce;     // trigger: one transport cycle now (dev tools)
    bool clearJobs;    // trigger: remove every permanent job (dev tools)
    RunSwitches() : orchestrator(false), garrison(false), medicRole(false),
                    haul(false), haulOnce(false), clearJobs(false) {}
};

const RunSwitches& runSwitches();
RunSwitches& runSwitchesMutable();

} // namespace core
} // namespace ls

#endif // LS_CORE_RUNSWITCHES_H
