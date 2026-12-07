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
//   UseableStuff::numOperatorsMax :116, getStatUsed() :150   (Staffing)
//   CharStats::getStat(StatsEnumerated, bool)  CharStats.h:81 (Staffing)
//
// "Inside the house" is read from the game in two ways, in this order:
// isIndoors() of the piece of furniture, then furnitureParentBuilding().
// Which one answered is counted and logged: neither was seen running in the
// game before this step.
#include "features/Houses.h"
#include "core/Diagnostics.h"
#include "core/Territory.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "adapters/BuildingKey.h"
#include "adapters/MineKind.h"
#include "domain/HousePolicy.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/CharStats.h>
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
bool g_readThisRound = false;                   // housesTick read the base
bool g_cutLogged = false;                       // "reading cut" said once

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
    // A mine is a mine of ore (adapters/MineKind.h): the game gives the
    // Well the function of a mine too. The Well goes with the farms, which
    // are what its water is for.
    if (adapters::buildingMinesOre(b)) {
        return domain::STATION_KIND_MINE;
    }
    if (adapters::worldResourceOf(b) == domain::WORLD_RES_WATER) {
        return domain::STATION_KIND_FARM;
    }
    return domain::STATION_KIND_WORKSHOP;
}

struct HouseFound {
    Building*     b;
    HouseLine     line;
    Ogre::Vector3 pos;
    int           nameCount;
    int           biggest;          // slots of its biggest station
    std::map<int, int> statSlots;   // stat a station asks for -> slots
    HouseFound() : b(0), pos(0.0f, 0.0f, 0.0f), nameCount(0), biggest(0) {}
};

// A station that belongs to this house: its operator slots count for the
// Demanda de moradores of the house.
void addStationSlots(HouseFound& h, Building* b) {
    UseableStuff* us = b->getUseableStuff();
    if (us == 0) {
        return;
    }
    const int slots = us->numOperatorsMax;
    if (slots <= 0) {
        return;
    }
    h.line.slots += slots;
    if (slots > h.biggest) {
        h.biggest = slots;
    }
    h.statSlots[static_cast<int>(us->getStatUsed())] += slots;
}

bool canTakeOrders(Character* c) {
    return c != 0 && c->isAnimal() == 0 && !c->isDead() && !c->isUnconcious()
        && c->canTakePlayerOrdersAtThisTime();
}

// Skill of the person in a stat; -1 = unknown. Plain data of the character,
// safe to read at any time (the same reading Staffing does).
int skillIn(Character* c, int stat) {
    if (c == 0 || stat < 0) {
        return -1;
    }
    CharStats* st = c->getStats();
    if (st == 0) {
        return -1;
    }
    return static_cast<int>(
        st->getStat(static_cast<StatsEnumerated>(stat), false));
}

struct FreePerson {
    Character* c;
    int        skill;
};

struct BetterSkill {
    bool operator()(const FreePerson& a, const FreePerson& b) const {
        return a.skill > b.skill;
    }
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
            << h.training << "," << (h.found ? 1 : 0) << "," << core::houseResidentCount(h.key)
            << "," << h.slots << "," << h.needed << "," << h.workers;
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
            if (h.training > 0) {
                s << "; " << h.training << " equipamento(s) de treino";
            }
            if (!h.stationNames.empty()) {
                s << " (" << h.stationNames << ")";
            }
        }
        s << "; moradores da casa: " << core::houseResidentCount(h.key);
        if (h.slots > 0) {
            s << "; DEMANDA: " << h.slots << " vaga(s) de estacao pedem "
              << h.needed << " pessoa(s), " << h.workers
              << " morador(es) podem trabalhar, faltam " << h.missing << " ("
              << h.covered << " vaga(s) com gente de fora";
            if (h.missing > 0) {
                s << "; melhores Livres: "
                  << (h.candidates.empty() ? std::string("nenhum")
                                           : h.candidates);
            }
            s << ")";
        }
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

bool housesReadThisRound() {
    return g_readThisRound;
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
    g_readThisRound = false;
    g_cutLogged = false;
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
    g_readThisRound = false;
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
    // The base the territory gate found this round (the reference
    // character's): the same one for every feature.
    TownBase* town = core::activeBase();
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
    // A reading cut by a cap is not the whole base.
    bool incomplete = static_cast<int>(results.size()) >= LS_M0_MAX_RESULTS;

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
        // Equipamento de treino (glossary): BF_TRAINING, Enums.h:132.
        const bool training = !station && f == BF_TRAINING;
        if (!station && !storage && !bed && !training) {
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
        if (training) {
            // Inside a Quartel: of that one. Anywhere else (outdoors, or
            // inside another house): of the nearest Quartel, as an outdoor
            // station is of the nearest house of its kind.
            int of = (inside >= 0
                      && houses[inside].line.fn == domain::HOUSE_BARRACKS)
                         ? inside : -1;
            if (of < 0) {
                const Ogre::Vector3 p = b->getPosition();
                double bestD2 = 0.0;
                for (size_t h = 0; h < houses.size(); ++h) {
                    if (houses[h].line.fn != domain::HOUSE_BARRACKS) {
                        continue;
                    }
                    const double dx = p.x - houses[h].pos.x;
                    const double dy = p.y - houses[h].pos.y;
                    const double dz = p.z - houses[h].pos.z;
                    const double d2 = dx * dx + dy * dy + dz * dz;
                    if (of < 0 || d2 < bestD2) {
                        of = static_cast<int>(h);
                        bestD2 = d2;
                    }
                }
            }
            if (of >= 0) {
                ++houses[of].line.training;
                houseOf[key] = houses[of].line.key;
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
                addStationSlots(houses[inside], b);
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
            addStationSlots(houses[best], b);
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
    if (houses.size() >= HOUSES_MAX || parts >= HOUSES_MAX_PARTS) {
        incomplete = true;
    }
    if (incomplete && !g_cutLogged) {
        g_cutLogged = true;
        std::ostringstream s;
        s << "CASAS: a leitura da base foi CORTADA por um limite (predios lidos="
          << LS_M0_MAX_RESULTS << " no maximo, casas=" << houses.size()
          << " de " << HOUSES_MAX << ", pecas=" << parts << " de "
          << HOUSES_MAX_PARTS << ") -- enquanto for assim o Trabalho nao "
          << "devolve cargo por causa de casa";
        diag::milestone(s.str());
    }

    // ---- Pass 3: Demanda de moradores (glossary). What the stations of
    //      each work house ask for, against the residents who can work now;
    //      and, when people are missing, the best free ones to move in. ----
    {
        std::map<std::string, int> ableOf;      // house key -> residents
        std::vector<Character*> freePeople;     // residents of no work house
        lektor<Character*>& chars = pl->playerCharacters;
        uint32_t n = chars.size();
        if (n > HOUSES_MAX_CHARS) {
            n = HOUSES_MAX_CHARS;
        }
        for (uint32_t i = 0; i < n; ++i) {
            Character* c = chars[i];
            if (!canTakeOrders(c) || !core::mayWorkIn(c, core::AREA_WORK)) {
                continue;
            }
            const std::string home = core::homeOfHand(c->getHandle());
            const int homeFn = core::houseFunction(home);
            if (!home.empty() && domain::isWorkHouse(homeFn)) {
                ++ableOf[home];
            } else if (core::professionOfHand(c->getHandle())
                           == domain::PROF_NONE) {
                freePeople.push_back(c);    // a miner or a refiner is not
                                            // suggested for a house
            }
        }
        // Slots of each house held, by the ledger, by people who do not
        // live in it.
        std::map<std::string, int> coveredOf;
        {
            const std::vector<core::JobRecord> jobs = core::jobRecords();
            for (size_t j = 0; j < jobs.size(); ++j) {
                if (jobs[j].area != core::AREA_WORK || jobs[j].subject.empty()) {
                    continue;
                }
                hand sh;
                sh.fromString(jobs[j].subject);
                Building* sb = sh.getBuilding();
                if (sb == 0) {
                    continue;
                }
                std::map<std::string, std::string>::const_iterator it =
                    houseOf.find(adapters::buildingKey(sb));
                if (it == houseOf.end()) {
                    continue;
                }
                hand wh;
                wh.fromString(jobs[j].worker);
                if (core::homeOfHand(wh) != it->second) {
                    ++coveredOf[it->second];
                }
            }
        }
        for (size_t h = 0; h < houses.size(); ++h) {
            HouseFound& hf = houses[h];
            if (!domain::isWorkHouse(hf.line.fn) || hf.line.slots <= 0) {
                continue;
            }
            hf.line.needed = domain::peopleNeeded(hf.line.slots, hf.biggest);
            std::map<std::string, int>::const_iterator ab =
                ableOf.find(hf.line.key);
            hf.line.workers = ab != ableOf.end() ? ab->second : 0;
            hf.line.missing = domain::peopleMissing(hf.line.needed,
                                                    hf.line.workers);
            std::map<std::string, int>::const_iterator cv =
                coveredOf.find(hf.line.key);
            hf.line.covered = cv != coveredOf.end() ? cv->second : 0;
            if (hf.line.missing <= 0 || freePeople.empty()) {
                continue;
            }
            // The stat most of its slots ask for.
            int stat = -1, statWeight = 0;
            for (std::map<int, int>::const_iterator st = hf.statSlots.begin();
                 st != hf.statSlots.end(); ++st) {
                if (st->first >= 0 && st->second > statWeight) {
                    stat = st->first;
                    statWeight = st->second;
                }
            }
            std::vector<FreePerson> ranked;
            for (size_t f = 0; f < freePeople.size(); ++f) {
                FreePerson fp;
                fp.c = freePeople[f];
                fp.skill = skillIn(fp.c, stat);
                ranked.push_back(fp);
            }
            std::stable_sort(ranked.begin(), ranked.end(), BetterSkill());
            for (size_t f = 0; f < ranked.size() && f < 3; ++f) {
                std::ostringstream one;
                one << ranked[f].c->getName();
                if (ranked[f].skill >= 0) {
                    one << " (" << ranked[f].skill << ")";
                }
                if (!hf.line.candidates.empty()) {
                    hf.line.candidates += ", ";
                }
                hf.line.candidates += one.str();
            }
        }
    }

    // ---- Publish: with a function first, in the order of the save. ----
    HousesView v;
    v.known = true;
    v.incomplete = incomplete;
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
    g_readThisRound = true;
}

} // namespace features
} // namespace ls
