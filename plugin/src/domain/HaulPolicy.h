// Living Settlements -- domain/HaulPolicy.h
// -----------------------------------------------------------------
// The rules of a carrier's trip that do not depend on the game (glossary,
// section 24 of the vision document: Deposito do item, Deposito geral,
// Escoamento, Entrega direta). Owner, 2026-12-06: "nao temos como guardar
// material de forma correta, minas ficam parada porque nao tem deposito de
// ferro mas tem deposito geral, os carregadores estao inuteis".
//
// What the game does by itself, and what it never does:
//   - the operator of a station carries its product to a storage MADE FOR
//     THE ITEM, and fetches inputs from one;
//   - nobody ever carries anything to or from a GENERAL storage.
// So the carriers of the mod do the second half: they empty a producer
// that is standing full (or whose product has no storage of its own) into
// a storage, and they bring an input to the station that asks for it --
// into a storage made for the item when there is one, straight into the
// station otherwise.
//
// Distances are in units of the game (about 10 to the metre: see
// domain/PatrolRoute.h).
//
// Pure: no KenshiLib / Ogre / Boost. C++03. ASCII only.
// -----------------------------------------------------------------
#ifndef LS_DOMAIN_HAULPOLICY_H
#define LS_DOMAIN_HAULPOLICY_H

namespace ls {
namespace domain {

// ---- arriving ----
// The carrier walks to the centre of a building and stops where the path
// ends. "Arrived" is being this close to the centre...
static const double HAUL_ARRIVE_UNITS = 60.0;     // 6 m
// ... or, for a big building whose centre cannot be reached (a well, a
// mine), standing still this close to it for a couple of rounds.
static const double HAUL_NEAR_UNITS = 250.0;      // 25 m
static const unsigned long HAUL_NEAR_STALL = 2;   // rounds without getting
                                                  // closer
// (Until 0.7.1 it was 12 units, 1.2 m: no trip ever finished in the play
// sessions of 2026-12-06 -- the carrier stood 12 m from the well and the
// trip was called off as "stuck".)
bool tripArrived(double dist2, unsigned long stalledRounds);

// ---- Escoamento ----
static const int DRAIN_MIN_UNITS = 3;    // product standing in a producer
static const int DRAIN_BATCH_MAX = 20;   // units per trip (the weight the
                                         // carrier can take limits it too)
// Should a carrier empty this producer now?
//   units:              units of its product standing in it;
//   full:               the game stopped it because the output is full;
//   itemStorageHasRoom: a storage made for the item has room;
//   operators:          people working it now.
// Until 0.7.4 a producer with an operator and a storage made for its
// product was left to the game (the operator carries the product there).
// Since 0.8.0 the collectors empty it too, as soon as DRAIN_MIN_UNITS
// stand in it: the operator keeps working (owner, 2026-12-07). The two
// last arguments stay for the callers and no longer change the answer.
bool shouldDrain(int units, bool full, bool itemStorageHasRoom,
                 int operators);

// A natural vein keeps the ore in itself (five units in the base game, ten
// of stone) and nobody mines it while it is full; the miner carries the ore
// away only to a storage made for it, within a distance the game does not
// tell (players' reports, Steam forum, 2018-2022). The game gives the mod no
// "full" state for a vein, so: the same units, DRAIN_MIN_UNITS or more,
// standing there for DRAIN_STILL_ROUNDS rounds (a minute) = nobody is taking
// it, and it counts as full.
static const unsigned long DRAIN_STILL_ROUNDS = 6;
bool standsStill(int units, unsigned long roundsSame);

// ---- where a load goes ----
enum StoreTier {
    STORE_NONE = 0,         // no room, or not a place for it
    STORE_GENERAL = 1,      // a general storage with room
    STORE_GENERAL_KEEPS = 2,// ... that already keeps the item
    STORE_FOR_ITEM = 3      // a storage made for the item, with room
};
int storeTier(bool hasRoom, bool madeForItem, bool keepsItem);
// Is destination A better than B? The higher tier; then the nearer.
bool betterStore(int tierA, double dist2A, int tierB, double dist2B);

// An input somebody asked for goes to a storage made for the item (the
// operator fetches it there) or, when there is none with room, straight
// into the station that asked (Entrega direta). Never to a general
// storage: nobody would fetch it there.
enum InputDestination {
    INPUT_NOWHERE = 0,
    INPUT_ITEM_STORAGE = 1,
    INPUT_DIRECT = 2
};
int inputDestination(bool itemStorageHasRoom, bool stationTakesIt);

} // namespace domain
} // namespace ls

#endif // LS_DOMAIN_HAULPOLICY_H
