// Living Settlements -- tests/unit/test_haulpolicy.cpp
// Tests of the pure rules of a carrier's trip (domain/HaulPolicy): when the
// carrier has arrived, when a producer is emptied, and where a load goes.
//
//   cl /nologo /EHsc /W4 /I..\..\plugin\src ..\..\plugin\src\domain\HaulPolicy.cpp
//      test_haulpolicy.cpp
#include "domain/HaulPolicy.h"

#include <iostream>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

static void testArrived() {
    // Close to the centre: arrived, whatever the clock says.
    CHECK(tripArrived(0.0, 0));
    CHECK(tripArrived(59.0 * 59.0, 0));
    CHECK(tripArrived(60.0 * 60.0, 0));
    CHECK(!tripArrived(61.0 * 61.0, 0));
    // The play session of 0.7.1: the carrier stood 120 units (12 m) from
    // the centre of the well and got no closer. That is "at the well".
    CHECK(!tripArrived(14549.1, 0));
    CHECK(!tripArrived(14549.1, 1));
    CHECK(tripArrived(14549.1, 2));
    CHECK(tripArrived(14549.1, 9));
    // Standing still far away is not arriving.
    CHECK(!tripArrived(251.0 * 251.0, 5));
    CHECK(tripArrived(250.0 * 250.0, 2));
    CHECK(!tripArrived(-1.0, 5));
    // The scale: several metres, not a step (10 units to the metre).
    CHECK(HAUL_ARRIVE_UNITS >= 30.0);
    CHECK(HAUL_NEAR_UNITS > HAUL_ARRIVE_UNITS);
}

// A vein has no "full" state the mod can read: ore that stands there for a
// minute is ore nobody is taking.
static void testStandsStill() {
    CHECK(!standsStill(5, 0));
    CHECK(!standsStill(5, DRAIN_STILL_ROUNDS - 1));
    CHECK(standsStill(5, DRAIN_STILL_ROUNDS));
    CHECK(standsStill(5, DRAIN_STILL_ROUNDS + 40));
    // One or two units: not worth a trip, however long they lie there.
    CHECK(!standsStill(DRAIN_MIN_UNITS - 1, 100));
    CHECK(standsStill(DRAIN_MIN_UNITS, DRAIN_STILL_ROUNDS));
    CHECK(!standsStill(0, 100));
    // The owner's vein, miners on it, a storage for iron: since 0.8.0
    // the collectors take the ore at once, the miner keeps mining.
    CHECK(shouldDrain(5, standsStill(5, 2), true, 2));   // 0.8.0
    CHECK(shouldDrain(5, standsStill(5, DRAIN_STILL_ROUNDS), true, 2));
}

static void testDrain() {
    // Nothing standing there: nothing to carry.
    CHECK(!shouldDrain(0, false, false, 0));
    CHECK(!shouldDrain(0, true, false, 1));
    // The owner's case: an iron vein, miners on it, no storage for iron,
    // a general storage in the base. The ore is the carriers'.
    CHECK(shouldDrain(3, false, false, 2));
    CHECK(shouldDrain(8, false, false, 0));
    CHECK(!shouldDrain(2, false, false, 2));     // not worth a trip yet
    // Stopped because it is full: always, even one unit.
    CHECK(shouldDrain(1, true, false, 0));
    CHECK(shouldDrain(5, true, true, 2));
    // A storage made for the product and somebody working: until 0.7.4
    // the game's own operator carried it; now the collectors do.
    CHECK(shouldDrain(5, false, true, 1));               // 0.8.0
    CHECK(!shouldDrain(2, false, true, 1));              // too little
    // ... with nobody working it, the product would stand there.
    CHECK(shouldDrain(5, false, true, 0));
    CHECK(DRAIN_BATCH_MAX >= DRAIN_MIN_UNITS);
}

static void testStore() {
    CHECK_EQ(storeTier(false, true, true), static_cast<int>(STORE_NONE));
    CHECK_EQ(storeTier(false, false, false), static_cast<int>(STORE_NONE));
    CHECK_EQ(storeTier(true, true, false), static_cast<int>(STORE_FOR_ITEM));
    CHECK_EQ(storeTier(true, true, true), static_cast<int>(STORE_FOR_ITEM));
    CHECK_EQ(storeTier(true, false, true),
             static_cast<int>(STORE_GENERAL_KEEPS));
    CHECK_EQ(storeTier(true, false, false), static_cast<int>(STORE_GENERAL));
    // Made for the item beats a general one, however near the general is.
    CHECK(betterStore(STORE_FOR_ITEM, 9.0e6, STORE_GENERAL, 1.0));
    CHECK(!betterStore(STORE_GENERAL, 1.0, STORE_FOR_ITEM, 9.0e6));
    // A general one that already keeps the item beats an empty general one.
    CHECK(betterStore(STORE_GENERAL_KEEPS, 400.0, STORE_GENERAL, 100.0));
    // The same layer: the nearer.
    CHECK(betterStore(STORE_GENERAL, 100.0, STORE_GENERAL, 400.0));
    CHECK(!betterStore(STORE_GENERAL, 400.0, STORE_GENERAL, 100.0));
    CHECK(!betterStore(STORE_GENERAL, 100.0, STORE_GENERAL, 100.0));
    // Anything with room beats nothing.
    CHECK(betterStore(STORE_GENERAL, 9.0e6, STORE_NONE, 0.0));
}

static void testInput() {
    // A storage made for the item: the operator fetches it there.
    CHECK_EQ(inputDestination(true, true),
             static_cast<int>(INPUT_ITEM_STORAGE));
    CHECK_EQ(inputDestination(true, false),
             static_cast<int>(INPUT_ITEM_STORAGE));
    // None: straight into the station that asked.
    CHECK_EQ(inputDestination(false, true), static_cast<int>(INPUT_DIRECT));
    // ... unless the station does not take it from a carrier.
    CHECK_EQ(inputDestination(false, false), static_cast<int>(INPUT_NOWHERE));
}

int main() {
    testArrived();
    testDrain();
    testStandsStill();
    testStore();
    testInput();
    std::cout << "test_haulpolicy: " << g_checks << " verificacoes, "
              << g_fails << " falhas\n";
    std::cout << (g_fails == 0 ? "OK" : "FALHOU") << "\n";
    return g_fails == 0 ? 0 : 1;
}
