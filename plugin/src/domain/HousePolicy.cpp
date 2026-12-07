// Living Settlements -- domain/HousePolicy.cpp
#include "domain/HousePolicy.h"

namespace ls {
namespace domain {

int clampHouseFunction(int v) {
    return (v > HOUSE_NONE && v < HOUSE_FUNCTION_COUNT) ? v : HOUSE_NONE;
}

const char* houseFunctionLogName(int fn) {
    switch (fn) {
        case HOUSE_NONE:      return "sem funcao";
        case HOUSE_FARM:      return "Fazenda";
        case HOUSE_MINE:      return "Mina";
        case HOUSE_WORKSHOP:  return "Oficina";
        case HOUSE_BUILDERS:  return "Obras";
        case HOUSE_WAREHOUSE: return "Armazem";
        case HOUSE_HOSPITAL:  return "Hospital";
        case HOUSE_BARRACKS:  return "Quartel";
        default:              return "?";
    }
}

int roleOfHouse(int fn) {
    switch (fn) {
        case HOUSE_FARM:
        case HOUSE_MINE:
        case HOUSE_WORKSHOP:
        case HOUSE_BUILDERS:  return HOUSE_ROLE_WORKER;
        case HOUSE_WAREHOUSE: return HOUSE_ROLE_CARRIER;
        case HOUSE_HOSPITAL:  return HOUSE_ROLE_MEDIC;
        case HOUSE_BARRACKS:  return HOUSE_ROLE_GUARD;
        default:              return HOUSE_ROLE_NONE;
    }
}

bool isWorkHouse(int fn) {
    return roleOfHouse(fn) == HOUSE_ROLE_WORKER;
}

bool houseTakesOutdoorStation(int fn, int kind) {
    switch (fn) {
        case HOUSE_FARM:     return kind == STATION_KIND_FARM;
        case HOUSE_MINE:     return kind == STATION_KIND_MINE;
        case HOUSE_WORKSHOP: return kind == STATION_KIND_WORKSHOP;
        default:             return false;
    }
}

int classifyWorker(const std::string& workerHome, int workerHomeFn,
                   const std::string& stationHouse) {
    if (workerHome.empty() || !isWorkHouse(workerHomeFn)) {
        return WORKER_FLOATING;
    }
    return workerHome == stationHouse ? WORKER_OF_HOUSE : WORKER_NOT_ALLOWED;
}

int clampProfession(int v) {
    return (v > PROF_NONE && v < PROF_COUNT) ? v : static_cast<int>(PROF_NONE);
}

const char* professionLogName(int prof) {
    switch (prof) {
        case PROF_MINER:   return "Minerador";
        case PROF_REFINER: return "Refinador";
        default:           return "sem profissao";
    }
}

bool professionTakes(int prof, int trade) {
    return (prof == PROF_MINER && trade == TRADE_MINE)
        || (prof == PROF_REFINER && trade == TRADE_REFINERY);
}

int classifyWorkerOf(const std::string& workerHome, int workerHomeFn,
                     int profession, const std::string& stationHouse,
                     int stationTrade) {
    if (!workerHome.empty() && isWorkHouse(workerHomeFn)) {
        return classifyWorker(workerHome, workerHomeFn, stationHouse);
    }
    if (clampProfession(profession) == PROF_NONE) {
        return WORKER_FLOATING;
    }
    if (!professionTakes(profession, stationTrade)) {
        return WORKER_NOT_ALLOWED;
    }
    return stationHouse.empty() ? WORKER_OF_TRADE : WORKER_FLOATING;
}

bool withinMinerReach(double dist2FromCentre, double baseRadius) {
    if (baseRadius <= 0.0 || dist2FromCentre < 0.0) {
        return false;
    }
    const double reach = baseRadius * MINER_REACH_FACTOR;
    return dist2FromCentre <= reach * reach;
}

bool isOreResource(int worldResource) {
    return worldResource == WORLD_RES_IRON || worldResource == WORLD_RES_STONE
        || worldResource == WORLD_RES_COPPER
        || worldResource == WORLD_RES_CARBON;
}

bool mayTakeOddJob(int profession, int jobsHeld, bool tradeHasFreeSlot,
                   int stationTrade, bool stationHasHouse) {
    if (clampProfession(profession) == PROF_NONE) {
        return false;   // no profession: an ordinary floating person
    }
    if (stationHasHouse || stationTrade != TRADE_NONE) {
        return false;   // only the common stations
    }
    return jobsHeld == 0 && !tradeHasFreeSlot;
}

bool oddJobEnds(int profession, bool holdsTradeJob, bool tradeHasFreeSlot) {
    if (clampProfession(profession) == PROF_NONE) {
        return false;
    }
    return holdsTradeJob || tradeHasFreeSlot;
}

int maxJobsFor(int profession) {
    return profession == PROF_MINER ? MINER_MAX_JOBS
                                    : HOUSE_MAX_JOBS_PER_PERSON;
}

bool minerShouldMove(int fromTier, double fromDist2, int toTier,
                     double toDist2, int toFreeSlots) {
    if (toFreeSlots <= 0 || toTier <= 0) {
        return false;
    }
    if (fromTier <= 0) {
        return true;    // the mine the miner is at cannot work at all
    }
    return toTier >= fromTier && toDist2 < fromDist2;
}

bool betterHousePick(const PickCandidate& a, const PickCandidate& b) {
    if (a.jobs != b.jobs) {
        return a.jobs < b.jobs;
    }
    if (a.skill != b.skill) {
        return a.skill > b.skill;
    }
    return a.dist2 < b.dist2;
}

bool betterFloatingPick(const PickCandidate& a, const PickCandidate& b) {
    if (a.skill != b.skill) {
        return a.skill > b.skill;
    }
    return a.dist2 < b.dist2;
}

bool shouldSwap(int idleSkill, int holderSkill) {
    if (idleSkill < 0 || holderSkill < 0) {
        return false;   // a station with no stat: nobody is "better"
    }
    return idleSkill >= holderSkill + SWAP_SKILL_MARGIN;
}

int buildersWanted(int sites) {
    if (sites <= 0) {
        return 0;
    }
    const int n = sites + 1;
    return n > 4 ? 4 : n;
}

int peopleNeeded(int slots, int biggestStation) {
    if (slots <= 0) {
        return 0;
    }
    const int bySlots = (slots + HOUSE_MAX_JOBS_PER_PERSON - 1)
                        / HOUSE_MAX_JOBS_PER_PERSON;
    return biggestStation > bySlots ? biggestStation : bySlots;
}

int peopleMissing(int needed, int peopleAbleToWork) {
    if (peopleAbleToWork < 0) {
        peopleAbleToWork = 0;
    }
    return needed > peopleAbleToWork ? needed - peopleAbleToWork : 0;
}

} // namespace domain
} // namespace ls
