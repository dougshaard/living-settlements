// Living Settlements -- tests/unit/test_patrolroute.cpp
// Tests of the pure rules of the round a patrol walks (domain/PatrolRoute):
// the places of the route, the loop around the base, the next place, where
// the guard stands, how several guards spread.
//
//   cl /nologo /EHsc /W4 /I..\..\plugin\src ..\..\plugin\src\domain\PatrolRoute.cpp
//      test_patrolroute.cpp
#include "domain/PatrolRoute.h"

#include <cmath>
#include <iostream>
#include <vector>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

static bool near(double a, double b) {
    return std::fabs(a - b) < 0.001;
}

static void testPlaces() {
    std::vector<RoutePoint> places;
    CHECK(addPlace(places, RoutePoint(100.0, 5.0, 0.0)));
    // Two miners at the same vein: one place.
    CHECK(!addPlace(places, RoutePoint(110.0, 5.0, 5.0)));
    CHECK(!addPlace(places, RoutePoint(100.0, 90.0, 20.0)));   // height ignored
    // Another vein, farther than the merge distance.
    CHECK(addPlace(places, RoutePoint(100.0, 5.0, 21.0)));
    CHECK_EQ(static_cast<int>(places.size()), 2);
    // The route has a limit.
    std::vector<RoutePoint> many;
    for (int i = 0; i < 40; ++i) {
        addPlace(many, RoutePoint(i * 100.0, 0.0, 0.0));
    }
    CHECK_EQ(static_cast<int>(many.size()), PATROL_MAX_PLACES);
    CHECK(near(groundDist2(RoutePoint(0, 7, 0), RoutePoint(3, 99, 4)), 25.0));
}

static void testLoop() {
    // Four places around the centre (0,0), given out of order.
    std::vector<RoutePoint> p;
    p.push_back(RoutePoint(0.0, 0.0, 100.0));     // angle  90
    p.push_back(RoutePoint(-100.0, 0.0, 0.0));    // angle 180
    p.push_back(RoutePoint(100.0, 0.0, 0.0));     // angle   0
    p.push_back(RoutePoint(0.0, 0.0, -100.0));    // angle -90
    orderAsLoop(p, 0.0, 0.0);
    CHECK(near(p[0].z, -100.0));
    CHECK(near(p[1].x, 100.0));
    CHECK(near(p[2].z, 100.0));
    CHECK(near(p[3].x, -100.0));
    // From a place, the next one around the loop; the last goes to the first.
    CHECK_EQ(nextPlace(p, 0.0, 0.0, p[0]), 1);
    CHECK_EQ(nextPlace(p, 0.0, 0.0, p[1]), 2);
    CHECK_EQ(nextPlace(p, 0.0, 0.0, p[2]), 3);
    CHECK_EQ(nextPlace(p, 0.0, 0.0, p[3]), 0);
    // Standing near a place counts as that place.
    CHECK_EQ(nextPlace(p, 0.0, 0.0, RoutePoint(95.0, 0.0, 10.0)), 2);
    // From somewhere off the route: the first place ahead in the loop.
    CHECK_EQ(nextPlace(p, 0.0, 0.0, RoutePoint(60.0, 0.0, 60.0)), 2);
    CHECK_EQ(nextPlace(p, 0.0, 0.0, RoutePoint(-60.0, 0.0, 60.0)), 3);
    CHECK_EQ(nextPlace(p, 0.0, 0.0, RoutePoint(-60.0, 0.0, 1.0)), 3);
    CHECK_EQ(nextPlace(p, 0.0, 0.0, RoutePoint(-60.0, 0.0, -1.0)), 0);
    CHECK_EQ(nearestPlace(p, RoutePoint(90.0, 0.0, 1.0)), 1);
    // Past the last direction of the route: back to the first place.
    std::vector<RoutePoint> half;
    half.push_back(RoutePoint(100.0, 0.0, 0.0));    // angle  0
    half.push_back(RoutePoint(0.0, 0.0, 100.0));    // angle 90
    orderAsLoop(half, 0.0, 0.0);
    CHECK_EQ(nextPlace(half, 0.0, 0.0, RoutePoint(-60.0, 0.0, 60.0)), 0);
    CHECK_EQ(nextPlace(half, 0.0, 0.0, RoutePoint(60.0, 0.0, 60.0)), 1);

    // One place: always that one. None: none.
    std::vector<RoutePoint> one;
    one.push_back(RoutePoint(50.0, 0.0, 50.0));
    CHECK_EQ(nextPlace(one, 0.0, 0.0, one[0]), 0);
    CHECK_EQ(nextPlace(one, 0.0, 0.0, RoutePoint(-500.0, 0.0, 3.0)), 0);
    std::vector<RoutePoint> none;
    CHECK_EQ(nextPlace(none, 0.0, 0.0, RoutePoint()), -1);
    CHECK_EQ(nearestPlace(none, RoutePoint()), -1);
}

static void testStandPoint() {
    const RoutePoint place(100.0, 7.0, 0.0);
    // Never on top of the worker: always the standoff distance away.
    for (int visit = 0; visit < 7; ++visit) {
        const RoutePoint s = standPoint(place, 0.0, 0.0, visit);
        CHECK(near(std::sqrt(groundDist2(s, place)), PATROL_STANDOFF_M));
        CHECK(near(s.y, 7.0));
    }
    // First side: between the place and the centre of the base.
    const RoutePoint s0 = standPoint(place, 0.0, 0.0, 0);
    CHECK(near(s0.x, 100.0 - PATROL_STANDOFF_M));
    CHECK(near(s0.z, 0.0));
    // The side changes at each visit and comes back after three.
    const RoutePoint s1 = standPoint(place, 0.0, 0.0, 1);
    const RoutePoint s2 = standPoint(place, 0.0, 0.0, 2);
    const RoutePoint s3 = standPoint(place, 0.0, 0.0, 3);
    CHECK(groundDist2(s0, s1) > 100.0);
    CHECK(groundDist2(s1, s2) > 100.0);
    CHECK(groundDist2(s0, s2) > 100.0);
    CHECK(near(s3.x, s0.x));
    CHECK(near(s3.z, s0.z));
    // A place exactly at the centre still gives a point at the distance.
    const RoutePoint c = standPoint(RoutePoint(0.0, 0.0, 0.0), 0.0, 0.0, 0);
    CHECK(near(std::sqrt(groundDist2(c, RoutePoint(0.0, 0.0, 0.0))),
               PATROL_STANDOFF_M));
    // A negative visit number does not break the side.
    const RoutePoint n = standPoint(place, 0.0, 0.0, -1);
    CHECK(near(std::sqrt(groundDist2(n, place)), PATROL_STANDOFF_M));
    // The guard arrives before touching the worker.
    CHECK(PATROL_ARRIVE_M < PATROL_STANDOFF_M);
}

static void testSpread() {
    // One guard starts at the first place.
    CHECK_EQ(startPlace(0, 1, 4), 0);
    // Two guards, four places: opposite sides of the loop.
    CHECK_EQ(startPlace(0, 2, 4), 0);
    CHECK_EQ(startPlace(1, 2, 4), 2);
    // Four guards, four places: one each.
    CHECK_EQ(startPlace(0, 4, 4), 0);
    CHECK_EQ(startPlace(1, 4, 4), 1);
    CHECK_EQ(startPlace(2, 4, 4), 2);
    CHECK_EQ(startPlace(3, 4, 4), 3);
    // More guards than places: still a valid place.
    CHECK_EQ(startPlace(2, 3, 1), 0);
    CHECK_EQ(startPlace(4, 5, 2), 1);
    // Nothing to watch.
    CHECK_EQ(startPlace(0, 1, 0), -1);
    // Odd numbers do not break it.
    CHECK_EQ(startPlace(-1, 2, 4), 0);
    CHECK_EQ(startPlace(1, 0, 4), 0);
}

int main() {
    testPlaces();
    testLoop();
    testStandPoint();
    testSpread();
    std::cout << "test_patrolroute: " << g_checks << " verificacoes, "
              << g_fails << " falhas\n";
    std::cout << (g_fails == 0 ? "OK" : "FALHOU") << "\n";
    return g_fails == 0 ? 0 : 1;
}
