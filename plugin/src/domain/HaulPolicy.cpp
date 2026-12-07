// Living Settlements -- domain/HaulPolicy.cpp
// See HaulPolicy.h. Pure. ASCII only.
#include "domain/HaulPolicy.h"

namespace ls {
namespace domain {

bool tripArrived(double dist2, unsigned long stalledRounds) {
    if (dist2 < 0.0) {
        return false;
    }
    if (dist2 <= HAUL_ARRIVE_UNITS * HAUL_ARRIVE_UNITS) {
        return true;
    }
    return stalledRounds >= HAUL_NEAR_STALL
        && dist2 <= HAUL_NEAR_UNITS * HAUL_NEAR_UNITS;
}

bool shouldDrain(int units, bool full, bool itemStorageHasRoom,
                 int operators) {
    if (units <= 0) {
        return false;
    }
    if (full) {
        return true;    // standing still: always
    }
    // 0.8.0 (owner, 2026-12-07): a producer with an operator and a
    // storage made for its product is the collectors' business too.
    // Left to the game, the miner stops mining to carry the ore.
    (void)itemStorageHasRoom;
    (void)operators;
    return units >= DRAIN_MIN_UNITS;
}

bool standsStill(int units, unsigned long roundsSame) {
    return units >= DRAIN_MIN_UNITS && roundsSame >= DRAIN_STILL_ROUNDS;
}

int storeTier(bool hasRoom, bool madeForItem, bool keepsItem) {
    if (!hasRoom) {
        return STORE_NONE;
    }
    if (madeForItem) {
        return STORE_FOR_ITEM;
    }
    return keepsItem ? STORE_GENERAL_KEEPS : STORE_GENERAL;
}

bool betterStore(int tierA, double dist2A, int tierB, double dist2B) {
    if (tierA != tierB) {
        return tierA > tierB;
    }
    return dist2A < dist2B;
}

int inputDestination(bool itemStorageHasRoom, bool stationTakesIt) {
    if (itemStorageHasRoom) {
        return INPUT_ITEM_STORAGE;
    }
    return stationTakesIt ? INPUT_DIRECT : INPUT_NOWHERE;
}

} // namespace domain
} // namespace ls
