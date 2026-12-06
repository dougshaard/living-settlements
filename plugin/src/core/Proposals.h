// Living Settlements -- core/Proposals.h
// Proposals of the areas in "Observando" (ADR-035; glossary, section 24 of
// the vision document: Proposta).
//
// How it works: while an area is Observando, its feature still runs and
// decides what it would do, but the single writer (adapters/OrderEmitter)
// does not write. A job it would give is recorded here as a proposal, with
// who, what and where. The menu lists the proposals; the player approves or
// refuses each one. An approved proposal is carried out by the feature
// itself: on the next round in which the feature asks for that same job
// (same person, same place, same task) the single writer lets that one write
// through. So every check of the feature is made again at that moment (free
// slot, turret still unmanned, deficit of medics) and the feature keeps its
// own books. If the feature stops asking for it, the situation changed and
// the approval expires.
//
// Only "give a permanent job" can be proposed in this version. What an area
// would do by removing jobs or by moving people is not proposed: in
// Observando it simply does not happen.
//
// A refusal lasts for the session (it is not saved): the same person is not
// proposed again for the same job at the same place until the game restarts
// or another world is loaded. The features skip a refused person when they
// choose who to propose (isProposalRefused), so the next best one is
// proposed instead. The permanent veto of ADR-036 is a later step.
//
// Main thread only.
#ifndef LS_CORE_PROPOSALS_H
#define LS_CORE_PROPOSALS_H

#include "core/SaveState.h"   // Area

#include <kenshi/Enums.h>     // TaskType

#include <string>
#include <vector>

class Character;
class RootObject;
namespace Ogre { class Vector3; }

namespace ls {
namespace core {

// What the menu shows for one proposal.
struct ProposalView {
    int         id;
    Area        area;
    std::string workerName;
    std::string subjectName;   // "" when the job has no target (medic)
    int         task;          // TaskType, for the text of the menu
    bool        approved;      // approved, waiting for the feature's round
    ProposalView() : id(0), area(AREA_WORK), task(0), approved(false) {}
};

// ---- called by the tick host around each observing feature ----
void proposalsBeginRound(Area a);
void proposalsEndRound(Area a);
// The area is not Observando (or the mod is not operating): drop its
// proposals, approved ones included.
void proposalsClearArea(Area a);
// Another world or the title screen: drop everything, refusals included.
void proposalsClearAll();

// ---- called by the single writer while an area is observing ----
enum ProposeResult {
    PROPOSE_RECORDED = 0,   // the job is a proposal (new or seen again)
    PROPOSE_APPROVED = 1,   // the player approved it: write it now
    PROPOSE_REJECTED = 2    // refused by the player, or the board is full
};
// PROPOSE_APPROVED also removes the proposal from the board: the caller
// must do the write in the same call.
ProposeResult proposeAddPermajob(Area a, Character* worker, RootObject* subject,
                                 TaskType task, const Ogre::Vector3& pos);

// ---- called by the features when they choose who to propose ----
// True when the player refused this person for this job at this place in
// this session. Cheap when nothing was refused.
bool isProposalRefused(Character* worker, RootObject* subject, TaskType task);

// ---- called by the menu ----
const std::vector<ProposalView>& proposalViews();
int  proposalCount(Area a);
void approveProposal(int id);
void refuseProposal(int id);

} // namespace core
} // namespace ls

#endif // LS_CORE_PROPOSALS_H
