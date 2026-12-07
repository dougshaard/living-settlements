// Living Settlements -- features/BaseSurvey.cpp
// Read-only survey of the base for the menu. ASCII only.
//
// Uses only reads the other features already do in the game:
//   GameWorld::getObjectsWithinSphere (Staffing, Garrison, Logistics)
//   Building::getTown / getName / getSpecialFunction / getBuildingClass /
//     getUseableStuff / getProductionBuilding         Building.h
//   UseableStuff::numOperatorsMax :116, currentOperators :169, isBroken :87
//   ProductionBuilding::productionState :134, getProductionItemData
//   Character::getPermajobCount :419 / getPermajob :417  Character.h
//   Inventory::hasItemFunction(ITEM_FIRSTAID)          (Medics)
//   MedicalSystem::needsFirstAidScoreTotal_fleshy/_robot (Medics)
//   CharStats::getStat(STAT_MEDIC)                     (Medics)
// currentOperators, inventories and the first aid scores are touched by
// worker threads: the round only runs with the thread queues clear.
#include "features/BaseSurvey.h"
#include "core/Diagnostics.h"
#include "core/Territory.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "adapters/BuildingKey.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/CharStats.h>
#include <kenshi/MedicalSystem.h>
#include <kenshi/Town.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Building/UseableStuff.h>
#include <kenshi/Building/ProductionBuilding.h>
#include <kenshi/Inventory.h>
#include <kenshi/GameData.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <ogre/OgreVector3.h>

#include <cstdint>
#include <cstdlib>   // free()
#include <sstream>
#include <string>
#include <vector>

namespace ls {
namespace features {

BaseSurveyView::BaseSurveyView()
    : known(false), buildings(0), unfinished(0), stationSlots(0),
      stationSlotsFilled(0),
      turretsManned(0), medicsOnDuty(0), medicsWithKit(0), wounded(0),
      people(0), revision(0) {
    for (int i = 0; i < ST_COUNT; ++i) {
        typeCount[i] = 0;
    }
}

namespace {

static const uint32_t SURVEY_MAX_CHARS = 512;
static const int SURVEY_MAX_SLOTS = 64;      // job slots read per person
static const size_t SURVEY_MAX_LINES = 64;   // lines kept per list

BaseSurveyView g_view;

int typeOf(Building* b) {
    if (b->getBuildingClass() == BCTYPE_TURRET) {
        return ST_TURRET;
    }
    switch (b->getSpecialFunction()) {
        case BF_MINE:
        case BF_MINE_NATURAL:
        case BF_REFINERY:
        case BF_CRAFTING:
        case BF_ITEM_FURNACE:
        case BF_RESEARCH:
            return ST_PRODUCTION;
        case BF_RESOURCE_STORAGE:
        case BF_GENERAL_STORAGE:
            return ST_STORAGE;
        case BF_GENERATOR:
        case BF_BATTERY:
            return ST_POWER;
        case BF_TURRET:
            return ST_TURRET;
        case BF_BED:
        case BF_SKELETON_BED:
            return ST_BED;
        case BF_TRAINING:
            return ST_TRAINING;
        case BF_SHELL_WITH_INTERIOR:
            return ST_HOUSE;
        case BF_WALL:
        case BF_GATE:
        case BF_DOOR:
            return ST_WALL;
        default:
            return ST_OTHER;
    }
}

int stateOf(ProductionBuilding::ProductionState s) {
    switch (s) {
        case ProductionBuilding::PRODUCTION_NORMAL:     return STATION_NORMAL;
        case ProductionBuilding::PRODUCTION_STARVED:    return STATION_STARVED;
        case ProductionBuilding::PRODUCTION_FULL:       return STATION_FULL;
        case ProductionBuilding::PRODUCTION_IMPOSSIBLE: return STATION_IMPOSSIBLE;
        default:                                        return STATION_UNKNOWN;
    }
}

template <class SetT>
int operatorNames(const SetT& ops, std::string& names) {
    int n = 0;
    for (typename SetT::const_iterator it = ops.begin(); it != ops.end(); ++it) {
        hand h = *it;
        if (!h.isValid()) {
            continue;
        }
        Character* oc = h.getCharacter();
        if (oc == 0) {
            continue;
        }
        if (n > 0) {
            names += ", ";
        }
        names += oc->getName();
        ++n;
        if (n >= 8) {
            break;
        }
    }
    return n;
}

bool usable(Character* c) {
    return c != 0 && c->isAnimal() == 0 && !c->isDead();
}

static const size_t   SURVEY_MAX_SITES = 8;
static const uint32_t SURVEY_MAX_MATS = 16;

// What a construction site still needs. Read only.
//   Building::getBuildState()                  Building.h:124
//   ConstructionState::mats                    Building.h:116
//   ConstructionState::constructionProgress    Building.h:96
//   ConstructionState::buildersThisFrame       Building.h:118
//   BuildMaterial::mat / getNumRemaining()     Building.h:101 / :105
SiteLine readSite(Building* b) {
    SiteLine line;
    line.name = b->getName();
    Building::ConstructionState* cs = b->getBuildState();
    if (cs == 0) {
        return line;
    }
    line.progress = cs->constructionProgress;
    line.builders = cs->buildersThisFrame;
    uint32_t n = cs->mats.size();
    if (n > SURVEY_MAX_MATS) {
        n = SURVEY_MAX_MATS;
    }
    std::ostringstream s;
    for (uint32_t i = 0; i < n; ++i) {
        Building::ConstructionState::BuildMaterial* m = cs->mats[i];
        if (m == 0 || m->mat == 0) {
            continue;
        }
        const float left = m->getNumRemaining();
        if (left < 0.01f) {
            continue;
        }
        int units = static_cast<int>(left);
        if (static_cast<float>(units) < left) {
            ++units;                    // a fraction still asks for one more
        }
        if (line.missingUnits > 0) {
            s << ", ";
        }
        s << units << "x " << m->mat->name;
        line.missingUnits += units;
    }
    line.missing = s.str();
    return line;
}

// The log says what each site needs and which jobs the squad has, once per
// change: enough to answer "why is nobody building" from the next session.
std::string g_sitesLogged;

void logSites(const BaseSurveyView& v, const std::string& jobs) {
    std::ostringstream key;
    for (size_t i = 0; i < v.sites.size(); ++i) {
        key << v.sites[i].name << "|" << v.sites[i].missing << "|"
            << (v.sites[i].builders > 0 ? 1 : 0) << ";";
    }
    key << v.unfinished << "#" << jobs;
    if (key.str() == g_sitesLogged) {
        return;
    }
    g_sitesLogged = key.str();
    if (v.unfinished == 0) {
        diag::log("OBRA: nenhuma obra na base agora");
        return;
    }
    for (size_t i = 0; i < v.sites.size(); ++i) {
        const SiteLine& l = v.sites[i];
        std::ostringstream s;
        s << "OBRA: \"" << l.name << "\" progresso=" << l.progress
          << " construtores(ultimo quadro)=" << l.builders << " -- "
          << (l.missing.empty() ? std::string("nenhum material faltando")
                                : "faltam " + l.missing);
        diag::log(s.str());
    }
    if (static_cast<size_t>(v.unfinished) > v.sites.size()) {
        std::ostringstream s;
        s << "OBRA: ... e mais " << (v.unfinished - v.sites.size())
          << " obra(s) nao listada(s)";
        diag::log(s.str());
    }
    diag::log("OBRA: cargos do esquadrao (nome do cargo no jogo e numero do "
              "tipo): " + (jobs.empty() ? std::string("nenhum") : jobs));
}

} // namespace

const BaseSurveyView& baseSurvey() {
    return g_view;
}

void baseSurveyForgetWorld() {
    g_sitesLogged.clear();
    const unsigned int rev = g_view.revision + 1;
    g_view = BaseSurveyView();
    g_view.revision = rev;
}

void baseSurveyTick(GameWorld* world) {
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
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > SURVEY_MAX_CHARS) {
        n = SURVEY_MAX_CHARS;
    }
    Character* anchor = 0;
    for (uint32_t i = 0; i < n; ++i) {
        Character* c = chars[i];
        if (usable(c) && !c->isUnconcious()
            && c->canTakePlayerOrdersAtThisTime()) {
            anchor = c;
            break;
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

    BaseSurveyView v;
    v.known = true;
    v.revision = g_view.revision + 1;
    std::string squadJobs;      // for the log of the construction sites

    // ---- Buildings of the base. ----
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
    for (uint32_t i = 0; i < results.size(); ++i) {
        RootObject* o = results[i];
        if (o == 0) {
            continue;
        }
        Building* b = static_cast<Building*>(o);
        if (b->getTown() != town) {
            continue;
        }
        const int type = typeOf(b);
        ++v.buildings;
        ++v.typeCount[type];
        if (!adapters::buildingComplete(b)) {
            ++v.unfinished;
            if (v.sites.size() < SURVEY_MAX_SITES) {
                v.sites.push_back(readSite(b));
            }
            continue;   // a construction site is counted, never staffed
        }
        UseableStuff* us = b->getUseableStuff();
        if (us == 0) {
            continue;
        }
        if (type == ST_TURRET) {
            TurretLine t;
            t.name = b->getName();
            t.broken = us->isBroken();
            if (operatorNames(us->currentOperators, t.gunner) > 0) {
                ++v.turretsManned;
            }
            if (v.turrets.size() < SURVEY_MAX_LINES) {
                v.turrets.push_back(t);
            }
            continue;
        }
        if (type != ST_PRODUCTION && type != ST_POWER) {
            continue;
        }
        if (us->numOperatorsMax <= 0) {
            continue;   // runs by itself: nobody to put there
        }
        StationLine s;
        s.name = b->getName();
        s.broken = us->isBroken();
        s.operatorsMax = us->numOperatorsMax;
        s.operators = operatorNames(us->currentOperators, s.operatorNames);
        ProductionBuilding* pb = b->getProductionBuilding();
        if (pb != 0) {
            s.state = stateOf(pb->productionState);
            GameData* prod = pb->getProductionItemData();
            if (prod != 0) {
                s.produces = prod->name;
            }
        }
        v.stationSlots += s.operatorsMax;
        v.stationSlotsFilled += s.operators < s.operatorsMax ? s.operators
                                                             : s.operatorsMax;
        if (v.stations.size() < SURVEY_MAX_LINES) {
            v.stations.push_back(s);
        }
    }
    if (results.stuff != 0) {
        free(results.stuff);
        results.stuff = 0;
        results.count = 0;
        results.maxSize = 0;
    }

    // ---- People: guards, medics, wounded. ----
    for (uint32_t i = 0; i < n; ++i) {
        Character* c = chars[i];
        if (!usable(c)) {
            continue;
        }
        ++v.people;
        MedicalSystem* med = c->getMedical();
        if (med != 0 && (med->needsFirstAidScoreTotal_fleshy > 0.0f
                         || med->needsFirstAidScoreTotal_robot > 0.0f)) {
            ++v.wounded;
        }
        int turretJobs = 0;
        bool medicJob = false;
        int slots = c->getPermajobCount();
        if (slots > SURVEY_MAX_SLOTS) {
            slots = SURVEY_MAX_SLOTS;
        }
        if (v.unfinished > 0 && slots > 0 && squadJobs.size() < 1500) {
            // Character::getPermajobName :416 / getPermajob :417
            std::ostringstream js;
            js << (squadJobs.empty() ? "" : "; ") << c->getName() << ": ";
            for (int s = 0; s < slots; ++s) {
                js << (s > 0 ? ", " : "") << "'" << c->getPermajobName(s)
                   << "'(" << static_cast<int>(c->getPermajob(s)) << ")";
            }
            squadJobs += js.str();
        }
        for (int s = 0; s < slots; ++s) {
            const TaskType k = c->getPermajob(s);
            if (k == MAN_A_TURRET_PLAYER_JOB) {
                ++turretJobs;
            } else if (k == JOB_MEDIC) {
                medicJob = true;
            }
        }
        const core::Role role = core::roleOfHand(c->getHandle());
        const bool resident = core::isResident(c);
        if (turretJobs > 0 || (resident && role == core::ROLE_GUARD)) {
            GuardLine g;
            g.name = c->getName();
            g.turretJobs = turretJobs;
            g.byRole = resident && role == core::ROLE_GUARD;
            g.guardClass = g.byRole
                ? core::guardClassOfHand(c->getHandle()) : 0;
            if (v.guards.size() < SURVEY_MAX_LINES) {
                v.guards.push_back(g);
            }
        }
        if (medicJob || (resident && role == core::ROLE_MEDIC)) {
            MedicLine m;
            m.name = c->getName();
            m.hasJob = medicJob;
            m.byRole = resident && role == core::ROLE_MEDIC;
            Inventory* inv = c->getInventory();
            m.kit = inv != 0 && inv->hasItemFunction(ITEM_FIRSTAID);
            CharStats* st = c->getStats();
            m.skill = st != 0 ? static_cast<int>(st->getStat(STAT_MEDIC, false))
                              : -1;
            if (medicJob) {
                ++v.medicsOnDuty;
                if (m.kit) {
                    ++v.medicsWithKit;
                }
            }
            if (v.medics.size() < SURVEY_MAX_LINES) {
                v.medics.push_back(m);
            }
        }
    }
    logSites(v, squadJobs);
    g_view = v;
}

} // namespace features
} // namespace ls
