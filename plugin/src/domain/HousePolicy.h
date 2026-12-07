// Living Settlements -- domain/HousePolicy.h
// Pure rules of "Funcao do predio" (glossary, section 24 of the vision
// document: Casa, Funcao do predio, Morador da casa, Estacao da casa,
// Construtor, Troca por habilidade). No game types here: the unit tests
// compile this file alone.
//
// Owner, 2026-12-06: a building has a function; a blacksmith lives and works
// in his workshop; the farmers stay at the farm; the best one gets the job;
// construction goes to the best builders, the nearest first.
#ifndef LS_DOMAIN_HOUSEPOLICY_H
#define LS_DOMAIN_HOUSEPOLICY_H

#include <string>

namespace ls {
namespace domain {

// What the player says a house is. Stored in the save: do not renumber.
enum HouseFunction {
    HOUSE_NONE = 0,       // no function: the mod behaves as if it were not there
    HOUSE_FARM = 1,       // Fazenda: its people work the crops
    HOUSE_MINE = 2,       // Mina: its people work the mines
    HOUSE_WORKSHOP = 3,   // Oficina: benches, furnaces, refineries, research
    HOUSE_BUILDERS = 4,   // Obras: its people keep the builder job
    HOUSE_WAREHOUSE = 5,  // Armazem: storage and the post of the carriers
    HOUSE_HOSPITAL = 6,   // Hospital: its people are the medics
    HOUSE_BARRACKS = 7,   // Quartel: its people are the guards
    HOUSE_FUNCTION_COUNT = 8
};

// What kind of work a station is, for a station standing outdoors.
enum StationKind {
    STATION_KIND_FARM = 0,
    STATION_KIND_MINE = 1,
    STATION_KIND_WORKSHOP = 2
};

// The role a function gives to the people of the house. The numbers are the
// ones of core::Role (core/SaveState.cpp checks it when it compiles).
enum HouseRole {
    HOUSE_ROLE_NONE = -1,
    HOUSE_ROLE_WORKER = 1,
    HOUSE_ROLE_CARRIER = 2,
    HOUSE_ROLE_GUARD = 3,
    HOUSE_ROLE_MEDIC = 4
};

// A number read from a save: anything unknown is "no function".
int clampHouseFunction(int v);
// ASCII name for the log.
const char* houseFunctionLogName(int fn);
// Role of the people of a house with this function.
int roleOfHouse(int fn);
// Farm, mine, workshop, builders: the people of the house are workers and
// work only for the house.
bool isWorkHouse(int fn);
// A station standing outdoors of this kind belongs to a house with this
// function (the nearest one).
bool houseTakesOutdoorStation(int fn, int kind);

// ---- who may take a slot of a station ----
enum WorkerClass {
    WORKER_NOT_ALLOWED = 0,  // lives in another work house, or has a
                             // profession that is not the one of the station
    WORKER_FLOATING = 1,     // lives in no work house (Livre, or a worker
                             // without a house)
    WORKER_OF_HOUSE = 2,     // lives in the house of the station
    WORKER_OF_TRADE = 3      // has the profession of the station, and the
                             // station belongs to no house
};
// workerHomeFn: function of the house the person lives in (HOUSE_NONE when
// the person has no house or the house lost its function).
int classifyWorker(const std::string& workerHome, int workerHomeFn,
                   const std::string& stationHouse);

// ---- Profissao (glossary): a specialty of a Trabalhador that needs no
//      house ("open world"). Stored in the save: do not renumber. ----
enum Profession {
    PROF_NONE = 0,
    PROF_MINER = 1,      // Minerador
    PROF_REFINER = 2,    // Refinador
    PROF_COUNT = 3
};
// What profession a station is for. The numbers are the ones of Profession.
enum StationTrade {
    TRADE_NONE = 0,
    TRADE_MINE = 1,      // a mine of the base or a natural vein
    TRADE_REFINERY = 2   // a refining machine
};
int clampProfession(int v);
const char* professionLogName(int prof);
bool professionTakes(int prof, int trade);
// The same question as classifyWorker, for a person who may have a
// profession. A person living in a work house follows the house (a house
// already says what the person does). A person with a profession takes only
// the stations of that trade: as the specialist (WORKER_OF_TRADE) when the
// station belongs to no house, as one more floating person when it belongs
// to a house (whose people come first).
int classifyWorkerOf(const std::string& workerHome, int workerHomeFn,
                     int profession, const std::string& stationHouse,
                     int stationTrade);

// Miners never go far: a mine or a vein outside the base counts only within
// this many times the radius of the base, from its centre.
static const double MINER_REACH_FACTOR = 2.5;
bool withinMinerReach(double dist2FromCentre, double baseRadius);

// What a building of the game with the function "mine" takes out of the
// world: the numbers of the game's MiningResource (Enums.h:951), which are
// the value of "world resource mining" in the data of the building. A well
// (water) and a farm (ground) have the function of a mine too, and are not
// mines for a Minerador.
enum WorldResource {
    WORLD_RES_NONE = 0,
    WORLD_RES_IRON = 1,
    WORLD_RES_STONE = 2,
    WORLD_RES_COPPER = 3,
    WORLD_RES_CARBON = 4,
    WORLD_RES_WATER = 5,
    WORLD_RES_GROUND = 6
};
bool isOreResource(int worldResource);

// A Minerador holds ONE mine, the one worked at (owner, 2026-12-06: "quanto
// mais trabalhador na mesma mina, mais rapido o minerio vem"): the miners
// fill every slot of the nearest mine before the next one is opened.
static const int MINER_MAX_JOBS = 1;
// How many jobs one person of a group (a house, or a profession) may hold.
int maxJobsFor(int profession);
// A miner at a mine moves to another one? Only to a mine nearer to the
// centre of the base, that is working at least as well (tier: 3 produces,
// 2 starved, 1 full, 0 cannot work) and has a slot nobody holds; or to any
// mine that works, when the one the miner is at cannot work at all.
bool minerShouldMove(int fromTier, double fromDist2, int toTier,
                     double toDist2, int toFreeSlots);

// Trabalho avulso (glossary; owner, 2026-12-06: "o trabalho nao e
// distribuido"): a person with a profession and no job takes a common
// station -- one of no house and of no trade -- while no station of the
// profession has a slot for that person.
bool mayTakeOddJob(int profession, int jobsHeld, bool tradeHasFreeSlot,
                   int stationTrade, bool stationHasHouse);
// The odd job is given back when a slot of the profession opens, or when
// the person already holds a job of the profession.
bool oddJobEnds(int profession, bool holdsTradeJob, bool tradeHasFreeSlot);

// One person considered for one slot.
struct PickCandidate {
    int    skill;   // in the stat the station asks for; -1 = not known
    int    jobs;    // jobs the person already has
    double dist2;   // person -> station, squared
    PickCandidate() : skill(-1), jobs(0), dist2(0.0) {}
    PickCandidate(int s, int j, double d) : skill(s), jobs(j), dist2(d) {}
};

// People of the house share its stations: the one with fewer jobs first (so
// the work spreads), then the best skill, then the nearest.
bool betterHousePick(const PickCandidate& a, const PickCandidate& b);
// Anyone else: the best skill first, then the nearest.
bool betterFloatingPick(const PickCandidate& a, const PickCandidate& b);

// How many jobs of the house one of its people may hold (a Refinador: of
// the trade; a Minerador: MINER_MAX_JOBS -- see maxJobsFor).
static const int HOUSE_MAX_JOBS_PER_PERSON = 4;
// "Clearly better": the idle person must beat the holder by this much.
static const int SWAP_SKILL_MARGIN = 5;
// An idle person takes the place of the holder of a slot?
bool shouldSwap(int idleSkill, int holderSkill);

// Builders the base wants for this many construction sites.
int buildersWanted(int sites);

// Demanda de moradores (glossary): the people a work house asks for.
// slots = operator slots of all its stations; biggestStation = the slots of
// its biggest station. One person holds up to HOUSE_MAX_JOBS_PER_PERSON jobs
// but only one slot of the same station, so a station with three slots asks
// for three people.
int peopleNeeded(int slots, int biggestStation);
// Of those, the ones still missing (never negative).
int peopleMissing(int needed, int peopleAbleToWork);

} // namespace domain
} // namespace ls

#endif // LS_DOMAIN_HOUSEPOLICY_H
