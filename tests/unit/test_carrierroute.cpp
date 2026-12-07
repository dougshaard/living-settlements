// Living Settlements -- tests/unit/test_carrierroute.cpp
// Tests of the route of a carrier (domain/CarrierRoute): which jobs one
// carrier takes in one go and the order of the stops.
//
//   cl /nologo /EHsc /W4 /I..\..\plugin\src
//      ..\..\plugin\src\domain\CarrierRoute.cpp test_carrierroute.cpp
#include "domain/CarrierRoute.h"

#include <iostream>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

static RouteJob job(int prio, const std::string& pick, double px,
                    const std::string& drop, double dx, int units,
                    double w = 0.0) {
    RouteJob j;
    j.priority = prio;
    j.pickKey = pick; j.px = px;
    j.dropKey = drop; j.dx = dx;
    j.units = units;
    j.unitWeight = w;
    return j;
}

static int taken(const RoutePlan& p) {
    int n = 0;
    for (std::size_t i = 0; i < p.units.size(); ++i) {
        if (p.units[i] > 0) {
            ++n;
        }
    }
    return n;
}

static std::string keys(const RoutePlan& p) {
    std::string s;
    for (std::size_t i = 0; i < p.stops.size(); ++i) {
        s += (p.stops[i].pickup ? "+" : "-") + p.stops[i].key + " ";
    }
    return s;
}

// Nothing to do: no route.
static void testEmpty() {
    std::vector<RouteJob> pool;
    RoutePlan p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK(p.empty());
    pool.push_back(job(ROUTE_PRIO_DRAIN, "mine", 10, "chest", 20, 0));
    p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK(p.empty());                       // zero units is no job
    CHECK_EQ(taken(p), 0);
}

// One job: pick up, then drop.
static void testOneJob() {
    std::vector<RouteJob> pool;
    pool.push_back(job(ROUTE_PRIO_DRAIN, "mine", 100, "chest", 40, 5));
    const RoutePlan p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK_EQ(keys(p), std::string("+mine -chest "));
    CHECK_EQ(p.units[0], 5);
    CHECK(routeOrderValid(p.stops, pool));
    CHECK(p.length > 159.9 && p.length < 160.1);   // 100 out, 60 back
}

// The owner's case: one walk empties two mines into the same chest and
// feeds a machine on the way, instead of three trips.
static void testOneWalkManyJobs() {
    std::vector<RouteJob> pool;
    // All on one line: carrier 0, mine A 100, mine B 200, machine 250,
    // chest 300.
    pool.push_back(job(ROUTE_PRIO_DRAIN, "mineA", 100, "chest", 300, 5));
    pool.push_back(job(ROUTE_PRIO_DRAIN, "mineB", 200, "chest", 300, 5));
    pool.push_back(job(ROUTE_PRIO_REQUEST, "mineB", 200, "machine", 250, 3));
    const RoutePlan p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK_EQ(taken(p), 3);
    CHECK_EQ(keys(p), std::string("+mineA +mineB -machine -chest "));
    CHECK(routeOrderValid(p.stops, pool));
    CHECK(p.length > 299.9 && p.length < 300.1);   // one straight walk
    // The stop at mine B serves two jobs; the chest receives two.
    CHECK_EQ(p.stops[1].jobs.size(), static_cast<std::size_t>(2));
    CHECK_EQ(p.stops[3].jobs.size(), static_cast<std::size_t>(2));
}

// A drop is never before its pickup, even when the drop is on the way.
static void testPickupBeforeDrop() {
    std::vector<RouteJob> pool;
    // The chest is between the carrier and the mine.
    pool.push_back(job(ROUTE_PRIO_DRAIN, "mine", 300, "chest", 100, 5));
    const RoutePlan p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK_EQ(keys(p), std::string("+mine -chest "));
    // By hand: the wrong order is refused.
    std::vector<RouteStop> wrong;
    wrong.push_back(p.stops[1]);
    wrong.push_back(p.stops[0]);
    CHECK(!routeOrderValid(wrong, pool));
    // A job index out of the pool is refused too.
    std::vector<RouteStop> bad = p.stops;
    bad[1].jobs.push_back(7);
    CHECK(!routeOrderValid(bad, pool));
}

// The most urgent job starts the route, even when another is nearer; the
// others are picked on the way when that is shorter.
static void testPriorityAndOrder() {
    std::vector<RouteJob> pool;
    pool.push_back(job(ROUTE_PRIO_GROUND, "item1", 10, "chest", 0, 1));
    pool.push_back(job(ROUTE_PRIO_CRITICAL, "still", 500, "farm", 600, 4));
    const RoutePlan p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK_EQ(taken(p), 2);     // 490 from the still: joins (< 1500)
    CHECK(p.units[1] == 4);
    CHECK(routeOrderValid(p.stops, pool));
    // Shortest valid walk: item, chest (at 0), still, farm = 10+10+500+100.
    CHECK(p.length > 619.9 && p.length < 620.1);
}

// A job far from everything the route does is left for another carrier.
static void testFarJobStaysOut() {
    std::vector<RouteJob> pool;
    pool.push_back(job(ROUTE_PRIO_REQUEST, "mill", 100, "oven", 150, 4));
    pool.push_back(job(ROUTE_PRIO_DRAIN, "vein", 100 + ROUTE_JOIN_UNITS + 200,
                       "store", 100 + ROUTE_JOIN_UNITS + 300, 5));
    const RoutePlan p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK_EQ(taken(p), 1);
    CHECK_EQ(p.units[0], 4);
    CHECK_EQ(p.units[1], 0);
    // Alone in the pool it is a route by itself (the first job always goes).
    std::vector<RouteJob> far;
    far.push_back(pool[1]);
    CHECK_EQ(taken(buildRoute(0, 0, 0, far, RouteLimits())), 1);
    // Far, but dropped at a place the route already goes to: it joins.
    pool[1].dropKey = "oven"; pool[1].dx = 150;
    CHECK_EQ(taken(buildRoute(0, 0, 0, pool, RouteLimits())), 2);
}

// The weight the carrier can still take: a job is cut to what fits, and a
// job of which not even one unit fits stays out.
static void testWeight() {
    std::vector<RouteJob> pool;
    pool.push_back(job(ROUTE_PRIO_REQUEST, "a", 10, "x", 20, 10, 2.0));
    pool.push_back(job(ROUTE_PRIO_DRAIN, "b", 30, "x", 20, 10, 3.0));
    pool.push_back(job(ROUTE_PRIO_GROUND, "c", 40, "x", 20, 1, 50.0));
    RouteLimits lim;
    lim.freeWeight = 26.0;
    RoutePlan p = buildRoute(0, 0, 0, pool, lim);
    CHECK_EQ(p.units[0], 10);   // 20 of 26
    CHECK_EQ(p.units[1], 2);    // 6 left: two of 3
    CHECK_EQ(p.units[2], 0);    // 50 does not fit
    CHECK(routeOrderValid(p.stops, pool));
    // No limit known: everything goes.
    p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK_EQ(p.units[1], 10);
    CHECK_EQ(p.units[2], 1);
    // Nothing fits: no route.
    lim.freeWeight = 1.0;
    p = buildRoute(0, 0, 0, pool, lim);
    CHECK(p.empty());
}

// What the carrier already has goes first, weighs nothing more, needs no
// pickup stop, and is dropped on the way.
static void testOnBoard() {
    std::vector<RouteJob> pool;
    RouteJob load = job(ROUTE_PRIO_DRAIN, "", 0, "chest", 50, 6, 4.0);
    load.onBoard = true;
    pool.push_back(load);
    pool.push_back(job(ROUTE_PRIO_CRITICAL, "well", 100, "farm", 150, 3, 1.0));
    RouteLimits lim;
    lim.freeWeight = 3.0;       // the 24 on board are already counted out
    const RoutePlan p = buildRoute(0, 0, 0, pool, lim);
    CHECK_EQ(p.units[0], 6);
    CHECK_EQ(p.units[1], 3);
    CHECK_EQ(keys(p), std::string("-chest +well -farm "));
    CHECK(routeOrderValid(p.stops, pool));
    // Only the load: a route of one stop.
    std::vector<RouteJob> only;
    only.push_back(load);
    const RoutePlan q = buildRoute(0, 0, 0, only, RouteLimits());
    CHECK_EQ(keys(q), std::string("-chest "));
}

// The caps: so many jobs, so many stops.
static void testCaps() {
    std::vector<RouteJob> pool;
    for (int i = 0; i < 20; ++i) {
        std::string k = "g";
        k += static_cast<char>('a' + i);
        pool.push_back(job(ROUTE_PRIO_GROUND, k, 10.0 * (i + 1), "chest", 0,
                           1));
    }
    RoutePlan p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK_EQ(taken(p), ROUTE_MAX_JOBS);
    CHECK(static_cast<int>(p.stops.size()) <= ROUTE_MAX_STOPS);
    CHECK(routeOrderValid(p.stops, pool));
    // The nearest ones were taken.
    CHECK_EQ(p.units[0], 1);
    CHECK_EQ(p.units[19], 0);
    // The chest is one stop, the last one: everything is dropped there.
    CHECK(!p.stops.back().pickup);
    CHECK_EQ(p.stops.back().jobs.size(),
             static_cast<std::size_t>(ROUTE_MAX_JOBS));
    RouteLimits lim;
    lim.maxStops = 3;           // two pickups and the chest
    p = buildRoute(0, 0, 0, pool, lim);
    CHECK_EQ(taken(p), 2);
    lim.maxStops = ROUTE_MAX_STOPS;
    lim.maxJobs = 1;
    p = buildRoute(0, 0, 0, pool, lim);
    CHECK_EQ(taken(p), 1);
}

// The search shortens the walk: the nearest stop first is not always the
// shortest walk, and a stop is moved when that helps.
static void testShorter() {
    std::vector<RouteJob> pool;
    // Carrier at 0. Pickups at -10 and +12, both dropped at +100.
    // Nearest first gives -10, +12, +100 = 10 + 22 + 88 = 120. That is
    // also the shortest valid walk here.
    pool.push_back(job(ROUTE_PRIO_DRAIN, "left", -10, "chest", 100, 1));
    pool.push_back(job(ROUTE_PRIO_DRAIN, "right", 12, "chest", 100, 1));
    RoutePlan p = buildRoute(0, 0, 0, pool, RouteLimits());
    CHECK(p.length > 119.9 && p.length < 120.1);
    // Two jobs crossing: A from 100 to 0 side (-50), B from 110 to 300.
    // Nearest first from the carrier at 0: +a(100), +b(110), then the
    // nearer drop is -a(-50): 100+10+160+350 = 620; the other order
    // +a +b -b -a costs 100+10+190+350 = 650. The search keeps 620.
    std::vector<RouteJob> cross;
    cross.push_back(job(ROUTE_PRIO_DRAIN, "a", 100, "da", -50, 1));
    cross.push_back(job(ROUTE_PRIO_DRAIN, "b", 110, "db", 300, 1));
    p = buildRoute(0, 0, 0, cross, RouteLimits());
    CHECK(routeOrderValid(p.stops, cross));
    CHECK(p.length < 620.1);
    // The length the plan reports is the length of its stops.
    const double again = routeLength(0, 0, 0, p.stops);
    CHECK(again > p.length - 0.001 && again < p.length + 0.001);
}

int main() {
    testEmpty();
    testOneJob();
    testOneWalkManyJobs();
    testPickupBeforeDrop();
    testPriorityAndOrder();
    testFarJobStaysOut();
    testWeight();
    testOnBoard();
    testCaps();
    testShorter();
    std::cout << "test_carrierroute: " << g_checks << " verificacoes, "
              << g_fails << " falhas\n";
    std::cout << (g_fails == 0 ? "OK" : "FALHOU") << "\n";
    return g_fails == 0 ? 0 : 1;
}
