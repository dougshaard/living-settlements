// Living Settlements -- features/Patrols.h
// PATRULHA (glossary, section 24 of the vision document; owner, 2026-12-06):
// a Guarda the player put on the round of a group -- the Mineradores, the
// Refinadores or the people of a house -- walks a loop through the PLACES
// that group works at and stands near each one for a while. It is not the
// game's "follow": the guard is never glued to a person.
//
//   - places = the buildings the people of the group have jobs at, plus
//     anyone of the group who is outside the base somewhere else; within
//     the miner reach of the base (domain::withinMinerReach);
//   - someone of the group down or fighting: the idle guards of that group
//     go there first;
//   - only an IDLE guard is sent anywhere (a guard the player selected, one
//     who is fighting or one who is doing something else is left alone);
//   - the walk is the proven one-shot move order
//     (adapters::emitPreposition), so it only happens while Defesa is in
//     "Agindo";
//   - a guard on a round gives back the turret jobs the mod gave.
//
// The route rules are pure and tested: domain/PatrolRoute.
#ifndef LS_FEATURES_PATROLS_H
#define LS_FEATURES_PATROLS_H

#include <string>
#include <vector>

class GameWorld;

namespace ls {
namespace features {

// One patrolled group, for the menu.
struct PatrolLine {
    std::string target;     // core::patrolTargetOf...: "prof:1", "house:<key>"
    std::string name;       // for the log and for a house: its name
    int guards;             // guards the player put on this round
    int members;            // people of the group (alive)
    int places;             // places in the round now
    int alarms;             // people of the group down or fighting
    PatrolLine() : guards(0), members(0), places(0), alarms(0) {}
};

struct PatrolsView {
    bool known;             // false = no round of the patrols ran yet
    bool observing;         // Defesa is not in "Agindo": nobody is sent
    int  guards;            // guards on a round, all groups
    std::vector<PatrolLine> lines;
    PatrolsView() : known(false), observing(false), guards(0) {}
};

// Once per round, inside the Defense area, before the garrison (a turret a
// patrolling guard gave back is manned again in the same round).
void patrolsTick(GameWorld* world);
void patrolsForgetWorld();
const PatrolsView& patrolsView();

} // namespace features
} // namespace ls

#endif // LS_FEATURES_PATROLS_H
