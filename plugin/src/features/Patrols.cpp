// Living Settlements -- features/Patrols.cpp
// PATRULHA: see Patrols.h. ASCII only. Symbols used, all checked in
// KenshiLib/Include/kenshi:
//   Character::getCurrentTownLocation()           Character.h:357
//   Character::isInCombatMode(bool, bool) const   Character.h:533
//   Character::isUnconcious() const               Character.h:465
//   Character::inSomething (IN_NOTHING)           Character.h:590, :124
//   Character::canTakePlayerOrdersAtThisTime()    Character.h:649
//   Character::getBody()                          Character.h:525
//   CharBody::isIdle(), getCurrentAction()        CharBody.h:67
//   Character::getPermajobCount/getPermajobData   (as features/Garrison.cpp)
//   TP_OBEDIENCE                                  Enums.h:1225
//   PlayerInterface::isObjectSelected(RootObject*) PlayerInterface.h:151
// The only write is adapters::emitPreposition (Character::setDestination),
// plus core::takeBackJob for the turret jobs of the mod.
#include "features/Patrols.h"
#include "core/RunSwitches.h"
#include "core/Diagnostics.h"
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
static const int      PAT_MAX_ORDERS     = 8;   // move orders per round
static const int      PAT_MAX_TAKE_BACK  = 4;   // turret jobs given back per round

// What the mod remembers of one guard on a round. Not saved: after a load
// the guard starts the round again from the place its turn gives.
struct GuardState {
    std::string        target;
    bool               hasGoal;
    bool               alarm;        // the goal is a person in trouble
    domain::RoutePoint place;        // the place being watched
    domain::RoutePoint stand;        // where the guard stands for it
    int                visit;        // visits made: picks the side to stand at
    int                dwell;        // rounds already spent watching the place
    unsigned long      orderedRound; // round of the last order for this goal
    unsigned long      seenRound;
    GuardState() : hasGoal(false), alarm(false), visit(0), dwell(0),
                   orderedRound(0), seenRound(0) {}
};

struct Guard {
    Character*  c;
    std::string key;
    std::string target;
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
    int         guards;
    int         members;
    std::vector<domain::RoutePoint> places;
    std::vector<domain::RoutePoint> alarms;
    Group() : profession(0), guards(0), members(0) {}
};

unsigned long g_round = 0;
std::map<std::string, GuardState> g_guards;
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
    if (g.profession != domain::PROF_NONE) {
        return core::professionOfHand(h) == g.profession;
    }
    return !g.houseKey.empty() && core::homeOfHand(h) == g.houseKey;
}

std::string groupName(const Group& g) {
    if (g.profession == domain::PROF_MINER) {
        return "Mineradores";
    }
    if (g.profession == domain::PROF_REFINER) {
        return "Refinadores";
    }
    return g.name.empty() ? std::string("casa") : g.name;
}

void setGoal(GuardState& st, const domain::RoutePoint& place,
             const domain::RoutePoint& stand, bool alarm) {
    st.hasGoal = true;
    st.alarm = alarm;
    st.place = place;
    st.stand = stand;
    st.dwell = 0;
    st.orderedRound = 0;
}

} // namespace

void patrolsForgetWorld() {
    g_round = 0;
    g_guards.clear();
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
        const std::string target = core::patrolOfHand(h);
        if (target.empty()) {
            continue;
        }
        Guard g;
        g.c = c;
        g.key = h.toString();
        g.target = target;
        guards.push_back(g);
    }
    PatrolsView view;
    view.known = true;
    view.observing = adapters::isObserving();
    view.guards = static_cast<int>(guards.size());
    if (guards.empty()) {
        g_guards.clear();
        g_groupLogged.clear();
        g_view = view;
        return;
    }
    std::sort(guards.begin(), guards.end(), GuardOrder());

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
    TownBase* town = anchor->getCurrentTownLocation();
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
    const double radius2 = static_cast<double>(radius) * radius;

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
                onRound = guards[g].key == rec.worker;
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

    // ---- 4) The groups and the places of each round ----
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
            if (core::patrolTargetIsProfession(gr.target, prof)) {
                gr.profession = prof;
            } else if (core::patrolTargetIsHouse(gr.target, houseKey)) {
                gr.houseKey = houseKey;
                for (size_t k = 0; k < houses.size(); ++k) {
                    if (houses[k].key == houseKey) {
                        gr.name = houses[k].name;
                        // The house itself is a place of its round.
                        domain::addPlace(gr.places, domain::RoutePoint(
                            houses[k].x, houses[k].y, houses[k].z));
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
            const Ogre::Vector3 cp = c->getPosition();
            const domain::RoutePoint here = pointOf(cp);
            const double fromCentre2 = domain::groundDist2(here, centre);
            if (!domain::withinMinerReach(fromCentre2, radius)) {
                continue;   // far away (taken on a trip): not this round's
            }
            // In trouble: down in the open (not in a bed nor in a cage:
            // Character::inSomething, Character.h:590), or fighting.
            if ((c->isUnconcious() && c->inSomething == IN_NOTHING)
                || c->isInCombatMode(true, true)) {
                gr.alarms.push_back(here);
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
                if (domain::withinMinerReach(
                        domain::groundDist2(at, centre), radius)) {
                    domain::addPlace(gr.places, at);
                }
            }
            // Outside the base somewhere else (on the way, hauling): a
            // place too, while the person is there.
            if (fromCentre2 > radius2) {
                domain::addPlace(gr.places, here);
            }
        }
    }
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        Group& gr = groups[gi];
        domain::orderAsLoop(gr.places, centre.x, centre.z);
        PatrolLine line;
        line.target = gr.target;
        line.name = gr.name;
        line.guards = gr.guards;
        line.members = gr.members;
        line.places = static_cast<int>(gr.places.size());
        line.alarms = static_cast<int>(gr.alarms.size());
        view.lines.push_back(line);
        std::ostringstream s;
        s << "PATRULHA '" << gr.name << "': " << gr.guards << " guarda(s), "
          << gr.members << " pessoa(s) no grupo, " << gr.places.size()
          << " lugar(es) na ronda";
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

    // ---- 5) Each guard: watch, or walk to the next place ----
    hand sel = pl->selectedCharacter;
    Character* selected = sel.isValid() ? sel.getCharacter() : 0;
    int orders = 0;
    // The turn of each guard inside its round (the list is in the order
    // of the rounds).
    std::vector<int> ordinals(guards.size(), 0);
    for (size_t g = 1; g < guards.size(); ++g) {
        ordinals[g] = guards[g].target == guards[g - 1].target
                          ? ordinals[g - 1] + 1 : 0;
    }
    // A different guard goes first each round, so the cap of orders per
    // round never leaves the same ones waiting.
    const size_t first = static_cast<size_t>(g_round % guards.size());
    for (size_t step = 0; step < guards.size(); ++step) {
        const size_t g = (first + step) % guards.size();
        const Guard& gd = guards[g];
        const int ordinal = ordinals[g];
        GuardState& st = g_guards[gd.key];
        st.seenRound = g_round;
        if (st.target != gd.target) {
            st = GuardState();
            st.target = gd.target;
            st.seenRound = g_round;
        }
        Group* gr = groupOf(groups, gd.target);
        if (gr == 0 || view.observing || orders >= PAT_MAX_ORDERS) {
            continue;
        }
        Character* c = gd.c;
        // The player's authority, a fight, or anything the guard is busy
        // with, comes first: only an idle guard is sent anywhere.
        if (!ableNow(c) || c == selected || pl->isObjectSelected(c)
            || c->isInCombatMode(true, true)) {
            continue;
        }
        CharBody* body = c->getBody();
        if (body == 0 || !body->isIdle()) {
            continue;
        }
        Tasker* action = body->getCurrentAction();
        if (action != 0 && static_cast<int>(action->priority)
                               >= static_cast<int>(TP_OBEDIENCE)) {
            continue;
        }
        const domain::RoutePoint here = pointOf(c->getPosition());
        const double arrive2 =
            domain::PATROL_ARRIVE_M * domain::PATROL_ARRIVE_M;
        const double merge2 = domain::PATROL_MERGE_M * domain::PATROL_MERGE_M;
        const int nplaces = static_cast<int>(gr->places.size());
        bool order = false;
        const char* what = "";

        if (!gr->alarms.empty()) {
            // Somebody of the group is in trouble: go there, right to it.
            const int a = domain::nearestPlace(gr->alarms, here);
            const domain::RoutePoint spot = gr->alarms[a];
            if (domain::groundDist2(here, spot) <= arrive2) {
                continue;   // already there: stays
            }
            setGoal(st, spot, spot, true);
            order = true;
            what = "alguem do grupo em apuros";
        } else if (nplaces == 0) {
            // Nobody of the group is working anywhere: back to the base.
            if (domain::groundDist2(here, centre) <= radius2) {
                st.hasGoal = false;
                continue;
            }
            setGoal(st, centre, centre, false);
            order = true;
            what = "ninguem do grupo trabalhando: de volta a base";
        } else {
            int idx = -1;
            if (st.hasGoal && !st.alarm) {
                const int at = domain::nearestPlace(gr->places, st.place);
                if (at >= 0 && domain::groundDist2(gr->places[at], st.place)
                                   <= merge2) {
                    if (domain::groundDist2(here, st.stand) <= arrive2) {
                        // Watching this place.
                        // The round the guard is first seen there does not
                        // count: two whole rounds watching.
                        if (++st.dwell <= domain::PATROL_DWELL_ROUNDS) {
                            continue;
                        }
                        idx = domain::nextPlace(gr->places, centre.x,
                                                centre.z, st.place);
                        ++st.visit;
                        what = "proximo lugar da ronda";
                    } else if (st.orderedRound != 0
                               && g_round - st.orderedRound
                                      >= static_cast<unsigned long>(
                                             domain::PATROL_REORDER_ROUNDS)) {
                        // Idle, and did not get there in all this time: the
                        // place may be out of reach. On to the next one.
                        idx = domain::nextPlace(gr->places, centre.x,
                                                centre.z, st.place);
                        ++st.visit;
                        what = "nao chegou ao lugar: segue para o proximo";
                    } else {
                        // Idle on the way (the order ended): same goal again.
                        const unsigned long was = st.orderedRound;
                        if (adapters::emitPreposition(mode, fence, c,
                                                      vectorOf(st.stand))
                                == adapters::EMIT_OK) {
                            ++orders;
                            st.orderedRound = was != 0 ? was : g_round;
                        }
                        continue;
                    }
                } else {
                    // The place left the round (nobody works there now).
                    idx = domain::nextPlace(gr->places, centre.x, centre.z,
                                            here);
                    what = "o lugar saiu da ronda: segue para o proximo";
                }
            } else if (st.hasGoal) {
                // The trouble is over: back to the round, from here.
                idx = domain::nextPlace(gr->places, centre.x, centre.z,
                                        here);
                what = "volta a ronda";
            } else {
                // First place: the guards of one round start spread over it.
                idx = domain::startPlace(ordinal, gr->guards, nplaces);
                what = "comeca a ronda";
            }
            if (idx < 0 || idx >= nplaces) {
                continue;
            }
            const domain::RoutePoint place = gr->places[idx];
            const int visit = st.visit;
            setGoal(st, place, domain::standPoint(place, centre.x, centre.z,
                                                  visit),
                    false);
            order = true;
        }
        if (!order) {
            continue;
        }
        const adapters::EmitResult r =
            adapters::emitPreposition(mode, fence, c, vectorOf(st.stand));
        if (r == adapters::EMIT_OK) {
            ++orders;
            st.orderedRound = g_round;
            std::ostringstream s;
            s << "PATRULHA '" << gr->name << "': \"" << c->getName()
              << "\" -> (" << static_cast<int>(st.stand.x) << ", "
              << static_cast<int>(st.stand.z) << ") -- " << what;
            diag::log(s.str());
        } else {
            st.hasGoal = false;   // not sent: decided again next round
        }
    }

    // Guards that left the rounds (role changed, died, gone): forgotten.
    for (std::map<std::string, GuardState>::iterator it = g_guards.begin();
         it != g_guards.end();) {
        if (it->second.seenRound != g_round) {
            g_guards.erase(it++);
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
