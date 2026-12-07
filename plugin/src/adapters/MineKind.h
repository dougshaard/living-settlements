// MineKind.h -- one rule, used by Work and by Houses, for "is this building
// a mine of ore" (glossary: Minerador).
//
// Found in the owner's play session of 2026-12-06 (0.7.0): the game gives
// the SAME building function (BF_MINE) to an iron mine, to the Well and to
// a farm, so a Minerador was given the Well and the wheat farm was treated
// as a mine. What tells them apart is in the data of the building's
// functionality: the int "world resource mining" (the game's
// MiningResource, Enums.h:951: iron 1, stone 2, copper 3, carbon 4,
// water 5, ground 6). Read from the game files on 2026-12-06:
//   Well        -> functionality "well":       function 1, resource 5
//   Iron mine   -> functionality "Ore mine":   function 1, resource 1
//   Wheat farm  -> functionality "farming wheat" (BCTYPE_FARM)
//
// API (KenshiLib 0.5.1, Include/kenshi):
//   Building::getSpecialFunction() (virtual)   Building/Building.h:204
//   Building::getBuildingClass()   (virtual)   Building/Building.h:233
//   BCTYPE_FARM                                Building/Building.h:29
//   BF_MINE, BF_MINE_NATURAL                   Enums.h:126, :152
//   UseableStuff::functionalityData (member)   Building/UseableStuff.h:171
//   GameData::idata (member)                   GameData.h:166
#pragma once

#include "domain/HousePolicy.h"

#include <kenshi/Building/Building.h>
#include <kenshi/Building/UseableStuff.h>
#include <kenshi/Enums.h>
#include <kenshi/GameData.h>

#include <string>

namespace ls {
namespace adapters {

// What the building takes out of the world (domain::WorldResource), or -1
// when its data does not say.
inline int worldResourceOf(Building* b) {
    if (b == 0) {
        return -1;
    }
    UseableStuff* us = b->getUseableStuff();
    GameData* fd = us != 0 ? us->functionalityData : 0;
    if (fd == 0) {
        return -1;
    }
    auto it = fd->idata.find("world resource mining");
    return it != fd->idata.end() ? it->second : -1;
}

// A mine of ore: a natural vein, or a mine the player built over iron,
// stone, copper or carbon. Never a farm, never the well.
inline bool buildingMinesOre(Building* b) {
    if (b == 0) {
        return false;
    }
    const BuildingFunction f = b->getSpecialFunction();
    if (f != BF_MINE && f != BF_MINE_NATURAL) {
        return false;
    }
    if (b->getBuildingClass() == BCTYPE_FARM) {
        return false;
    }
    const int res = worldResourceOf(b);
    if (res >= 0) {
        return domain::isOreResource(res);
    }
    // The data does not say: a natural vein is ore; a built "mine" stays an
    // ordinary station (what it was before the professions).
    return f == BF_MINE_NATURAL;
}

} // namespace adapters
} // namespace ls
