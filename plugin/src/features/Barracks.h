// Living Settlements -- features/Barracks.h
// QUARTEL (glossary, section 24 of the vision document; owner, 2026-12-07):
// the house where the guards live, rest and train. This module is the part
// of it that gives orders, once per round, only to the guards of the
// RESERVA (no turret, no patrol) while the base is in peace:
//
//   - TREINO: one guard on each training equipment of his Quartel (training
//     dummy, training turret, assassination dummy), in turns: who waited
//     longest goes first, then who knows less. A turn lasts about three
//     minutes; a guard who learned nothing on an equipment does not go back
//     to it for about half an hour;
//   - DESCANSO: a guard of the Reserva with nothing to do far from his
//     Quartel is called back to stand beside it.
//
// When the Reserva is called out (features/Patrols: an enemy inside the base
// or a resident in trouble) this module gives no order and every turn ends:
// the patrols have the guards.
//
// The mod decides and orders each round; the game only executes
// (owner, 2026-12-07). Nobody is given a fixed job here.
//
// NOT PROVEN IN THE GAME (1.1.0): the order that puts a person on a training
// equipment. Three ways of giving it are tried, one guard at a time, and the
// result is measured (the guard as the user of the equipment); the log says
// which one worked. If none does, training is off and the menu says so.
//
// The rules are pure and tested: domain/BarracksPolicy.
#ifndef LS_FEATURES_BARRACKS_H
#define LS_FEATURES_BARRACKS_H

#include <string>
#include <vector>

class GameWorld;

namespace ls {
namespace features {

// One Quartel, for the menu.
struct BarracksLine {
    std::string key;        // adapters::buildingKey of the house
    std::string name;
    int guards;             // Contingente: the guards who live in it
    int reserve;            // of those, in the Reserva now
    int training;           // of those, on an equipment or on the way to it
    int equipment;          // training equipment of this Quartel
    int beds;
    BarracksLine() : guards(0), reserve(0), training(0), equipment(0),
                     beds(0) {}
};

struct BarracksView {
    bool known;             // false = no round of the Quartel ran yet
    bool observing;         // Defesa is not in "Agindo": nobody is sent
    bool reserveCalled;     // the Reserva is out: no training now
    int  guards;            // guards of the base
    int  homeless;          // of those, the ones with no Quartel
    int  orderWay;          // way of giving the order being used: 1..3
    bool orderProven;       // that way put somebody on an equipment
    bool orderDead;         // no way did: training is off in this world
    std::vector<BarracksLine> lines;
    BarracksView() : known(false), observing(false), reserveCalled(false),
                     guards(0), homeless(0), orderWay(1), orderProven(false),
                     orderDead(false) {}
};

// Once per round, inside the Defense area, after the patrols and the
// garrison.
void barracksTick(GameWorld* world);
void barracksForgetWorld();
const BarracksView& barracksView();
// Is this guard (hand::toString) on a training equipment, or on the way to
// it, by the mod's own order? The patrols may call such a guard at once.
bool barracksTrainingByMod(const std::string& guardKey);

} // namespace features
} // namespace ls

#endif // LS_FEATURES_BARRACKS_H
