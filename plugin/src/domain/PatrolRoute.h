// Living Settlements -- domain/PatrolRoute.h
// Pure rules of the round a patrol walks (glossary, section 24 of the vision
// document: Patrulha). No type of the game here: tested outside it
// (tests/unit/test_patrolroute.cpp).
//
// A patrol watches a group of people who work spread out (the miners at
// several veins, the people of a house at its stations). The route is the
// list of PLACES those people work at, in a loop around the centre of the
// base. A guard walks from place to place and stands NEAR each one for a
// while, never on top of the worker, at a different side on each visit.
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

// Distances, in the game's metres (the scale Logistics already uses).
static const double PATROL_MERGE_M = 20.0;     // work spots this close are one place
static const double PATROL_STANDOFF_M = 14.0;  // how far from the place a guard stands
static const double PATROL_ARRIVE_M = 9.0;     // "arrived" at the standing point
static const int    PATROL_MAX_PLACES = 16;
static const int    PATROL_DWELL_ROUNDS = 2;   // rounds watching one place (~20 s)
static const int    PATROL_REORDER_ROUNDS = 9; // an idle guard that did not
                                               // get to the place in this
                                               // long (~90 s) goes on to
                                               // the next one

// Squared distance on the ground.
double groundDist2(const RoutePoint& a, const RoutePoint& b);

// Adds a work spot to the places of the route, unless a place is already
// within PATROL_MERGE_M of it or the route is full. True when it was added.
bool addPlace(std::vector<RoutePoint>& places, const RoutePoint& spot);

// Puts the places in the order of a loop around the centre (by angle), so a
// round goes around the base instead of crossing it back and forth.
void orderAsLoop(std::vector<RoutePoint>& places, double cx, double cz);

// The place a guard goes to after `from` (the place the guard was watching,
// or where the guard stands): the next one around the loop. With one place
// it is that place. -1 when there is no place. `places` must be in the
// order of orderAsLoop for the same centre.
int nextPlace(const std::vector<RoutePoint>& places, double cx, double cz,
              const RoutePoint& from);

// The place nearest to a point; -1 when there is none.
int nearestPlace(const std::vector<RoutePoint>& places, const RoutePoint& p);

// Where the guard stands to watch a place: PATROL_STANDOFF_M away from it,
// at a side that changes at every visit (three sides, 120 degrees apart, the
// first one facing the centre of the base). The height is the place's.
RoutePoint standPoint(const RoutePoint& place, double cx, double cz,
                      int visit);

// First place of each guard of a patrol, so that several guards start
// spread over the loop: guard `ordinal` of `guards`, `places` in the route.
int startPlace(int ordinal, int guards, int places);

} // namespace domain
} // namespace ls

#endif // LS_DOMAIN_PATROLROUTE_H
