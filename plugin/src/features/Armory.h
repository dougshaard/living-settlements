// Living Settlements -- features/Armory.h
// ARSENAL (glossary, section 24 of the vision document; owner, 2026-12-07):
// the part of the Quartel that dresses the guards.
//
//   - CATALOGO DE EQUIPAMENTO: every weapon, crossbow, bolt and armour piece
//     of the game, read once per world and sorted into category and
//     subcategory (domain/EquipPolicy). The window "Equipamento padrao"
//     walks it.
//   - EQUIPAMENTO PADRAO: for each class of guard, one exact piece per place
//     (main weapon, second weapon, bolts, head, body, shirt, legs, boots),
//     picked by the owner. An empty place is left alone.
//   - Each round, in peace, a guard with a class who does not wear a listed
//     piece gets it: from his own backpack, or he walks to the container
//     that has it -- a storage inside a Quartel (the ARSENAL) or the output
//     of a crafting bench -- and the mod moves the piece and puts it on him.
//     The piece he wore in that place goes into the container.
//   - A listed piece nobody has is asked of the workshops: one craft order
//     on a bench that offers it (the owner may turn this off).
//
// The mod decides and orders each round; the game only executes. Nobody is
// given a fixed job here.
//
// NOT PROVEN IN THE GAME (1.2.0), each one measured and told in the log:
//   - putting a piece on a person (three ways are tried, the result is read
//     on the piece: Item::isEquipped);
//   - the craft order on a bench (the queue of the bench must grow by one).
//
// The rules are pure and tested: domain/EquipPolicy.
#ifndef LS_FEATURES_ARMORY_H
#define LS_FEATURES_ARMORY_H

#include <string>
#include <vector>

class GameWorld;

namespace ls {
namespace features {

// One piece of the catalogue.
struct CatalogueEntry {
    std::string sid;       // the record's stringID
    std::string name;      // the record's name
    int category;          // domain::EquipCategory
    int sub;               // domain::EquipSub
    int body;              // domain::BodyPlace
    int stock;             // units in the Arsenais and on the benches now
    int worn;              // guards wearing it now
    CatalogueEntry() : category(0), sub(0), body(0), stock(0), worn(0) {}
};

// One class, for the menu.
struct ArmoryClassLine {
    int guards;            // guards of this class
    int listed;            // places of its standard equipment with a piece
    int dressed;           // of those guards, the ones wearing all of it
    int locked;            // of those guards, the ones the owner locked
    ArmoryClassLine() : guards(0), listed(0), dressed(0), locked(0) {}
};

// One listed piece somebody still lacks.
struct ArmoryMissing {
    std::string sid;
    std::string name;
    int without;           // guards who need it and do not wear it
    int stock;             // units the base has to hand out
    int beingMade;         // in the queue of a bench
    int toMake;            // still to be asked of a bench
    bool noBench;          // no bench of the base offers it
    ArmoryMissing() : without(0), stock(0), beingMade(0), toMake(0),
                      noBench(false) {}
};

struct ArmoryView {
    bool known;            // false = no round of the Arsenal ran yet
    bool observing;        // Defesa is not in "Agindo": nothing is moved
    bool peace;            // no enemy in the base, Reserva not called
    int  arsenals;         // storages inside a Quartel
    int  benches;          // crafting benches of the base
    int  fetching;         // guards walking to a container now
    int  dressWay;         // way of putting a piece on being used: 1..3
    bool dressProven;      // that way put a piece on somebody
    bool dressDead;        // no way did: dressing is off in this world
    bool craftProven;      // a craft order made the queue of a bench grow
    bool craftDead;        // it did not, three times: orders are off
    int  craftOrders;      // craft orders given in this world
    ArmoryClassLine classes[5];   // domain::CLASS_COUNT
    std::vector<ArmoryMissing> missing;
    ArmoryView() : known(false), observing(false), peace(true), arsenals(0),
                   benches(0), fetching(0), dressWay(1), dressProven(false),
                   dressDead(false), craftProven(false), craftDead(false),
                   craftOrders(0) {}
};

// Once per round, inside the Defense area, after the garrison and before
// the Quartel.
void armoryTick(GameWorld* world);
void armoryForgetWorld();
const ArmoryView& armoryView();
// The catalogue, sorted by name; empty until the first round of a world.
const std::vector<CatalogueEntry>& armoryCatalogue();
// Is this guard (hand::toString) walking to a container by the Arsenal's
// order? The patrols, the towers and the training leave him alone.
bool armoryBusy(const std::string& guardKey);
// The "Padrao sugerido" button: writes the suggested standard equipment of
// the class (domain::suggestedName, then domain::suggestedSub) with what
// the catalogue has. Returns how many places got a piece.
int armoryApplySuggested(int guardClass);
// The bolts a crossbow of the catalogue shoots (the list "ammo" of its
// record, [CROSSBOW,GUN_DATA] in fcs.def): the stringID of a piece of
// the catalogue, "" when the piece is not a crossbow or names none.
std::string armoryAmmoOf(const std::string& crossbowSid);

} // namespace features
} // namespace ls

#endif // LS_FEATURES_ARMORY_H
