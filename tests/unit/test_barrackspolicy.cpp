// Living Settlements -- tests/unit/test_barrackspolicy.cpp
// Tests of the pure rules of the Quartel (domain/BarracksPolicy): who trains
// where, one turn on an equipment, and which way of giving the order works.
//
//   cl /nologo /EHsc /W4 /I..\..\plugin\src
//      ..\..\plugin\src\domain\BarracksPolicy.cpp test_barrackspolicy.cpp
#include "domain/BarracksPolicy.h"

#include <iostream>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

static TrainPair pairOf(int recruit, int equipment, double skill,
                        unsigned long lastTrained) {
    TrainPair p;
    p.recruit = recruit;
    p.equipment = equipment;
    p.skill = skill;
    p.lastTrained = lastTrained;
    return p;
}

static int equipmentOf(const std::vector<TrainChoice>& c, int recruit) {
    for (size_t i = 0; i < c.size(); ++i) {
        if (c[i].recruit == recruit) {
            return c[i].equipment;
        }
    }
    return -1;
}

static void testAssign() {
    // Nobody and nothing.
    CHECK(assignTraining(std::vector<TrainPair>()).empty());

    // Three recruits who never trained, one dummy: the one who knows least.
    {
        std::vector<TrainPair> p;
        p.push_back(pairOf(0, 0, 12.0, 0));
        p.push_back(pairOf(1, 0, 3.0, 0));
        p.push_back(pairOf(2, 0, 7.0, 0));
        const std::vector<TrainChoice> c = assignTraining(p);
        CHECK_EQ(c.size(), static_cast<size_t>(1));
        CHECK_EQ(equipmentOf(c, 1), 0);
        CHECK_EQ(equipmentOf(c, 0), -1);
    }
    // The turn: the one who just trained waits, even knowing least.
    {
        std::vector<TrainPair> p;
        p.push_back(pairOf(0, 0, 12.0, 0));     // never trained
        p.push_back(pairOf(1, 0, 3.0, 50));     // trained, ended at round 50
        p.push_back(pairOf(2, 0, 7.0, 20));     // trained before that
        const std::vector<TrainChoice> c = assignTraining(p);
        CHECK_EQ(c.size(), static_cast<size_t>(1));
        CHECK_EQ(equipmentOf(c, 0), 0);
    }
    {
        std::vector<TrainPair> p;
        p.push_back(pairOf(0, 0, 12.0, 80));
        p.push_back(pairOf(1, 0, 3.0, 50));
        p.push_back(pairOf(2, 0, 7.0, 20));
        const std::vector<TrainChoice> c = assignTraining(p);
        CHECK_EQ(equipmentOf(c, 2), 0);         // waited longest
    }
    // Two dummies and a training turret; each recruit one equipment, each
    // equipment one recruit.
    {
        std::vector<TrainPair> p;
        for (int r = 0; r < 4; ++r) {
            for (int e = 0; e < 3; ++e) {
                p.push_back(pairOf(r, e, 10.0 - r, 0));
            }
        }
        const std::vector<TrainChoice> c = assignTraining(p);
        CHECK_EQ(c.size(), static_cast<size_t>(3));
        // The three who know least (recruits 3, 2, 1), each on another one.
        CHECK(equipmentOf(c, 3) >= 0);
        CHECK(equipmentOf(c, 2) >= 0);
        CHECK(equipmentOf(c, 1) >= 0);
        CHECK_EQ(equipmentOf(c, 0), -1);
        CHECK(equipmentOf(c, 3) != equipmentOf(c, 2));
        CHECK(equipmentOf(c, 2) != equipmentOf(c, 1));
        CHECK(equipmentOf(c, 3) != equipmentOf(c, 1));
    }
    // A recruit who can use only one equipment is not left out by another
    // who took it when a second one was free for that other... the rule is
    // greedy, and says so: the first in the queue picks first.
    {
        std::vector<TrainPair> p;
        p.push_back(pairOf(0, 0, 1.0, 0));      // first in the queue
        p.push_back(pairOf(0, 1, 1.0, 0));
        p.push_back(pairOf(1, 0, 2.0, 0));      // can use only equipment 0
        const std::vector<TrainChoice> c = assignTraining(p);
        CHECK_EQ(equipmentOf(c, 0), 0);
        CHECK_EQ(equipmentOf(c, 1), -1);
    }
    // The same input gives the same answer.
    {
        std::vector<TrainPair> p;
        p.push_back(pairOf(1, 1, 5.0, 0));
        p.push_back(pairOf(0, 1, 5.0, 0));
        p.push_back(pairOf(1, 0, 5.0, 0));
        p.push_back(pairOf(0, 0, 5.0, 0));
        const std::vector<TrainChoice> a = assignTraining(p);
        const std::vector<TrainChoice> b = assignTraining(p);
        CHECK_EQ(a.size(), static_cast<size_t>(2));
        CHECK_EQ(equipmentOf(a, 0), 0);
        CHECK_EQ(equipmentOf(a, 1), 1);
        CHECK_EQ(equipmentOf(b, 0), 0);
        CHECK_EQ(equipmentOf(b, 1), 1);
    }
    // Negative indexes are ignored.
    {
        std::vector<TrainPair> p;
        p.push_back(pairOf(-1, 0, 5.0, 0));
        p.push_back(pairOf(0, -1, 5.0, 0));
        CHECK(assignTraining(p).empty());
    }
}

static void testSession() {
    TrainSession s;
    CHECK_EQ(s.phase, static_cast<int>(TRAIN_IDLE));
    CHECK_EQ(stepSession(s, true, 10, 3.0), static_cast<int>(TRAIN_EV_NONE));

    // Ordered at round 100; on the equipment at round 103.
    beginSession(s, 100);
    CHECK_EQ(s.phase, static_cast<int>(TRAIN_GOING));
    CHECK_EQ(stepSession(s, false, 101, 3.0), static_cast<int>(TRAIN_EV_NONE));
    CHECK_EQ(stepSession(s, false, 102, 3.0), static_cast<int>(TRAIN_EV_NONE));
    CHECK_EQ(stepSession(s, true, 103, 3.0), static_cast<int>(TRAIN_EV_STARTED));
    CHECK_EQ(s.phase, static_cast<int>(TRAIN_ON));
    // The turn is counted from getting on it, not from the order.
    for (unsigned long r = 104; r < 103 + TRAIN_SESSION_ROUNDS; ++r) {
        CHECK_EQ(stepSession(s, true, r, 3.0 + (r - 103) * 0.05),
                 static_cast<int>(TRAIN_EV_NONE));
    }
    CHECK_EQ(stepSession(s, true, 103 + TRAIN_SESSION_ROUNDS, 3.9),
             static_cast<int>(TRAIN_EV_ENDED_GAIN));
    CHECK_EQ(s.phase, static_cast<int>(TRAIN_IDLE));

    // Never got on it.
    beginSession(s, 200);
    for (unsigned long r = 201; r < 200 + TRAIN_START_ROUNDS; ++r) {
        CHECK_EQ(stepSession(s, false, r, 3.0),
                 static_cast<int>(TRAIN_EV_NONE));
    }
    CHECK_EQ(stepSession(s, false, 200 + TRAIN_START_ROUNDS, 3.0),
             static_cast<int>(TRAIN_EV_NEVER_STARTED));
    CHECK_EQ(s.phase, static_cast<int>(TRAIN_IDLE));

    // A whole turn with no gain: the equipment teaches this guard no more.
    beginSession(s, 300);
    CHECK_EQ(stepSession(s, true, 301, 15.0), static_cast<int>(TRAIN_EV_STARTED));
    CHECK_EQ(stepSession(s, true, 301 + TRAIN_SESSION_ROUNDS, 15.0),
             static_cast<int>(TRAIN_EV_ENDED_NO_GAIN));

    // The guard leaves the equipment early (the game took him off it):
    // one round off is a blink, two end the turn.
    beginSession(s, 400);
    CHECK_EQ(stepSession(s, true, 401, 5.0), static_cast<int>(TRAIN_EV_STARTED));
    CHECK_EQ(stepSession(s, false, 402, 5.2), static_cast<int>(TRAIN_EV_NONE));
    CHECK_EQ(stepSession(s, true, 403, 5.3), static_cast<int>(TRAIN_EV_NONE));
    CHECK_EQ(stepSession(s, false, 404, 5.4), static_cast<int>(TRAIN_EV_NONE));
    CHECK_EQ(stepSession(s, false, 405, 5.4),
             static_cast<int>(TRAIN_EV_ENDED_GAIN));
    beginSession(s, 500);
    CHECK_EQ(stepSession(s, true, 501, 5.0), static_cast<int>(TRAIN_EV_STARTED));
    CHECK_EQ(stepSession(s, false, 502, 5.0), static_cast<int>(TRAIN_EV_NONE));
    CHECK_EQ(stepSession(s, false, 503, 5.0),
             static_cast<int>(TRAIN_EV_ENDED_NO_GAIN));

    // The scale: a turn is minutes, and the start is slower than a walk
    // across a base.
    CHECK(TRAIN_SESSION_ROUNDS >= 12);
    CHECK(TRAIN_START_ROUNDS >= 6);
    CHECK(TRAIN_BLOCK_ROUNDS > TRAIN_SESSION_ROUNDS * 4);
}

static void testOrderProof() {
    OrderProof p;
    CHECK_EQ(p.variant, 0);
    CHECK(!p.proven);
    CHECK(!p.dead);
    // One failure is not enough to change the way.
    CHECK(!noteOrderResult(p, false));
    CHECK_EQ(p.variant, 0);
    // The second one is.
    CHECK(noteOrderResult(p, false));
    CHECK_EQ(p.variant, 1);
    CHECK(!p.dead);
    // The second way works: kept for good.
    CHECK(!noteOrderResult(p, true));
    CHECK(p.proven);
    for (int i = 0; i < 10; ++i) {
        CHECK(!noteOrderResult(p, false));
    }
    CHECK_EQ(p.variant, 1);
    CHECK(!p.dead);

    // No way works: given up after every one failed twice.
    OrderProof q;
    int changes = 0;
    for (int i = 0; i < TRAIN_ORDER_VARIANTS * TRAIN_VARIANT_FAILS; ++i) {
        CHECK(!q.dead);
        if (noteOrderResult(q, false)) {
            ++changes;
        }
    }
    CHECK(q.dead);
    CHECK_EQ(changes, TRAIN_ORDER_VARIANTS);
    // Dead stays dead.
    CHECK(!noteOrderResult(q, true));
    CHECK(q.dead);
    CHECK(!q.proven);

    // A success between two failures starts the count again.
    OrderProof r;
    CHECK(!noteOrderResult(r, false));
    CHECK(!noteOrderResult(r, true));
    CHECK(!noteOrderResult(r, false));
    CHECK_EQ(r.variant, 0);
}

int main() {
    testAssign();
    testSession();
    testOrderProof();
    std::cout << "barrackspolicy: " << g_checks << " verificacoes, "
              << g_fails << " falha(s)\n";
    return g_fails == 0 ? 0 : 1;
}
