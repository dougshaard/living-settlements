// Living Settlements -- features/CombatStance.h
// POSTURA DE COMBATE (glossary, section 24 of the vision document; owner,
// 2026-12-06: "todo mundo luta, so soldado deveria lutar").
//
// The game has an order per character, "passivo" (the checkbox of the
// orders panel): a passive character does not join a fight by itself.
//   Character::setStandingOrder(MessageForB::StandingOrder, bool)
//                                                   Character.h:400
//   Character::getStandingOrder(...) const           Character.h:402
//   MessageForB::M_SET_ORDER_PASSIVE                 Enums.h:632
//
// With Defesa in "Agindo":
//   - every Morador who is not a Guarda, and holds no defense job of the
//     mod (a Livre on a turret is fighting for the base), is set passive;
//   - every Guarda has passive turned off;
//   - "Fora do mod", visitors and the character the player has selected are
//     left as they are.
// With Defesa in "Observando" nothing is written; the view says how many
// people would change. Turning Defesa off does not undo the order: it is
// the game's own checkbox, and the player can untick it.
#ifndef LS_FEATURES_COMBATSTANCE_H
#define LS_FEATURES_COMBATSTANCE_H

class GameWorld;

namespace ls {
namespace features {

struct StanceView {
    bool known;       // false until the first round of Defense
    bool observing;   // Defesa is not acting: nothing was written
    int  passive;     // residents that are passive now and should be
    int  fighters;    // guards (and people on a defense job) free to fight
    int  pending;     // people whose order still differs from the rule
    StanceView() : known(false), observing(false), passive(0), fighters(0),
                   pending(0) {}
};

// Called by the tick host once per round, inside the Defense area.
void combatStanceTick(GameWorld* world);
const StanceView& combatStanceView();
void combatStanceForgetWorld();

} // namespace features
} // namespace ls

#endif // LS_FEATURES_COMBATSTANCE_H
