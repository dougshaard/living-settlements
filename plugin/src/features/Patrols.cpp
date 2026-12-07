// Living Settlements -- features/Patrols.cpp
// PATRULHA: see Patrols.h. ASCII only. Symbols used, all checked in
// KenshiLib/Include/kenshi:
//   Character::getCurrentTownLocation()           Character.h:357
//   Character::isInCombatMode(bool, bool) const   Character.h:533
//   Character::isUnconcious() const               Character.h:465
//   Character::inSomething (IN_NOTHING)           Character.h:590, :126
//   Character::canTakePlayerOrdersAtThisTime()    Character.h:649
//   Character::getBody()                          Character.h:525
//   CharBody::isIdle(), getCurrentAction()        CharBody.h:67
//   Character::getPermajobCount/getPermajobData   (as features/Garrison.cpp)
//   TP_OBEDIENCE                                  Enums.h:1225
//   PlayerInterface::isObjectSelected(RootObject*) PlayerInterface.h:151
//   GameWorld::getObjectsWithinSphere (BUILDING)  GameWorld.h:119
//   GameWorld::getCharactersWithinSphere          GameWorld.h:120
//   Character::isEnemy(Character*, bool)          Character.h:624
//   Building::getTown()                           (as features/Garrison.cpp)
// The writes are adapters::emitPreposition (Character::setDestination)
// and, since 0.8.0, adapters::emitAttack (Character::attackTarget,
// Character.h:496), plus core::takeBackJob for the turret jobs of the mod.
//
// 0.8.0 (owner, 2026-12-07): a patrol is a group of guards the player
// makes ("group:N"). It walks the whole base without standing and
// attacks an enemy inside the base.
//
// 1.1.0 (owner, 2026-12-07, decision 3 of the Quartel proposal): the Ronda
// da base is gone. The guards with no patrol and no turret are the RESERVA:
// in peace this module sends them nowhere (features/Barracks has them
// training or resting); with an enemy inside the base or a resident in
// trouble they go out as one group, as the Ronda da base did.
//
// 0.7.1: the guards of one patrol move TOGETHER (one goal for the group, a
// spot of a small formation for each guard), the places of the round are
// the ones where people of the group are working NOW, and the distances are
// in the real scale of the game (about 10 units to the metre). The rules
// are in domain/PatrolRoute (advanceSquad, standPoint).
#include "features/Patrols.h"
#include "features/Barracks.h"
#include "features/Garrison.h"
#include "features/Armory.h"
#include "core/RunSwitches.h"
#include "core/Diagnostics.h"
#include "core/Territory.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "core/JobLedger.h"
#include "adapters/OrderEmitter.h"
#include "domain/HousePolicy.h"
#include "domain/PatrolRoute.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/CharBody.h>
#include <kenshi/Faction.h>
#include <kenshi/Tasker.h>
#include <kenshi/Town.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <ogre/OgreVector3.h>

#include <cstdint>
#include <cstdlib>   // free()
#include <algorithm>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace ls {
namespace features {

namespace {

// Hard caps.
static const uint32_t PAT_MAX_CHARS      = 512;
static const int      PAT_MAX_SLOTS      = 64;
static const int      PAT_MAX_GUARDS     = 64;
static const int      PAT_MAX_ORDERS     = 24;  // move orders per round
static const int      PAT_MAX_TAKE_BACK  = 8;   // turret jobs given back per round
static const int      PAT_MAX_SPOTS      = 64;  // job buildings of one group
// An idle guard who is not at the own spot is sent again only after this
// many rounds (the first order may still be starting; ~30 s).
static const unsigned long PAT_RESEND_ROUNDS = 3;
// Reserva (glossary): the group of the guards with no round and no turret.
static const char* const PAT_BASE_TARGET = PATROL_RESERVE_TARGET;
static const size_t   PAT_MAX_DOWN       = 256; // people down remembered
static const int      PAT_MAX_BUILDINGS  = 512; // buildings of the base read
static const int      PAT_MAX_NEAR       = 256; // characters read in the base
static const int      PAT_MAX_FOES       = 32;
// A guard this near to the enemy of the group is told to attack it
// (60 m); farther away he walks towards it with the group.
static const double   PAT_ATTACK_RANGE   = 600.0;
// The order to attack is not proven in the game: given at most this
// many times for one enemy, one every PAT_ATTACK_EVERY rounds; a guard
// it does not put in a fight walks up to the enemy instead.
static const int      PAT_ATTACK_TRIES   = 3;
static const unsigned long PAT_ATTACK_EVERY = 2;
// An enemy the group stood beside this long with no fight (~90 s) is
// left alone for this long (~5 min).
static const int      PAT_FOE_GIVE_UP    = 9;
static const unsigned long PAT_FOE_IGNORE = 30;

// What the mod remembers of one guard on a round. Not saved.
struct GuardMemo {
    std::string   target;
    unsigned      serial;        // goal of the group the guard was sent for
    unsigned long orderedRound;  // round of the last order (0 = none)
    unsigned long seenRound;
    std::string   foe;           // enemy the guard was told to attack
    int           attackTries;   // orders to attack given for that enemy
    unsigned long attackRound;   // round of the last one (0 = none)
    unsigned long selectedRound; // last round the player had him selected
    GuardMemo() : serial(0), orderedRound(0), seenRound(0), attackTries(0),
                  attackRound(0), selectedRound(0) {}
};

// A place of a round, and the last round somebody of the group was there.
struct KnownPlace {
    domain::RoutePoint p;
    unsigned long      seen;
};

// What the mod remembers of one patrol (the group of guards of one target).
// Not saved: after a load the group starts at the place nearest to it.
struct SquadMemo {
    domain::SquadState      st;
    std::vector<KnownPlace> known;
    // Person of the group -> round first seen down in the open.
    std::map<std::string, unsigned long> downSince;
    unsigned long           seenRound;
    std::string             foeKey;     // enemy the group is going for
    int                     foeRounds;  // rounds on it with nobody fighting
    SquadMemo() : seenRound(0), foeRounds(0) {}
};

struct Guard {
    Character*         c;
    std::string        key;
    std::string        target;
    int                ordinal;     // place in the formation of its patrol
    bool               present;     // can be moved now or soon
    bool               idle;        // can be given a move order right now
    bool               fighting;    // in combat mode
    bool               selected;    // the player has him selected
    domain::RoutePoint here;
    Guard() : c(0), ordinal(0), present(false), idle(false),
              fighting(false), selected(false) {}
};

struct GuardOrder {
    bool operator()(const Guard& a, const Guard& b) const {
        if (a.target != b.target) {
            return a.target < b.target;
        }
        return a.key < b.key;
    }
};

struct Group {
    std::string target;
    std::string name;
    int         profession;     // domain::Profession, or 0 for a house
    std::string houseKey;       // "" for a profession
    bool        base;           // Reserva: everybody who works
    int         number;         // Patrulha N the player made; 0 = not one
    bool        walksBase;      // base or Patrulha N: the round is the
                                // whole base
    bool        hasHouse;       // the house was found: it is a place
    domain::RoutePoint house;
    int         guards;
    int         members;
    std::vector<domain::RoutePoint> spots;      // job buildings of the group
    std::vector<domain::RoutePoint> memberAt;   // where its people are now
    std::vector<domain::RoutePoint> places;     // the round, this round
    std::vector<domain::RoutePoint> alarms;
    Group() : profession(0), base(false), number(0), walksBase(false),
              hasHouse(false), guards(0), members(0) {}
};

unsigned long g_round = 0;
std::map<std::string, GuardMemo> g_guards;
std::map<std::string, SquadMemo> g_squads;          // by target
std::map<std::string, std::string> g_groupLogged;   // target -> last summary
bool g_foesInBase = false;                          // enemies seen last round
std::map<std::string, unsigned long> g_foeIgnoreUntil;  // enemy -> round
PatrolsView g_view;

domain::RoutePoint pointOf(const Ogre::Vector3& v) {
    return domain::RoutePoint(v.x, v.y, v.z);
}

Ogre::Vector3 vectorOf(const domain::RoutePoint& p) {
    return Ogre::Vector3(static_cast<float>(p.x), static_cast<float>(p.y),
                         static_cast<float>(p.z));
}

bool alive(Character* c) {
    return c != 0 && c->isAnimal() == 0 && !c->isDead();
}

// The same test the garrison uses for "may be given something now".
bool ableNow(Character* c) {
    return alive(c) && !c->isUnconcious()
        && c->canTakePlayerOrdersAtThisTime();
}

Group* groupOf(std::vector<Group>& groups, const std::string& target) {
    for (size_t i = 0; i < groups.size(); ++i) {
        if (groups[i].target == target) {
            return &groups[i];
        }
    }
    return 0;
}

// Is this person one of the group?
bool memberOf(const Group& g, const hand& h) {
    if (!core::isResidentHand(h)) {
        return false;
    }
    if (g.walksBase) {
        // Everybody the base has at work: not the guards themselves, and
        // not the people the mod never touches.
        const int role = core::roleOfHand(h);
        return role != core::ROLE_GUARD && role != core::ROLE_OUTSIDE;
    }
    if (g.profession != domain::PROF_NONE) {
        return core::professionOfHand(h) == g.profession;
    }
    return !g.houseKey.empty() && core::homeOfHand(h) == g.houseKey;
}

std::string groupName(const Group& g) {
    if (g.base) {
        return "Reserva";
    }
    if (g.number > 0) {
        std::ostringstream s;
        s << "Patrulha " << g.number;
        return s.str();
    }
    if (g.profession == domain::PROF_MINER) {
        return "Mineradores";
    }
    if (g.profession == domain::PROF_REFINER) {
        return "Refinadores";
    }
    return g.name.empty() ? std::string("casa") : g.name;
}

const char* changeText(int change) {
    switch (change) {
        case domain::SQUAD_START:         return "comeca a ronda";
        case domain::SQUAD_NEXT_PLACE:    return "proximo lugar da ronda";
        case domain::SQUAD_OTHER_SIDE:    return "mesmo lugar, outro lado";
        case domain::SQUAD_NOT_ARRIVED:
            return "o grupo nao chegou ao lugar: segue para o proximo";
        case domain::SQUAD_PLACE_GONE:
            return "ninguem mais trabalha naquele lugar: segue para o mais "
                   "proximo";
        case domain::SQUAD_BACK_TO_ROUND: return "volta a ronda";
        case domain::SQUAD_ALARM:         return "alguem do grupo em apuros";
        case domain::SQUAD_ENEMY:
            return "inimigo dentro da base: o grupo vai ate ele e ataca";
        case domain::SQUAD_HOME:
            return "ninguem do grupo trabalhando: de volta ao centro da base";
        default:                          return "";
    }
}

// The spot of one guard for the goal of its group.
domain::RoutePoint spotOf(const domain::SquadState& st,
                          const domain::RoutePoint& centre, int ordinal,
                          int guards) {
    return domain::standPoint(st.place, centre.x, centre.z, st.visit, ordinal,
                              guards, domain::standoffOf(st.goal));
}

// Is the guard where the goal of its group wants it? At the centre of the
// base any spot well inside the base will do.
bool atSpot(const Guard& gd, const domain::SquadState& st,
            const domain::RoutePoint& centre, int guards, double homeReach) {
    if (st.goal == domain::GOAL_NONE) {
        return false;
    }
    if (st.goal == domain::GOAL_HOME) {
        return domain::groundDist2(gd.here, centre) <= homeReach * homeReach;
    }
    const domain::RoutePoint spot = spotOf(st, centre, gd.ordinal, guards);
    return domain::groundDist2(gd.here, spot)
        <= domain::PATROL_ARRIVE * domain::PATROL_ARRIVE;
}

} // namespace

void patrolsForgetWorld() {
    g_round = 0;
    g_guards.clear();
    g_squads.clear();
    g_groupLogged.clear();
    g_foesInBase = false;
    g_foeIgnoreUntil.clear();
    g_view = PatrolsView();
}

const PatrolsView& patrolsView() {
    return g_view;
}

void patrolsTick(GameWorld* world) {
    if (!core::runSwitches().garrison || world == 0) {
        return;
    }
    core::CoordMode mode = core::evaluateLifecycle(world, true);
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return;
    }
    PlayerInterface* pl = world->player;
    if (pl == 0) {
        return;
    }
    core::WriteFence fence = core::evaluateWriteFence(world);
    if (!core::writeGateOpen(mode, fence) || !fence.threadsClear) {
        return;   // the next round tries again; nothing is lost
    }
    ++g_round;

    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > PAT_MAX_CHARS) {
        n = PAT_MAX_CHARS;
    }

    // ---- 1) The guards the player put on a round ----
    hand sel = pl->selectedCharacter;
    Character* selected = sel.isValid() ? sel.getCharacter() : 0;
    std::vector<Guard> guards;
    for (uint32_t i = 0; i < n
                      && static_cast<int>(guards.size()) < PAT_MAX_GUARDS; ++i) {
        Character* c = chars[i];
        if (!alive(c)) {
            continue;
        }
        hand h(c);
        if (core::roleOfHand(h) != core::ROLE_GUARD) {
            continue;
        }
        std::string target = core::patrolOfHand(h);
        if (target.empty()) {
            // No round chosen. A guard with a job (one the player gave)
            // or with a turret of the garrison (held by the mod's order
            // since 1.2.0) is busy; one with neither is of the Reserva.
            if (c->getPermajobCount() != 0
                || garrisonHolds(h.toString())) {
                continue;
            }
            target = PAT_BASE_TARGET;
        }
        Guard g;
        g.c = c;
        g.key = h.toString();
        g.target = target;
        g.here = pointOf(c->getPosition());
        // The player's authority and a fight come first: such a guard is
        // not of the group for now, and joins it again afterwards.
        g.selected = c == selected || pl->isObjectSelected(c);
        g.fighting = c->isInCombatMode(true, true);
        // (And a guard on his way to a container by the Arsenal's order
        // is left to finish: that only happens in peace.)
        g.present = ableNow(c) && !g.selected && !g.fighting
            && !armoryBusy(g.key);
        if (g.present) {
            // Only an idle guard is given a move order.
            CharBody* body = c->getBody();
            if (body != 0 && body->isIdle()) {
                Tasker* action = body->getCurrentAction();
                g.idle = action == 0
                    || static_cast<int>(action->priority)
                           < static_cast<int>(TP_OBEDIENCE);
            }
            // A guard of the Reserva on a training equipment (or on the
            // way to it) by the mod's own order is free to be called: the
            // training is the mod's, not the player's.
            if (!g.idle && target == PAT_BASE_TARGET
                && barracksTrainingByMod(g.key)) {
                g.idle = true;
            }
        }
        guards.push_back(g);
    }
    PatrolsView view;
    view.known = true;
    view.observing = adapters::isObserving();
    view.guards = static_cast<int>(guards.size());
    if (guards.empty()) {
        g_guards.clear();
        g_squads.clear();
        g_groupLogged.clear();
        g_view = view;
        return;
    }
    std::sort(guards.begin(), guards.end(), GuardOrder());
    for (size_t g = 1; g < guards.size(); ++g) {
        guards[g].ordinal = guards[g].target == guards[g - 1].target
                                ? guards[g - 1].ordinal + 1 : 0;
    }

    // ---- 2) The base: the centre the rounds go around ----
    // Same anchor as the garrison: the reference character is in the base
    // (the territory gate is open, or this would not be running).
    Character* anchor = 0;
    for (uint32_t i = 0; i < n && anchor == 0; ++i) {
        if (ableNow(chars[i])) {
            anchor = chars[i];
        }
    }
    if (anchor == 0) {
        g_view = view;
        return;
    }
    // The base the territory gate found this round (the reference
    // character's): the same one for every feature.
    TownBase* town = core::activeBase();
    if (town == 0) {
        g_view = view;
        return;
    }
    const Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        const float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
    const domain::RoutePoint centre = pointOf(center);
    // A guard far from the base (taken on a trip) is not of the group for
    // now: not counted, not called back across the map.
    for (size_t g = 0; g < guards.size(); ++g) {
        if (!domain::withinMinerReach(
                domain::groundDist2(guards[g].here, centre), radius)) {
            guards[g].present = false;
            guards[g].idle = false;
        }
    }
    // "Back at the base": well inside it.
    double homeReach = radius * 0.5;
    if (homeReach < domain::PATROL_MERGE) {
        homeReach = domain::PATROL_MERGE;
    }

    // ---- 3) A guard on a round gives back the turrets the mod gave ----
    // The owner dragged the guard to the round: that is the approval. Only
    // while the area acts: while it observes nobody is sent on a round, so
    // the guard keeps the turret.
    if (!view.observing) {
        const std::vector<core::JobRecord> records = core::jobRecords();
        int taken = 0;
        for (size_t r = 0; r < records.size() && taken < PAT_MAX_TAKE_BACK;
             ++r) {
            const core::JobRecord& rec = records[r];
            if (rec.area != core::AREA_DEFENSE) {
                continue;
            }
            bool onRound = false;
            for (size_t g = 0; g < guards.size() && !onRound; ++g) {
                onRound = guards[g].key == rec.worker
                    && guards[g].target != PAT_BASE_TARGET;
            }
            if (!onRound) {
                continue;
            }
            adapters::ApprovedWrite approved;
            if (core::takeBackJob(world, rec)) {
                ++taken;
                std::ostringstream s;
                s << "PATRULHA: \"" << rec.workerName << "\" saiu de \""
                  << rec.subjectName << "\" -- agora faz ronda";
                diag::milestone(s.str());
            }
        }
    }

    // ---- 4) The groups, and where their people are working now ----
    std::vector<Group> groups;
    {
        const std::vector<core::HouseRecord> houses = core::houseRecords();
        for (size_t g = 0; g < guards.size(); ++g) {
            Group* have = groupOf(groups, guards[g].target);
            if (have != 0) {
                ++have->guards;
                continue;
            }
            Group gr;
            gr.target = guards[g].target;
            gr.guards = 1;
            int prof = 0;
            std::string houseKey;
            int number = 0;
            if (gr.target == PAT_BASE_TARGET) {
                gr.base = true;
                gr.walksBase = true;
            } else if (core::patrolTargetIsGroup(gr.target, number)) {
                gr.number = number;
                gr.walksBase = true;
            } else if (core::patrolTargetIsProfession(gr.target, prof)) {
                gr.profession = prof;
            } else if (core::patrolTargetIsHouse(gr.target, houseKey)) {
                gr.houseKey = houseKey;
                for (size_t k = 0; k < houses.size(); ++k) {
                    if (houses[k].key == houseKey) {
                        gr.name = houses[k].name;
                        gr.hasHouse = true;
                        gr.house = domain::RoutePoint(
                            houses[k].x, houses[k].y, houses[k].z);
                        break;
                    }
                }
            }
            gr.name = groupName(gr);
            groups.push_back(gr);
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        Character* c = chars[i];
        if (!alive(c)) {
            continue;
        }
        hand h(c);
        for (size_t gi = 0; gi < groups.size(); ++gi) {
            Group& gr = groups[gi];
            if (!memberOf(gr, h)) {
                continue;
            }
            ++gr.members;
            const domain::RoutePoint here = pointOf(c->getPosition());
            const double fromCentre2 = domain::groundDist2(here, centre);
            // The round of the base stays inside the base; the others go
            // as far as the miners do.
            const double baseR2 = static_cast<double>(radius) * radius;
            if (gr.walksBase ? fromCentre2 > baseR2
                        : !domain::withinMinerReach(fromCentre2, radius)) {
                continue;   // far away (taken on a trip): not this round's
            }
            gr.memberAt.push_back(here);
            // In trouble: fighting; or down in the open (not in a bed nor
            // in a cage: Character::inSomething, Character.h:590) -- that
            // one only for a while (domain::downIsAlarm).
            {
                const bool fighting = c->isInCombatMode(true, true);
                const bool down = c->isUnconcious()
                    && c->inSomething == IN_NOTHING;
                SquadMemo& mm = g_squads[gr.target];
                const std::string who = h.toString();
                if (down) {
                    if (mm.downSince.size() > PAT_MAX_DOWN) {
                        mm.downSince.clear();
                    }
                    std::map<std::string, unsigned long>::iterator ds =
                        mm.downSince.find(who);
                    if (ds == mm.downSince.end()) {
                        mm.downSince[who] = g_round;
                        ds = mm.downSince.find(who);
                    }
                    if (fighting
                        || domain::downIsAlarm(g_round - ds->second)) {
                        gr.alarms.push_back(here);
                    }
                } else {
                    mm.downSince.erase(who);
                    if (fighting) {
                        gr.alarms.push_back(here);
                    }
                }
            }
            // The buildings the person has a job at.
            int slots = c->getPermajobCount();
            if (slots > PAT_MAX_SLOTS) {
                slots = PAT_MAX_SLOTS;
            }
            for (int s = 0; s < slots; ++s) {
                const Tasker* tk = c->getPermajobData(s);
                if (tk == 0) {
                    continue;
                }
                hand subj = tk->subject;
                if (!subj.isValid()) {
                    continue;
                }
                Building* b = subj.getBuilding();
                if (b == 0) {
                    continue;
                }
                const domain::RoutePoint at = pointOf(b->getPosition());
                const double at2 = domain::groundDist2(at, centre);
                if (static_cast<int>(gr.spots.size()) < PAT_MAX_SPOTS
                    && (gr.walksBase ? at2 <= baseR2
                                : domain::withinMinerReach(at2, radius))) {
                    gr.spots.push_back(at);
                }
            }
        }
    }
    // ---- 4b) The whole base, for the patrols that walk it ----
    // Every building of the base is a spot; the places of the round are
    // spread over them (domain::spreadPlaces).
    std::vector<domain::RoutePoint> basePlaces;
    {
        bool wanted = false;
        for (size_t gi = 0; gi < groups.size() && !wanted; ++gi) {
            wanted = groups[gi].walksBase && !groups[gi].base;
        }
        if (wanted) {
            std::vector<domain::RoutePoint> spots;
            lektor<RootObject*> results;
            world->getObjectsWithinSphere(results, center, radius, BUILDING,
                                          PAT_MAX_BUILDINGS, 0);
            for (uint32_t i = 0; i < results.size(); ++i) {
                RootObject* o = results[i];
                if (o == 0) {
                    continue;
                }
                Building* b = static_cast<Building*>(o);
                if (b->getTown() != town) {
                    continue;
                }
                spots.push_back(pointOf(b->getPosition()));
            }
            if (results.stuff != 0) {
                free(results.stuff);
                results.stuff = 0;
                results.count = 0;
                results.maxSize = 0;
            }
            basePlaces = domain::spreadPlaces(spots, domain::PATROL_MAX_PLACES);
            domain::orderAsLoop(basePlaces, centre.x, centre.z);
        }
    }

    // ---- 4c) Enemies on their feet inside the base ----
    //   GameWorld::getCharactersWithinSphere          GameWorld.h:120
    //   Character::isEnemy(Character*, bool)          Character.h:624
    // (both as probes/ThreatProbe.cpp reads them). Not the ones lying down
    // nor the ones in a cage or a bed.
    std::vector<Character*> foes;
    std::vector<domain::RoutePoint> foeAt;
    {
        lektor<RootObject*> nearby;
        world->getCharactersWithinSphere(nearby, center, radius, radius,
                                         radius, PAT_MAX_NEAR, PAT_MAX_NEAR,
                                         0);
        const double baseR2 = static_cast<double>(radius) * radius;
        for (uint32_t i = 0; i < nearby.size()
                          && static_cast<int>(foes.size()) < PAT_MAX_FOES;
             ++i) {
            RootObject* o = nearby[i];
            if (o == 0) {
                continue;
            }
            Character* c = static_cast<Character*>(o);
            if (c->isDead() || c->isUnconcious()
                || c->inSomething != IN_NOTHING) {
                continue;
            }
            // Not somebody being carried (to a cage, to a bed) nor in
            // chains:  Character::isBeingCarried()  Character.h:616,
            //          Character::isChained         Character.h:594
            if (c->isBeingCarried() || c->isChained) {
                continue;
            }
            Faction* f = c->getFaction();
            if (f == 0 || f->isThePlayer() || !anchor->isEnemy(c, false)) {
                continue;
            }
            const domain::RoutePoint at = pointOf(c->getPosition());
            if (domain::groundDist2(at, centre) > baseR2) {
                continue;
            }
            // One the patrols stood beside for a while with no fight is
            // left alone for some minutes (see step 5).
            {
                std::map<std::string, unsigned long>::iterator ig =
                    g_foeIgnoreUntil.find(hand(c).toString());
                if (ig != g_foeIgnoreUntil.end()) {
                    if (g_round < ig->second) {
                        continue;
                    }
                    g_foeIgnoreUntil.erase(ig);
                }
            }
            foes.push_back(c);
            foeAt.push_back(at);
        }
        if (nearby.stuff != 0) {
            free(nearby.stuff);
            nearby.stuff = 0;
            nearby.count = 0;
            nearby.maxSize = 0;
        }
    }
    view.enemies = static_cast<int>(foes.size());
    // One line when enemies appear and one when the last one is gone (not
    // one per round of a raid).
    if (!foes.empty() && !g_foesInBase) {
        Faction* f = foes[0]->getFaction();
        std::ostringstream s;
        s << "PATRULHA: " << foes.size() << " inimigo(s) de pe dentro da "
          << "base (ex.: \"" << foes[0]->getName() << "\""
          << (f != 0 ? std::string(" de \"") + f->getName() + "\""
                     : std::string()) << ")"
          << (view.observing ? " -- Defesa em Observando: ninguem e enviado"
                             : " -- as patrulhas vao atacar");
        diag::milestone(s.str());
    } else if (foes.empty() && g_foesInBase) {
        diag::milestone("PATRULHA: nenhum inimigo de pe dentro da base agora "
                        "-- as patrulhas voltam a ronda");
    }
    g_foesInBase = !foes.empty();

    const double present2 = domain::PATROL_PRESENT * domain::PATROL_PRESENT;
    const double merge2 = domain::PATROL_MERGE * domain::PATROL_MERGE;
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        Group& gr = groups[gi];
        SquadMemo& memo = g_squads[gr.target];
        memo.seenRound = g_round;
        // A job building is a place of the round while somebody of the
        // group is at it, and for a while after the last one left (people
        // come and go: the group does not chase them).
        for (size_t s = 0; s < gr.spots.size(); ++s) {
            bool someone = false;
            for (size_t m = 0; m < gr.memberAt.size() && !someone; ++m) {
                someone = domain::groundDist2(gr.spots[s], gr.memberAt[m])
                          <= present2;
            }
            if (!someone) {
                continue;
            }
            bool had = false;
            for (size_t k = 0; k < memo.known.size() && !had; ++k) {
                if (domain::groundDist2(memo.known[k].p, gr.spots[s])
                        <= merge2) {
                    memo.known[k].seen = g_round;
                    had = true;
                }
            }
            if (!had && static_cast<int>(memo.known.size())
                            < domain::PATROL_MAX_PLACES) {
                KnownPlace kp;
                kp.p = gr.spots[s];
                kp.seen = g_round;
                memo.known.push_back(kp);
            }
        }
        for (size_t k = 0; k < memo.known.size();) {
            if (g_round - memo.known[k].seen
                    > static_cast<unsigned long>(
                          domain::PATROL_PLACE_KEEP_ROUNDS)) {
                memo.known.erase(memo.known.begin() + k);
            } else {
                ++k;
            }
        }
        if (gr.base) {
            // Reserva: no round. It only goes to an enemy inside the base
            // or to a resident in trouble (step 5).
            continue;
        }
        if (gr.walksBase) {
            // Patrulha (0.8.0): the whole base, not only where people work
            // now, so the group keeps walking. Every other group goes
            // round the other way, so two groups do not walk one behind
            // the other.
            gr.places = basePlaces;
            if (gr.number % 2 == 0) {
                std::reverse(gr.places.begin(), gr.places.end());
            }
            continue;
        }
        // The house itself is always a place of its round.
        if (gr.hasHouse) {
            domain::addPlace(gr.places, gr.house);
        }
        for (size_t k = 0; k < memo.known.size(); ++k) {
            domain::addPlace(gr.places, memo.known[k].p);
        }
        domain::orderAsLoop(gr.places, centre.x, centre.z);
    }

    // ---- 5) Each group: one goal for all its guards ----
    std::vector<int> sentOf(groups.size(), 0);
    std::vector<int> changeOf(groups.size(), domain::SQUAD_KEEP);
    std::vector<int> attackOf(groups.size(), 0);
    std::vector<std::string> foeNameOf(groups.size());
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        Group& gr = groups[gi];
        SquadMemo& memo = g_squads[gr.target];
        int present = 0, arrived = 0;
        double sx = 0.0, sy = 0.0, sz = 0.0;
        for (size_t g = 0; g < guards.size(); ++g) {
            const Guard& gd = guards[g];
            if (gd.target != gr.target || !gd.present) {
                continue;
            }
            ++present;
            sx += gd.here.x;
            sy += gd.here.y;
            sz += gd.here.z;
            if (atSpot(gd, memo.st, centre, gr.guards, homeReach)) {
                ++arrived;
            }
        }
        int change = domain::SQUAD_KEEP;
        // The Reserva is called out by an enemy inside the base or by a
        // resident in trouble; in peace it has no goal and nobody is sent.
        const bool reservePeace = gr.base && foes.empty() && gr.alarms.empty();
        if (gr.base) {
            view.reserveCalled = !reservePeace;
            if (reservePeace && memo.st.goal != domain::GOAL_NONE) {
                memo.st = domain::SquadState();
                memo.foeKey.clear();
                memo.foeRounds = 0;
                if (!view.observing) {
                    diag::milestone("RESERVA: nada mais a acudir -- os "
                                    "guardas voltam ao Quartel (treino e "
                                    "descanso)");
                }
            }
        }
        if (!view.observing && present > 0 && !reservePeace) {
            const domain::RoutePoint squadAt(sx / present, sy / present,
                                             sz / present);
            // A patrol that watches a group of people (miners, a house)
            // goes to its own people in trouble before an enemy that is
            // only standing in the base.
            static const std::vector<domain::RoutePoint> noFoes;
            const std::vector<domain::RoutePoint>& seen =
                (gr.walksBase || gr.alarms.empty()) ? foeAt : noFoes;
            change = domain::advanceSquad(memo.st, gr.places, gr.alarms,
                                          seen, centre, squadAt, present,
                                          arrived);
            // The way out of an enemy that does not fight (the order to
            // attack is not proven, and the enemy may not answer): after
            // PAT_FOE_GIVE_UP rounds beside the same one with no guard of
            // the group fighting, it is left alone for PAT_FOE_IGNORE
            // rounds and the group goes back to its round.
            if (memo.st.goal == domain::GOAL_ENEMY) {
                const int k = domain::nearestPlace(foeAt, memo.st.place);
                const std::string foeKey =
                    k >= 0 ? hand(foes[static_cast<size_t>(k)]).toString()
                           : std::string();
                bool fighting = false;
                for (size_t g = 0; g < guards.size() && !fighting; ++g) {
                    fighting = guards[g].target == gr.target
                        && guards[g].fighting;
                }
                if (foeKey != memo.foeKey) {
                    memo.foeKey = foeKey;
                    memo.foeRounds = 0;
                } else if (fighting) {
                    memo.foeRounds = 0;
                } else if (++memo.foeRounds >= PAT_FOE_GIVE_UP
                           && !foeKey.empty()) {
                    if (g_foeIgnoreUntil.size() > 256) {
                        g_foeIgnoreUntil.clear();
                    }
                    g_foeIgnoreUntil[foeKey] = g_round + PAT_FOE_IGNORE;
                    std::ostringstream gs;
                    gs << "PATRULHA '" << gr.name << "': \""
                       << foes[static_cast<size_t>(k)]->getName()
                       << "\" esta na base ha " << memo.foeRounds
                       << " rodada(s) sem lutar com o grupo -- o grupo volta "
                       << "a ronda e nao vai atras dele por uns "
                       << (PAT_FOE_IGNORE / 6) << " min";
                    diag::milestone(gs.str());
                    memo.foeKey.clear();
                    memo.foeRounds = 0;
                }
            } else {
                memo.foeKey.clear();
                memo.foeRounds = 0;
            }
            if (change != domain::SQUAD_KEEP) {
                arrived = 0;
                for (size_t g = 0; g < guards.size(); ++g) {
                    if (guards[g].target == gr.target && guards[g].present
                        && atSpot(guards[g], memo.st, centre, gr.guards,
                                  homeReach)) {
                        ++arrived;
                    }
                }
            }
        }
        changeOf[gi] = change;

        PatrolLine line;
        line.target = gr.target;
        line.name = gr.name;
        line.guards = gr.guards;
        line.members = gr.members;
        line.places = static_cast<int>(gr.places.size());
        line.alarms = static_cast<int>(gr.alarms.size());
        line.present = present;
        line.arrived = arrived;
        if (reservePeace) {
            line.state = PATROL_RESERVE;
        } else if (view.observing || memo.st.goal == domain::GOAL_NONE) {
            line.state = PATROL_WAITING;
        } else if (present == 0) {
            line.state = PATROL_NO_FREE_GUARD;
        } else if (memo.st.goal == domain::GOAL_ENEMY) {
            line.state = PATROL_ATTACKING;
        } else if (memo.st.goal == domain::GOAL_ALARM) {
            line.state = PATROL_HELPING;
        } else if (memo.st.goal == domain::GOAL_HOME) {
            line.state = PATROL_AT_BASE;
        } else {
            line.state = domain::squadArrived(present, arrived)
                             ? PATROL_WATCHING : PATROL_WALKING;
        }
        view.lines.push_back(line);

        std::ostringstream s;
        if (gr.base) {
            s << "RESERVA: " << gr.guards << " guarda(s) sem patrulha e sem "
              << "torre"
              << (reservePeace ? " -- em paz: treino e descanso no Quartel"
                               : " -- CHAMADA: sai em grupo");
            if (!foes.empty()) {
                s << ", " << foes.size() << " inimigo(s) dentro da base";
            }
        } else {
            s << "PATRULHA '" << gr.name << "': " << gr.guards
              << " guarda(s), " << gr.members << " pessoa(s) no grupo, "
              << gr.places.size()
              << (gr.walksBase ? " lugar(es) na volta pela base"
                               : " lugar(es) com gente trabalhando");
        }
        if (!gr.alarms.empty()) {
            s << ", " << gr.alarms.size() << " pessoa(s) em apuros";
        }
        if (view.observing) {
            s << " (Defesa em Observando: ninguem e enviado)";
        }
        std::string& last = g_groupLogged[gr.target];
        if (last != s.str()) {
            last = s.str();
            diag::milestone(last);
        }
    }

    // ---- 6) The guards walk to their spots, the whole group at once ----
    // Only an idle guard is given a move order: a guard the player
    // selected, one fighting or one doing something else is left alone and
    // joins the group afterwards.
    int orders = 0;
    // A different guard goes first each round, so the cap of orders per
    // round never leaves the same ones waiting.
    const size_t first = static_cast<size_t>(g_round % guards.size());
    for (size_t step = 0; step < guards.size(); ++step) {
        const size_t g = (first + step) % guards.size();
        const Guard& gd = guards[g];
        GuardMemo& gm = g_guards[gd.key];
        gm.seenRound = g_round;
        if (gm.target != gd.target) {
            gm = GuardMemo();
            gm.target = gd.target;
            gm.seenRound = g_round;
        }
        if (gd.selected) {
            gm.selectedRound = g_round;
        }
        // Walking by the mod's own order: it was given not long ago and
        // after the last time the player had the guard selected.
        const bool ours = gm.orderedRound != 0
            && gm.selectedRound < gm.orderedRound
            && g_round - gm.orderedRound
                   <= static_cast<unsigned long>(domain::PATROL_WALK_ROUNDS);
        if (view.observing || orders >= PAT_MAX_ORDERS || !gd.present) {
            continue;
        }
        size_t gi = 0;
        while (gi < groups.size() && groups[gi].target != gd.target) {
            ++gi;
        }
        if (gi >= groups.size()) {
            continue;
        }
        const Group& gr = groups[gi];
        const domain::SquadState& st = g_squads[gr.target].st;
        if (st.goal == domain::GOAL_ENEMY) {
            // The enemy the group goes for: the one at its goal. A guard
            // near enough is told to attack (also one who is walking: the
            // order of the patrol comes before the walk the mod gave). A
            // guard already fighting is not `present` and is left alone.
            const int k = domain::nearestPlace(foeAt, st.place);
            // Not a guard doing something the player (or the game) told
            // him: only one who is idle or walking by the mod's own order.
            if (k >= 0 && (gd.idle || ours)
                && domain::groundDist2(gd.here, foeAt[k])
                       <= PAT_ATTACK_RANGE * PAT_ATTACK_RANGE) {
                Character* foe = foes[static_cast<size_t>(k)];
                const std::string foeKey = hand(foe).toString();
                if (gm.foe != foeKey) {
                    // Another enemy: the tries start again, the pause
                    // between two orders does not.
                    gm.foe = foeKey;
                    gm.attackTries = 0;
                }
                if (gm.attackTries < PAT_ATTACK_TRIES) {
                    if (gm.attackRound == 0
                        || g_round - gm.attackRound >= PAT_ATTACK_EVERY) {
                        if (adapters::emitAttack(mode, fence, gd.c, foe)
                                == adapters::EMIT_OK) {
                            ++orders;
                            ++attackOf[gi];
                            ++gm.attackTries;
                            gm.attackRound = g_round;
                            foeNameOf[gi] = foe->getName();
                        }
                    }
                    continue;   // the order is given: see if it took
                }
                // The order did not put the guard in a fight: he walks up
                // to the enemy like the rest of the group (below).
            }
        }
        if (!gd.idle && !(ours && st.goal == domain::GOAL_ENEMY)) {
            continue;
        }
        if (st.goal == domain::GOAL_NONE
            || atSpot(gd, st, centre, gr.guards, homeReach)) {
            continue;
        }
        // Sent already for this goal: again only after a while (or at once
        // for somebody in trouble or an enemy, whose place moves).
        if (gm.serial == st.serial && gm.orderedRound != 0
            && st.goal != domain::GOAL_ALARM
            && st.goal != domain::GOAL_ENEMY
            && g_round - gm.orderedRound < PAT_RESEND_ROUNDS) {
            continue;
        }
        const domain::RoutePoint spot =
            spotOf(st, centre, gd.ordinal, gr.guards);
        if (adapters::emitPreposition(mode, fence, gd.c, vectorOf(spot))
                == adapters::EMIT_OK) {
            ++orders;
            ++sentOf[gi];
            gm.serial = st.serial;
            gm.orderedRound = g_round;
        }
    }
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        if (attackOf[gi] > 0) {
            std::ostringstream a;
            a << "PATRULHA '" << groups[gi].name << "': " << attackOf[gi]
              << " guarda(s) mandado(s) atacar \"" << foeNameOf[gi]
              << "\"";
            diag::milestone(a.str());
        }
        if (changeOf[gi] == domain::SQUAD_KEEP && sentOf[gi] == 0) {
            continue;
        }
        const Group& gr = groups[gi];
        const domain::SquadState& st = g_squads[gr.target].st;
        std::ostringstream s;
        s << "PATRULHA '" << gr.name << "': o grupo (" << gr.guards
          << " guarda(s)) ";
        if (changeOf[gi] != domain::SQUAD_KEEP) {
            s << "vai para (" << static_cast<int>(st.place.x) << ", "
              << static_cast<int>(st.place.z) << ") -- "
              << changeText(changeOf[gi]);
        } else {
            s << "segue para (" << static_cast<int>(st.place.x) << ", "
              << static_cast<int>(st.place.z) << ")";
        }
        s << "; " << sentOf[gi] << " guarda(s) enviado(s) agora";
        diag::log(s.str());
    }

    // Guards and groups that left the rounds: forgotten.
    for (std::map<std::string, GuardMemo>::iterator it = g_guards.begin();
         it != g_guards.end();) {
        if (it->second.seenRound != g_round) {
            g_guards.erase(it++);
        } else {
            ++it;
        }
    }
    for (std::map<std::string, SquadMemo>::iterator it = g_squads.begin();
         it != g_squads.end();) {
        if (it->second.seenRound != g_round) {
            g_squads.erase(it++);
        } else {
            ++it;
        }
    }
    for (std::map<std::string, std::string>::iterator it =
             g_groupLogged.begin();
         it != g_groupLogged.end();) {
        if (groupOf(groups, it->first) == 0) {
            g_groupLogged.erase(it++);
        } else {
            ++it;
        }
    }
    g_view = view;
}

} // namespace features
} // namespace ls
