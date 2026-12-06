// Living Settlements -- features/DevKit.h
// -----------------------------------------------------------------
// TEST KIT (dev tools only). Puts materials where a test needs them, so a
// test battery does not depend on mining and farming first:
//   - give N units of an item to the selected character or building;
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

struct DevKitItem {
    std::string sid;        // GameData::stringID
    std::string name;
    int         units;      // units seen in the base and the squad now
    bool        hasSample;  // false = nobody holds one (give uses createItem)
    DevKitItem() : units(0), hasSample(false) {}
};

struct DevKitView {
    std::vector<DevKitItem> items;      // sorted by name
    std::string characterName;          // selected character ("" = none)
    std::string buildingName;           // selected building ("" = none)
    bool        buildingHasInventory;
    std::string lastResult;             // what the last click did
    bool        waiting;                // a click waits for the game
    unsigned int revision;              // changes when anything above does
    DevKitView() : buildingHasInventory(false), waiting(false), revision(0) {}
};

// Every frame of the main loop. Cheap unless `windowOpen` or a click waits.
void devKitFrame(GameWorld* world, bool windowOpen);
void devKitForgetWorld();
const DevKitView& devKitView();

// ---- asked by the dev tools window ----
void devKitRequestGive(const std::string& sid, int quantity, bool toBuilding);
void devKitRequestClone();

} // namespace features
} // namespace ls

#endif // LS_FEATURES_DEVKIT_H
