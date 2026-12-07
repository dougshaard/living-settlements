// Living Settlements -- features/Patrols.h
// PATRULHA (glossary, section 24 of the vision document; owner, 2026-12-06):
// the Guardas the player put on the round of a group -- the Mineradores, the
// Refinadores or the people of a house -- walk TOGETHER, as one group, a
// loop through the PLACES where that group is working, and stand near each
// one for a while, side by side. It is not the game's "follow": nobody is
// glued to a person.
//
//   - places = the buildings the people of the group have jobs at, while
//     somebody of the group is there (and for about a minute after), within
//     the miner reach of the base (domain::withinMinerReach); for a house,
//     also the house itself;
//   - nobody of the group working anywhere: the patrol goes back to the
//     centre of the base;
//   - someone of the group down or fighting: the whole patrol goes there
//     first;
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

// What a patrol is doing now, for the menu.
enum PatrolState {
    PATROL_WAITING = 0,         // no goal yet (first round, or Observando)
    PATROL_WALKING = 1,         // on the way to a place of the round
    PATROL_WATCHING = 2,        // standing near a place
    PATROL_HELPING = 3,         // going to somebody of the group in trouble
    PATROL_AT_BASE = 4,         // nobody of the group working: at the base
    PATROL_NO_FREE_GUARD = 5,   // every guard is busy, fighting or selected
    PATROL_ATTACKING = 6,       // going to an enemy inside the base
    PATROL_RESERVE = 7          // the Reserva in peace: nobody is sent
                                // anywhere by the patrols (features/Barracks
                                // has them training or resting)
};

// One patrolled group, for the menu.
struct PatrolLine {
    std::string target;     // core::patrolTargetOf...: "prof:1", "house:<key>"
    std::string name;       // for the log and for a house: its name
    int guards;             // guards the player put on this round
    int members;            // people of the group (alive)
    int places;             // places in the round now
    int alarms;             // people of the group down or fighting
    int present;            // guards the mod can move now
    int arrived;            // of those, the ones at their spot
    int state;              // PatrolState
    PatrolLine() : guards(0), members(0), places(0), alarms(0), present(0),
                   arrived(0), state(PATROL_WAITING) {}
};

// The target of the line of the Reserva (glossary): the guards with no
// patrol and no turret. Not a target the player picks, so it is never
// stored.
static const char* const PATROL_RESERVE_TARGET = "base";

struct PatrolsView {
    bool known;             // false = no round of the patrols ran yet
    bool observing;         // Defesa is not in "Agindo": nobody is sent
    int  guards;            // guards on a round, all groups
    int  enemies;           // enemies on their feet inside the base
    bool reserveCalled;     // the Reserva is out as a group: an enemy is
                            // inside the base or a resident is in trouble
    std::vector<PatrolLine> lines;
    PatrolsView() : known(false), observing(false), guards(0), enemies(0),
                    reserveCalled(false) {}
};

// Once per round, inside the Defense area, before the garrison (a turret a
// patrolling guard gave back is manned again in the same round).
void patrolsTick(GameWorld* world);
void patrolsForgetWorld();
const PatrolsView& patrolsView();

} // namespace features
} // namespace ls

#endif // LS_FEATURES_PATROLS_H
