// Living Settlements -- domain/BarracksPolicy.cpp
// See BarracksPolicy.h.
#include "domain/BarracksPolicy.h"

#include <algorithm>

namespace ls {
namespace domain {

namespace {

struct PairOrder {
    bool operator()(const TrainPair& a, const TrainPair& b) const {
        if (a.lastTrained != b.lastTrained) {
            return a.lastTrained < b.lastTrained;   // waited longest first
        }
        if (a.skill != b.skill) {
            return a.skill < b.skill;               // then who knows least
        }
        if (a.recruit != b.recruit) {
            return a.recruit < b.recruit;
        }
        return a.equipment < b.equipment;
    }
};

bool has(const std::vector<int>& v, int x) {
    return std::find(v.begin(), v.end(), x) != v.end();
}

} // namespace

std::vector<TrainChoice> assignTraining(std::vector<TrainPair> pairs) {
    std::sort(pairs.begin(), pairs.end(), PairOrder());
    std::vector<TrainChoice> out;
    std::vector<int> recruits;
    std::vector<int> equipment;
    for (size_t i = 0; i < pairs.size(); ++i) {
        const TrainPair& p = pairs[i];
        if (p.recruit < 0 || p.equipment < 0 || has(recruits, p.recruit)
            || has(equipment, p.equipment)) {
            continue;
        }
        TrainChoice c;
        c.recruit = p.recruit;
        c.equipment = p.equipment;
        out.push_back(c);
        recruits.push_back(p.recruit);
        equipment.push_back(p.equipment);
    }
    return out;
}

void beginSession(TrainSession& s, unsigned long round) {
    s = TrainSession();
    s.phase = TRAIN_GOING;
    s.since = round;
}

int stepSession(TrainSession& s, bool onEquipment, unsigned long round,
                double skillNow) {
    if (s.phase == TRAIN_GOING) {
        if (onEquipment) {
            s.phase = TRAIN_ON;
            s.since = round;
            s.skillAtStart = skillNow;
            s.off = 0;
            return TRAIN_EV_STARTED;
        }
        if (round - s.since >= static_cast<unsigned long>(TRAIN_START_ROUNDS)) {
            s = TrainSession();
            return TRAIN_EV_NEVER_STARTED;
        }
        return TRAIN_EV_NONE;
    }
    if (s.phase == TRAIN_ON) {
        s.off = onEquipment ? 0 : s.off + 1;
        const bool timeUp = round - s.since
            >= static_cast<unsigned long>(TRAIN_SESSION_ROUNDS);
        if (!timeUp && s.off < TRAIN_OFF_ROUNDS) {
            return TRAIN_EV_NONE;
        }
        const bool gain = skillNow - s.skillAtStart >= TRAIN_MIN_GAIN;
        s = TrainSession();
        return gain ? TRAIN_EV_ENDED_GAIN : TRAIN_EV_ENDED_NO_GAIN;
    }
    return TRAIN_EV_NONE;
}

bool noteOrderResult(OrderProof& p, bool worked) {
    if (p.dead) {
        return false;
    }
    if (worked) {
        p.proven = true;
        p.failures = 0;
        return false;
    }
    ++p.failures;
    // A way that worked once is kept: a later failure is the path or the
    // guard, not the order.
    if (p.proven || p.failures < TRAIN_VARIANT_FAILS) {
        return false;
    }
    p.failures = 0;
    ++p.variant;
    if (p.variant >= TRAIN_ORDER_VARIANTS) {
        p.variant = 0;
        p.dead = true;
    }
    return true;
}

} // namespace domain
} // namespace ls
