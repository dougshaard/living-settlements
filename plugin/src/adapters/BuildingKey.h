// BuildingKey.h -- one rule, used everywhere, for "which building is this"
// and "is it built yet".
//
// Found in the owner's play session of 2026-12-06 (new game): buildings the
// player put up have an EMPTY InstanceID::uid ("Poco", "Fazenda de Trigo P"),
// while buildings that came with the world have one. The features used the
// uid alone and skipped the empty ones as "under construction", so in a new
// game they could see no station at all.
//
// Key:    the uid when there is one; otherwise the position ("pos:x,y,z").
//         A building does not walk, so the position survives save and load.
// Built:  the game's own construction state, not the uid.
//
// API (KenshiLib 0.5.1, Include/kenshi):
//   Building::getInstanceID()            Building/Building.h:239
//   InstanceID::uid                      InstanceID.h:9
//   Building::getBuildState() (virtual)  Building/Building.h:124
//   ConstructionState::isComplete        Building/Building.h:93
//   RootObject::getPosition()            (already used by every feature)
#pragma once

#include <kenshi/Building/Building.h>
#include <kenshi/InstanceID.h>
#include <ogre/OgreVector3.h>

#include <sstream>
#include <string>

namespace ls {
namespace adapters {

inline std::string buildingKey(Building* b) {
    std::string key;
    if (b == 0) {
        return key;
    }
    InstanceID* iid = b->getInstanceID();
    if (iid != 0) {
        key = iid->uid;
    }
    if (key.empty()) {
        Ogre::Vector3 p = b->getPosition();
        std::ostringstream k;
        k << "pos:" << static_cast<int>(p.x) << "," << static_cast<int>(p.y)
          << "," << static_cast<int>(p.z);
        key = k.str();
    }
    return key;
}

// False while the building is still a construction site. A building with no
// construction state at all counts as built.
inline bool buildingComplete(Building* b) {
    if (b == 0) {
        return false;
    }
    Building::ConstructionState* st = b->getBuildState();
    return st == 0 || st->isComplete;
}

} // namespace adapters
} // namespace ls
