// Living Settlements -- domain/PatrolRoute.h
// Pure rules of the round a patrol walks (glossary, section 24 of the vision
// document: Patrulha). No type of the game here: tested outside it
// (tests/unit/test_patrolroute.cpp).
//
// A patrol watches a group of people who work spread out (the miners at
// their mines, the people of a house at its stations). Since 0.7.1 (owner,
// 2026-12-06: "se sao grupos de patrulha porque nao agem como grupo?") the
// guards of one patrol move TOGETHER: the patrol has one goal at a time,
// every guard has a spot of a small formation next to it, and the whole
// group goes on to the next place at once.
//
//   - the places of the round are the places where people of the group are
//     working now, in a loop around the centre of the base;
//   - the group stands NEAR a place, never on top of the worker, side by
//     side, and changes side at each visit;
//   - somebody of the group in trouble: the whole group goes there;
//   - nobody of the group working anywhere: the group goes back to the
//     centre of the base.
//
// DISTANCES are in units of the game. About 10 units are 1 metre: read off
// the game's own data on 2026-12-06 (radius of the owner's base 1250, the
// "use range" of a station 18 to 50, buildings 24 to 90 high). The first
// version (0.7.0) took a unit for a metre: a guard had to stop within 90 cm
// of a point and almost never "arrived".
#ifndef LS_DOMAIN_PATROLROUTE_H
#define LS_DOMAIN_PATROLROUTE_H

#include <cstddef>
#include <vector>

namespace ls {
namespace domain {

struct RoutePoint {
    double x, y, z;     // y = height; distances are measured on the ground
    RoutePoint() : x(0.0), y(0.0), z(0.0) {}
    RoutePoint(double ax, double ay, double az) : x(ax), y(ay), z(az) {}
};

static const double PATROL_UNITS_PER_METRE = 10.0;
static const double PATROL_MERGE = 300.0;     // work spots this close are one
                                              // place (30 m)
static const double PATROL_PRESENT = 400.0;   // a person this close to a
                                              // place is "there" (40 m)
static const double PATROL_STANDOFF = 120.0;  // how far from the place the
                                              // group stands (12 m)
static const double PATROL_ALARM_STANDOFF = 30.0; // ... from a person in
                                              // trouble (3 m)
static const double PATROL_SPACING = 35.0;    // between two guards of the
                                              // group (3.5 m)
static const double PATROL_ARRIVE = 60.0;     // "arrived" at the own spot
                                              // (6 m)
static const int    PATROL_ROW = 4;           // guards side by side; the
                                              // others stand behind
static const int    PATROL_MAX_PLACES = 12;
static const int    PATROL_DWELL_ROUNDS = 1;  // rounds watching from one side
                                              // (~10 s). It was 4 until
                                              // 0.7.4; owner, 2026-12-07:
                                              // the patrol must keep walking
static const int    PATROL_WALK_ROUNDS = 8;   // the group did not get to the
                                              // place in this long (~80 s):
                                              // on to the next one
static const int    PATROL_PLACE_KEEP_ROUNDS = 6; // a place stays in the round
                                              // this long after the last
                                              // person left it (~1 min)

static const int    PATROL_DOWN_ROUNDS = 6;   // a person lying knocked out
                                              // in the open calls the group
                                              // for this long (~1 min)

// Squared distance on the ground.
double groundDist2(const RoutePoint& a, const RoutePoint& b);

// Somebody of the group is down in the open: is that still a call for the
// group? Only for the first PATROL_DOWN_ROUNDS rounds: the group goes
// there, stays a while and returns to its round, instead of standing beside
// a person who may lie there for minutes (play session of 0.7.1). A person
// who is FIGHTING always calls the group; that is not asked here.
bool downIsAlarm(unsigned long roundsDown);

// Adds a work spot to the places of the route. Returns the index of the
// place it is part of: a place already within PATROL_MERGE of it, or the
// new one. -1 when the route is full.
int addPlace(std::vector<RoutePoint>& places, const RoutePoint& spot);

// Puts the places in the order of a loop around the centre (by angle), so a
// round goes around the base instead of crossing it back and forth.
void orderAsLoop(std::vector<RoutePoint>& places, double cx, double cz);

// The place nearest to a point; -1 when there is none.
int nearestPlace(const std::vector<RoutePoint>& places, const RoutePoint& p);

// Where guard `ordinal` (0-based) of a group of `guards` stands to watch a
// place: the group stands `standoff` away from it, side by side (at most
// PATROL_ROW in a row, the others behind), PATROL_SPACING apart, at a side
// that changes at every visit (three sides, 120 degrees apart, the first
// one facing the centre of the base). The height is the place's.
RoutePoint standPoint(const RoutePoint& place, double cx, double cz,
                      int visit, int ordinal, int guards, double standoff);

// ---- the group ----
enum SquadGoal {
    GOAL_NONE = 0,
    GOAL_PLACE = 1,     // watching a place of the round, or walking to it
    GOAL_ALARM = 2,     // going to somebody of the group in trouble
    GOAL_HOME = 3,      // nobody working anywhere: the centre of the base
    GOAL_ENEMY = 4      // going to an enemy standing inside the base
};

struct SquadState {
    int        goal;    // SquadGoal
    RoutePoint place;   // the place, the person in trouble, or the centre
    int        visit;   // visits made: picks the side the group stands at
    int        dwell;   // rounds already spent watching the place
    int        walked;  // rounds on the way to it
    unsigned   serial;  // changes whenever the guards must walk again
    SquadState() : goal(GOAL_NONE), visit(0), dwell(0), walked(0), serial(0) {}
};

// What one round changed for the group (why the guards walk again).
enum SquadChange {
    SQUAD_KEEP = 0,         // same goal, same spots
    SQUAD_START = 1,        // first place of the round
    SQUAD_NEXT_PLACE = 2,   // watched long enough: the next place
    SQUAD_OTHER_SIDE = 3,   // one place only: the same place, another side
    SQUAD_NOT_ARRIVED = 4,  // did not get there: on to the next
    SQUAD_PLACE_GONE = 5,   // nobody works there any more
    SQUAD_BACK_TO_ROUND = 6,// the trouble is over, or people work again
    SQUAD_ALARM = 7,        // somebody of the group is in trouble
    SQUAD_HOME = 8,         // nobody of the group is working anywhere
    SQUAD_ENEMY = 9         // an enemy inside the base: the group attacks
};

// The group has arrived when at least half of the guards who can be moved
// now are at their spots.
bool squadArrived(int present, int arrived);

// One round of the group.
//   places:  the places of the round now, in the order of orderAsLoop;
//   alarms:  where people of the group are in trouble;
//   centre:  of the base;  squadAt: where the group is (its guards' mean);
//   present: guards who can be moved now (not fighting, not selected);
//   arrived: of those, the ones at their spot of the current goal.
// With no guard present nothing changes and no clock runs.
int advanceSquad(SquadState& st, const std::vector<RoutePoint>& places,
                 const std::vector<RoutePoint>& alarms,
                 const RoutePoint& centre, const RoutePoint& squadAt,
                 int present, int arrived);

// The same round, for a patrol that also looks for enemies (glossary:
// Patrulha; owner, 2026-12-07: "se ta dentro da zona da base e ela esta
// passando perto, ela tem que atacar"). `enemies` are the enemies on their
// feet inside the area the patrol watches. An enemy comes before
// everything else: the group goes to the one nearest to it and follows it
// while it moves. With no enemy this is the round above.
int advanceSquad(SquadState& st, const std::vector<RoutePoint>& places,
                 const std::vector<RoutePoint>& alarms,
                 const std::vector<RoutePoint>& enemies,
                 const RoutePoint& centre, const RoutePoint& squadAt,
                 int present, int arrived);

// The places of a round that covers a whole base: at most `maxPlaces`
// of the spots, no two closer than PATROL_MERGE. When the spots do not
// fit, the distance grows until they do, so the places stay spread over
// the base instead of being the first ones of the list. The answer does
// not depend on the order of `spots`.
std::vector<RoutePoint> spreadPlaces(const std::vector<RoutePoint>& spots,
                                     int maxPlaces);

// How far from its goal the group stands.
double standoffOf(int goal);

} // namespace domain
} // namespace ls

#endif // LS_DOMAIN_PATROLROUTE_H
