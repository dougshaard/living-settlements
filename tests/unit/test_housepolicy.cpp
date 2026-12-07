// Living Settlements -- tests/unit/test_housepolicy.cpp
// Tests of the pure rules of "Funcao do predio": the role a function gives,
// which stations a house takes, who may work where, who is picked for a
// slot, when a swap happens, how many builders a base wants.
//
//   cl /nologo /EHsc /W4 /I..\..\plugin\src ..\..\plugin\src\domain\HousePolicy.cpp
//      test_housepolicy.cpp
#include "domain/HousePolicy.h"

#include <iostream>
#include <string>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

static void testNumbersOfTheSave() {
    // Stored in the save: these numbers never change.
    CHECK_EQ(static_cast<int>(HOUSE_NONE), 0);
    CHECK_EQ(static_cast<int>(HOUSE_FARM), 1);
    CHECK_EQ(static_cast<int>(HOUSE_MINE), 2);
    CHECK_EQ(static_cast<int>(HOUSE_WORKSHOP), 3);
    CHECK_EQ(static_cast<int>(HOUSE_BUILDERS), 4);
    CHECK_EQ(static_cast<int>(HOUSE_WAREHOUSE), 5);
    CHECK_EQ(static_cast<int>(HOUSE_HOSPITAL), 6);
    CHECK_EQ(static_cast<int>(HOUSE_BARRACKS), 7);
    CHECK_EQ(static_cast<int>(HOUSE_FUNCTION_COUNT), 8);
}

static void testClamp() {
    CHECK_EQ(clampHouseFunction(-1), static_cast<int>(HOUSE_NONE));
    CHECK_EQ(clampHouseFunction(0), static_cast<int>(HOUSE_NONE));
    CHECK_EQ(clampHouseFunction(1), static_cast<int>(HOUSE_FARM));
    CHECK_EQ(clampHouseFunction(7), static_cast<int>(HOUSE_BARRACKS));
    CHECK_EQ(clampHouseFunction(8), static_cast<int>(HOUSE_NONE));
    CHECK_EQ(clampHouseFunction(9999), static_cast<int>(HOUSE_NONE));
}

static void testRoles() {
    CHECK_EQ(roleOfHouse(HOUSE_NONE), static_cast<int>(HOUSE_ROLE_NONE));
    CHECK_EQ(roleOfHouse(HOUSE_FARM), static_cast<int>(HOUSE_ROLE_WORKER));
    CHECK_EQ(roleOfHouse(HOUSE_MINE), static_cast<int>(HOUSE_ROLE_WORKER));
    CHECK_EQ(roleOfHouse(HOUSE_WORKSHOP), static_cast<int>(HOUSE_ROLE_WORKER));
    CHECK_EQ(roleOfHouse(HOUSE_BUILDERS), static_cast<int>(HOUSE_ROLE_WORKER));
    CHECK_EQ(roleOfHouse(HOUSE_WAREHOUSE), static_cast<int>(HOUSE_ROLE_CARRIER));
    CHECK_EQ(roleOfHouse(HOUSE_HOSPITAL), static_cast<int>(HOUSE_ROLE_MEDIC));
    CHECK_EQ(roleOfHouse(HOUSE_BARRACKS), static_cast<int>(HOUSE_ROLE_GUARD));
    CHECK_EQ(roleOfHouse(42), static_cast<int>(HOUSE_ROLE_NONE));

    CHECK(isWorkHouse(HOUSE_FARM));
    CHECK(isWorkHouse(HOUSE_MINE));
    CHECK(isWorkHouse(HOUSE_WORKSHOP));
    CHECK(isWorkHouse(HOUSE_BUILDERS));
    CHECK(!isWorkHouse(HOUSE_NONE));
    CHECK(!isWorkHouse(HOUSE_WAREHOUSE));
    CHECK(!isWorkHouse(HOUSE_HOSPITAL));
    CHECK(!isWorkHouse(HOUSE_BARRACKS));

    // Every function has a name for the log.
    for (int fn = 0; fn < HOUSE_FUNCTION_COUNT; ++fn) {
        CHECK(std::string(houseFunctionLogName(fn)) != "?");
    }
    CHECK(std::string(houseFunctionLogName(99)) == "?");
}

static void testOutdoorStations() {
    CHECK(houseTakesOutdoorStation(HOUSE_FARM, STATION_KIND_FARM));
    CHECK(!houseTakesOutdoorStation(HOUSE_FARM, STATION_KIND_MINE));
    CHECK(!houseTakesOutdoorStation(HOUSE_FARM, STATION_KIND_WORKSHOP));
    CHECK(houseTakesOutdoorStation(HOUSE_MINE, STATION_KIND_MINE));
    CHECK(!houseTakesOutdoorStation(HOUSE_MINE, STATION_KIND_FARM));
    CHECK(houseTakesOutdoorStation(HOUSE_WORKSHOP, STATION_KIND_WORKSHOP));
    CHECK(!houseTakesOutdoorStation(HOUSE_WORKSHOP, STATION_KIND_FARM));
    // Houses that are not about stations take none.
    for (int kind = 0; kind <= STATION_KIND_WORKSHOP; ++kind) {
        CHECK(!houseTakesOutdoorStation(HOUSE_NONE, kind));
        CHECK(!houseTakesOutdoorStation(HOUSE_BUILDERS, kind));
        CHECK(!houseTakesOutdoorStation(HOUSE_WAREHOUSE, kind));
        CHECK(!houseTakesOutdoorStation(HOUSE_HOSPITAL, kind));
        CHECK(!houseTakesOutdoorStation(HOUSE_BARRACKS, kind));
    }
}

static void testWhoMayWork() {
    // No house: works anywhere.
    CHECK_EQ(classifyWorker("", HOUSE_NONE, "farm1"),
             static_cast<int>(WORKER_FLOATING));
    CHECK_EQ(classifyWorker("", HOUSE_NONE, ""),
             static_cast<int>(WORKER_FLOATING));
    // Lives in the farm: works the stations of the farm, and only those.
    CHECK_EQ(classifyWorker("farm1", HOUSE_FARM, "farm1"),
             static_cast<int>(WORKER_OF_HOUSE));
    CHECK_EQ(classifyWorker("farm1", HOUSE_FARM, "shop1"),
             static_cast<int>(WORKER_NOT_ALLOWED));
    CHECK_EQ(classifyWorker("farm1", HOUSE_FARM, ""),
             static_cast<int>(WORKER_NOT_ALLOWED));
    // A builder never takes a station of another house.
    CHECK_EQ(classifyWorker("works1", HOUSE_BUILDERS, "farm1"),
             static_cast<int>(WORKER_NOT_ALLOWED));
    // A house that lost its function (or is not a work house) does not hold
    // the person.
    CHECK_EQ(classifyWorker("old", HOUSE_NONE, "farm1"),
             static_cast<int>(WORKER_FLOATING));
    CHECK_EQ(classifyWorker("depot", HOUSE_WAREHOUSE, "farm1"),
             static_cast<int>(WORKER_FLOATING));
}

static void testHousePick() {
    // Fewer jobs first: the work of the house spreads.
    CHECK(betterHousePick(PickCandidate(10, 0, 900.0),
                          PickCandidate(80, 1, 1.0)));
    CHECK(!betterHousePick(PickCandidate(80, 1, 1.0),
                           PickCandidate(10, 0, 900.0)));
    // Same number of jobs: the best skill.
    CHECK(betterHousePick(PickCandidate(40, 1, 900.0),
                          PickCandidate(10, 1, 1.0)));
    // Same jobs and skill: the nearest.
    CHECK(betterHousePick(PickCandidate(40, 1, 4.0),
                          PickCandidate(40, 1, 9.0)));
    CHECK(!betterHousePick(PickCandidate(40, 1, 9.0),
                           PickCandidate(40, 1, 9.0)));
    // Two farmers, five fields: A (skill 40) and B (skill 10) alternate.
    int jobsA = 0, jobsB = 0;
    std::string order;
    for (int field = 0; field < 5; ++field) {
        if (betterHousePick(PickCandidate(40, jobsA, 0.0),
                            PickCandidate(10, jobsB, 0.0))) {
            ++jobsA; order += "A";
        } else {
            ++jobsB; order += "B";
        }
    }
    CHECK(order == "ABABA");
}

static void testFloatingPick() {
    // The owner's rule: never the weaker farmer when a better one is free.
    CHECK(betterFloatingPick(PickCandidate(50, 0, 10000.0),
                             PickCandidate(49, 0, 1.0)));
    CHECK(!betterFloatingPick(PickCandidate(49, 0, 1.0),
                              PickCandidate(50, 0, 10000.0)));
    // Same skill: the nearest (travel time).
    CHECK(betterFloatingPick(PickCandidate(0, 0, 25.0),
                             PickCandidate(0, 0, 100.0)));
    CHECK(!betterFloatingPick(PickCandidate(0, 0, 100.0),
                              PickCandidate(0, 0, 25.0)));
    // The number of jobs does not count here.
    CHECK(betterFloatingPick(PickCandidate(30, 3, 1.0),
                             PickCandidate(20, 0, 1.0)));
}

static void testSwap() {
    CHECK_EQ(static_cast<int>(SWAP_SKILL_MARGIN), 5);
    CHECK(shouldSwap(15, 10));       // exactly the margin
    CHECK(shouldSwap(60, 10));
    CHECK(!shouldSwap(14, 10));      // better, but not clearly
    CHECK(!shouldSwap(10, 10));
    CHECK(!shouldSwap(5, 10));
    // A swap never goes back: after A (15) replaced B (10), B does not
    // replace A.
    CHECK(!shouldSwap(10, 15));
    // Unknown skill on either side: no swap.
    CHECK(!shouldSwap(-1, 10));
    CHECK(!shouldSwap(50, -1));
    CHECK(!shouldSwap(-1, -1));
}

static void testBuilders() {
    CHECK_EQ(buildersWanted(-3), 0);
    CHECK_EQ(buildersWanted(0), 0);
    CHECK_EQ(buildersWanted(1), 2);
    CHECK_EQ(buildersWanted(2), 3);
    CHECK_EQ(buildersWanted(3), 4);
    CHECK_EQ(buildersWanted(4), 4);
    CHECK_EQ(buildersWanted(50), 4);
}

static void testDemand() {
    // No station, no demand.
    CHECK_EQ(peopleNeeded(0, 0), 0);
    CHECK_EQ(peopleNeeded(-2, 3), 0);
    // One person holds up to four jobs.
    CHECK_EQ(peopleNeeded(1, 1), 1);
    CHECK_EQ(peopleNeeded(4, 1), 1);
    CHECK_EQ(peopleNeeded(5, 1), 2);
    CHECK_EQ(peopleNeeded(8, 1), 2);
    CHECK_EQ(peopleNeeded(12, 1), 3);   // the owner's case: twelve crop plots
    CHECK_EQ(peopleNeeded(13, 1), 4);
    // ... but only one slot of the same station: a mine with three slots.
    CHECK_EQ(peopleNeeded(3, 3), 3);
    CHECK_EQ(peopleNeeded(4, 3), 3);
    CHECK_EQ(peopleNeeded(16, 3), 4);
    // Missing people.
    CHECK_EQ(peopleMissing(3, 1), 2);
    CHECK_EQ(peopleMissing(3, 3), 0);
    CHECK_EQ(peopleMissing(3, 5), 0);
    CHECK_EQ(peopleMissing(0, 0), 0);
    CHECK_EQ(peopleMissing(2, -1), 2);
}

static void testProfessions() {
    // Stored in the save: these numbers never change.
    CHECK_EQ(static_cast<int>(PROF_NONE), 0);
    CHECK_EQ(static_cast<int>(PROF_MINER), 1);
    CHECK_EQ(static_cast<int>(PROF_REFINER), 2);
    CHECK_EQ(static_cast<int>(PROF_COUNT), 3);
    CHECK_EQ(clampProfession(-1), 0);
    CHECK_EQ(clampProfession(0), 0);
    CHECK_EQ(clampProfession(1), 1);
    CHECK_EQ(clampProfession(2), 2);
    CHECK_EQ(clampProfession(3), 0);
    CHECK(std::string(professionLogName(PROF_MINER)) == "Minerador");
    CHECK(std::string(professionLogName(PROF_REFINER)) == "Refinador");
    CHECK(std::string(professionLogName(9)) == "sem profissao");
    // Each profession, its trade.
    CHECK(professionTakes(PROF_MINER, TRADE_MINE));
    CHECK(!professionTakes(PROF_MINER, TRADE_REFINERY));
    CHECK(!professionTakes(PROF_MINER, TRADE_NONE));
    CHECK(professionTakes(PROF_REFINER, TRADE_REFINERY));
    CHECK(!professionTakes(PROF_REFINER, TRADE_MINE));
    CHECK(!professionTakes(PROF_NONE, TRADE_MINE));
    CHECK(!professionTakes(PROF_NONE, TRADE_NONE));

    const std::string none;
    // Nobody special: as before.
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, PROF_NONE, none, TRADE_NONE),
             static_cast<int>(WORKER_FLOATING));
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, PROF_NONE, "h1", TRADE_MINE),
             static_cast<int>(WORKER_FLOATING));
    // A miner: the specialist at a mine with no house ...
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, PROF_MINER, none, TRADE_MINE),
             static_cast<int>(WORKER_OF_TRADE));
    // ... one more floating person at a mine of a house ...
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, PROF_MINER, "h1", TRADE_MINE),
             static_cast<int>(WORKER_FLOATING));
    // ... and never at anything else.
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, PROF_MINER, none, TRADE_NONE),
             static_cast<int>(WORKER_NOT_ALLOWED));
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, PROF_MINER, none,
                              TRADE_REFINERY),
             static_cast<int>(WORKER_NOT_ALLOWED));
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, PROF_MINER, "h1", TRADE_NONE),
             static_cast<int>(WORKER_NOT_ALLOWED));
    // A refiner.
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, PROF_REFINER, none,
                              TRADE_REFINERY),
             static_cast<int>(WORKER_OF_TRADE));
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, PROF_REFINER, none, TRADE_MINE),
             static_cast<int>(WORKER_NOT_ALLOWED));
    // A house says what the person does: the profession is not looked at.
    CHECK_EQ(classifyWorkerOf("h1", HOUSE_FARM, PROF_MINER, "h1", TRADE_NONE),
             static_cast<int>(WORKER_OF_HOUSE));
    CHECK_EQ(classifyWorkerOf("h1", HOUSE_FARM, PROF_MINER, none, TRADE_MINE),
             static_cast<int>(WORKER_NOT_ALLOWED));
    // A house that is not a work house (hospital) does not count.
    CHECK_EQ(classifyWorkerOf("h9", HOUSE_HOSPITAL, PROF_MINER, none,
                              TRADE_MINE),
             static_cast<int>(WORKER_OF_TRADE));
    // An unknown profession number is no profession.
    CHECK_EQ(classifyWorkerOf(none, HOUSE_NONE, 7, none, TRADE_MINE),
             static_cast<int>(WORKER_FLOATING));

    // Miners never go far.
    CHECK(withinMinerReach(0.0, 100.0));
    CHECK(withinMinerReach(250.0 * 250.0, 100.0));
    CHECK(!withinMinerReach(251.0 * 251.0, 100.0));
    CHECK(!withinMinerReach(10.0, 0.0));
    CHECK(!withinMinerReach(-1.0, 100.0));

    // What is a mine for a Minerador: ore, never the well nor the farm
    // (the numbers are the game's MiningResource, Enums.h:951).
    CHECK(isOreResource(1));    // iron
    CHECK(isOreResource(2));    // stone
    CHECK(isOreResource(3));    // copper
    CHECK(isOreResource(4));    // carbon
    CHECK(!isOreResource(0));   // none
    CHECK(!isOreResource(5));   // water: the well
    CHECK(!isOreResource(6));   // ground: the farm
    CHECK(!isOreResource(7));
    CHECK(!isOreResource(-1));

    // One mine per miner; the others share up to four stations.
    CHECK_EQ(maxJobsFor(PROF_MINER), 1);
    CHECK_EQ(maxJobsFor(PROF_REFINER), HOUSE_MAX_JOBS_PER_PERSON);
    CHECK_EQ(maxJobsFor(PROF_NONE), HOUSE_MAX_JOBS_PER_PERSON);

    // The miners get together at the nearest mine.
    CHECK(minerShouldMove(3, 900.0, 3, 400.0, 1));      // nearer, a slot free
    CHECK(!minerShouldMove(3, 900.0, 3, 400.0, 0));     // nearer but full
    CHECK(!minerShouldMove(3, 400.0, 3, 900.0, 2));     // farther
    CHECK(!minerShouldMove(3, 400.0, 3, 400.0, 2));     // the same distance
    CHECK(!minerShouldMove(3, 900.0, 1, 400.0, 2));     // nearer but full of ore
    CHECK(!minerShouldMove(3, 900.0, 0, 400.0, 2));     // nearer but cannot work
    CHECK(minerShouldMove(1, 900.0, 3, 400.0, 1));      // nearer and better
    CHECK(minerShouldMove(1, 900.0, 1, 400.0, 1));      // nearer, as good
    CHECK(!minerShouldMove(0, 900.0, 0, 400.0, 1));     // neither can work
    CHECK(minerShouldMove(0, 400.0, 3, 900.0, 1));      // out of a dead mine
    CHECK(!minerShouldMove(0, 400.0, 3, 900.0, 0));     // ... but no slot
}

// Trabalho avulso (glossary): a person with a profession at a common
// station while the profession has no slot.
void testOddJob() {
    // A refiner with no job, no refinery slot: the well (no house, no trade).
    CHECK(mayTakeOddJob(PROF_REFINER, 0, false, TRADE_NONE, false));
    CHECK(mayTakeOddJob(PROF_MINER, 0, false, TRADE_NONE, false));
    // A slot of the profession is open: that one first.
    CHECK(!mayTakeOddJob(PROF_REFINER, 0, true, TRADE_NONE, false));
    // Already with a job: no odd job on top.
    CHECK(!mayTakeOddJob(PROF_REFINER, 1, false, TRADE_NONE, false));
    // Never a station of a house, nor one of another trade.
    CHECK(!mayTakeOddJob(PROF_REFINER, 0, false, TRADE_NONE, true));
    CHECK(!mayTakeOddJob(PROF_REFINER, 0, false, TRADE_MINE, false));
    CHECK(!mayTakeOddJob(PROF_MINER, 0, false, TRADE_REFINERY, false));
    // Somebody without a profession is not an odd-job person at all.
    CHECK(!mayTakeOddJob(PROF_NONE, 0, false, TRADE_NONE, false));
    CHECK(!mayTakeOddJob(99, 0, false, TRADE_NONE, false));

    // It ends when the profession has a slot, or already a job.
    CHECK(!oddJobEnds(PROF_MINER, false, false));
    CHECK(oddJobEnds(PROF_MINER, false, true));
    CHECK(oddJobEnds(PROF_REFINER, true, false));
    CHECK(oddJobEnds(PROF_REFINER, true, true));
    CHECK(!oddJobEnds(PROF_NONE, true, true));
}

int main() {
    testOddJob();
    testNumbersOfTheSave();
    testClamp();
    testRoles();
    testOutdoorStations();
    testWhoMayWork();
    testHousePick();
    testFloatingPick();
    testSwap();
    testBuilders();
    testDemand();
    testProfessions();
    std::cout << "test_housepolicy: " << g_checks << " verificacoes, "
              << g_fails << " falhas\n";
    std::cout << (g_fails == 0 ? "OK" : "FALHOU") << "\n";
    return g_fails == 0 ? 0 : 1;
}
