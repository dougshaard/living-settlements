// Living Settlements -- features/Houses.cpp
// Read-only reading of the houses of the base. ASCII only.
//
// API (KenshiLib 0.5.1, Include/kenshi), every symbol exported by the
// game's KenshiLib.dll or virtual:
//   GameWorld::getObjectsWithinSphere         (Staffing, BaseSurvey, Logistics)
//   Building::hasInterior()                   Building/Building.h:177
//   Building::getBuildingClass() (virtual)    Building/Building.h:233
//   BCTYPE_SHELL_WITH_INTERIOR, BCTYPE_FARM,
//   BCTYPE_DOOR                               Building/Building.h:28, :29, :17
//   Building::isIndoors() (virtual)           Building/Building.h:367
//   Building::isFurniture()                   Building/Building.h:305
//   Building::furnitureParentBuilding()       Building/Building.h:311
//   Building::doorParentBuilding() (virtual)  Building/Building.h:297
//   Building::getSpecialFunction() (virtual)  Building/Building.h:204
//   Building::getUseableStuff / getProductionBuilding / getTown / getName
//   UseableStuff::needsOperating :115, getDefaultTask :95   (Staffing)
//   PlayerInterface::selectedObject           PlayerInterface.h:241
//   hand::getBuilding()                       util/hand.h:52
//
// "Inside the house" is read from the game in two ways, in this order:
// isIndoors() of the piece of furniture, then furnitureParentBuilding().
// Which one answered is counted and logged: neither was seen running in the
// game before this step.
#include "features/Houses.h"
#include "core/Diagnostics.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "adapters/BuildingKey.h"
#include "domain/HousePolicy.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/Town.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Building/UseableStuff.h>
#include <kenshi/Building/ProductionBuilding.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <ogre/OgreVector3.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>   // free()
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace ls {
namespace features {

namespace {

static const uint32_t HOUSES_MAX_CHARS = 512;
static const size_t   HOUSES_MAX = 64;          // houses kept per reading
static const size_t   HOUSES_MAX_PARTS = 1024;  // stations, storages, beds
static const size_t   HOUSES_LOG_NO_FUNCTION = 8;

HousesView g_view;
std::map<std::string, std::string> g_houseOf;   // building key -> house key
std::string g_logged;                           // what the log said last
bool g_firstInsideRead = true;

hand         g_lastSelected;                    // housesFrame
std::string  g_clickedKey;
unsigned int g_clickedSerial = 0;

bool isHouse(Building* b) {
    return b->getBuildingClass() == BCTYPE_SHELL_WITH_INTERIOR
        || b->hasInterior();
}

// The building this one is inside of; 0 = outdoors (or the game does not
// say). how: 1 = isIndoors, 2 = furnitureParentBuilding.
Building* insideOf(Building* b, int& how) {
    how = 0;
    const hand in = b->isIndoors();
    if (in.isValid()) {
        Building* p = in.getBuilding();
        if (p != 0 && p != b) {
            how = 1;
            return p;
        }
    }
    if (b->isFurniture()) {
        Building* p = b->furnitureParentBuilding();
        if (p != 0 && p != b) {
            how = 2;
            return p;
        }
    }
    return 0;
}

bool isStation(Building* b) {
    UseableStuff* us = b->getUseableStuff();
    if (us == 0 || b->getProductionBuilding() == 0) {
        return false;
    }
    return us->needsOperating && us->getDefaultTask() != NULL_TASK;
}

int stationKind(Building* b) {
    if (b->getBuildingClass() == BCTYPE_FARM) {
        return domain::STATION_KIND_FARM;
    }
    const BuildingFunction f = b->getSpecialFunction();
    if (f == BF_MINE || f == BF_MINE_NATURAL) {
        return domain::STATION_KIND_MINE;
    }
    return domain::STATION_KIND_WORKSHOP;
}

struct HouseFound {
    Building*     b;
    HouseLine     line;
    Ogre::Vector3 pos;
    int           nameCount;
    HouseFound() : b(0), pos(0.0f, 0.0f, 0.0f), nameCount(0) {}
};

void addStationName(HouseFound& h, const std::string& name) {
    if (h.nameCount < 4) {
        if (!h.line.stationNames.empty()) {
            h.line.stationNames += ", ";
        }
        h.line.stationNames += name;
    }
    ++h.nameCount;
}

struct LineByName {
    bool operator()(const HouseLine& a, const HouseLine& b) const {
        if (a.name != b.name) {
            return a.name < b.name;
        }
        return a.key < b.key;
    }
};

void logReading(const HousesView& v, int byIndoors, int byParent,
                int insideUnknown) {
    std::ostringstream key;
    key << v.stations << "/" << v.stationsWithHouse << "/" << byIndoors << "/"
        << byParent << "/" << insideUnknown;
    for (size_t i = 0; i < v.houses.size(); ++i) {
        const HouseLine& h = v.houses[i];
        key << ";" << h.key << "=" << h.fn << "," << h.stationsInside << ","
            << h.stationsOutside << "," << h.storages << "," << h.beds << ","
            << (h.found ? 1 : 0) << "," << core::houseResidentCount(h.key);
    }
    if (key.str() == g_logged) {
        return;
    }
    g_logged = key.str();
    int withFunction = 0;
    for (size_t i = 0; i < v.houses.size(); ++i) {
        if (v.houses[i].fn != domain::HOUSE_NONE) {
            ++withFunction;
        }
    }
    {
        std::ostringstream s;
        s << "CASAS: " << v.houses.size() << " casa(s) na base, " << withFunction
          << " com funcao; " << v.stations << " estacao(oes) de trabalho, "
          << v.stationsWithHouse << " com casa; interior lido por isIndoors="
          << byIndoors << ", por furnitureParent=" << byParent
          << ", dentro de algo que nao e casa=" << insideUnknown;
        diag::milestone(s.str());
    }
    size_t plain = 0;
    for (size_t i = 0; i < v.houses.size(); ++i) {
        const HouseLine& h = v.houses[i];
        if (h.fn == domain::HOUSE_NONE && ++plain > HOUSES_LOG_NO_FUNCTION) {
            continue;
        }
        std::ostringstream s;
        s << "CASA '" << domain::houseFunctionLogName(h.fn) << "' \"" << h.name
          << "\" [" << h.key << "]";
        if (!h.found) {
            s << " -- NAO ENCONTRADA na base agora (so no save)";
        } else {
            s << ": dentro " << h.stationsInside << " estacao(oes), "
              << h.storages << " deposito(s), " << h.beds << " cama(s); fora "
              << h.stationsOutside << " estacao(oes)";
            if (!h.stationNames.empty()) {
                s << " (" << h.stationNames << ")";
            }
        }
        s << "; moradores da casa: " << core::houseResidentCount(h.key);
        diag::log(s.str());
    }
    if (plain > HOUSES_LOG_NO_FUNCTION) {
        std::ostringstream s;
        s << "CASAS: ... e mais " << (plain - HOUSES_LOG_NO_FUNCTION)
          << " casa(s) sem funcao nao listada(s)";
        diag::log(s.str());
    }
}

} // namespace

const HousesView& housesView() {
    return g_view;
}

std::string houseOfBuilding(const std::string& buildingKey) {
    if (buildingKey.empty()) {
        return std::string();
    }
    std::map<std::string, std::string>::const_iterator it =
        g_houseOf.find(buildingKey);
    return it != g_houseOf.end() ? it->second : std::string();
}

const std::string& clickedHouseKey() {
    return g_clickedKey;
}

unsigned int clickedHouseSerial() {
    return g_clickedSerial;
}

void housesForgetWorld() {
    const unsigned int rev = g_view.revision + 1;
    g_view = HousesView();
    g_view.revision = rev;
    g_houseOf.clear();
    g_logged.clear();
    g_lastSelected = hand();
    g_clickedKey.clear();
    ++g_clickedSerial;
}

void housesFrame(GameWorld* world) {
    if (world == 0 || world->player == 0 || !g_view.known) {
        return;
    }
    const hand sel = world->player->selectedObject;
    if (!sel.isValid() || sel == g_lastSelected) {
        return;     // act only when the selection changes
    }
    g_lastSelected = sel;
    Building* b = sel.getBuilding();
    if (b == 0) {
        return;     // a character or an item
    }
    // Clicking a house selects its DOOR (seen in the game, 2026-07-28).
    Building* house = 0;
    if (isHouse(b)) {
        house = b;
    } else if (b->getBuildingClass() == BCTYPE_DOOR) {
        Building* p = b->doorParentBuilding();
        if (p != 0 && p != b && isHouse(p)) {
            house = p;
        }
    } else {
        int how = 0;
        Building* p = insideOf(b, how);
        if (p != 0 && isHouse(p)) {
            house = p;
        }
    }
    if (house == 0) {
        return;
    }
    const std::string key = adapters::buildingKey(house);
    for (size_t i = 0; i < g_view.houses.size(); ++i) {
        if (g_view.houses[i].key == key) {
            g_clickedKey = key;
            ++g_clickedSerial;
            return;
        }
    }
}

void housesTick(GameWorld* world) {
    if (world == 0) {
        return;
    }
    if (core::evaluateLifecycle(world, true) != core::MODE_OBSERVE_AND_ACT) {
        return;   // the last reading stays; nothing is read during a load
    }
    PlayerInterface* pl = world->player;
    if (pl == 0) {
        return;
    }
    const core::WriteFence fence = core::evaluateWriteFence(world);
    if (!fence.threadsClear) {
        return;
    }
    Character* anchor = 0;
    {
        lektor<Character*>& chars = pl->playerCharacters;
        uint32_t n = chars.size();
        if (n > HOUSES_MAX_CHARS) {
            n = HOUSES_MAX_CHARS;
        }
        for (uint32_t i = 0; i < n; ++i) {
            Character* c = chars[i];
            if (c != 0 && c->isAnimal() == 0 && !c->isDead()
                && !c->isUnconcious() && c->canTakePlayerOrdersAtThisTime()) {
                anchor = c;
                break;
            }
        }
    }
    if (anchor == 0) {
        return;
    }
    TownBase* town = anchor->getCurrentTownLocation();
    if (town == 0) {
        return;
    }
    const std::vector<core::HouseRecord> records = core::houseRecords();

    Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
    lektor<RootObject*> results;
    world->getObjectsWithinSphere(results, center, radius, BUILDING,
                                  LS_M0_MAX_RESULTS, 0);

    // ---- Pass 1: the houses. ----
    std::vector<HouseFound> houses;
    for (uint32_t i = 0; i < results.size() && houses.size() < HOUSES_MAX; ++i) {
        RootObject* o = results[i];
        if (o == 0) {
            continue;
        }
        Building* b = static_cast<Building*>(o);
        if (b->getTown() != town || !adapters::buildingComplete(b)
            || !isHouse(b)) {
            continue;
        }
        HouseFound h;
        h.b = b;
        h.pos = b->getPosition();
        h.line.key = adapters::buildingKey(b);
        h.line.name = b->getName();
        h.line.x = h.pos.x;
        h.line.y = h.pos.y;
        h.line.z = h.pos.z;
        h.line.found = true;
        for (size_t r = 0; r < records.size(); ++r) {
            if (records[r].key == h.line.key) {
                h.line.fn = records[r].fn;
                break;
            }
        }
        houses.push_back(h);
    }

    // ---- Pass 2: what is inside each house, and the outdoor stations. ----
    std::map<std::string, std::string> houseOf;
    int stations = 0, stationsWithHouse = 0;
    int byIndoors = 0, byParent = 0, insideUnknown = 0;
    size_t parts = 0;
    if (g_firstInsideRead && results.size() > 0) {
        g_firstInsideRead = false;
        diag::milestone("CASAS: primeira leitura do interior das casas "
                        "(Building::isIndoors / furnitureParentBuilding)...");
        diag::flush();
    }
    for (uint32_t i = 0; i < results.size() && parts < HOUSES_MAX_PARTS; ++i) {
        RootObject* o = results[i];
        if (o == 0) {
            continue;
        }
        Building* b = static_cast<Building*>(o);
        if (b->getTown() != town || !adapters::buildingComplete(b)
            || isHouse(b)) {
            continue;
        }
        const BuildingFunction f = b->getSpecialFunction();
        const bool station = isStation(b);
        const bool storage = !station
            && (f == BF_RESOURCE_STORAGE || f == BF_GENERAL_STORAGE);
        const bool bed = (f == BF_BED || f == BF_SKELETON_BED);
        if (!station && !storage && !bed) {
            continue;
        }
        ++parts;
        int how = 0;
        Building* parent = insideOf(b, how);
        int inside = -1;
        if (parent != 0) {
            for (size_t h = 0; h < houses.size(); ++h) {
                if (houses[h].b == parent) {
                    inside = static_cast<int>(h);
                    break;
                }
            }
            if (inside < 0) {
                ++insideUnknown;
            } else if (how == 1) {
                ++byIndoors;
            } else {
                ++byParent;
            }
        }
        const std::string key = adapters::buildingKey(b);
        if (bed) {
            if (inside >= 0) {
                ++houses[inside].line.beds;
            }
            continue;
        }
        if (storage) {
            if (inside >= 0) {
                ++houses[inside].line.storages;
                houseOf[key] = houses[inside].line.key;
            }
            continue;
        }
        // A work station.
        ++stations;
        if (inside >= 0) {
            ++houses[inside].line.stationsInside;
            addStationName(houses[inside], b->getName());
            if (domain::isWorkHouse(houses[inside].line.fn)) {
                houseOf[key] = houses[inside].line.key;
                ++stationsWithHouse;
                continue;
            }
            // Inside a house that is not a work house: treated like an
            // outdoor station below.
        }
        const int kind = stationKind(b);
        const Ogre::Vector3 p = b->getPosition();
        int best = -1;
        double bestD2 = 0.0;
        for (size_t h = 0; h < houses.size(); ++h) {
            if (!domain::houseTakesOutdoorStation(houses[h].line.fn, kind)) {
                continue;
            }
            const double dx = p.x - houses[h].pos.x;
            const double dy = p.y - houses[h].pos.y;
            const double dz = p.z - houses[h].pos.z;
            const double d2 = dx * dx + dy * dy + dz * dz;
            if (best < 0 || d2 < bestD2) {
                best = static_cast<int>(h);
                bestD2 = d2;
            }
        }
        if (best >= 0) {
            houseOf[key] = houses[best].line.key;
            ++stationsWithHouse;
            if (best != inside) {
                ++houses[best].line.stationsOutside;
                addStationName(houses[best], b->getName());
            }
        }
    }
    if (results.stuff != 0) {
        free(results.stuff);
        results.stuff = 0;
        results.count = 0;
        results.maxSize = 0;
    }

    // ---- Publish: with a function first, in the order of the save. ----
    HousesView v;
    v.known = true;
    v.revision = g_view.revision + 1;
    v.stations = stations;
    v.stationsWithHouse = stationsWithHouse;
    for (size_t r = 0; r < records.size(); ++r) {
        bool seen = false;
        for (size_t h = 0; h < houses.size() && !seen; ++h) {
            if (houses[h].line.key == records[r].key) {
                v.houses.push_back(houses[h].line);
                seen = true;
            }
        }
        if (!seen) {
            HouseLine line;         // in the save, not in the base now
            line.key = records[r].key;
            line.name = records[r].name;
            line.fn = records[r].fn;
            line.x = records[r].x;
            line.y = records[r].y;
            line.z = records[r].z;
            v.houses.push_back(line);
        }
    }
    std::vector<HouseLine> plain;
    for (size_t h = 0; h < houses.size(); ++h) {
        if (houses[h].line.fn == domain::HOUSE_NONE) {
            plain.push_back(houses[h].line);
        }
    }
    std::sort(plain.begin(), plain.end(), LineByName());
    v.houses.insert(v.houses.end(), plain.begin(), plain.end());

    logReading(v, byIndoors, byParent, insideUnknown);
    g_houseOf.swap(houseOf);
    g_view = v;
}

} // namespace features
} // namespace ls
