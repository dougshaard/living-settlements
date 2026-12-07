// Living Settlements -- features/Garrison.h
// (formerly pocs/Poc028_Guarnicao.h; moved in step 0.3)
// GUARNICAO / TORRE (glossary: Posto, Torre). What the game does not do by
// itself: CHOOSE, DISTRIBUTE and REBALANCE the guards of the turrets.
//
// Since 1.2.0 (owner, 2026-12-07, decision 7) the turret is a post held by
// the mod's own order, given again whenever the guard is found off it --
// not a fixed job of the game:
//   - every complete turret of the base is a post;
//   - the guard is chosen by the class the owner gave (Atirador first),
//     then by the skill the turret itself declares (getStatUsed);
//   - one guard per turret, one turret per guard; a guard who holds a post
//     is not of the Reserva (garrisonHolds);
//   - a guard found on a turret with no post simply keeps it.
//
// NOT PROVEN IN THE GAME (1.2.0): the order that puts a person on a turret.
// Three ways of giving it are tried, one guard at a time, and the result is
// measured (the guard as the user of the turret); the log says which one
// worked. If none does, the garrison goes back to what it did until 1.1.0:
// the game's fixed job (Character::addJob through the single writer), and
// the log and the menu say so.
//
// While the area is "Observando" nobody is sent: an order cannot be
// proposed. (The fixed job of the fallback still becomes a proposal.)
#ifndef LS_FEATURES_GARRISON_H
#define LS_FEATURES_GARRISON_H

#include <string>

class GameWorld;

namespace ls {
namespace features {

struct GarrisonView {
    bool known;        // false = no round of the garrison ran yet
    bool observing;    // Defesa is not in "Agindo": nobody is sent
    int  turrets;      // complete turrets of the base
    int  onPost;       // guards on their turret now, by the mod's order
    int  walking;      // guards with a post, not on the turret now
    int  fixedJobs;    // turrets held by a fixed job (the player's, an old
                       // one of the mod, or the fallback)
    int  unmanned;     // turrets with nobody
    int  orderWay;     // way of giving the order being used: 1..3
    bool orderProven;  // that way put somebody on a turret
    bool orderDead;    // no way did: the garrison uses the fixed job
    GarrisonView() : known(false), observing(false), turrets(0), onPost(0),
                     walking(0), fixedJobs(0), unmanned(0), orderWay(1),
                     orderProven(false), orderDead(false) {}
};

void garrisonTick(GameWorld* world);
void garrisonForgetWorld();
const GarrisonView& garrisonView();
// Does this guard (hand::toString) hold a turret by the mod's order? Such a
// guard is not of the Reserva: the patrols and the Quartel leave him be.
bool garrisonHolds(const std::string& guardKey);

} // namespace features
} // namespace ls

#endif // LS_FEATURES_GARRISON_H
