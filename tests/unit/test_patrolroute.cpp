// Living Settlements -- tests/unit/test_patrolroute.cpp
// Tests of the pure rules of the round a patrol walks (domain/PatrolRoute):
// the places of the route, the loop around the base, the formation the
// group stands in, and the group moving together from place to place.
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

static double dist(const RoutePoint& a, const RoutePoint& b) {
    return std::sqrt(groundDist2(a, b));
}

static void testScale() {
    // The distances are in units of the game, about 10 to the metre: a
    // guard must not have to stop within a step of a point (the 0.7.0 bug).
    CHECK(PATROL_ARRIVE >= 3.0 * PATROL_UNITS_PER_METRE);
    CHECK(PATROL_STANDOFF > PATROL_ARRIVE);
    CHECK(PATROL_MERGE > 2.0 * PATROL_STANDOFF);
    CHECK(PATROL_PRESENT >= PATROL_MERGE);
    CHECK(PATROL_SPACING >= 2.0 * PATROL_UNITS_PER_METRE);
    // A guard a step off the own spot still counts as arrived, so the
    // group does not keep shuffling.
    CHECK(PATROL_SPACING < PATROL_ARRIVE);
}

static void testPlaces() {
    std::vector<RoutePoint> places;
    CHECK_EQ(addPlace(places, RoutePoint(1000.0, 5.0, 0.0)), 0);
    // Two miners at the same vein: one place.
    CHECK_EQ(addPlace(places, RoutePoint(1100.0, 5.0, 50.0)), 0);
    CHECK_EQ(addPlace(places, RoutePoint(1000.0, 900.0, 290.0)), 0); // height ignored
    // Another vein, farther than the merge distance.
    CHECK_EQ(addPlace(places, RoutePoint(1000.0, 5.0, 310.0)), 1);
    CHECK_EQ(static_cast<int>(places.size()), 2);
    // The route has a limit.
    std::vector<RoutePoint> many;
    int full = 0;
    for (int i = 0; i < 40; ++i) {
        if (addPlace(many, RoutePoint(i * 1000.0, 0.0, 0.0)) < 0) {
            ++full;
        }
    }
    CHECK_EQ(static_cast<int>(many.size()), PATROL_MAX_PLACES);
    CHECK_EQ(full, 40 - PATROL_MAX_PLACES);
    CHECK(near(groundDist2(RoutePoint(0, 7, 0), RoutePoint(3, 99, 4)), 25.0));
    CHECK_EQ(nearestPlace(std::vector<RoutePoint>(), RoutePoint()), -1);
    CHECK_EQ(nearestPlace(places, RoutePoint(900.0, 0.0, 400.0)), 1);
    CHECK_EQ(nearestPlace(places, RoutePoint(900.0, 0.0, 10.0)), 0);
}

static void testLoop() {
    // Four places around the centre (0,0), given out of order.
    std::vector<RoutePoint> p;
    p.push_back(RoutePoint(0.0, 0.0, 1000.0));     // angle  90
    p.push_back(RoutePoint(-1000.0, 0.0, 0.0));    // angle 180
    p.push_back(RoutePoint(1000.0, 0.0, 0.0));     // angle   0
    p.push_back(RoutePoint(0.0, 0.0, -1000.0));    // angle -90
    orderAsLoop(p, 0.0, 0.0);
    CHECK(near(p[0].z, -1000.0));
    CHECK(near(p[1].x, 1000.0));
    CHECK(near(p[2].z, 1000.0));
    CHECK(near(p[3].x, -1000.0));
    // Same direction: the nearer one first.
    std::vector<RoutePoint> q;
    q.push_back(RoutePoint(2000.0, 0.0, 0.0));
    q.push_back(RoutePoint(1000.0, 0.0, 0.0));
    orderAsLoop(q, 0.0, 0.0);
    CHECK(near(q[0].x, 1000.0));
}

static void testFormation() {
    const RoutePoint place(1000.0, 7.0, 0.0);
    // One guard: on the line to the centre, the stand-off away.
    const RoutePoint one = standPoint(place, 0.0, 0.0, 0, 0, 1,
                                      PATROL_STANDOFF);
    CHECK(near(one.x, 1000.0 - PATROL_STANDOFF));
    CHECK(near(one.z, 0.0));
    CHECK(near(one.y, 7.0));
    // Three guards: side by side, the middle one where a single one stands,
    // the others one spacing to each side. All near the place, none on it.
    const RoutePoint a = standPoint(place, 0.0, 0.0, 0, 0, 3, PATROL_STANDOFF);
    const RoutePoint b = standPoint(place, 0.0, 0.0, 0, 1, 3, PATROL_STANDOFF);
    const RoutePoint c = standPoint(place, 0.0, 0.0, 0, 2, 3, PATROL_STANDOFF);
    CHECK(near(b.x, one.x));
    CHECK(near(b.z, one.z));
    CHECK(near(dist(a, b), PATROL_SPACING));
    CHECK(near(dist(b, c), PATROL_SPACING));
    CHECK(near(dist(a, c), 2.0 * PATROL_SPACING));
    CHECK(near(a.x, b.x));                      // a straight line
    CHECK(near(c.x, b.x));
    CHECK(dist(a, place) >= PATROL_STANDOFF - 0.001);
    CHECK(dist(a, place) < PATROL_STANDOFF + 2.0 * PATROL_SPACING);
    // The group is a group: nobody farther from a mate than the formation.
    CHECK(dist(a, c) < PATROL_MERGE);
    // Two guards: centred on the side.
    const RoutePoint d0 = standPoint(place, 0.0, 0.0, 0, 0, 2, PATROL_STANDOFF);
    const RoutePoint d1 = standPoint(place, 0.0, 0.0, 0, 1, 2, PATROL_STANDOFF);
    CHECK(near((d0.z + d1.z) / 2.0, 0.0));
    CHECK(near(dist(d0, d1), PATROL_SPACING));
    // Six guards: four in the first row, two behind (farther from the place).
    const RoutePoint r0 = standPoint(place, 0.0, 0.0, 0, 0, 6, PATROL_STANDOFF);
    const RoutePoint r3 = standPoint(place, 0.0, 0.0, 0, 3, 6, PATROL_STANDOFF);
    const RoutePoint r4 = standPoint(place, 0.0, 0.0, 0, 4, 6, PATROL_STANDOFF);
    const RoutePoint r5 = standPoint(place, 0.0, 0.0, 0, 5, 6, PATROL_STANDOFF);
    CHECK(near(dist(r0, r3), 3.0 * PATROL_SPACING));
    CHECK(near(r4.x, 1000.0 - PATROL_STANDOFF - PATROL_SPACING));
    CHECK(near(dist(r4, r5), PATROL_SPACING));
    CHECK(near((r4.z + r5.z) / 2.0, 0.0));
    // Every spot is a different one.
    for (int i = 0; i < 6; ++i) {
        for (int j = i + 1; j < 6; ++j) {
            CHECK(dist(standPoint(place, 0.0, 0.0, 0, i, 6, PATROL_STANDOFF),
                       standPoint(place, 0.0, 0.0, 0, j, 6, PATROL_STANDOFF))
                  >= PATROL_SPACING - 0.001);
        }
    }
    // Another visit: another side, 120 degrees on, the same distance.
    const RoutePoint v1 = standPoint(place, 0.0, 0.0, 1, 0, 1, PATROL_STANDOFF);
    const RoutePoint v2 = standPoint(place, 0.0, 0.0, 2, 0, 1, PATROL_STANDOFF);
    const RoutePoint v3 = standPoint(place, 0.0, 0.0, 3, 0, 1, PATROL_STANDOFF);
    CHECK(near(dist(v1, place), PATROL_STANDOFF));
    CHECK(near(dist(v2, place), PATROL_STANDOFF));
    CHECK(dist(one, v1) > PATROL_STANDOFF);
    CHECK(dist(v1, v2) > PATROL_STANDOFF);
    CHECK(near(v3.x, one.x));                   // three sides, then again
    CHECK(near(v3.z, one.z));
    // A place at the very centre still gives a spot the stand-off away.
    const RoutePoint mid = standPoint(RoutePoint(0.0, 0.0, 0.0), 0.0, 0.0, 0,
                                      0, 1, PATROL_STANDOFF);
    CHECK(near(dist(mid, RoutePoint(0.0, 0.0, 0.0)), PATROL_STANDOFF));
    // Odd numbers do not break it.
    const RoutePoint odd = standPoint(place, 0.0, 0.0, -1, 9, 0,
                                      PATROL_STANDOFF);
    CHECK(near(dist(odd, place), PATROL_STANDOFF));
    // Next to a person in trouble the group stands close.
    CHECK(standoffOf(GOAL_ALARM) < standoffOf(GOAL_PLACE));
    CHECK(near(standoffOf(GOAL_HOME), PATROL_STANDOFF));
}

static void testArrived() {
    CHECK(!squadArrived(0, 0));
    CHECK(squadArrived(1, 1));
    CHECK(!squadArrived(1, 0));
    CHECK(squadArrived(2, 1));      // half is enough
    CHECK(!squadArrived(3, 1));
    CHECK(squadArrived(3, 2));
    CHECK(squadArrived(4, 2));
}

static void testSquadRound() {
    const RoutePoint centre(0.0, 0.0, 0.0);
    std::vector<RoutePoint> places;
    places.push_back(RoutePoint(1000.0, 0.0, 0.0));
    places.push_back(RoutePoint(0.0, 0.0, 1000.0));
    places.push_back(RoutePoint(-1000.0, 0.0, 0.0));
    orderAsLoop(places, 0.0, 0.0);
    const std::vector<RoutePoint> noAlarm;
    SquadState st;
    // No guard can be moved: nothing happens.
    CHECK_EQ(advanceSquad(st, places, noAlarm, centre, centre, 0, 0),
             static_cast<int>(SQUAD_KEEP));
    CHECK_EQ(st.goal, static_cast<int>(GOAL_NONE));
    // The round starts at the place nearest to the group.
    const RoutePoint groupAt(100.0, 0.0, 900.0);
    CHECK_EQ(advanceSquad(st, places, noAlarm, centre, groupAt, 3, 0),
             static_cast<int>(SQUAD_START));
    CHECK_EQ(st.goal, static_cast<int>(GOAL_PLACE));
    CHECK(near(st.place.z, 1000.0));
    const unsigned s1 = st.serial;
    CHECK(s1 != 0u);
    // On the way: the goal stays, for the whole group.
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(advanceSquad(st, places, noAlarm, centre, groupAt, 3, 0),
                 static_cast<int>(SQUAD_KEEP));
    }
    CHECK_EQ(st.serial, s1);
    // Arrived (two of three): watches for PATROL_DWELL_ROUNDS rounds...
    for (int i = 0; i < PATROL_DWELL_ROUNDS; ++i) {
        CHECK_EQ(advanceSquad(st, places, noAlarm, centre, st.place, 3, 2),
                 static_cast<int>(SQUAD_KEEP));
    }
    // ... and then the whole group goes on to the next place of the loop.
    CHECK_EQ(advanceSquad(st, places, noAlarm, centre, st.place, 3, 2),
             static_cast<int>(SQUAD_NEXT_PLACE));
    CHECK(near(st.place.x, -1000.0));
    CHECK(st.serial != s1);
    CHECK_EQ(st.visit, 1);
    CHECK_EQ(st.dwell, 0);
    // The last place of the loop leads to the first.
    for (int i = 0; i <= PATROL_DWELL_ROUNDS; ++i) {
        advanceSquad(st, places, noAlarm, centre, st.place, 3, 3);
    }
    CHECK(near(st.place.x, 1000.0));
    // Never arriving: after PATROL_WALK_ROUNDS the group goes on.
    int change = SQUAD_KEEP;
    int rounds = 0;
    while (change == SQUAD_KEEP && rounds < 100) {
        change = advanceSquad(st, places, noAlarm, centre, centre, 3, 0);
        ++rounds;
    }
    CHECK_EQ(change, static_cast<int>(SQUAD_NOT_ARRIVED));
    CHECK_EQ(rounds, PATROL_WALK_ROUNDS);
    CHECK(near(st.place.z, 1000.0));
    // A guard away fighting does not stop the clock of those who arrived:
    // one of one present is the whole group for now.
    CHECK_EQ(advanceSquad(st, places, noAlarm, centre, st.place, 1, 1),
             static_cast<int>(SQUAD_KEEP));
    CHECK_EQ(st.dwell, 1);
}

static void testSquadOnePlace() {
    const RoutePoint centre(0.0, 0.0, 0.0);
    std::vector<RoutePoint> places;
    places.push_back(RoutePoint(1000.0, 0.0, 0.0));
    const std::vector<RoutePoint> noAlarm;
    SquadState st;
    CHECK_EQ(advanceSquad(st, places, noAlarm, centre, centre, 2, 0),
             static_cast<int>(SQUAD_START));
    for (int i = 0; i < PATROL_DWELL_ROUNDS; ++i) {
        CHECK_EQ(advanceSquad(st, places, noAlarm, centre, st.place, 2, 2),
                 static_cast<int>(SQUAD_KEEP));
    }
    const unsigned before = st.serial;
    // One place only: the group stays with it and changes side.
    CHECK_EQ(advanceSquad(st, places, noAlarm, centre, st.place, 2, 2),
             static_cast<int>(SQUAD_OTHER_SIDE));
    CHECK(near(st.place.x, 1000.0));
    CHECK_EQ(st.visit, 1);
    CHECK(st.serial != before);
    // The place drifts a little (the miners moved along the vein): the same
    // place, nobody walks again.
    places[0] = RoutePoint(1100.0, 0.0, 50.0);
    const unsigned s2 = st.serial;
    CHECK_EQ(advanceSquad(st, places, noAlarm, centre, st.place, 2, 0),
             static_cast<int>(SQUAD_KEEP));
    CHECK_EQ(st.serial, s2);
    CHECK(near(st.place.x, 1100.0));
    // The people went to another vein: the place is gone, the group follows.
    places[0] = RoutePoint(-2000.0, 0.0, 0.0);
    CHECK_EQ(advanceSquad(st, places, noAlarm, centre, st.place, 2, 0),
             static_cast<int>(SQUAD_PLACE_GONE));
    CHECK(near(st.place.x, -2000.0));
}

static void testSquadAlarmAndHome() {
    const RoutePoint centre(0.0, 0.0, 0.0);
    std::vector<RoutePoint> places;
    places.push_back(RoutePoint(1000.0, 0.0, 0.0));
    places.push_back(RoutePoint(-1000.0, 0.0, 0.0));
    orderAsLoop(places, 0.0, 0.0);
    std::vector<RoutePoint> alarms;
    SquadState st;
    advanceSquad(st, places, alarms, centre, RoutePoint(900.0, 0.0, 0.0), 2, 0);
    CHECK(near(st.place.x, 1000.0));
    // Somebody of the group in trouble: the whole group goes there.
    alarms.push_back(RoutePoint(-900.0, 0.0, 200.0));
    CHECK_EQ(advanceSquad(st, places, alarms, centre,
                          RoutePoint(900.0, 0.0, 0.0), 2, 0),
             static_cast<int>(SQUAD_ALARM));
    CHECK_EQ(st.goal, static_cast<int>(GOAL_ALARM));
    CHECK(near(st.place.x, -900.0));
    const unsigned sa = st.serial;
    // The person moves while fighting: the goal follows, it is the same
    // trouble.
    alarms[0] = RoutePoint(-800.0, 0.0, 250.0);
    CHECK_EQ(advanceSquad(st, places, alarms, centre,
                          RoutePoint(0.0, 0.0, 0.0), 2, 0),
             static_cast<int>(SQUAD_KEEP));
    CHECK(near(st.place.x, -800.0));
    CHECK_EQ(st.serial, sa);
    // Another person in trouble far from the first, the first one safe: a
    // new alarm, the one nearest to the group.
    alarms[0] = RoutePoint(900.0, 0.0, 900.0);
    alarms.push_back(RoutePoint(5000.0, 0.0, 5000.0));
    CHECK_EQ(advanceSquad(st, places, alarms, centre,
                          RoutePoint(-700.0, 0.0, 200.0), 2, 0),
             static_cast<int>(SQUAD_ALARM));
    CHECK(near(st.place.x, 900.0));
    // Over: back to the round, at the place nearest to the group.
    alarms.clear();
    CHECK_EQ(advanceSquad(st, places, alarms, centre,
                          RoutePoint(800.0, 0.0, 800.0), 2, 0),
             static_cast<int>(SQUAD_BACK_TO_ROUND));
    CHECK_EQ(st.goal, static_cast<int>(GOAL_PLACE));
    CHECK(near(st.place.x, 1000.0));
    // Nobody working anywhere: the group goes to the centre of the base...
    std::vector<RoutePoint> none;
    CHECK_EQ(advanceSquad(st, none, alarms, centre,
                          RoutePoint(800.0, 0.0, 0.0), 2, 0),
             static_cast<int>(SQUAD_HOME));
    CHECK_EQ(st.goal, static_cast<int>(GOAL_HOME));
    CHECK(near(st.place.x, 0.0));
    const unsigned sh = st.serial;
    CHECK_EQ(advanceSquad(st, none, alarms, centre, centre, 2, 2),
             static_cast<int>(SQUAD_KEEP));
    CHECK_EQ(st.serial, sh);
    // ... and out again when people work again.
    CHECK_EQ(advanceSquad(st, places, alarms, centre, centre, 2, 0),
             static_cast<int>(SQUAD_BACK_TO_ROUND));
    CHECK_EQ(st.goal, static_cast<int>(GOAL_PLACE));
    // An alarm with no place at all still calls the group.
    SquadState fresh;
    alarms.push_back(RoutePoint(300.0, 0.0, 300.0));
    CHECK_EQ(advanceSquad(fresh, none, alarms, centre, centre, 1, 0),
             static_cast<int>(SQUAD_ALARM));
}

static void testSquadSidesWithThreePlaces() {
    // Three places and three sides: each place must still be seen from a
    // different side on the next lap.
    const RoutePoint centre(0.0, 0.0, 0.0);
    std::vector<RoutePoint> places;
    places.push_back(RoutePoint(1000.0, 0.0, 0.0));
    places.push_back(RoutePoint(0.0, 0.0, 1000.0));
    places.push_back(RoutePoint(-1000.0, 0.0, 0.0));
    orderAsLoop(places, 0.0, 0.0);
    const std::vector<RoutePoint> noAlarm;
    SquadState st;
    advanceSquad(st, places, noAlarm, centre, places[0], 1, 0);
    CHECK(near(st.place.x, 1000.0));
    int sideAtFirst[2] = { -1, -1 };
    int lap = 0;
    sideAtFirst[0] = st.visit % 3;
    for (int i = 0; i < 100 && lap < 1; ++i) {
        const int change = advanceSquad(st, places, noAlarm, centre, st.place,
                                        1, 1);
        if (change == SQUAD_NEXT_PLACE && near(st.place.x, 1000.0)
            && near(st.place.z, 0.0)) {
            ++lap;
            sideAtFirst[1] = st.visit % 3;
        }
    }
    CHECK_EQ(lap, 1);
    CHECK(sideAtFirst[0] != sideAtFirst[1]);
    // Two places: the side changes by itself, nothing is skipped.
    std::vector<RoutePoint> two;
    two.push_back(RoutePoint(1000.0, 0.0, 0.0));
    two.push_back(RoutePoint(-1000.0, 0.0, 0.0));
    orderAsLoop(two, 0.0, 0.0);
    SquadState s2;
    advanceSquad(s2, two, noAlarm, centre, two[0], 1, 0);
    for (int i = 0; i <= PATROL_DWELL_ROUNDS; ++i) {
        advanceSquad(s2, two, noAlarm, centre, s2.place, 1, 1);
    }
    for (int i = 0; i <= PATROL_DWELL_ROUNDS; ++i) {
        advanceSquad(s2, two, noAlarm, centre, s2.place, 1, 1);
    }
    CHECK_EQ(s2.visit, 2);
}

// A person down in the open calls the group for about a minute only.
void testDownAlarm() {
    CHECK(downIsAlarm(0));
    CHECK(downIsAlarm(1));
    CHECK(downIsAlarm(static_cast<unsigned long>(PATROL_DOWN_ROUNDS)));
    CHECK(!downIsAlarm(static_cast<unsigned long>(PATROL_DOWN_ROUNDS) + 1));
    CHECK(!downIsAlarm(600));
    // About a minute, at one round every ten seconds.
    CHECK(PATROL_DOWN_ROUNDS >= 4 && PATROL_DOWN_ROUNDS <= 12);
}

// 0.8.0: an enemy inside the base comes before the round and before a
// person of the group in trouble; the group follows it while it moves.
static void testSquadEnemy() {
    const RoutePoint centre(0.0, 0.0, 0.0);
    std::vector<RoutePoint> places;
    places.push_back(RoutePoint(1000.0, 0.0, 0.0));
    places.push_back(RoutePoint(-1000.0, 0.0, 0.0));
    orderAsLoop(places, 0.0, 0.0);
    std::vector<RoutePoint> alarms, enemies;
    SquadState st;
    CHECK_EQ(advanceSquad(st, places, alarms, enemies, centre,
                          RoutePoint(900.0, 0.0, 0.0), 3, 0),
             static_cast<int>(SQUAD_START));
    CHECK_EQ(st.goal, static_cast<int>(GOAL_PLACE));
    // An enemy, and somebody in trouble elsewhere: the enemy first.
    alarms.push_back(RoutePoint(-900.0, 0.0, 200.0));
    enemies.push_back(RoutePoint(0.0, 0.0, 800.0));
    enemies.push_back(RoutePoint(700.0, 0.0, 300.0));
    const unsigned before = st.serial;
    CHECK_EQ(advanceSquad(st, places, alarms, enemies, centre,
                          RoutePoint(900.0, 0.0, 0.0), 3, 0),
             static_cast<int>(SQUAD_ENEMY));
    CHECK_EQ(st.goal, static_cast<int>(GOAL_ENEMY));
    CHECK(near(st.place.x, 700.0));         // the one nearest to the group
    CHECK(st.serial != before);
    // It moves a little: same goal, the place follows, nobody is re-sent.
    enemies[1] = RoutePoint(650.0, 0.0, 350.0);
    const unsigned follow = st.serial;
    CHECK_EQ(advanceSquad(st, places, alarms, enemies, centre,
                          RoutePoint(800.0, 0.0, 100.0), 3, 0),
             static_cast<int>(SQUAD_KEEP));
    CHECK(near(st.place.x, 650.0));
    CHECK_EQ(st.serial, follow);
    // That one falls: the other enemy.
    enemies.erase(enemies.begin() + 1);
    CHECK_EQ(advanceSquad(st, places, alarms, enemies, centre,
                          RoutePoint(650.0, 0.0, 350.0), 3, 0),
             static_cast<int>(SQUAD_ENEMY));
    CHECK(near(st.place.z, 800.0));
    // No enemy left: the person in trouble, then the round again.
    enemies.clear();
    CHECK_EQ(advanceSquad(st, places, alarms, enemies, centre,
                          RoutePoint(0.0, 0.0, 800.0), 3, 0),
             static_cast<int>(SQUAD_ALARM));
    alarms.clear();
    CHECK_EQ(advanceSquad(st, places, alarms, enemies, centre,
                          RoutePoint(-900.0, 0.0, 200.0), 3, 0),
             static_cast<int>(SQUAD_BACK_TO_ROUND));
    CHECK_EQ(st.goal, static_cast<int>(GOAL_PLACE));
    // Nobody to move: nothing changes, even with an enemy.
    enemies.push_back(RoutePoint(0.0, 0.0, 0.0));
    SquadState idle = st;
    CHECK_EQ(advanceSquad(idle, places, alarms, enemies, centre,
                          RoutePoint(0.0, 0.0, 0.0), 0, 0),
             static_cast<int>(SQUAD_KEEP));
    CHECK_EQ(idle.goal, st.goal);
    // The group stands close to an enemy, like to a person in trouble.
    CHECK(standoffOf(GOAL_ENEMY) == standoffOf(GOAL_ALARM));
    CHECK(standoffOf(GOAL_ENEMY) < standoffOf(GOAL_PLACE));
}

// 0.8.0: the round of a whole base.
static void testSpreadPlaces() {
    std::vector<RoutePoint> spots;
    CHECK(spreadPlaces(spots, 12).empty());
    spots.push_back(RoutePoint(0.0, 0.0, 0.0));
    CHECK(spreadPlaces(spots, 0).empty());
    CHECK_EQ(static_cast<int>(spreadPlaces(spots, 12).size()), 1);
    // Two buildings side by side are one place; a far one is another.
    spots.push_back(RoutePoint(100.0, 0.0, 50.0));
    spots.push_back(RoutePoint(2000.0, 0.0, 0.0));
    CHECK_EQ(static_cast<int>(spreadPlaces(spots, 12).size()), 2);
    // A big base: a grid of 10 x 10 buildings 200 units apart. Never more
    // than the limit, and the places cover the base from end to end.
    std::vector<RoutePoint> grid;
    for (int i = 0; i < 10; ++i) {
        for (int j = 0; j < 10; ++j) {
            grid.push_back(RoutePoint(i * 200.0, 0.0, j * 200.0));
        }
    }
    const std::vector<RoutePoint> twelve = spreadPlaces(grid, PATROL_MAX_PLACES);
    CHECK(static_cast<int>(twelve.size()) <= PATROL_MAX_PLACES);
    CHECK(static_cast<int>(twelve.size()) >= 4);
    double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
    for (size_t i = 0; i < twelve.size(); ++i) {
        if (twelve[i].x < minX) { minX = twelve[i].x; }
        if (twelve[i].x > maxX) { maxX = twelve[i].x; }
        if (twelve[i].z < minZ) { minZ = twelve[i].z; }
        if (twelve[i].z > maxZ) { maxZ = twelve[i].z; }
    }
    CHECK(maxX - minX >= 1000.0);
    CHECK(maxZ - minZ >= 1000.0);
    // No two places of the answer closer than the merge distance.
    for (size_t i = 0; i < twelve.size(); ++i) {
        for (size_t j = i + 1; j < twelve.size(); ++j) {
            CHECK(groundDist2(twelve[i], twelve[j])
                  > PATROL_MERGE * PATROL_MERGE);
        }
    }
    // The order the game lists the buildings in does not change the round.
    std::vector<RoutePoint> back(grid.rbegin(), grid.rend());
    const std::vector<RoutePoint> again = spreadPlaces(back, PATROL_MAX_PLACES);
    CHECK_EQ(again.size(), twelve.size());
    for (size_t i = 0; i < twelve.size() && i < again.size(); ++i) {
        CHECK(near(again[i].x, twelve[i].x) && near(again[i].z, twelve[i].z));
    }
    // The patrol keeps walking: it does not stand at a place for long.
    CHECK(PATROL_DWELL_ROUNDS <= 2);
}

int main() {
    testDownAlarm();
    testScale();
    testPlaces();
    testLoop();
    testFormation();
    testArrived();
    testSquadRound();
    testSquadOnePlace();
    testSquadAlarmAndHome();
    testSquadSidesWithThreePlaces();
    testSquadEnemy();
    testSpreadPlaces();
    std::cout << "test_patrolroute: " << g_checks << " verificacoes, "
              << g_fails << " falhas\n";
    std::cout << (g_fails == 0 ? "OK" : "FALHOU") << "\n";
    return g_fails == 0 ? 0 : 1;
}
