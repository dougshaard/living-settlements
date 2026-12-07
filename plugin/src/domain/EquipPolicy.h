// Living Settlements -- domain/EquipPolicy.h
// Pure rules of the guard classes and of their standard equipment (glossary,
// section 24 of the vision document: Classe de guarda, Equipamento padrao,
// Catalogo de equipamento, Arsenal). No game types here: the unit tests
// compile this file alone.
//
// Owner, 2026-12-07:
//   - the classes are Tanque, Atirador, Assalto and Socorrista, plus the
//     Recruta (no class yet); the owner gives the class;
//   - the standard equipment of a class is an EXACT list, one piece per
//     place, picked by walking a catalogue of every piece of equipment of
//     the game: category (melee weapon, ranged, armour) and subcategory
//     (katanas, sabres...; crossbows, bolts; light, medium, heavy armour);
//   - the mod may take a piece off a guard to put the listed one on;
//   - a piece nobody has is asked of the workshops.
#ifndef LS_DOMAIN_EQUIPPOLICY_H
#define LS_DOMAIN_EQUIPPOLICY_H

namespace ls {
namespace domain {

// ---- classes ----
enum GuardClass {
    CLASS_RECRUIT = 0,   // no class: the mod does not dress him
    CLASS_TANK = 1,
    CLASS_SHOOTER = 2,
    CLASS_ASSAULT = 3,
    CLASS_MEDIC = 4,     // Socorrista: a guard, not the Medico of the Hospital
    CLASS_COUNT = 5
};
int clampGuardClass(int v);
const char* guardClassLogName(int c);   // ASCII, for the log

// ---- the places of a standard equipment ----
enum LoadSlot {
    SLOT_WEAPON = 0,     // main weapon: melee, or the crossbow of a shooter
    SLOT_SIDEARM = 1,    // second weapon
    SLOT_AMMO = 2,       // bolts, carried in the inventory
    SLOT_HEAD = 3,
    SLOT_BODY = 4,
    SLOT_SHIRT = 5,
    SLOT_LEGS = 6,
    SLOT_BOOTS = 7,
    LOAD_SLOT_COUNT = 8
};
const char* loadSlotLogName(int s);

// ---- the catalogue ----
enum EquipCategory {
    EQ_NONE = 0,
    EQ_MELEE = 1,
    EQ_RANGED = 2,
    EQ_ARMOUR = 3
};

enum EquipSub {
    SUB_NONE = 0,
    // EQ_MELEE (the game's weapon skill categories)
    SUB_KATANA = 1,
    SUB_SABRE = 2,
    SUB_BLUNT = 3,
    SUB_HEAVY = 4,
    SUB_HACKER = 5,
    SUB_POLEARM = 6,
    // EQ_RANGED
    SUB_CROSSBOW = 7,
    SUB_AMMO = 8,
    // EQ_ARMOUR (the game's armour class of the piece)
    SUB_CLOTH = 9,
    SUB_LIGHT = 10,
    SUB_MEDIUM = 11,
    SUB_HEAVY_ARMOUR = 12,
    SUB_COUNT = 13
};
const char* equipSubLogName(int sub);

// Where on the body an armour piece goes; BODY_NONE for what is not armour.
enum BodyPlace {
    BODY_NONE = 0,
    BODY_HEAD = 1,
    BODY_TORSO = 2,
    BODY_SHIRT = 3,
    BODY_LEGS = 4,
    BODY_BOOTS = 5
};

struct EquipKind {
    int category;   // EquipCategory
    int sub;        // EquipSub
    int body;       // BodyPlace
    EquipKind() : category(EQ_NONE), sub(SUB_NONE), body(BODY_NONE) {}
    bool known() const { return category != EQ_NONE; }
};

// A melee weapon, from the "skill category" of its record (the game's
// WeaponCategory: 0 katanas, 1 sabres, 2 blunt, 3 heavy, 4 hackers,
// 8 polearms). Anything else (fists, animal weapons) is not equipment.
EquipKind kindOfWeapon(int skillCategory);
EquipKind kindOfCrossbow();
EquipKind kindOfAmmo();
// An armour piece, from "slot" (the game's AttachSlot: 3 hat, 5 body,
// 6 legs, 8 shirt, 9 boots) and "class" (0 cloth, 1 light, 2 medium,
// 3 heavy) of its record. Other slots (backpack, belt...) are not equipment.
EquipKind kindOfArmour(int attachSlot, int armourClass);

// May a piece of this kind be the listed piece of this place?
bool fitsSlot(const EquipKind& k, int loadSlot);
// The subcategories the catalogue offers for a place, in the order the
// window walks them; SUB_NONE ends the list. `index` from 0.
int subOfSlot(int loadSlot, int index);
int subCountOfSlot(int loadSlot);

// ---- the suggested equipment of a class ----
// The name (of the game's record) the "suggested" button looks for first,
// "" when the class has nothing suggested for the place. Names of the base
// game only.
const char* suggestedName(int guardClass, int loadSlot);
// And the subcategory it takes a piece from when that name is not in the
// catalogue; SUB_NONE = leave the place empty.
int suggestedSub(int guardClass, int loadSlot);

// ---- what to ask of the workshops ----
// Pieces still to be made: the guards who need the piece and do not wear
// it, less the ones the base has to hand out, less the ones a bench is
// already making. Never negative.
int craftNeed(int guardsWithout, int inStock, int beingMade);

// ---- bolts ----
// A guard with fewer bolts than AMMO_LOW_UNITS goes for more, up to
// AMMO_FULL_UNITS.
static const int AMMO_FULL_UNITS = 40;
static const int AMMO_LOW_UNITS = 10;
// How many bolts to fetch for a guard who has `has`; 0 = he has enough.
int ammoToFetch(int has);

// The game's AttachSlot of an armour place of the standard equipment
// (3 hat, 5 body, 6 legs, 8 shirt, 9 boots); -1 for a place that is not
// armour.
int attachSlotOfPlace(int loadSlot);

// ---- which training a class prefers (domain/BarracksPolicy pairs) ----
enum TrainKind {
    TRAINS_MELEE = 0,
    TRAINS_TURRET = 1,
    TRAINS_ASSASSIN = 2
};
// 0 = the class does not use that equipment; higher = preferred.
int trainPreference(int guardClass, int trainKind);

} // namespace domain
} // namespace ls

#endif // LS_DOMAIN_EQUIPPOLICY_H
