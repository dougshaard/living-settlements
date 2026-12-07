// Living Settlements -- features/Barracks.cpp
// QUARTEL: see Barracks.h. ASCII only. Symbols used, all checked in
// KenshiLib/Include/kenshi:
//   Building::getSpecialFunction() const          Building.h:204
//   BF_TRAINING                                   Enums.h:132
//   Building::getUseableStuff()                   Building.h:208
//   UseableStuff::getDefaultTask()                UseableStuff.h:95
//   UseableStuff::getOccupant() const             UseableStuff.h:111
//   UseableStuff::currentOperators                UseableStuff.h:169
//   UseableStuff::getStatUsed() const             UseableStuff.h:150
//   USE_TRAINING_DUMMY                            Enums.h:376
//   OPERATE_MACHINERY                             Enums.h:366
//   STAT_MELEE_ATTACK, STAT_TURRETS, STAT_ASSASSINATION  Enums.h (StatsEnumerated)
//   Character::getStats()                         Character.h:527
//   CharStats::getStat(StatsEnumerated, bool)     CharStats.h:81
//   CharBody::isIdle(), getCurrentAction()        CharBody.h:70, :67
//   Tasker::subject, Tasker::priority             Tasker.h:133, :131
//   GameWorld::getObjectsWithinSphere (BUILDING)  GameWorld.h:119
//   and the reads features/Patrols.cpp already does on a guard.
// The writes are adapters::emitUse (Character::addOrder, Character.h:422)
// and adapters::emitPreposition (Character::setDestination).
//
// currentOperators is touched by worker threads: the round only runs with
// the thread queues clear (as features/BaseSurvey).
#include "features/Barracks.h"
#include "features/Patrols.h"
#include "features/Garrison.h"
#include "features/Armory.h"
#include "features/Houses.h"
#include "core/RunSwitches.h"
#include "core/Diagnostics.h"
#include "core/Territory.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "adapters/OrderEmitter.h"
#include "adapters/BuildingKey.h"
#include "domain/HousePolicy.h"
#include "domain/PatrolRoute.h"
#include "domain/BarracksPolicy.h"
#include "domain/EquipPolicy.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/CharBody.h>
#include <kenshi/CharStats.h>
#include <kenshi/Tasker.h>
#include <kenshi/Town.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Building/UseableStuff.h>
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
static const uint32_t BAR_MAX_CHARS     = 512;
static const int      BAR_MAX_GUARDS    = 64;
static const int      BAR_MAX_EQUIP     = 64;
static const int      BAR_MAX_BUILDINGS = 512;
static const int      BAR_MAX_ORDERS    = 8;    // orders per round
static const size_t   BAR_MAX_BLOCKED   = 512;
// A guard this near to an equipment that is the subject of what he is doing
// counts as using it (4 m; the equipment's own use range is 1 to 3 m).
static const double   BAR_USE_NEAR      = 40.0;
// A guard called back to the Quartel is called again only after this many
// rounds (~30 s).
static const unsigned long BAR_RESEND_ROUNDS = 3;
// After the end of a turn the guard is told to walk away; this many rounds
// later the log says whether that took him off the equipment.
static const unsigned long BAR_LEAVE_CHECK = 3;

// How the game showed a guard on an equipment.
enum UseSign {
    SIGN_NONE = 0,
    SIGN_OCCUPANT = 1,   // UseableStuff::getOccupant
    SIGN_OPERATOR = 2,   // UseableStuff::currentOperators
    SIGN_ACTION = 3      // the guard's current action is on it, and he is at it
};

// What the mod remembers of one guard. Not saved: after a load every guard
// starts with no turn.
struct GuardMemo {
    domain::TrainSession s;
    std::string   equipKey;
    std::string   equipName;
    int           stat;          // StatsEnumerated of the turn
    int           way;           // way the order of the turn was given: 0..2
    int           sign;          // UseSign that showed him on the equipment
    unsigned long lastTrained;   // round the last turn ended (0 = never)
    unsigned long restRound;     // round of the last call back (0 = none)
    bool          leave;         // the turn is over: walk away from it
    unsigned long leaveRound;    // round he was told to (0 = none)
    bool          byMod;         // the mod sent him to the equipment and he
                                 // was not seen off it since
    unsigned long seenRound;
    GuardMemo() : stat(0), way(0), sign(SIGN_NONE), lastTrained(0),
                  restRound(0), leave(false), leaveRound(0), byMod(false),
                  seenRound(0) {}
};

struct Guard {
    Character*         c;
    std::string        key;
    std::string        name;
    int                quartel;   // index in the view's lines; -1 = none
    int                ordinal;   // among the Reserva of that Quartel
    bool               reserve;   // no patrol, no fixed job
    bool               present;   // can be ordered now
    bool               idle;      // doing nothing of his own
    bool               selected;
    bool               fighting;
    int                guardClass; // domain::GuardClass the owner gave
    domain::RoutePoint here;
    Guard() : c(0), quartel(-1), ordinal(0), reserve(false), present(false),
              idle(false), selected(false), fighting(false), guardClass(0) {}
};

struct Equip {
    Building*          b;
    UseableStuff*      us;
    std::string        key;
    std::string        name;
    int                quartel;
    int                stat;
    bool               busy;      // somebody is on it, or a turn holds it
    domain::RoutePoint at;
    Equip() : b(0), us(0), quartel(-1), stat(0), busy(false) {}
};

unsigned long g_round = 0;
std::map<std::string, GuardMemo> g_memo;
std::map<std::string, unsigned long> g_blocked;   // "guard|equip" -> until
std::map<std::string, std::string> g_logged;      // Quartel -> last summary
domain::OrderProof g_proof;
int  g_homelessLogged = -1;
bool g_calledLogged = false;
BarracksView g_view;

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

bool ableNow(Character* c) {
    return alive(c) && !c->isUnconcious()
        && c->canTakePlayerOrdersAtThisTime();
}

// What a guard may train: what he fights with, the turrets he mans and
// (owner, 2026-12-07, decision 6) assassination.
bool guardStat(int stat) {
    return stat == static_cast<int>(STAT_MELEE_ATTACK)
        || stat == static_cast<int>(STAT_TURRETS)
        || stat == static_cast<int>(STAT_ASSASSINATION);
}

const char* statText(int stat) {
    if (stat == static_cast<int>(STAT_MELEE_ATTACK)) {
        return "ataque corpo a corpo";
    }
    if (stat == static_cast<int>(STAT_TURRETS)) {
        return "torretas";
    }
    if (stat == static_cast<int>(STAT_ASSASSINATION)) {
        return "assassinato";
    }
    return "?";
}

// What an equipment trains, as domain/EquipPolicy names it.
int trainKindOf(int stat) {
    if (stat == static_cast<int>(STAT_TURRETS)) {
        return domain::TRAINS_TURRET;
    }
    if (stat == static_cast<int>(STAT_ASSASSINATION)) {
        return domain::TRAINS_ASSASSIN;
    }
    return domain::TRAINS_MELEE;
}

const char* signText(int sign) {
    switch (sign) {
        case SIGN_OCCUPANT: return "ocupante do equipamento";
        case SIGN_OPERATOR: return "operador do equipamento";
        case SIGN_ACTION:   return "a acao dele e no equipamento e ele esta "
                                   "junto dele";
        default:            return "nenhum";
    }
}

double skillOf(Character* c, int stat) {
    CharStats* st = c->getStats();
    return st != 0
        ? static_cast<double>(
              st->getStat(static_cast<StatsEnumerated>(stat), true))
        : 0.0;
}

template <typename SetT>
bool isOperator(const SetT& ops, Character* c) {
    int seen = 0;
    for (typename SetT::const_iterator it = ops.begin();
         it != ops.end() && seen < 8; ++it, ++seen) {
        hand h = *it;
        if (h.isValid() && h.getCharacter() == c) {
            return true;
        }
    }
    return false;
}

// Does the game show this guard on this equipment?
int useSign(Character* c, const Equip& e, const domain::RoutePoint& here) {
    {
        hand occ = e.us->getOccupant();
        if (occ.isValid() && occ.getCharacter() == c) {
            return SIGN_OCCUPANT;
        }
    }
    if (isOperator(e.us->currentOperators, c)) {
        return SIGN_OPERATOR;
    }
    CharBody* body = c->getBody();
    Tasker* action = body != 0 ? body->getCurrentAction() : 0;
    if (action != 0) {
        hand subj = action->subject;
        if (subj.isValid() && subj.getBuilding() == e.b
            && domain::groundDist2(here, e.at)
                   <= BAR_USE_NEAR * BAR_USE_NEAR) {
            return SIGN_ACTION;
        }
    }
    return SIGN_NONE;
}

// The three ways of giving the order "use this equipment" (not proven in
// the game): the task a click on the building gives, with the building as
// the subject too (0) or not (1); and the task of a work station (2).
TaskType taskOfWay(const Equip& e, int way, bool& asSubject) {
    TaskType own = e.us->getDefaultTask();
    if (own == NULL_TASK) {
        own = USE_TRAINING_DUMMY;
    }
    asSubject = way == 0;
    if (way < 2) {
        return own;
    }
    return own == OPERATE_MACHINERY ? USE_TRAINING_DUMMY : OPERATE_MACHINERY;
}

std::string pairKey(const std::string& guard, const std::string& equip) {
    return guard + "|" + equip;
}

void block(const std::string& guard, const std::string& equip) {
    if (g_blocked.size() > BAR_MAX_BLOCKED) {
        for (std::map<std::string, unsigned long>::iterator it =
                 g_blocked.begin();
             it != g_blocked.end();) {
            if (it->second <= g_round) {
                g_blocked.erase(it++);
            } else {
                ++it;
            }
        }
        if (g_blocked.size() > BAR_MAX_BLOCKED) {
            g_blocked.clear();
        }
    }
    g_blocked[pairKey(guard, equip)] =
        g_round + static_cast<unsigned long>(domain::TRAIN_BLOCK_ROUNDS);
}

bool blocked(const std::string& guard, const std::string& equip) {
    std::map<std::string, unsigned long>::const_iterator it =
        g_blocked.find(pairKey(guard, equip));
    return it != g_blocked.end() && g_round < it->second;
}

// The order did not put the guard on the equipment (or put him on it and
// taught nothing, with no proof yet that the order is the right one).
void orderFailed() {
    const int was = g_proof.variant;
    if (!domain::noteOrderResult(g_proof, false)) {
        return;
    }
    std::ostringstream s;
    if (g_proof.dead) {
        s << "TREINO: nenhum dos " << domain::TRAIN_ORDER_VARIANTS
          << " jeitos de dar a ordem colocou um guarda num equipamento de "
          << "treino -- o treino fica DESLIGADO neste mundo (os guardas da "
          << "Reserva so descansam no Quartel)";
        diag::error(s.str());
    } else {
        s << "TREINO: o jeito " << (was + 1) << " de dar a ordem falhou "
          << domain::TRAIN_VARIANT_FAILS << " vez(es) -- passo a tentar o "
          << "jeito " << (g_proof.variant + 1) << " de "
          << domain::TRAIN_ORDER_VARIANTS;
        diag::milestone(s.str());
    }
}

void orderWorked(int way, int sign) {
    const bool first = !g_proof.proven;
    domain::noteOrderResult(g_proof, true);
    if (first) {
        std::ostringstream s;
        s << "TREINO: PROVADO -- o jeito " << (way + 1) << " de dar a ordem "
          << "coloca o guarda no equipamento (sinal: " << signText(sign)
          << "). A partir de agora todos os equipamentos livres sao usados";
        diag::milestone(s.str());
    }
}

} // namespace

void barracksForgetWorld() {
    g_round = 0;
    g_memo.clear();
    g_blocked.clear();
    g_logged.clear();
    g_proof = domain::OrderProof();
    g_homelessLogged = -1;
    g_calledLogged = false;
    g_view = BarracksView();
}

const BarracksView& barracksView() {
    return g_view;
}

bool barracksTrainingByMod(const std::string& guardKey) {
    std::map<std::string, GuardMemo>::const_iterator it =
        g_memo.find(guardKey);
    return it != g_memo.end() && it->second.byMod;
}

void barracksTick(GameWorld* world) {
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
    const HousesView& hv = housesView();
    if (!hv.known) {
        return;   // the houses were not read yet
    }
    TownBase* town = core::activeBase();
    if (town == 0) {
        return;
    }
    ++g_round;

    BarracksView view;
    view.known = true;
    view.observing = adapters::isObserving();
    view.reserveCalled = patrolsView().reserveCalled;

    const Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        const float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
    const domain::RoutePoint centre = pointOf(center);

    // ---- 1) The Quarteis of the base ----
    std::vector<domain::RoutePoint> quartelAt;
    for (size_t i = 0; i < hv.houses.size(); ++i) {
        const HouseLine& h = hv.houses[i];
        if (h.fn != domain::HOUSE_BARRACKS || !h.found) {
            continue;
        }
        BarracksLine line;
        line.key = h.key;
        line.name = h.name;
        line.beds = h.beds;
        view.lines.push_back(line);
        quartelAt.push_back(domain::RoutePoint(h.x, h.y, h.z));
    }

    // ---- 2) The guards ----
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > BAR_MAX_CHARS) {
        n = BAR_MAX_CHARS;
    }
    hand sel = pl->selectedCharacter;
    Character* selected = sel.isValid() ? sel.getCharacter() : 0;
    std::vector<Guard> guards;
    for (uint32_t i = 0; i < n
                      && static_cast<int>(guards.size()) < BAR_MAX_GUARDS; ++i) {
        Character* c = chars[i];
        if (!alive(c)) {
            continue;
        }
        hand h(c);
        if (core::roleOfHand(h) != core::ROLE_GUARD) {
            continue;
        }
        Guard g;
        g.c = c;
        g.key = h.toString();
        g.name = c->getName();
        g.here = pointOf(c->getPosition());
        const std::string home = core::homeOfHand(h);
        for (size_t q = 0; q < view.lines.size(); ++q) {
            if (view.lines[q].key == home) {
                g.quartel = static_cast<int>(q);
                break;
            }
        }
        ++view.guards;
        if (g.quartel < 0) {
            ++view.homeless;
        } else {
            ++view.lines[static_cast<size_t>(g.quartel)].guards;
        }
        // The Reserva: as features/Patrols reads it (no round, no fixed
        // job, no turret held by the mod's order).
        g.reserve = core::patrolOfHand(h).empty()
            && c->getPermajobCount() == 0 && !garrisonHolds(g.key);
        g.guardClass = core::guardClassOfHand(h);
        g.selected = c == selected || pl->isObjectSelected(c);
        g.fighting = c->isInCombatMode(true, true);
        // (A guard on his way to a container by the Arsenal's order is
        // left to finish.)
        g.present = ableNow(c) && !g.selected && !g.fighting
            && !armoryBusy(g.key)
            && domain::withinMinerReach(domain::groundDist2(g.here, centre),
                                        radius);
        if (g.present) {
            CharBody* body = c->getBody();
            if (body != 0 && body->isIdle()) {
                Tasker* action = body->getCurrentAction();
                g.idle = action == 0
                    || static_cast<int>(action->priority)
                           < static_cast<int>(TP_OBEDIENCE);
            }
        }
        if (g.reserve && g.quartel >= 0) {
            g.ordinal = view.lines[static_cast<size_t>(g.quartel)].reserve++;
        }
        guards.push_back(g);
    }

    // ---- 3) The training equipment of each Quartel ----
    std::vector<Equip> equips;
    if (!view.lines.empty()) {
        lektor<RootObject*> results;
        world->getObjectsWithinSphere(results, center, radius, BUILDING,
                                      BAR_MAX_BUILDINGS, 0);
        for (uint32_t i = 0; i < results.size()
                          && static_cast<int>(equips.size()) < BAR_MAX_EQUIP;
             ++i) {
            RootObject* o = results[i];
            if (o == 0) {
                continue;
            }
            Building* b = static_cast<Building*>(o);
            if (b->getTown() != town || b->getSpecialFunction() != BF_TRAINING
                || !adapters::buildingComplete(b)) {
                continue;
            }
            UseableStuff* us = b->getUseableStuff();
            if (us == 0 || us->isBroken()) {
                continue;
            }
            Equip e;
            e.stat = static_cast<int>(us->getStatUsed());
            if (!guardStat(e.stat)) {
                continue;   // lockpicking, thievery: not for the guards
            }
            e.key = adapters::buildingKey(b);
            const std::string of = houseOfBuilding(e.key);
            for (size_t q = 0; q < view.lines.size(); ++q) {
                if (view.lines[q].key == of) {
                    e.quartel = static_cast<int>(q);
                    break;
                }
            }
            if (e.quartel < 0) {
                continue;
            }
            e.b = b;
            e.us = us;
            e.name = b->getName();
            e.at = pointOf(b->getPosition());
            {
                hand occ = us->getOccupant();
                e.busy = occ.isValid() || !us->currentOperators.empty();
            }
            ++view.lines[static_cast<size_t>(e.quartel)].equipment;
            equips.push_back(e);
        }
        if (results.stuff != 0) {
            free(results.stuff);
            results.stuff = 0;
            results.count = 0;
            results.maxSize = 0;
        }
    }

    // ---- 4) The turns in course ----
    const bool noTraining = view.observing || view.reserveCalled;
    int interrupted = 0;
    int active = 0;
    for (size_t gi = 0; gi < guards.size(); ++gi) {
        Guard& gd = guards[gi];
        GuardMemo& m = g_memo[gd.key];
        m.seenRound = g_round;
        if (m.s.phase == domain::TRAIN_IDLE) {
            // No turn, but the mod put him on an equipment: is he still on
            // it? While he is, the patrols may call him (it is the mod's
            // doing, not the player's). And: told to walk away from it, did
            // that take him off it? (Not proven in the game.)
            if (m.byMod || m.leaveRound != 0) {
                int still = SIGN_NONE;
                for (size_t ei = 0; ei < equips.size(); ++ei) {
                    if (equips[ei].key == m.equipKey) {
                        still = useSign(gd.c, equips[ei], gd.here);
                        break;
                    }
                }
                if (still == SIGN_NONE || gd.selected) {
                    m.byMod = false;
                    m.leaveRound = 0;
                } else if (m.leaveRound != 0
                           && g_round - m.leaveRound == BAR_LEAVE_CHECK) {
                    std::ostringstream s;
                    s << "TREINO: \"" << gd.name << "\" continua em \""
                      << m.equipName << "\" " << BAR_LEAVE_CHECK
                      << " rodadas depois da ordem de sair -- a ordem de "
                      << "andar NAO tira o guarda do equipamento";
                    diag::milestone(s.str());
                    m.leaveRound = 0;
                }
            }
            continue;
        }
        Equip* eq = 0;
        for (size_t ei = 0; ei < equips.size(); ++ei) {
            if (equips[ei].key == m.equipKey) {
                eq = &equips[ei];
                break;
            }
        }
        // The turn ends with no more ado when the guard is not of the
        // Reserva any more, the equipment is gone, he is in a fight, the
        // player has him selected (the player's authority comes first), or
        // the Reserva was called out (the patrols have him now), or the
        // Arsenal has him walking to a container (equipment comes first).
        if (eq == 0 || !gd.reserve || gd.quartel < 0 || gd.fighting
            || gd.selected || !ableNow(gd.c) || noTraining
            || armoryBusy(gd.key)) {
            if (noTraining) {
                ++interrupted;
            }
            m.s = domain::TrainSession();
            m.lastTrained = g_round;
            m.leave = false;
            if (gd.selected) {
                m.byMod = false;
            }
            continue;
        }
        const int sign = useSign(gd.c, *eq, gd.here);
        const double skill = skillOf(gd.c, m.stat);
        const double before = m.s.skillAtStart;
        const int ev = domain::stepSession(m.s, sign != SIGN_NONE, g_round,
                                           skill);
        if (ev == domain::TRAIN_EV_STARTED) {
            m.sign = sign;
            if (sign != SIGN_ACTION) {
                orderWorked(m.way, sign);
            }
            std::ostringstream s;
            s << "TREINO: \"" << gd.name << "\" comecou em \"" << eq->name
              << "\" (" << statText(m.stat) << " " << skill << "; ordem do "
              << "jeito " << (m.way + 1) << "; sinal: " << signText(sign)
              << ")";
            diag::milestone(s.str());
        } else if (ev == domain::TRAIN_EV_NEVER_STARTED) {
            std::ostringstream s;
            s << "TREINO: \"" << gd.name << "\" NAO chegou a usar \""
              << eq->name << "\" em " << domain::TRAIN_START_ROUNDS
              << " rodadas (ordem do jeito " << (m.way + 1) << ")";
            diag::milestone(s.str());
            if (g_proof.proven) {
                // The order is right: it is this guard and this equipment
                // (no way to it, say).
                block(gd.key, eq->key);
            } else {
                orderFailed();
            }
            m.lastTrained = g_round;
        } else if (ev == domain::TRAIN_EV_ENDED_GAIN) {
            orderWorked(m.way, m.sign);
            std::ostringstream s;
            s << "TREINO: \"" << gd.name << "\" terminou o turno em \""
              << eq->name << "\": " << statText(m.stat) << " " << before
              << " -> " << skill;
            m.lastTrained = g_round;
            // Nobody else waiting for this equipment: he stays on it for
            // another turn instead of walking away and coming back.
            bool waiting = false;
            for (size_t gj = 0; gj < guards.size() && !waiting; ++gj) {
                const Guard& other = guards[gj];
                waiting = gj != gi && other.reserve
                    && other.quartel == gd.quartel && other.present
                    && other.idle
                    && g_memo[other.key].s.phase == domain::TRAIN_IDLE
                    && !blocked(other.key, eq->key);
            }
            if (sign != SIGN_NONE && !waiting) {
                m.s.phase = domain::TRAIN_ON;
                m.s.since = g_round;
                m.s.skillAtStart = skill;
                m.s.off = 0;
                s << " -- ninguem esperando: segue no mesmo equipamento";
            } else {
                m.leave = true;
            }
            diag::milestone(s.str());
        } else if (ev == domain::TRAIN_EV_ENDED_NO_GAIN) {
            std::ostringstream s;
            s << "TREINO: \"" << gd.name << "\" nao aprendeu nada em \""
              << eq->name << "\" (" << statText(m.stat) << " " << skill
              << ") -- nao volta a esse equipamento por uns "
              << (domain::TRAIN_BLOCK_ROUNDS / 6) << " min";
            diag::milestone(s.str());
            block(gd.key, eq->key);
            if (!g_proof.proven && m.sign == SIGN_ACTION) {
                // Standing at it with nothing learned and no other sign of
                // use: the order may not be the one that trains.
                orderFailed();
            }
            m.lastTrained = g_round;
            m.leave = true;
        }
        if (m.s.phase != domain::TRAIN_IDLE) {
            eq->busy = true;
            ++active;
            ++view.lines[static_cast<size_t>(gd.quartel)].training;
        }
    }
    if (interrupted > 0 && !g_calledLogged) {
        std::ostringstream s;
        s << "TREINO: " << interrupted << " turno(s) interrompido(s) -- "
          << (view.reserveCalled ? "a Reserva foi chamada"
                                 : "Defesa em Observando");
        diag::milestone(s.str());
    }
    g_calledLogged = noTraining;

    // ---- 5) New turns: who waited longest, then who knows less ----
    int orders = 0;
    if (!noTraining && !g_proof.dead && !equips.empty()
        && (g_proof.proven || active == 0)) {
        std::vector<domain::TrainPair> pairs;
        for (size_t gi = 0; gi < guards.size(); ++gi) {
            const Guard& gd = guards[gi];
            if (!gd.reserve || gd.quartel < 0 || !gd.present || !gd.idle) {
                continue;
            }
            const GuardMemo& m = g_memo[gd.key];
            if (m.s.phase != domain::TRAIN_IDLE || m.leave) {
                continue;
            }
            // The class the owner gave says what he trains (glossary:
            // Classe de guarda): of the equipment free for him now, only
            // the kind his class wants most. A kind it has no use for is
            // never taken.
            int wanted = 0;
            for (size_t ei = 0; ei < equips.size(); ++ei) {
                const Equip& e = equips[ei];
                if (e.quartel != gd.quartel || e.busy
                    || blocked(gd.key, e.key)) {
                    continue;
                }
                const int pref = domain::trainPreference(gd.guardClass,
                                                         trainKindOf(e.stat));
                if (pref > wanted) {
                    wanted = pref;
                }
            }
            if (wanted == 0) {
                continue;
            }
            for (size_t ei = 0; ei < equips.size(); ++ei) {
                const Equip& e = equips[ei];
                if (e.quartel != gd.quartel || e.busy
                    || blocked(gd.key, e.key)
                    || domain::trainPreference(gd.guardClass,
                                               trainKindOf(e.stat))
                           != wanted) {
                    continue;
                }
                domain::TrainPair p;
                p.recruit = static_cast<int>(gi);
                p.equipment = static_cast<int>(ei);
                p.skill = skillOf(gd.c, e.stat);
                p.lastTrained = m.lastTrained;
                pairs.push_back(p);
            }
        }
        const std::vector<domain::TrainChoice> choices =
            domain::assignTraining(pairs);
        // Until one way of giving the order is proven, one guard at a time:
        // a wrong order costs one guard a minute and a half, not all.
        const size_t limit = g_proof.proven ? choices.size()
                                            : (choices.empty() ? 0 : 1);
        for (size_t k = 0; k < limit && orders < BAR_MAX_ORDERS; ++k) {
            Guard& gd = guards[static_cast<size_t>(choices[k].recruit)];
            Equip& e = equips[static_cast<size_t>(choices[k].equipment)];
            bool asSubject = false;
            const int way = g_proof.variant;
            const TaskType task = taskOfWay(e, way, asSubject);
            if (adapters::emitUse(mode, fence, gd.c, e.b, task, asSubject,
                                  vectorOf(e.at)) != adapters::EMIT_OK) {
                continue;
            }
            ++orders;
            GuardMemo& m = g_memo[gd.key];
            domain::beginSession(m.s, g_round);
            m.equipKey = e.key;
            m.equipName = e.name;
            m.stat = e.stat;
            m.way = way;
            m.sign = SIGN_NONE;
            m.leaveRound = 0;
            m.byMod = true;
            e.busy = true;
            gd.idle = false;
            ++view.lines[static_cast<size_t>(gd.quartel)].training;
            std::ostringstream s;
            s << "TREINO: \"" << gd.name << "\" mandado para \"" << e.name
              << "\" (" << statText(e.stat) << " "
              << skillOf(gd.c, e.stat) << "; ordem do jeito " << (way + 1)
              << ": tarefa " << static_cast<int>(task)
              << (asSubject ? ", o equipamento tambem como alvo" : "")
              << (g_proof.proven ? "" : "; jeito ainda nao provado")
              << ")";
            diag::log(s.str());
        }
    }

    // ---- 6) Rest: the Reserva with nothing to do stands by its Quartel ----
    if (!noTraining) {
        for (size_t gi = 0; gi < guards.size() && orders < BAR_MAX_ORDERS;
             ++gi) {
            const Guard& gd = guards[gi];
            GuardMemo& m = g_memo[gd.key];
            if (!gd.reserve || gd.quartel < 0 || !gd.present
                || m.s.phase != domain::TRAIN_IDLE) {
                m.leave = false;
                continue;
            }
            const size_t q = static_cast<size_t>(gd.quartel);
            const bool away = domain::groundDist2(gd.here, quartelAt[q])
                > domain::REST_NEAR_UNITS * domain::REST_NEAR_UNITS;
            const bool again = m.restRound == 0
                || g_round - m.restRound >= BAR_RESEND_ROUNDS;
            if (!m.leave && !(gd.idle && away && again)) {
                continue;
            }
            const domain::RoutePoint spot = domain::standPoint(
                quartelAt[q], centre.x, centre.z, 0, gd.ordinal,
                view.lines[q].reserve, domain::PATROL_STANDOFF);
            if (adapters::emitPreposition(mode, fence, gd.c, vectorOf(spot))
                    != adapters::EMIT_OK) {
                continue;
            }
            ++orders;
            m.restRound = g_round;
            if (m.leave) {
                m.leave = false;
                m.leaveRound = g_round;
            } else {
                std::ostringstream s;
                s << "DESCANSO: \"" << gd.name << "\" chamado de volta ao "
                  << "Quartel \"" << view.lines[q].name << "\"";
                diag::log(s.str());
            }
        }
    }

    // ---- 7) The log: one line when something changes ----
    for (size_t q = 0; q < view.lines.size(); ++q) {
        const BarracksLine& l = view.lines[q];
        std::ostringstream s;
        s << "QUARTEL '" << l.name << "': " << l.guards
          << " guarda(s) no contingente, " << l.reserve << " na Reserva, "
          << l.equipment << " equipamento(s) de treino, " << l.beds
          << " cama(s)";
        if (l.reserve > 0 && l.equipment == 0) {
            s << " -- sem equipamento de treino: a Reserva so descansa";
        }
        std::string& last = g_logged[l.key];
        if (last != s.str()) {
            last = s.str();
            diag::milestone(last);
        }
    }
    if (view.homeless != g_homelessLogged) {
        g_homelessLogged = view.homeless;
        if (view.homeless > 0) {
            std::ostringstream s;
            s << "QUARTEL: " << view.homeless << " guarda(s) sem Quartel -- "
              << "continuam guardas, mas nao treinam e nao tem onde "
              << "descansar";
            diag::milestone(s.str());
        }
    }

    // Guards that are gone, Quarteis that are gone: forgotten.
    for (std::map<std::string, GuardMemo>::iterator it = g_memo.begin();
         it != g_memo.end();) {
        if (it->second.seenRound != g_round) {
            g_memo.erase(it++);
        } else {
            ++it;
        }
    }
    for (std::map<std::string, std::string>::iterator it = g_logged.begin();
         it != g_logged.end();) {
        bool have = false;
        for (size_t q = 0; q < view.lines.size() && !have; ++q) {
            have = view.lines[q].key == it->first;
        }
        if (!have) {
            g_logged.erase(it++);
        } else {
            ++it;
        }
    }
    view.orderWay = g_proof.variant + 1;
    view.orderProven = g_proof.proven;
    view.orderDead = g_proof.dead;
    g_view = view;
}

} // namespace features
} // namespace ls
