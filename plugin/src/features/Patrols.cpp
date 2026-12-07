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
// The only write is adapters::emitPreposition (Character::setDestination),
// plus core::takeBackJob for the turret jobs of the mod.
//
// 0.7.1: the guards of one patrol move TOGETHER (one goal for the group, a
// spot of a small formation for each guard), the places of the round are
// the ones where people of the group are working NOW, and the distances are
// in the real scale of the game (about 10 units to the metre). The rules
// are in domain/PatrolRoute (advanceSquad, standPoint).
#include "features/Patrols.h"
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
#include <kenshi/Tasker.h>
#include <kenshi/Town.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <ogre/OgreVector3.h>

#include <cstdint>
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
static const int      PAT_MAX_ORDERS     = 12;  // move orders per round
static const int      PAT_MAX_TAKE_BACK  = 4;   // turret jobs given back per round
static const int      PAT_MAX_SPOTS      = 64;  // job buildings of one group
// An idle guard who is not at the own spot is sent again only after this
// many rounds (the first order may still be starting; ~30 s).
static const unsigned long PAT_RESEND_ROUNDS = 3;
// Ronda da base (glossary): the group of the guards with no round and no
// turret. Not a target the player picks, so it is never stored.
static const char* const PAT_BASE_TARGET = "base";
static const size_t   PAT_MAX_DOWN       = 256; // people down remembered

// What the mod remembers of one guard on a round. Not saved.
struct GuardMemo {
    std::string   target;
    unsigned      serial;        // goal of the group the guard was sent for
    unsigned long orderedRound;  // round of the last order (0 = none)
    unsigned long seenRound;
    GuardMemo() : serial(0), orderedRound(0), seenRound(0) {}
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
    SquadMemo() : seenRound(0) {}
};

struct Guard {
    Character*         c;
    std::string        key;
    std::string        target;
    int                ordinal;     // place in the formation of its patrol
    bool               present;     // can be moved now or soon
    bool               idle;        // can be given a move order right now
    domain::RoutePoint here;
    Guard() : c(0), ordinal(0), present(false), idle(false) {}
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
    bool        base;           // Ronda da base: everybody who works
    bool        hasHouse;       // the house was found: it is a place
    domain::RoutePoint house;
    int         guards;
    int         members;
    std::vector<domain::RoutePoint> spots;      // job buildings of the group
    std::vector<domain::RoutePoint> memberAt;   // where its people are now
    std::vector<domain::RoutePoint> places;     // the round, this round
    std::vector<domain::RoutePoint> alarms;
    Group() : profession(0), base(false), hasHouse(false), guards(0),
              members(0) {}
};

unsigned long g_round = 0;
std::map<std::string, GuardMemo> g_guards;
std::map<std::string, SquadMemo> g_squads;          // by target
std::map<std::string, std::string> g_groupLogged;   // target -> last summary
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
    if (g.base) {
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
        return "Base";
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
            // No round chosen. A guard with a job (a turret of the
            // garrison, or one the player gave) is busy; one with none
            // walks the round of the base instead of standing around.
            if (c->getPermajobCount() != 0) {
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
        g.present = ableNow(c) && c != selected && !pl->isObjectSelected(c)
            && !c->isInCombatMode(true, true);
        if (g.present) {
            // Only an idle guard is given a move order.
            CharBody* body = c->getBody();
            if (body != 0 && body->isIdle()) {
                Tasker* action = body->getCurrentAction();
                g.idle = action == 0
                    || static_cast<int>(action->priority)
                           < static_cast<int>(TP_OBEDIENCE);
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
            if (gr.target == PAT_BASE_TARGET) {
                gr.base = true;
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
            if (gr.base ? fromCentre2 > baseR2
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
                    && (gr.base ? at2 <= baseR2
                                : domain::withinMinerReach(at2, radius))) {
                    gr.spots.push_back(at);
                }
            }
        }
    }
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
        if (!view.observing && present > 0) {
            const domain::RoutePoint squadAt(sx / present, sy / present,
                                             sz / present);
            change = domain::advanceSquad(memo.st, gr.places, gr.alarms,
                                          centre, squadAt, present, arrived);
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
        if (view.observing || memo.st.goal == domain::GOAL_NONE) {
            line.state = PATROL_WAITING;
        } else if (present == 0) {
            line.state = PATROL_NO_FREE_GUARD;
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
        s << "PATRULHA '" << gr.name << "': " << gr.guards << " guarda(s), "
          << gr.members << " pessoa(s) no grupo, " << gr.places.size()
          << " lugar(es) com gente trabalhando";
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
        if (view.observing || orders >= PAT_MAX_ORDERS || !gd.present
            || !gd.idle) {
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
        if (st.goal == domain::GOAL_NONE
            || atSpot(gd, st, centre, gr.guards, homeReach)) {
            continue;
        }
        // Sent already for this goal: again only after a while (or at once
        // for somebody in trouble, whose place moves).
        if (gm.serial == st.serial && gm.orderedRound != 0
            && st.goal != domain::GOAL_ALARM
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
