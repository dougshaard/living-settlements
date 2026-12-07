// Living Settlements -- domain/BarracksPolicy.h
// Pure rules of the Quartel (glossary, section 24 of the vision document:
// Quartel, Contingente, Reserva, Equipamento de treino). No game types here:
// the unit tests compile this file alone.
//
// Owner, 2026-12-07: the Quartel is where the guards live, rest and train;
// a guard with no turret, no patrol and no sentinel post is the Reserva; in
// peace the Reserva trains on the equipment of its Quartel, one person on
// each, in turns, and rests at the Quartel otherwise.
#ifndef LS_DOMAIN_BARRACKSPOLICY_H
#define LS_DOMAIN_BARRACKSPOLICY_H

#include <vector>

namespace ls {
namespace domain {

// A round is about 10 seconds.
static const int    TRAIN_SESSION_ROUNDS = 18;  // one turn on an equipment (~3 min)
static const int    TRAIN_START_ROUNDS = 9;     // to walk to it and get on it
                                                // (~90 s) before the try fails
static const int    TRAIN_OFF_ROUNDS = 2;       // off it this long: the turn is over
static const int    TRAIN_BLOCK_ROUNDS = 180;   // an equipment that taught
                                                // nothing is not tried again by
                                                // that guard for ~30 min
static const double TRAIN_MIN_GAIN = 0.01;      // of a skill point, in one turn
// The order "use this equipment" is not proven in the game: three ways of
// giving it are tried, each one twice, before the training is given up.
static const int    TRAIN_ORDER_VARIANTS = 3;
static const int    TRAIN_VARIANT_FAILS = 2;
// A guard this far from his Quartel is called back to rest (40 m; the game
// has about 10 units to the metre).
static const double REST_NEAR_UNITS = 400.0;

// ---- who trains where ----
// One possible pair: this recruit could use this equipment now.
struct TrainPair {
    int           recruit;      // index in the caller's list
    int           equipment;    // index in the caller's list
    double        skill;        // of the recruit, in what the equipment teaches
    unsigned long lastTrained;  // round the recruit's last turn ended; 0 = never
    TrainPair() : recruit(0), equipment(0), skill(0.0), lastTrained(0) {}
};

struct TrainChoice {
    int recruit;
    int equipment;
    TrainChoice() : recruit(0), equipment(0) {}
};

// Each recruit gets at most one equipment and each equipment one recruit.
// The turn goes to who waited longest (who never trained comes first); among
// those, the lowest skill; then the lower indexes, so the answer is the same
// every time.
std::vector<TrainChoice> assignTraining(std::vector<TrainPair> pairs);

// ---- one turn of one guard on one equipment ----
enum TrainPhase {
    TRAIN_IDLE = 0,     // no turn
    TRAIN_GOING = 1,    // ordered to the equipment, not on it yet
    TRAIN_ON = 2        // using it
};

enum TrainEvent {
    TRAIN_EV_NONE = 0,
    TRAIN_EV_STARTED = 1,        // got on the equipment
    TRAIN_EV_NEVER_STARTED = 2,  // did not get on it in time
    TRAIN_EV_ENDED_GAIN = 3,     // the turn is over and the skill rose
    TRAIN_EV_ENDED_NO_GAIN = 4   // the turn is over and it did not
};

struct TrainSession {
    int           phase;         // TrainPhase
    unsigned long since;         // round the phase began
    double        skillAtStart;  // when the guard got on the equipment
    int           off;           // rounds in a row seen off it while TRAIN_ON
    TrainSession() : phase(TRAIN_IDLE), since(0), skillAtStart(0.0), off(0) {}
};

// The guard was just ordered to the equipment.
void beginSession(TrainSession& s, unsigned long round);
// Once per round while the phase is not TRAIN_IDLE. onEquipment: the game
// shows the guard using it now.
int stepSession(TrainSession& s, bool onEquipment, unsigned long round,
                double skillNow);

// ---- which way of giving the order works ----
struct OrderProof {
    int  variant;   // 0 .. TRAIN_ORDER_VARIANTS - 1
    bool proven;    // this variant put somebody on an equipment
    bool dead;      // no variant did: training is off for this world
    int  failures;  // in a row, of the current variant
    OrderProof() : variant(0), proven(false), dead(false), failures(0) {}
};

// The order did (true) or did not (false) put the guard on the equipment.
// True when the variant changed or the training was given up.
bool noteOrderResult(OrderProof& p, bool worked);

} // namespace domain
} // namespace ls

#endif // LS_DOMAIN_BARRACKSPOLICY_H
