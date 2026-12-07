// Living Settlements -- features/DevKit.h
// -----------------------------------------------------------------
// TEST KIT (dev tools only). Puts materials where a test needs them, so a
// test battery does not depend on mining and farming first:
//   - give N units of an item to the selected character or building;
//   - give money (cats) to the player, to buy what a test needs;
//   - EXPERIMENTAL: make a copy of the selected character in its squad.
//
// It is NOT part of the mod's logic: it runs only while the dev tools
// window is open or a click is waiting, and it writes outside the single
// writer on purpose (it is the player's own cheat, not an area acting).
//
// The UI only asks (devKitRequest*); the work is done on the main loop,
// behind the same lifecycle gate and write fence as every other write.
// -----------------------------------------------------------------
#ifndef LS_FEATURES_DEVKIT_H
#define LS_FEATURES_DEVKIT_H

#include <string>
#include <vector>

class GameWorld;

namespace ls {
namespace features {

// Why an item is in the list (a bit each; an item may be in several).
enum DevKitGroup {
    KIT_GROUP_BASE = 1,      // the base or the squad holds, uses or makes it
    KIT_GROUP_BUILD = 2,     // a material of construction: several of the
                             // buildings a research unlocks are built with it
    KIT_GROUP_RESEARCH = 4,  // what researches are paid with (books, cores)
    KIT_GROUP_SUPPLY = 8,    // what the machines of a base consume (water,
                             // fuel, ore, ...)
    KIT_GROUP_SEED = 16,     // a crop: only the farms that grow it are built
                             // with it (and the research of that farm)
    KIT_GROUP_GEAR = 64,     // what a guard wears and fights with: weapons,
                             // armour, crossbows and bolts (the catalogue of
                             // domain/EquipPolicy)
    KIT_GROUP_TRAINING = 32  // what the training equipment (dummies, training
                             // turrets, practice boxes) is built with
};

struct DevKitItem {
    std::string sid;        // GameData::stringID
    std::string name;
    int         units;      // units seen in the base and the squad now
    bool        hasSample;  // false = nobody holds one (give uses createItem)
    int         groups;     // DevKitGroup bits
    int         builtIn;    // buildings a research unlocks built with it
    int         paysFor;    // researches that cost it
    DevKitItem() : units(0), hasSample(false), groups(0), builtIn(0),
                   paysFor(0) {}
};

struct DevKitView {
    std::vector<DevKitItem> items;      // sorted by name
    std::string characterName;          // selected character ("" = none)
    std::string buildingName;           // selected building ("" = none)
    bool        buildingHasInventory;
    std::string lastResult;             // what the last click did
    bool        waiting;                // a click waits for the game
    bool        hasMoney;               // false = no character to read it from
    int         money;                  // what the game says the player has
    unsigned int revision;              // changes when anything above does
    DevKitView() : buildingHasInventory(false), waiting(false),
                   hasMoney(false), money(0), revision(0) {}
};

// Every frame of the main loop. Cheap unless `windowOpen` or a click waits.
void devKitFrame(GameWorld* world, bool windowOpen);
void devKitForgetWorld();
const DevKitView& devKitView();

// ---- asked by the dev tools window ----
void devKitRequestGive(const std::string& sid, int quantity, bool toBuilding);
void devKitRequestClone();
// Adds `amount` cats to the money of the player.
void devKitRequestMoney(int amount);

} // namespace features
} // namespace ls

#endif // LS_FEATURES_DEVKIT_H
