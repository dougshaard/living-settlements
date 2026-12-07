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
