// Living Settlements -- tests/unit/test_equippolicy.cpp
// Tests of the pure rules of the guard classes and of the standard equipment
// (domain/EquipPolicy): the catalogue, which piece fits which place, the
// suggested equipment of a class, what to ask of the workshops, and which
// training a class prefers.
//
//   cl /nologo /EHsc /W4 /I..\..\plugin\src
//      ..\..\plugin\src\domain\EquipPolicy.cpp test_equippolicy.cpp
#include "domain/EquipPolicy.h"

#include <cstring>
#include <iostream>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

static void testClasses() {
    CHECK_EQ(clampGuardClass(-1), static_cast<int>(CLASS_RECRUIT));
    CHECK_EQ(clampGuardClass(0), static_cast<int>(CLASS_RECRUIT));
    CHECK_EQ(clampGuardClass(4), static_cast<int>(CLASS_MEDIC));
    CHECK_EQ(clampGuardClass(5), static_cast<int>(CLASS_RECRUIT));
    for (int c = 0; c < CLASS_COUNT; ++c) {
        CHECK(std::strlen(guardClassLogName(c)) > 0);
    }
    for (int s = 0; s < LOAD_SLOT_COUNT; ++s) {
        CHECK(std::strcmp(loadSlotLogName(s), "?") != 0);
    }
    for (int s = 1; s < SUB_COUNT; ++s) {
        CHECK(std::strcmp(equipSubLogName(s), "?") != 0);
    }
}

static void testCatalogue() {
    // Weapons: the game's skill categories.
    CHECK_EQ(kindOfWeapon(0).sub, static_cast<int>(SUB_KATANA));
    CHECK_EQ(kindOfWeapon(1).sub, static_cast<int>(SUB_SABRE));
    CHECK_EQ(kindOfWeapon(2).sub, static_cast<int>(SUB_BLUNT));
    CHECK_EQ(kindOfWeapon(3).sub, static_cast<int>(SUB_HEAVY));
    CHECK_EQ(kindOfWeapon(4).sub, static_cast<int>(SUB_HACKER));
    CHECK_EQ(kindOfWeapon(8).sub, static_cast<int>(SUB_POLEARM));
    CHECK_EQ(kindOfWeapon(0).category, static_cast<int>(EQ_MELEE));
    // Fists (5), bows (6), turrets (7) and the animal weapons are not.
    CHECK(!kindOfWeapon(5).known());
    CHECK(!kindOfWeapon(6).known());
    CHECK(!kindOfWeapon(7).known());
    CHECK(!kindOfWeapon(9).known());
    CHECK(!kindOfWeapon(20).known());
    CHECK(!kindOfWeapon(-1).known());

    CHECK_EQ(kindOfCrossbow().category, static_cast<int>(EQ_RANGED));
    CHECK_EQ(kindOfCrossbow().sub, static_cast<int>(SUB_CROSSBOW));
    CHECK_EQ(kindOfAmmo().sub, static_cast<int>(SUB_AMMO));

    // Armour: Samurai Armour is slot 5 class 3; Chainmail slot 8 class 2.
    const EquipKind samurai = kindOfArmour(5, 3);
    CHECK_EQ(samurai.category, static_cast<int>(EQ_ARMOUR));
    CHECK_EQ(samurai.sub, static_cast<int>(SUB_HEAVY_ARMOUR));
    CHECK_EQ(samurai.body, static_cast<int>(BODY_TORSO));
    const EquipKind chain = kindOfArmour(8, 2);
    CHECK_EQ(chain.sub, static_cast<int>(SUB_MEDIUM));
    CHECK_EQ(chain.body, static_cast<int>(BODY_SHIRT));
    CHECK_EQ(kindOfArmour(3, 1).body, static_cast<int>(BODY_HEAD));
    CHECK_EQ(kindOfArmour(6, 0).sub, static_cast<int>(SUB_CLOTH));
    CHECK_EQ(kindOfArmour(6, 0).body, static_cast<int>(BODY_LEGS));
    CHECK_EQ(kindOfArmour(9, 3).body, static_cast<int>(BODY_BOOTS));
    CHECK_EQ(kindOfArmour(5, 7).sub, static_cast<int>(SUB_CLOTH));
    // Backpacks (12), belts (14), the weapon slot (0): not armour.
    CHECK(!kindOfArmour(12, 1).known());
    CHECK(!kindOfArmour(14, 0).known());
    CHECK(!kindOfArmour(0, 3).known());
}

static void testFits() {
    const EquipKind katana = kindOfWeapon(0);
    const EquipKind bow = kindOfCrossbow();
    const EquipKind bolts = kindOfAmmo();
    const EquipKind helmet = kindOfArmour(3, 3);
    const EquipKind boots = kindOfArmour(9, 1);
    const EquipKind nothing;

    CHECK(fitsSlot(katana, SLOT_WEAPON));
    CHECK(fitsSlot(katana, SLOT_SIDEARM));
    CHECK(!fitsSlot(katana, SLOT_AMMO));
    CHECK(!fitsSlot(katana, SLOT_HEAD));
    // The crossbow is a main weapon, never the second one.
    CHECK(fitsSlot(bow, SLOT_WEAPON));
    CHECK(!fitsSlot(bow, SLOT_SIDEARM));
    CHECK(fitsSlot(bolts, SLOT_AMMO));
    CHECK(!fitsSlot(bolts, SLOT_WEAPON));
    CHECK(fitsSlot(helmet, SLOT_HEAD));
    CHECK(!fitsSlot(helmet, SLOT_BODY));
    CHECK(!fitsSlot(helmet, SLOT_WEAPON));
    CHECK(fitsSlot(boots, SLOT_BOOTS));
    CHECK(!fitsSlot(boots, SLOT_LEGS));
    for (int s = 0; s < LOAD_SLOT_COUNT; ++s) {
        CHECK(!fitsSlot(nothing, s));
    }
    CHECK(!fitsSlot(katana, LOAD_SLOT_COUNT));

    // The subcategories the window walks.
    CHECK_EQ(subCountOfSlot(SLOT_WEAPON), 7);
    CHECK_EQ(subCountOfSlot(SLOT_SIDEARM), 6);
    CHECK_EQ(subCountOfSlot(SLOT_AMMO), 1);
    CHECK_EQ(subCountOfSlot(SLOT_BODY), 4);
    CHECK_EQ(subCountOfSlot(LOAD_SLOT_COUNT), 0);
    CHECK_EQ(subOfSlot(SLOT_WEAPON, 0), static_cast<int>(SUB_KATANA));
    CHECK_EQ(subOfSlot(SLOT_WEAPON, 6), static_cast<int>(SUB_CROSSBOW));
    CHECK_EQ(subOfSlot(SLOT_WEAPON, 7), static_cast<int>(SUB_NONE));
    CHECK_EQ(subOfSlot(SLOT_AMMO, 0), static_cast<int>(SUB_AMMO));
    CHECK_EQ(subOfSlot(SLOT_HEAD, 0), static_cast<int>(SUB_HEAVY_ARMOUR));
    CHECK_EQ(subOfSlot(SLOT_HEAD, 3), static_cast<int>(SUB_CLOTH));
    CHECK_EQ(subOfSlot(SLOT_HEAD, -1), static_cast<int>(SUB_NONE));
    // Every subcategory offered for a place fits that place.
    for (int s = 0; s < LOAD_SLOT_COUNT; ++s) {
        for (int i = 0; i < subCountOfSlot(s); ++i) {
            const int sub = subOfSlot(s, i);
            EquipKind k;
            if (sub <= SUB_POLEARM) {
                k.category = EQ_MELEE;
            } else if (sub <= SUB_AMMO) {
                k.category = EQ_RANGED;
            } else {
                k = kindOfArmour(s == SLOT_HEAD ? 3 : s == SLOT_BODY ? 5
                                 : s == SLOT_SHIRT ? 8 : s == SLOT_LEGS ? 6 : 9,
                                 0);
            }
            k.sub = sub;
            CHECK(fitsSlot(k, s));
        }
    }
}

static void testSuggested() {
    // The recruit has nothing suggested.
    for (int s = 0; s < LOAD_SLOT_COUNT; ++s) {
        CHECK_EQ(std::strlen(suggestedName(CLASS_RECRUIT, s)),
                 static_cast<size_t>(0));
        CHECK_EQ(suggestedSub(CLASS_RECRUIT, s), static_cast<int>(SUB_NONE));
    }
    // The tank: heavy everywhere, chain under it, a sabre.
    CHECK(std::strcmp(suggestedName(CLASS_TANK, SLOT_BODY), "Samurai Armour")
          == 0);
    CHECK_EQ(suggestedSub(CLASS_TANK, SLOT_WEAPON),
             static_cast<int>(SUB_SABRE));
    CHECK_EQ(suggestedSub(CLASS_TANK, SLOT_HEAD),
             static_cast<int>(SUB_HEAVY_ARMOUR));
    CHECK_EQ(suggestedSub(CLASS_TANK, SLOT_SHIRT),
             static_cast<int>(SUB_MEDIUM));
    CHECK_EQ(suggestedSub(CLASS_TANK, SLOT_AMMO), static_cast<int>(SUB_NONE));
    // The shooter: a crossbow with its bolts, and nothing heavy.
    CHECK(std::strcmp(suggestedName(CLASS_SHOOTER, SLOT_WEAPON), "Ranger")
          == 0);
    CHECK(std::strcmp(suggestedName(CLASS_SHOOTER, SLOT_AMMO),
                      "Bolts [Regulars]") == 0);
    CHECK_EQ(suggestedSub(CLASS_SHOOTER, SLOT_WEAPON),
             static_cast<int>(SUB_CROSSBOW));
    CHECK_EQ(suggestedSub(CLASS_SHOOTER, SLOT_AMMO),
             static_cast<int>(SUB_AMMO));
    CHECK_EQ(suggestedSub(CLASS_SHOOTER, SLOT_HEAD),
             static_cast<int>(SUB_NONE));
    CHECK_EQ(suggestedSub(CLASS_SHOOTER, SLOT_BODY),
             static_cast<int>(SUB_LIGHT));
    // Whatever is suggested by subcategory fits the place.
    for (int c = 0; c < CLASS_COUNT; ++c) {
        for (int s = 0; s < LOAD_SLOT_COUNT; ++s) {
            const int sub = suggestedSub(c, s);
            if (sub == SUB_NONE) {
                continue;
            }
            bool offered = false;
            for (int i = 0; i < subCountOfSlot(s); ++i) {
                offered = offered || subOfSlot(s, i) == sub;
            }
            CHECK(offered);
        }
    }
    // No heavy armour for who shoots or treats.
    for (int s = 0; s < LOAD_SLOT_COUNT; ++s) {
        CHECK(suggestedSub(CLASS_SHOOTER, s) != SUB_HEAVY_ARMOUR);
        CHECK(suggestedSub(CLASS_MEDIC, s) != SUB_HEAVY_ARMOUR);
    }
}

static void testCraftNeed() {
    CHECK_EQ(craftNeed(3, 0, 0), 3);
    CHECK_EQ(craftNeed(3, 1, 0), 2);
    CHECK_EQ(craftNeed(3, 1, 2), 0);
    CHECK_EQ(craftNeed(3, 5, 0), 0);
    CHECK_EQ(craftNeed(0, 0, 0), 0);
    CHECK_EQ(craftNeed(2, 0, 5), 0);
    CHECK_EQ(craftNeed(-1, 0, 0), 0);
    CHECK_EQ(craftNeed(2, -3, -3), 2);
}

static void testAmmo() {
    CHECK(ammoToFetch(0) == AMMO_FULL_UNITS);
    CHECK(ammoToFetch(-3) == AMMO_FULL_UNITS);
    CHECK(ammoToFetch(AMMO_LOW_UNITS - 1) == AMMO_FULL_UNITS - AMMO_LOW_UNITS + 1);
    CHECK(ammoToFetch(AMMO_LOW_UNITS) == 0);
    CHECK(ammoToFetch(AMMO_FULL_UNITS) == 0);
    CHECK(ammoToFetch(999) == 0);
    // The armour places name the game's slot of the piece, and each armour
    // piece of that slot fits the place.
    const int places[] = { SLOT_HEAD, SLOT_BODY, SLOT_SHIRT, SLOT_LEGS,
                           SLOT_BOOTS };
    for (int i = 0; i < 5; ++i) {
        const int at = attachSlotOfPlace(places[i]);
        CHECK(at >= 0);
        CHECK(fitsSlot(kindOfArmour(at, 2), places[i]));
    }
    CHECK(attachSlotOfPlace(SLOT_WEAPON) == -1);
    CHECK(attachSlotOfPlace(SLOT_SIDEARM) == -1);
    CHECK(attachSlotOfPlace(SLOT_AMMO) == -1);
    CHECK(attachSlotOfPlace(99) == -1);
}

void testTraining() {
    // The shooter goes to the training turret first.
    CHECK(trainPreference(CLASS_SHOOTER, TRAINS_TURRET)
          > trainPreference(CLASS_SHOOTER, TRAINS_MELEE));
    CHECK_EQ(trainPreference(CLASS_SHOOTER, TRAINS_ASSASSIN), 0);
    // The tank and the medic: the dummy only.
    CHECK(trainPreference(CLASS_TANK, TRAINS_MELEE) > 0);
    CHECK_EQ(trainPreference(CLASS_TANK, TRAINS_TURRET), 0);
    CHECK_EQ(trainPreference(CLASS_TANK, TRAINS_ASSASSIN), 0);
    CHECK_EQ(trainPreference(CLASS_MEDIC, TRAINS_ASSASSIN), 0);
    // The assault: the dummy, then the assassination dummy.
    CHECK(trainPreference(CLASS_ASSAULT, TRAINS_MELEE)
          > trainPreference(CLASS_ASSAULT, TRAINS_ASSASSIN));
    CHECK(trainPreference(CLASS_ASSAULT, TRAINS_ASSASSIN) > 0);
    // The recruit: everything, with no preference.
    CHECK_EQ(trainPreference(CLASS_RECRUIT, TRAINS_MELEE), 1);
    CHECK_EQ(trainPreference(CLASS_RECRUIT, TRAINS_TURRET), 1);
    CHECK_EQ(trainPreference(CLASS_RECRUIT, TRAINS_ASSASSIN), 1);
}

int main() {
    testClasses();
    testCatalogue();
    testFits();
    testSuggested();
    testCraftNeed();
    testAmmo();
    testTraining();
    std::cout << "equippolicy: " << g_checks << " verificacoes, "
              << g_fails << " falha(s)\n";
    return g_fails == 0 ? 0 : 1;
}
