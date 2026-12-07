// Living Settlements -- features/Garrison.cpp
// (formerly pocs/Poc028_Guarnicao.cpp; moved in step 0.3)
// GUARNICAO / TORRE. ASCII-only. Only verified symbols:
//   Building::getBuildingClass()/BCTYPE_TURRET      Building.h:249/40
//   UseableStuff::numOperatorsMax/isFreeSlot/getStatUsed/getDefaultTask
//   UseableStuff::getOccupant() const               UseableStuff.h:111
//   UseableStuff::currentOperators                  UseableStuff.h:169
//   Character::addJob/getPermajob*/getStats          Character.h
//   CharStats::getStat                                (padrao Poc025)
//   TaskType USE_TURRET / MAN_A_TURRET               Enums.h:425/428
//
// Since 1.2.0 the turret is a POST held by the mod's order (owner,
// 2026-12-07, decision 7): adapters::emitUse, given again whenever the
// guard is found off the turret. The order is not proven in the game: three
// ways are tried and measured (domain::OrderProof). If none works the round
// below, legacyFill, runs instead -- the fixed job of the game, exactly as
// it was until 1.1.0.
//
// Writes ONLY through the OrderEmitter behind writeGateOpen. Hard caps on
// every loop. currentOperators is touched by worker threads: the round only
// runs with the thread queues clear.
#include "features/Garrison.h"
#include "features/Barracks.h"   // barracksTrainingByMod
#include "features/Armory.h"     // armoryBusy
#include "core/RunSwitches.h"
#include "core/Roster.h"
#include "core/Diagnostics.h"
#include "core/Territory.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"
#include "adapters/OrderEmitter.h"
#include "adapters/BuildingKey.h"
#include "core/SaveState.h"   // isResident (ADR-034)
#include "core/JobLedger.h"   // isVetoed (ADR-036)
#include "domain/HousePolicy.h"     // withinMinerReach
#include "domain/PatrolRoute.h"     // RoutePoint, groundDist2
#include "domain/BarracksPolicy.h"  // OrderProof
#include "domain/EquipPolicy.h"     // trainPreference

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/CharBody.h>
#include <kenshi/CharStats.h>
#include <kenshi/Tasker.h>
#include <kenshi/Town.h>
#include <kenshi/InstanceID.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Building/UseableStuff.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <ogre/OgreVector3.h>

#include <cstdint>
#include <cstdlib>   // free()
#include <algorithm> // std::sort
#include <map>
#include <set>
#include <string>
#include <vector>
#include <sstream>

namespace ls {
namespace features {

namespace {

// Caps duros.
static const uint32_t GAR_MAX_CHARS     = 512;
static const int      GAR_MAX_SLOTS     = 64;
static const int      GAR_MAX_TURRETS   = 64;
static const int      GAR_MAX_EMIT_PER  = 12;  // emissoes por rodada (4 ate 0.7.3)
static const int      GAR_MAX_CAND      = 256;

// ---- the post by order (1.2.0) ----
static const int           GAR_MAX_TAKE_BACK = 4;    // old fixed jobs per round
static const size_t        GAR_MAX_BLOCKED   = 256;
// A guard this near to a turret that is the subject of what he is doing
// counts as on it when the game shows no occupant and no operator.
static const double        GAR_ON_NEAR       = 60.0;
// Rounds a guard has to get on the turret (about a minute and a half).
static const int           GAR_START_ROUNDS  = 9;
// The order is given again this many rounds after the last one.
static const unsigned long GAR_RESEND_ROUNDS = 3;
// A guard who could not get to a turret is not sent to it again for this
// many rounds (about fifteen minutes).
static const unsigned long GAR_BLOCK_ROUNDS  = 90;
// A guard knocked out for longer than this loses the post (three minutes).
static const int           GAR_KO_ROUNDS     = 18;
// Rounds a guard told to leave a turret has to get off it.
static const unsigned long GAR_LEAVE_ROUNDS  = 6;
// How far from the turret, towards the centre of the base, he is told to
// walk.
static const float         GAR_LEAVE_UNITS   = 120.0f;

// How the game showed a guard on a turret.
enum TurretSign {
    TSIGN_NONE = 0,
    TSIGN_OCCUPANT = 1,   // UseableStuff::getOccupant
    TSIGN_OPERATOR = 2,   // UseableStuff::currentOperators
    TSIGN_ACTION = 3      // his current action is on it, and he is at it
};

// One turret held by the mod's order. Not saved: after a load the guard
// found on a turret keeps it, the others are chosen again.
struct Post {
    std::string   guardKey;
    std::string   guardName;
    std::string   turretName;
    unsigned long since;       // round the post was given
    unsigned long lastOrder;   // round of the last order (0 = none)
    int           way;         // way the last order was given: 0..2
    bool          testing;     // an order was given with him off the turret
                               // and he was not seen on it since
    bool          everOn;
    int           offRounds;   // rounds in a row off it, able to be ordered
    int           weakRounds;  // rounds in a row with only TSIGN_ACTION
    int           koRounds;    // rounds in a row unable to take orders
    Post() : since(0), lastOrder(0), way(0), testing(false), everOn(false),
             offRounds(0), weakRounds(0), koRounds(0) {}
};

// A guard told to get off a turret (his post went to an Atirador).
struct Leaving {
    std::string   turretKey;
    std::string   guardName;
    unsigned long since;
    unsigned long firstOrder;   // round of the first walk order given
    unsigned long lastOrder;
    Leaving() : since(0), firstOrder(0), lastOrder(0) {}
};

std::map<std::string, Post> g_posts;              // turret key -> post
std::map<std::string, Leaving> g_leaving;         // guard key -> leaving
std::map<std::string, unsigned long> g_blocked;   // "guard|turret" -> until
domain::OrderProof g_proof;
bool g_wayTried[domain::TRAIN_ORDER_VARIANTS] = { false, false, false };
bool g_deadLogged = false;
bool g_tookTestJob = false;   // one old fixed job was taken back for the test
bool g_leaveDead = false;     // the order to walk does not take a guard off
std::string g_summary;
GarrisonView g_view;

unsigned long g_round = 0;
unsigned long g_lastLog = 0;

// Cargos que marcam um char como NAO-candidato a guarda: producao/medico/
// logistica. Treino e torre sao PARTE do pacote do guarda (diretriz 10).
// Constantes NOMEADAS (inv.12).
bool isNonGuardDuty(TaskType k) {
    switch (k) {
        case OPERATE_MACHINERY:
        case OPERATE_AUTOMATIC_MACHINERY:
        case OPERATE_STORAGE:
        case FILL_MACHINE:
        case COLLECT_OUTPUT_RESOURCE:
        case EMPTY_MACHINE_OUTPUTS:
        case JOB_MEDIC:
        case BUILD:
            return true;
        default:
            return false;
    }
}

bool eligible(Character* c) {
    return c != 0 && c->isAnimal() == 0 && !c->isDead() && !c->isUnconcious()
        && c->canTakePlayerOrdersAtThisTime();
}

// uid, or the position when the game gave the building no uid
// (adapters/BuildingKey.h).
std::string uidOf(Building* b) {
    return adapters::buildingKey(b);
}

// uid presente numa lista CSV (LS_GARRISON_ONLY/EXCLUDE)? Comparacao por
// item EXATO (delimitado por virgula), nao substring.
bool csvHas(const std::string& csv, const std::string& uid) {
    if (csv.empty() || uid.empty()) {
        return false;
    }
    std::string::size_type pos = 0;
    while (pos <= csv.size()) {
        std::string::size_type end = csv.find(',', pos);
        if (end == std::string::npos) {
            end = csv.size();
        }
        // trim de espacos do item
        std::string::size_type a = pos, b = end;
        while (a < b && csv[a] == ' ') ++a;
        while (b > a && csv[b - 1] == ' ') --b;
        if (b - a == uid.size() && csv.compare(a, b - a, uid) == 0) {
            return true;
        }
        pos = end + 1;
    }
    return false;
}

// Every complete turret of the base is a garrison post. (The whitelist
// that came from poc.txt is gone with ADR-029; excluding a turret, if
// it is ever wanted, belongs in the menu.)
bool isDeclaredPost(const std::string& /*uid*/) {
    return true;
}

// O char ja tem cargo de torre apontando p/ ESTA torre? (chave 234 + subject)
bool hasTurretCargoFor(Character* c, const std::string& turretUid) {
    int n = c->getPermajobCount();
    if (n > GAR_MAX_SLOTS) {
        n = GAR_MAX_SLOTS;
    }
    for (int s = 0; s < n; ++s) {
        if (c->getPermajob(s) != MAN_A_TURRET_PLAYER_JOB) {
            continue;
        }
        const Tasker* tk = c->getPermajobData(s);
        if (tk == 0) {
            continue;
        }
        hand subj = tk->subject;
        if (!subj.isValid()) {
            continue;
        }
        Building* b = subj.getBuilding();
        if (b != 0 && uidOf(b) == turretUid) {
            return true;
        }
    }
    return false;
}

// Perfil do char p/ a guarnicao: candidato? quantos cargos de torre ja tem?
void profileChar(Character* c, bool& candidate, int& turretCargos) {
    candidate = true;
    turretCargos = 0;
    int n = c->getPermajobCount();
    if (n > GAR_MAX_SLOTS) {
        n = GAR_MAX_SLOTS;
    }
    for (int s = 0; s < n; ++s) {
        TaskType k = c->getPermajob(s);
        if (isNonGuardDuty(k)) {
            candidate = false; // produtor/medico: nao arrancar do posto dele
        }
        if (k == MAN_A_TURRET_PLAYER_JOB) {
            ++turretCargos;
        }
    }
}

int skillOf(Character* c, StatsEnumerated stat) {
    CharStats* st = c->getStats();
    if (st == 0) {
        return -1;
    }
    return static_cast<int>(st->getStat(stat, false));
}

struct TurretSpot {
    Building*   b;
    std::string uid;
    double      dist2; // ao centro (ordem estavel de preenchimento)
};

struct SpotOrder {
    bool operator()(const TurretSpot& a, const TurretSpot& c) const {
        if (a.dist2 != c.dist2) return a.dist2 < c.dist2;
        return a.uid < c.uid;
    }
};


const char* signText(int sign) {
    switch (sign) {
        case TSIGN_OCCUPANT: return "ocupante da torre";
        case TSIGN_OPERATOR: return "operador da torre";
        case TSIGN_ACTION:   return "a acao dele e na torre e ele esta junto "
                                    "dela";
        default:             return "nenhum";
    }
}

domain::RoutePoint pointOf(const Ogre::Vector3& v) {
    return domain::RoutePoint(v.x, v.y, v.z);
}

// The character the game shows on this turret (occupant, then the first
// operator); 0 = nobody.
Character* userOf(UseableStuff* us) {
    {
        hand occ = us->getOccupant();
        if (occ.isValid()) {
            Character* c = occ.getCharacter();
            if (c != 0) {
                return c;
            }
        }
    }
    int seen = 0;
    for (std::set<hand, std::less<hand>,
                  Ogre::STLAllocator<hand, Ogre::GeneralAllocPolicy> >
             ::const_iterator it = us->currentOperators.begin();
         it != us->currentOperators.end() && seen < 8; ++it, ++seen) {
        hand h = *it;
        if (h.isValid()) {
            Character* c = h.getCharacter();
            if (c != 0) {
                return c;
            }
        }
    }
    return 0;
}

// Does the game show this guard on this turret?
int turretSign(Character* c, Building* b, UseableStuff* us) {
    {
        hand occ = us->getOccupant();
        if (occ.isValid() && occ.getCharacter() == c) {
            return TSIGN_OCCUPANT;
        }
    }
    {
        int seen = 0;
        for (std::set<hand, std::less<hand>,
                      Ogre::STLAllocator<hand, Ogre::GeneralAllocPolicy> >
                 ::const_iterator it = us->currentOperators.begin();
             it != us->currentOperators.end() && seen < 8; ++it, ++seen) {
            hand h = *it;
            if (h.isValid() && h.getCharacter() == c) {
                return TSIGN_OPERATOR;
            }
        }
    }
    CharBody* body = c->getBody();
    Tasker* action = body != 0 ? body->getCurrentAction() : 0;
    if (action != 0) {
        hand subj = action->subject;
        if (subj.isValid() && subj.getBuilding() == b
            && domain::groundDist2(pointOf(c->getPosition()),
                                   pointOf(b->getPosition()))
                   <= GAR_ON_NEAR * GAR_ON_NEAR) {
            return TSIGN_ACTION;
        }
    }
    return TSIGN_NONE;
}

// The three ways of giving the order "man this turret" (not proven in the
// game): the task a click on the turret gives (USE_TURRET), with the turret
// as the subject too (0) or not (1); and MAN_A_TURRET with the turret as
// the subject (2).
TaskType taskOfWay(int way, bool& asSubject) {
    asSubject = way != 1;
    return way < 2 ? USE_TURRET : MAN_A_TURRET;
}

std::string pairKey(const std::string& guard, const std::string& turret) {
    return guard + "|" + turret;
}

void block(const std::string& guard, const std::string& turret) {
    if (g_blocked.size() > GAR_MAX_BLOCKED) {
        for (std::map<std::string, unsigned long>::iterator it =
                 g_blocked.begin();
             it != g_blocked.end();) {
            if (it->second <= g_round) {
                g_blocked.erase(it++);
            } else {
                ++it;
            }
        }
        if (g_blocked.size() > GAR_MAX_BLOCKED) {
            g_blocked.clear();
        }
    }
    g_blocked[pairKey(guard, turret)] = g_round + GAR_BLOCK_ROUNDS;
}

bool blocked(const std::string& guard, const std::string& turret) {
    std::map<std::string, unsigned long>::const_iterator it =
        g_blocked.find(pairKey(guard, turret));
    return it != g_blocked.end() && g_round < it->second;
}

// The order did not put the guard on the turret.
void orderFailed() {
    const int was = g_proof.variant;
    if (!domain::noteOrderResult(g_proof, false)) {
        return;
    }
    std::ostringstream s;
    if (g_proof.dead) {
        s << "TORRE: nenhum dos " << domain::TRAIN_ORDER_VARIANTS
          << " jeitos de dar a ordem colocou um guarda numa torre -- a "
          << "guarnicao volta a usar o CARGO FIXO do jogo neste mundo (como "
          << "ate a 1.1.0)";
        diag::error(s.str());
    } else {
        s << "TORRE: o jeito " << (was + 1) << " de dar a ordem falhou "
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
        s << "TORRE: PROVADO -- o jeito " << (way + 1) << " de dar a ordem "
          << "coloca o guarda na torre (sinal: " << signText(sign) << "). A "
          << "partir de agora todas as torres sao guarnecidas por ordem do "
          << "mod, e os cargos fixos antigos do mod sao retirados";
        diag::milestone(s.str());
    }
}

// One candidate of the round, for the post by order.
struct CandInfo {
    std::string key;
    bool guard;       // role Guarda (a Livre resident is the last choice)
    int  pref;        // domain::trainPreference(class, TRAINS_TURRET)
    bool selected;
    bool fighting;
    bool idle;        // nothing of his own to do (or training by the mod)
    bool inBase;
    CandInfo() : guard(false), pref(0), selected(false), fighting(false),
                 idle(false), inBase(false) {}
    // Higher is better: Atirador, Recruta, the other classes, Livre.
    int rank() const { return guard ? 1 + pref : 0; }
};

// The old round, exactly as it was until 1.1.0: one FIXED JOB per turret.
// Runs only when no way of giving the order worked in this world.
void legacyFill(core::CoordMode mode, const core::WriteFence& fence,
                PlayerInterface* pl, std::vector<TurretSpot>& spots,
                Character** cand, int* candTurrets, int ncand,
                bool throttle) {
    // ---- 3) Cobrir cada torre sem guarda: melhor skill, sem torre ainda ----
    // v1 = 1 guarda/torre e 1 torre/guarda (previsivel; papeis-fase2 sec.3).
    int emitted = 0, covered = 0, uncovered = 0;
    for (size_t si = 0; si < spots.size(); ++si) {
        TurretSpot& ts = spots[si];
        UseableStuff* us = ts.b->getUseableStuff();
        if (us == 0) {
            continue;
        }
        // Ja guarnecida? Varre o roster INTEIRO, nao so os candidatos
        // (auditoria 27/07): guarda em KO ou recrutado p/ producao saia de
        // cand[] e o cargo dele ficava invisivel -> torre guarnecida em
        // DOBRO (2 chars presos numa torre de 1 slot p/ sempre). Cargo de
        // char VIVO conta como guarnicao -- KO acorda e volta; so morte
        // libera a vaga de verdade.
        bool manned = false;
        {
            lektor<Character*>& allc = pl->playerCharacters;
            uint32_t na = allc.size();
            if (na > GAR_MAX_CHARS) {
                na = GAR_MAX_CHARS;
            }
            for (uint32_t w = 0; w < na && !manned; ++w) {
                Character* c = allc[w];
                if (c != 0 && !c->isDead() && hasTurretCargoFor(c, ts.uid)) {
                    manned = true;
                }
            }
        }
        if (manned) {
            ++covered;
            continue;
        }
        if (emitted >= GAR_MAX_EMIT_PER) {
            ++uncovered; // proxima rodada continua daqui (idempotente)
            continue;
        }
        // Melhor candidato LIVRE de torre, pelo skill que a torre declara.
        StatsEnumerated stat = us->getStatUsed();
        int best = -1, bestSkill = -0x7fffffff;
        for (int w = 0; w < ncand; ++w) {
            if (candTurrets[w] > 0) {
                continue; // v1: 1 torre por guarda
            }
            // ADR-036: a veto forbids this guard at this turret (job
            // removed by hand, or proposal refused): next best one.
            if (core::isVetoed(cand[w], ts.b, USE_TURRET)) {
                continue;
            }
            int sk = skillOf(cand[w], stat);
            if (sk > bestSkill) {
                bestSkill = sk;
                best = w;
            }
        }
        if (best < 0) {
            ++uncovered;
            continue; // acabaram os guardas livres
        }
        Character* g = cand[best];
        {
            hand gh(g);
            if (!us->isFreeSlot(gh)) {
                ++uncovered;
                continue; // torre sem vaga real p/ este guarda
            }
        }
        // Verbo declarado pela torre, validado por constante nomeada (TUR-09).
        TaskType dt = us->getDefaultTask();
        if (dt != USE_TURRET) {
            ++uncovered;
            continue; // nao emitir em torre que nao declara USE_TURRET
        }
        Ogre::Vector3 tp = ts.b->getPosition();
        adapters::EmitResult r =
            adapters::emitAddPermajob(mode, fence, g, ts.b, dt, tp,
                core::Why(core::WHY_TURRET_UNMANNED, bestSkill, 0));
        if (r == adapters::EMIT_OK) {
            candTurrets[best] = 1; // consome o guarda nesta rodada
            ++emitted;
            ++covered;
            std::ostringstream s;
            s << "GUARNICAO: torre " << ts.uid << " <- \"" << g->getName()
              << "\" (skill=" << bestSkill << ")";
            diag::milestone(s.str());
        } else if (r == adapters::EMIT_PROPOSED) {
            // Observando (ADR-035): became a proposal. The guard counts as
            // planned for this round; nothing was written.
            candTurrets[best] = 1;
            ++uncovered;
        } else {
            ++uncovered;
        }
    }

    if (emitted > 0 || (throttle && uncovered > 0)) {
        std::ostringstream s;
        s << "GUARNICAO #" << g_round << ": " << covered << "/" << spots.size()
          << " torres guarnecidas (" << emitted << " novas nesta rodada, "
          << ncand << " candidatos)";
        if (uncovered > 0) {
            s << " -- " << uncovered << " sem guarda (sem candidato livre/vaga)";
        }
        diag::milestone(s.str());
        g_lastLog = g_round;
    }
}

bool sendToTurret(core::CoordMode mode, const core::WriteFence& fence,
                  Character* g, Building* turret, int way) {
    bool asSubject = false;
    const TaskType task = taskOfWay(way, asSubject);
    if (!g_wayTried[way]) {
        // A first call of a way nobody tried in the game: leave a mark in
        // the log before it, in case the game does not come back from it.
        g_wayTried[way] = true;
        std::ostringstream s;
        s << "TORRE: primeira ordem do jeito " << (way + 1) << " (tarefa "
          << static_cast<int>(task)
          << (asSubject ? ", a torre tambem como alvo" : "") << ")";
        diag::milestone(s.str());
        diag::flush();
    }
    return adapters::emitUse(mode, fence, g, turret, task, asSubject,
                             turret->getPosition()) == adapters::EMIT_OK;
}

// The round of the post by order.
void orderRound(GameWorld* world, core::CoordMode mode,
                const core::WriteFence& fence, PlayerInterface* pl,
                std::vector<TurretSpot>& spots, Character** cand,
                int* candTurrets, int ncand, const Ogre::Vector3& center,
                float radius) {
    GarrisonView view;
    view.known = true;
    view.observing = adapters::isObserving();
    view.turrets = static_cast<int>(spots.size());
    const domain::RoutePoint centre = pointOf(center);

    // ---- a) the people: everybody alive by key, the candidates in detail
    std::map<std::string, Character*> byKey;
    {
        lektor<Character*>& chars = pl->playerCharacters;
        uint32_t n = chars.size();
        if (n > GAR_MAX_CHARS) {
            n = GAR_MAX_CHARS;
        }
        for (uint32_t i = 0; i < n; ++i) {
            Character* c = chars[i];
            if (c != 0 && c->isAnimal() == 0 && !c->isDead()) {
                byKey[hand(c).toString()] = c;
            }
        }
    }
    hand sel = pl->selectedCharacter;
    Character* selected = sel.isValid() ? sel.getCharacter() : 0;
    std::vector<CandInfo> info(static_cast<size_t>(ncand));
    std::map<std::string, int> candOf;
    for (int w = 0; w < ncand; ++w) {
        Character* c = cand[w];
        CandInfo& ci = info[static_cast<size_t>(w)];
        hand h(c);
        ci.key = h.toString();
        ci.guard = core::roleOfHand(h) == core::ROLE_GUARD;
        ci.pref = ci.guard
            ? domain::trainPreference(core::guardClassOfHand(h),
                                      domain::TRAINS_TURRET)
            : 0;
        ci.selected = c == selected || pl->isObjectSelected(c);
        ci.fighting = c->isInCombatMode(true, true);
        ci.inBase = domain::withinMinerReach(
            domain::groundDist2(pointOf(c->getPosition()), centre), radius);
        CharBody* body = c->getBody();
        if (body != 0 && body->isIdle()) {
            Tasker* action = body->getCurrentAction();
            ci.idle = action == 0
                || static_cast<int>(action->priority)
                       < static_cast<int>(TP_OBEDIENCE);
        }
        if (!ci.idle && barracksTrainingByMod(ci.key)) {
            ci.idle = true;   // on a training equipment by the mod's order
        }
        candOf[ci.key] = w;
    }

    // ---- b) the turrets: a fixed job on it? who is on it? ----
    std::vector<bool> hasJob(spots.size(), false);
    for (size_t si = 0; si < spots.size(); ++si) {
        lektor<Character*>& allc = pl->playerCharacters;
        uint32_t na = allc.size();
        if (na > GAR_MAX_CHARS) {
            na = GAR_MAX_CHARS;
        }
        for (uint32_t w = 0; w < na && !hasJob[si]; ++w) {
            Character* c = allc[w];
            if (c != 0 && !c->isDead() && hasTurretCargoFor(c, spots[si].uid)) {
                hasJob[si] = true;
            }
        }
    }

    // Posts of turrets that are gone (taken down, broken): forgotten.
    for (std::map<std::string, Post>::iterator it = g_posts.begin();
         it != g_posts.end();) {
        bool have = false;
        for (size_t si = 0; si < spots.size() && !have; ++si) {
            have = spots[si].uid == it->first;
        }
        if (!have) {
            std::ostringstream s;
            s << "TORRE: a torre \"" << it->second.turretName << "\" nao "
              << "existe mais (ou quebrou) -- \"" << it->second.guardName
              << "\" fica sem posto";
            diag::milestone(s.str());
            g_posts.erase(it++);
        } else {
            ++it;
        }
    }

    // ---- c) the posts there are ----
    std::set<std::string> onNow;   // turrets whose guard is on them now
    int emitted = 0;
    int tests = 0;   // posts with an order on its way, not seen on yet
    for (std::map<std::string, Post>::const_iterator it = g_posts.begin();
         it != g_posts.end(); ++it) {
        if (it->second.testing) {
            ++tests;
        }
    }
    for (size_t si = 0; si < spots.size(); ++si) {
        TurretSpot& ts = spots[si];
        std::map<std::string, Post>::iterator pit = g_posts.find(ts.uid);
        if (pit == g_posts.end()) {
            continue;
        }
        Post& p = pit->second;
        UseableStuff* us = ts.b->getUseableStuff();
        std::map<std::string, Character*>::const_iterator who =
            byKey.find(p.guardKey);
        Character* c = who != byKey.end() ? who->second : 0;
        const char* gone = 0;
        if (us == 0) {
            gone = "a torre nao pode ser usada";
        } else if (hasJob[si]) {
            gone = "a torre tem um cargo fixo (o jogador mandou alguem)";
        } else if (c == 0) {
            gone = "morreu ou saiu da base";
        }
        std::map<std::string, int>::const_iterator cw = candOf.find(p.guardKey);
        const bool able = c != 0 && eligible(c);
        if (gone == 0 && able && cw == candOf.end()) {
            gone = "nao e mais da guarnicao (ronda, papel ou outro cargo)";
        }
        if (gone == 0 && able && candTurrets[cw->second] > 0) {
            gone = "tem um cargo fixo em outra torre";
        }
        if (gone != 0) {
            std::ostringstream s;
            s << "TORRE: \"" << p.guardName << "\" deixa o posto em \""
              << p.turretName << "\" -- " << gone;
            diag::milestone(s.str());
            if (p.testing) {
                --tests;
            }
            g_posts.erase(pit);
            continue;
        }
        const int sign = turretSign(c, ts.b, us);
        if (sign == TSIGN_ACTION) {
            ++p.weakRounds;
        } else {
            p.weakRounds = 0;
        }
        const bool on = sign == TSIGN_OCCUPANT || sign == TSIGN_OPERATOR
            || (sign == TSIGN_ACTION && p.weakRounds >= 2);
        if (on) {
            if (p.testing) {
                p.testing = false;
                --tests;
                const bool first = !g_proof.proven;
                if (sign != TSIGN_ACTION) {
                    orderWorked(p.way, sign);
                }
                if (first || !p.everOn) {
                    std::ostringstream s;
                    s << "TORRE: \"" << p.guardName << "\" esta em \""
                      << p.turretName << "\" (ordem do jeito " << (p.way + 1)
                      << "; sinal: " << signText(sign) << ")";
                    if (sign == TSIGN_ACTION) {
                        // The order itself sets that action: he may be
                        // standing at the foot of the turret (as
                        // features/Barracks, the weak sign is no proof).
                        s << " -- sinal fraco: NAO conta como prova da "
                          << "ordem; olhe no jogo se ele esta na torreta";
                    }
                    diag::milestone(s.str());
                }
            }
            p.everOn = true;
            p.offRounds = 0;
            p.koRounds = 0;
            ++view.onPost;
            onNow.insert(ts.uid);
            continue;
        }
        ++view.walking;
        if (sign == TSIGN_ACTION) {
            continue;   // at the turret, one more round to be sure
        }
        if (!able) {
            if (++p.koRounds > GAR_KO_ROUNDS) {
                std::ostringstream s;
                s << "TORRE: \"" << p.guardName << "\" esta fora de combate "
                  << "ha mais de " << (GAR_KO_ROUNDS / 6) << " min -- o posto "
                  << "em \"" << p.turretName << "\" vai para outro";
                diag::milestone(s.str());
                if (p.testing) {
                    --tests;
                }
                --view.walking;
                g_posts.erase(pit);
            }
            continue;
        }
        p.koRounds = 0;
        const CandInfo& ci = info[static_cast<size_t>(cw->second)];
        if (ci.selected || ci.fighting || armoryBusy(ci.key)) {
            continue;   // the player, a fight and the Arsenal come first
        }
        if (view.observing) {
            continue;   // nobody is sent while observing: no time counted
        }
        if (++p.offRounds >= GAR_START_ROUNDS) {
            std::ostringstream s;
            if (p.testing) {
                s << "TORRE: \"" << p.guardName << "\" NAO chegou a usar \""
                  << p.turretName << "\" em " << GAR_START_ROUNDS
                  << " rodadas (ordem do jeito " << (p.way + 1) << ")";
                diag::milestone(s.str());
                --tests;
                if (g_proof.proven) {
                    // The order is right: it is this guard and this turret
                    // (no way up to it, say).
                    block(p.guardKey, ts.uid);
                } else {
                    orderFailed();
                }
            } else {
                s << "TORRE: \"" << p.guardName << "\" esta ocupado com "
                  << "outra coisa ha " << GAR_START_ROUNDS << " rodadas -- o "
                  << "posto em \"" << p.turretName << "\" vai para outro";
                diag::milestone(s.str());
            }
            --view.walking;
            g_posts.erase(pit);
            continue;
        }
        if (view.observing || g_proof.dead || !ci.idle) {
            continue;
        }
        if (p.lastOrder != 0 && g_round - p.lastOrder < GAR_RESEND_ROUNDS) {
            continue;
        }
        if (!g_proof.proven && tests > 0 && !p.testing) {
            continue;   // one test at a time until a way is proven
        }
        if (emitted >= GAR_MAX_EMIT_PER) {
            continue;
        }
        const int way = g_proof.variant;
        if (sendToTurret(mode, fence, c, ts.b, way)) {
            ++emitted;
            if (!p.testing) {
                p.testing = true;
                ++tests;
                p.offRounds = 0;   // the wait starts with this order
            }
            p.way = way;
            p.lastOrder = g_round;
        }
    }
    if (g_proof.dead) {
        // The last way just failed: the posts end here, the old round
        // takes over from the next round on.
        g_posts.clear();
        g_view = view;
        g_view.orderWay = g_proof.variant + 1;
        g_view.orderDead = true;
        return;
    }

    // ---- d) the mod's old fixed jobs on turrets ----
    if (!view.observing) {
        bool freeTurret = false;
        for (size_t si = 0; si < spots.size() && !freeTurret; ++si) {
            freeTurret = !hasJob[si];
        }
        int want = 0;
        if (g_proof.proven) {
            want = GAR_MAX_TAKE_BACK;
        } else if (!freeTurret && g_posts.empty() && !g_tookTestJob) {
            want = 1;   // every turret has a fixed job: free one for the test
        }
        if (want > 0) {
            const std::vector<core::JobRecord> records = core::jobRecords();
            int taken = 0;
            for (size_t r = 0; r < records.size() && taken < want; ++r) {
                const core::JobRecord& rec = records[r];
                if (rec.area != core::AREA_DEFENSE
                    || rec.emitTask != static_cast<int>(USE_TURRET)) {
                    continue;
                }
                if (core::takeBackJob(world, rec)) {
                    ++taken;
                    std::ostringstream s;
                    s << "TORRE: cargo fixo de \"" << rec.workerName
                      << "\" em \"" << rec.subjectName << "\" retirado -- "
                      << (g_proof.proven
                              ? "a torre agora e guarnecida por ordem do mod"
                              : "para testar a ordem numa torre");
                    diag::milestone(s.str());
                }
            }
            if (taken > 0) {
                if (!g_proof.proven) {
                    g_tookTestJob = true;
                }
                // The jobs changed under this round: the next one reads
                // the turrets again.
                g_view = view;
                g_view.orderWay = g_proof.variant + 1;
                g_view.orderProven = g_proof.proven;
                return;
            }
        }
    }

    // ---- e) guards told to get off a turret ----
    for (std::map<std::string, Leaving>::iterator it = g_leaving.begin();
         it != g_leaving.end();) {
        Leaving& lv = it->second;
        std::map<std::string, Character*>::const_iterator who =
            byKey.find(it->first);
        Character* c = who != byKey.end() ? who->second : 0;
        Building* b = 0;
        for (size_t si = 0; si < spots.size() && b == 0; ++si) {
            if (spots[si].uid == lv.turretKey) {
                b = spots[si].b;
            }
        }
        UseableStuff* us = b != 0 ? b->getUseableStuff() : 0;
        if (c == 0 || us == 0 || turretSign(c, b, us) == TSIGN_NONE) {
            g_leaving.erase(it++);
            continue;
        }
        // Counted from the first order really given: a guard the player
        // holds selected, or an area only observing, got no order yet.
        if (lv.firstOrder != 0
            && g_round - lv.firstOrder >= GAR_LEAVE_ROUNDS) {
            std::ostringstream s;
            s << "TORRE: \"" << lv.guardName << "\" continua na torre "
              << GAR_LEAVE_ROUNDS << " rodadas depois da ordem de sair -- a "
              << "ordem de andar NAO tira o guarda da torre; ele fica com o "
              << "posto e as trocas de posto ficam desligadas neste mundo";
            diag::milestone(s.str());
            g_leaveDead = true;
            g_leaving.erase(it++);
            continue;
        }
        const bool mine = c == selected || pl->isObjectSelected(c);
        if (!view.observing && !mine && eligible(c)
            && (lv.lastOrder == 0
                || g_round - lv.lastOrder >= GAR_RESEND_ROUNDS)) {
            Ogre::Vector3 at = b->getPosition();
            Ogre::Vector3 dir = center - at;
            dir.y = 0.0f;
            const float len = dir.length();
            Ogre::Vector3 to = at;
            if (len > 1.0f) {
                to = at + dir * ((len < GAR_LEAVE_UNITS ? len : GAR_LEAVE_UNITS)
                                 / len);
            } else {
                to.x += GAR_LEAVE_UNITS;
            }
            if (adapters::emitPreposition(mode, fence, c, to)
                    == adapters::EMIT_OK) {
                lv.lastOrder = g_round;
                if (lv.firstOrder == 0) {
                    lv.firstOrder = g_round;
                }
            }
        }
        ++it;
    }

    // ---- f) turrets with no post: who is on it keeps it; else the best
    //         guard is sent ----
    std::set<std::string> holding;
    for (std::map<std::string, Post>::const_iterator it = g_posts.begin();
         it != g_posts.end(); ++it) {
        holding.insert(it->second.guardKey);
    }
    const int cap = g_proof.proven ? GAR_MAX_EMIT_PER : 1;
    int freeTurrets = 0;
    for (size_t si = 0; si < spots.size(); ++si) {
        TurretSpot& ts = spots[si];
        if (hasJob[si]) {
            ++view.fixedJobs;
            continue;
        }
        if (g_posts.find(ts.uid) != g_posts.end()) {
            continue;
        }
        UseableStuff* us = ts.b->getUseableStuff();
        if (us == 0 || us->getDefaultTask() != USE_TURRET) {
            ++view.unmanned;
            continue;   // as before: only a turret that declares USE_TURRET
        }
        Character* user = userOf(us);
        if (user != 0) {
            const std::string ukey = hand(user).toString();
            std::map<std::string, int>::const_iterator cw = candOf.find(ukey);
            if (cw != candOf.end() && candTurrets[cw->second] == 0
                && holding.find(ukey) == holding.end()
                && g_leaving.find(ukey) == g_leaving.end()) {
                Post p;
                p.guardKey = ukey;
                p.guardName = user->getName();
                p.turretName = ts.b->getName();
                p.since = g_round;
                p.everOn = true;
                g_posts[ts.uid] = p;
                holding.insert(ukey);
                ++view.onPost;
                onNow.insert(ts.uid);
                std::ostringstream s;
                s << "TORRE: \"" << p.guardName << "\" ja esta em \""
                  << p.turretName << "\" -- fica com o posto";
                diag::milestone(s.str());
            } else if (g_leaving.find(ukey) == g_leaving.end()) {
                ++view.fixedJobs;   // somebody the garrison does not order
            }
            continue;   // (a guard leaving it: wait for him to get off)
        }
        ++freeTurrets;
        if (view.observing || emitted >= cap
            || (!g_proof.proven && tests > 0)) {
            ++view.unmanned;
            continue;
        }
        // Best guard for it: the class the owner gave, then the skill the
        // turret declares.
        const StatsEnumerated stat = us->getStatUsed();
        int best = -1, bestRank = -1, bestSkill = -0x7fffffff;
        for (int w = 0; w < ncand; ++w) {
            const CandInfo& ci = info[static_cast<size_t>(w)];
            if (candTurrets[w] > 0 || holding.find(ci.key) != holding.end()) {
                continue;   // one turret per guard
            }
            if (ci.selected || ci.fighting || !ci.idle || !ci.inBase
                || armoryBusy(ci.key)
                || g_leaving.find(ci.key) != g_leaving.end()) {
                continue;
            }
            if (blocked(ci.key, ts.uid)
                || core::isVetoed(cand[w], ts.b, USE_TURRET)) {
                continue;
            }
            const int rank = ci.rank();
            const int sk = skillOf(cand[w], stat);
            if (rank > bestRank || (rank == bestRank && sk > bestSkill)) {
                bestRank = rank;
                bestSkill = sk;
                best = w;
            }
        }
        if (best < 0) {
            ++view.unmanned;
            continue;
        }
        Character* g = cand[best];
        {
            hand gh(g);
            if (!us->isFreeSlot(gh)) {
                ++view.unmanned;
                continue;
            }
        }
        const int way = g_proof.variant;
        if (!sendToTurret(mode, fence, g, ts.b, way)) {
            ++view.unmanned;
            continue;
        }
        ++emitted;
        ++tests;
        --freeTurrets;
        const CandInfo& bi = info[static_cast<size_t>(best)];
        Post p;
        p.guardKey = bi.key;
        p.guardName = g->getName();
        p.turretName = ts.b->getName();
        p.since = g_round;
        p.lastOrder = g_round;
        p.way = way;
        p.testing = true;
        g_posts[ts.uid] = p;
        holding.insert(bi.key);
        ++view.walking;
        bool asSubject = false;
        const TaskType task = taskOfWay(way, asSubject);
        std::ostringstream s;
        s << "TORRE: \"" << p.guardName << "\" ("
          << (bi.guard ? domain::guardClassLogName(
                             core::guardClassOfHand(hand(g)))
                       : "Livre")
          << ") mandado para \"" << p.turretName << "\" (skill "
          << bestSkill << "; ordem do jeito " << (way + 1) << ": tarefa "
          << static_cast<int>(task)
          << (asSubject ? ", a torre tambem como alvo" : "")
          << (g_proof.proven ? "" : "; jeito ainda nao provado") << ")";
        diag::log(s.str());
    }

    // ---- g) an Atirador with no post takes the turret of somebody who
    //         is not one (one exchange per round, every turret taken) ----
    if (g_proof.proven && !g_leaveDead && !view.observing && emitted == 0
        && freeTurrets == 0 && g_leaving.empty()) {
        int shooter = -1, shooterSkill = -0x7fffffff;
        for (int w = 0; w < ncand; ++w) {
            const CandInfo& ci = info[static_cast<size_t>(w)];
            if (ci.rank() < 4 || candTurrets[w] > 0
                || holding.find(ci.key) != holding.end() || ci.selected
                || ci.fighting || !ci.idle || !ci.inBase
                || armoryBusy(ci.key)) {
                continue;
            }
            const int sk = skillOf(cand[w], STAT_TURRETS);
            if (sk > shooterSkill) {
                shooterSkill = sk;
                shooter = w;
            }
        }
        if (shooter >= 0) {
            const CandInfo& sh = info[static_cast<size_t>(shooter)];
            for (size_t si = 0; si < spots.size(); ++si) {
                std::map<std::string, Post>::iterator pit =
                    g_posts.find(spots[si].uid);
                if (pit == g_posts.end() || pit->second.testing
                    || !pit->second.everOn
                    || onNow.find(spots[si].uid) == onNow.end()) {
                    continue;   // only a guard who is on it this round
                }
                std::map<std::string, int>::const_iterator cw =
                    candOf.find(pit->second.guardKey);
                if (cw == candOf.end()
                    || info[static_cast<size_t>(cw->second)].rank() >= 4
                    || info[static_cast<size_t>(cw->second)].selected
                    || info[static_cast<size_t>(cw->second)].fighting) {
                    continue;
                }
                if (blocked(sh.key, spots[si].uid)
                    || core::isVetoed(cand[shooter], spots[si].b,
                                      USE_TURRET)) {
                    continue;
                }
                Leaving lv;
                lv.turretKey = spots[si].uid;
                lv.guardName = pit->second.guardName;
                lv.since = g_round;
                g_leaving[pit->second.guardKey] = lv;
                std::ostringstream s;
                s << "TORRE: \"" << pit->second.guardName << "\" deixa \""
                  << pit->second.turretName << "\" para o Atirador \""
                  << cand[shooter]->getName() << "\"";
                diag::milestone(s.str());
                g_posts.erase(pit);
                --view.onPost;
                break;
            }
        }
    }

    // ---- h) the log: one line when something changes ----
    view.orderWay = g_proof.variant + 1;
    view.orderProven = g_proof.proven;
    view.orderDead = g_proof.dead;
    {
        std::ostringstream s;
        s << "TORRE: " << view.turrets << " torre(s) -- " << view.onPost
          << " com guarda no posto por ordem do mod, " << view.walking
          << " com guarda a caminho, " << view.fixedJobs
          << " com cargo fixo ou outra pessoa, " << view.unmanned
          << " sem ninguem";
        if (view.observing) {
            s << " (Defesa em Observando: ninguem e mandado)";
        } else if (!g_proof.proven) {
            s << " (ordem ainda nao provada: uma torre de cada vez)";
        }
        if (s.str() != g_summary) {
            g_summary = s.str();
            diag::milestone(g_summary);
        }
    }
    g_view = view;
}

} // namespace

void garrisonTick(GameWorld* world) {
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
    ++g_round;
    bool throttle = (g_round - g_lastLog) >= 6;
    if (!core::writeGateOpen(mode, fence)) {
        return; // silencioso: a rodada seguinte tenta de novo
    }
    // isFreeSlot le currentOperators (worker thread) -> rodada inteira exige
    // filas limpas (inv.21). Idempotente: adiar nao perde nada.
    if (!fence.threadsClear) {
        return;
    }

    // Ancora da base = town do 1o char valido (padrao das POCs).
    Character* anchor = 0;
    {
        lektor<Character*>& chars = pl->playerCharacters;
        uint32_t n = chars.size();
        if (n > GAR_MAX_CHARS) {
            n = GAR_MAX_CHARS;
        }
        for (uint32_t i = 0; i < n; ++i) {
            if (eligible(chars[i])) {
                anchor = chars[i];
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

    // ---- 1) Torres da base (completas: com uid; em obra ainda nao tem) ----
    Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
    std::vector<TurretSpot> spots;
    lektor<RootObject*> results;
    world->getObjectsWithinSphere(results, center, radius, BUILDING,
                                  LS_M0_MAX_RESULTS, 0);
    for (uint32_t i = 0; i < results.size()
                      && static_cast<int>(spots.size()) < GAR_MAX_TURRETS; ++i) {
        RootObject* o = results[i];
        if (o == 0) {
            continue;
        }
        Building* b = static_cast<Building*>(o);
        if (b->getBuildingClass() != BCTYPE_TURRET || b->getTown() != town) {
            continue;
        }
        UseableStuff* us = b->getUseableStuff();
        if (us == 0 || us->isBroken()) {
            continue;
        }
        TurretSpot ts;
        ts.b = b;
        if (!adapters::buildingComplete(b)) {
            continue; // em obra: sem guarnicao ainda
        }
        ts.uid = uidOf(b);
        if (!isDeclaredPost(ts.uid)) {
            continue; // o jogador declarou esta torre FORA da guarnicao
        }
        Ogre::Vector3 bp = b->getPosition();
        double dx = bp.x - center.x, dy = bp.y - center.y, dz = bp.z - center.z;
        ts.dist2 = dx * dx + dy * dy + dz * dz;
        spots.push_back(ts);
    }
    if (results.stuff != 0) {
        free(results.stuff);
        results.stuff = 0;
        results.count = 0;
        results.maxSize = 0;
    }
    if (spots.empty()) {
        g_posts.clear();
        g_leaving.clear();
        g_view = GarrisonView();
        g_view.known = true;
        g_view.observing = adapters::isObserving();
        g_view.orderWay = g_proof.variant + 1;
        g_view.orderProven = g_proof.proven;
        g_view.orderDead = g_proof.dead;
        if (throttle) {
            diag::log("GUARNICAO: nenhuma torre completa na base.");
            g_lastLog = g_round;
        }
        return;
    }
    std::sort(spots.begin(), spots.end(), SpotOrder());

    // ---- 2) Candidatos a guarda (sem cargos de producao/medico) ----
    Character* cand[GAR_MAX_CAND];
    int        candTurrets[GAR_MAX_CAND];
    int ncand = 0;
    {
        lektor<Character*>& chars = pl->playerCharacters;
        uint32_t n = chars.size();
        if (n > GAR_MAX_CHARS) {
            n = GAR_MAX_CHARS;
        }
        for (uint32_t i = 0; i < n && ncand < GAR_MAX_CAND; ++i) {
            Character* c = chars[i];
            if (!eligible(c)) {
                continue;
            }
            if (!core::mayWorkIn(c, core::AREA_DEFENSE)) {
                continue; // ADR-034: only residents, and only the roles
                          // Livre and Guarda (a hauler is never a guard)
            }
            if (!core::patrolOfHand(hand(c)).empty()) {
                continue; // on a round (glossary: Patrulha): the player
                          // took this guard out of the garrison
            }
            bool ok = false;
            int tc = 0;
            profileChar(c, ok, tc);
            if (!ok) {
                continue;
            }
            cand[ncand] = c;
            candTurrets[ncand] = tc;
            ++ncand;
        }
    }

    // ---- 3) The post by order; the fixed job only when no way of giving
    //         the order worked in this world ----
    if (!g_proof.dead) {
        orderRound(world, mode, fence, pl, spots, cand, candTurrets, ncand,
                   center, radius);
        return;
    }
    if (!g_deadLogged) {
        g_deadLogged = true;
        diag::milestone("GUARNICAO: a ordem por rodada nao funcionou neste "
                        "mundo -- as torres voltam a ser guarnecidas com o "
                        "cargo fixo do jogo");
    }
    legacyFill(mode, fence, pl, spots, cand, candTurrets, ncand, throttle);
    {
        GarrisonView view;
        view.known = true;
        view.observing = adapters::isObserving();
        view.turrets = static_cast<int>(spots.size());
        for (size_t si = 0; si < spots.size(); ++si) {
            bool job = false;
            lektor<Character*>& allc = pl->playerCharacters;
            uint32_t na = allc.size();
            if (na > GAR_MAX_CHARS) {
                na = GAR_MAX_CHARS;
            }
            for (uint32_t w = 0; w < na && !job; ++w) {
                Character* c = allc[w];
                job = c != 0 && !c->isDead()
                    && hasTurretCargoFor(c, spots[si].uid);
            }
            if (job) {
                ++view.fixedJobs;
            } else {
                ++view.unmanned;
            }
        }
        view.orderWay = g_proof.variant + 1;
        view.orderDead = true;
        g_view = view;
    }
}

void garrisonForgetWorld() {
    g_round = 0;
    g_lastLog = 0;
    g_posts.clear();
    g_leaving.clear();
    g_blocked.clear();
    g_proof = domain::OrderProof();
    for (int i = 0; i < domain::TRAIN_ORDER_VARIANTS; ++i) {
        g_wayTried[i] = false;
    }
    g_deadLogged = false;
    g_tookTestJob = false;
    g_leaveDead = false;
    g_summary.clear();
    g_view = GarrisonView();
}

const GarrisonView& garrisonView() {
    return g_view;
}

bool garrisonHolds(const std::string& guardKey) {
    for (std::map<std::string, Post>::const_iterator it = g_posts.begin();
         it != g_posts.end(); ++it) {
        if (it->second.guardKey == guardKey) {
            return true;
        }
    }
    return false;
}

} // namespace features
} // namespace ls
