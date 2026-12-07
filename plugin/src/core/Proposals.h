// Living Settlements -- core/Proposals.h
// Proposals of the areas in "Observando" (ADR-035; glossary, section 24 of
// the vision document: Proposta).
//
// How it works: while an area is Observando, its feature still runs and
// decides what it would do, but nothing is written. What it would do is
// recorded here as a proposal, with who, what, where and why. The menu lists
// the proposals; the player approves or refuses each one.
//
// Two kinds:
//   - a permanent job (Work, Defense, Health). Recorded by the single writer
//     (adapters/OrderEmitter) in place of the write. An approved one is
//     carried out by the feature itself: on the next round in which the
//     feature asks for that same job, the single writer lets that one write
//     through, so every check of the feature is made again at that moment.
//     A refused one becomes a veto (core/JobLedger, ADR-036): it is kept in
//     the save and can be undone in the menu.
//   - a transport (Logistics). Recorded by the feature before it reserves
//     anything. An approved one is dispatched by the feature on its next
//     round. A refused one is not proposed again in this session.
//
// A proposal the feature stops asking for disappears by itself: the
// situation changed. An approval the feature does not come back for expires.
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

// Why a feature wants something. A code and two numbers, so the menu can say
// it in the player's language.
enum WhyCode {
    WHY_NONE = 0,
    WHY_STATION_VACANT = 1,   // a = skill of the person (-1 = n/a), b = free slots
    WHY_TURRET_UNMANNED = 2,  // a = skill of the person
    WHY_MEDIC_SHORT = 3,      // a = wounded people, b = 1 when the person has a kit
    WHY_RESTORE = 4,          // puts back a job the person already had: never
                              // proposed and never counted as a job of the mod
    WHY_STATION_STARVED = 5,  // transport: a = units the station is short of
    WHY_STOCK_LOW = 6,        // transport: a = units in stock, b = minimum wanted
    WHY_BUILDER_HOME = 7,     // lives in a house of Obras: a = construction skill
    WHY_SITE_WAITING = 8,     // a = construction skill, b = construction sites
    WHY_HOUSE_STATION = 9,    // station of the person's house: a = skill
                              // (-1 = n/a), b = jobs the person already has
    WHY_TRADE_STATION = 10    // station of the person's profession: a = skill
                              // (-1 = n/a), b = jobs the person already has
};

struct Why {
    int code;
    int a;
    int b;
    Why() : code(WHY_NONE), a(0), b(0) {}
    Why(int c, int a_, int b_) : code(c), a(a_), b(b_) {}
};

enum ProposalKind {
    PROPOSAL_JOB = 0,
    PROPOSAL_HAUL = 1
};

// What the menu shows for one proposal.
struct ProposalView {
    int         id;
    Area        area;
    int         kind;          // ProposalKind
    std::string workerName;    // who would do it
    std::string subjectName;   // job: the place ("" = none); haul: destination
    int         task;          // job: TaskType
    std::string itemName;      // haul: what
    int         quantity;      // haul: how many
    std::string fromName;      // haul: origin
    Why         why;
    bool        approved;      // approved, waiting for the feature's round
    ProposalView() : id(0), area(AREA_WORK), kind(PROPOSAL_JOB), task(0),
                     quantity(0), approved(false) {}
};

enum ProposeResult {
    PROPOSE_RECORDED = 0,   // it is a proposal (new or seen again)
    PROPOSE_APPROVED = 1,   // the player approved it: do it now
    PROPOSE_REJECTED = 2    // vetoed or refused by the player, or board full
};

// ---- called by the tick host around each observing feature ----
void proposalsBeginRound(Area a);
void proposalsEndRound(Area a);
// The area is not Observando (or the mod is not operating): drop its
// proposals, approved ones included.
void proposalsClearArea(Area a);
// Another world or the title screen: drop everything.
void proposalsClearAll();

// ---- called by the single writer while an area is observing ----
// PROPOSE_APPROVED also removes the proposal from the board: the caller
// must do the write in the same call.
ProposeResult proposeAddPermajob(Area a, Character* worker, RootObject* subject,
                                 TaskType task, const Ogre::Vector3& pos,
                                 const Why& why);

// ---- called by Logistics while it is observing ----
// `key` identifies the transport (who asks + what). PROPOSE_APPROVED also
// removes the proposal: the caller must dispatch the transport now.
ProposeResult proposeHaul(const std::string& key, const std::string& carrierName,
                          const std::string& itemName, int quantity,
                          const std::string& fromName, const std::string& toName,
                          const Why& why);

// The player refused the transport with this key (kept until the world
// changes).
bool haulRefused(const std::string& key);
// The transport is still wanted and still possible: its proposal, approved
// or not, does not expire in this round.
void keepHaul(const std::string& key);
// true when the proposal of this transport is approved and waiting to be
// done; gives the carrier the player saw when approving.
bool approvedHaulCarrier(const std::string& key, std::string& carrierName);
// The approved plan cannot be done as it was shown (the carrier is gone):
// the proposal goes back to waiting for an answer.
void unapproveHaul(const std::string& key);

// ---- called by the menu ----
const std::vector<ProposalView>& proposalViews();
int  proposalCount(Area a);
void approveProposal(int id);
void refuseProposal(int id);

} // namespace core
} // namespace ls

#endif // LS_CORE_PROPOSALS_H
