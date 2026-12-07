// Living Settlements -- features/Logistics.cpp
// LOGISTICS AS REQUESTS (ADR-040). ASCII only.
//
// Every need of a station becomes a request in domain/Requests; the chain
// there says how it is fulfilled. This file is the part that touches the
// game: it reads the base into BaseFacts, runs the trips that the chain asks
// for and publishes the view the menu shows.
//
// The trip itself (walk to the source, scripted pick up, walk to the storage,
// scripted delivery, with conservation counted at both ends) is the code
// proved in the game before this rewrite and is unchanged: processPlan,
// scriptedTransfer, the leg stall rules.
//
// Verified symbols (KenshiLib Include):
//   Character::setDestination (through OrderEmitter::emitPreposition)
//   Character::getInventory / getTotalCarryWeight           Character.h
//   Inventory::getAllItems / removeItemDontDestroy_returnsItem / addItem /
//     hasRoomForItem                                        Inventory.h
//   Item::quantity / getItemWeightSingle / data             Item.h
//   StorageBuilding::getResourcesNeededBecauseEmpty :68,
//     getResourcesNeededBecauseNotFull :70, getConsumtionItems :82,
//     ConsumptionItem::amount :40 / maxCapacity :42 / item :43
//   ProductionBuilding::productionState :134, getItemsWeWantRidOf :125,
//     getNumConsumtionItems :128
//   UseableStuff::currentOperators :169, isBroken :87, getInventory :51
// Orders are written only through OrderEmitter. The scripted transfer runs
// whole in one tick with the write fence open and the thread queues clear.
#include "features/Logistics.h"
#include "features/Houses.h"   // houseOfBuilding
#include "core/RunSwitches.h"
#include "core/Roster.h"
#include "core/Diagnostics.h"
#include "core/Territory.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "core/Proposals.h"
#include "adapters/OrderEmitter.h"
#include "adapters/BuildingKey.h"
#include "domain/Debouncer.h"
#include "domain/ReservationManager.h"
#include "domain/Requests.h"
#include "domain/HaulPolicy.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/CharBody.h>
#include <kenshi/CharStats.h>
#include <kenshi/MedicalSystem.h>
#include <kenshi/Tasker.h>
#include <kenshi/Town.h>
#include <kenshi/InstanceID.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Building/UseableStuff.h>
#include <kenshi/Building/ProductionBuilding.h>
#include <kenshi/Inventory.h>
#include <kenshi/Item.h>
#include <kenshi/GameData.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <ogre/OgreVector3.h>

#include <cstdint>
#include <cstdlib>   // free()
#include <string>
#include <vector>
#include <map>
#include <set>
#include <sstream>

namespace ls {
namespace features {

namespace {
// ---- Caps duros (guardrail do hang) e parametros da v1 ----
static const uint32_t HAUL_MAX_CHARS        = 512;
static const int      HAUL_MAX_ITEM_SCAN    = 512;  // itens varridos por inventario
static const int      HAUL_MAX_STACK_MOVES  = 16;   // stacks movidos por transferencia
static const int      HAUL_BATCH_MAX        = 10;   // REQ-LOG-004: lote seguro (unidades)
static const double   HAUL_MAX_LOAD_RATIO   = 0.80; // nunca lotar o inventario (deadlock
                                                    // de fome reportado pelo dono)
// Arriving: domain::tripArrived (domain/HaulPolicy.h), in units of the
// game. Until 0.7.1 this was 12 units (1.2 m) from the centre of the
// building and no trip finished.
                                                    // do predio. Evidencia 27/07: fazenda
                                                    // grande deixou o carregador a 6.4m e
                                                    // o limiar de 6m nao disparou a coleta
                                                    // (dist2=41.8 > 36) -- o char para na
                                                    // BORDA, o centro fica longe.
// Timeout por perna e por PROGRESSO, nao por tempo fixo: bases grandes tem
// caminhadas de >1500m (evidencia 17/07: haul abortava a meio caminho com o
// carregador ainda andando). So aborta se PARAR de se aproximar (pathing
// travado) por N rodadas; um teto absoluto generoso e o ultimo backstop.
static const unsigned long HAUL_LEG_STALL_MAX = 9;   // rodadas SEM progresso -> travado
static const unsigned long HAUL_LEG_HARD_CAP  = 120; // teto absoluto por perna (~20min)
static const double        HAUL_PROGRESS_EPS  = 25.0;// dist2 tem que cair ao menos isto
static const unsigned long HAUL_REEMIT_EVERY  = 6;  // re-emitir destino a cada N rodadas
static const int           HAUL_MAX_REEMITS   = 6;
static const unsigned long HAUL_FAIL_COOLDOWN = 30; // rodadas ate re-tentar a mesma tarefa
static const unsigned long HAUL_DONE_COOLDOWN = 6;  // pos-sucesso: deixa o estoque assentar
// Lease LONGO + renovado a cada rodada ativa (touch): a reserva nunca expira
// enquanto o haul avanca; expire() so recolhe orfaos que ninguem renova.
static const double        HAUL_LEASE_HOURS   = 48.0;
static const int           HAUL_MAX_DEMANDS   = 16; // pares (estacao,item) avaliados/rodada

// ---- Plano do haul: SO ids estaveis (uid/nome/stringID) e floats. NENHUM
// ponteiro do jogo vive aqui (save-agnostico; re-resolucao a cada tick). ----
enum HaulPhase { HP_GO_SRC = 0, HP_GO_DST };

struct HaulPlan {
    bool        active;
    int         phase;          // HaulPhase
    std::string itemSid;        // GameData::stringID (identidade + procedencia)
    std::string itemName;       // rotulo humano (log)
    std::string srcUid, srcName;
    std::string dstUid, dstName;
    std::string demandUid, demandName; // estacao faminta que motivou (pull)
    hand        haulerHand;     // IDENTIDADE do carregador (ADR-015: referencia
                                // fraca do proprio jogo, index+serial). Nome NAO
                                // identifica: roster grande tem "Hive 23" em
                                // dobro (bug real 17/07: plano escolheu o de
                                // perto, rastreio re-resolvia o gemeo a 2km)
    std::string haulerName;     // so p/ log
    float       srcX, srcY, srcZ;
    float       dstX, dstY, dstZ;
    int         batch;          // unidades alvo desta viagem
    int         pickedUp;       // unidades a bordo (contadas na coleta)
    unsigned long legStart;     // rodada em que a perna comecou (teto absoluto)
    double        legBestDist2; // menor dist2 ja visto nesta perna (-1 = novo)
    unsigned long legStall;     // rodadas consecutivas SEM aproximar
    int         reEmits;
    bool        topup;          // viagem de REPOSICAO (banda), nao de falta critica
    unsigned long seq;          // numero da viagem (logs; multi-viagem)
    std::string owner;          // dono logico das reservas ("haul:<seq>")
    int         requestId;      // request of the book this trip serves
    std::string srcHand;        // source outside the town (a natural vein):
                                // the text of its hand; "" = find by uid
    bool        drain;          // Escoamento (glossary): no request behind it
    bool        direct;         // Entrega direta: the destination is the
                                // station that asked, not a storage
    bool        unload;         // a load left with the carrier goes to a
                                // storage (no source leg)
    int         unloadFails;    // of an unload trip: the ones before it
    HaulPlan() : active(false), phase(HP_GO_SRC),
                 srcX(0), srcY(0), srcZ(0), dstX(0), dstY(0), dstZ(0),
                 batch(0), pickedUp(0), legStart(0), legBestDist2(-1.0),
                 legStall(0), reEmits(0), topup(false), seq(0), requestId(0),
                 drain(false), direct(false), unload(false), unloadFails(0) {}
};

// A load that stayed in a carrier's inventory when a trip ended early. The
// mod takes it to a storage as soon as that carrier is free.
struct Stranded {
    hand        h;
    std::string name;       // the carrier, for the log
    std::string sid;
    std::string itemName;
    int         qty;
    std::string avoidUid;   // the destination that refused it
    int         fails;      // unload trips of this load that failed in a row
    unsigned long retryAt;  // round before which no unload trip is planned
    Stranded() : qty(0), fails(0), retryAt(0) {}
};
static const size_t HAUL_MAX_STRANDED = 16;
// Unload trips of one load that may fail in a row before the mod leaves the
// load with the carrier for the player.
static const int HAUL_UNLOAD_MAX_FAILS = 3;
// Rounds a station that refused a direct delivery is not tried again.
static const unsigned long HAUL_NO_DIRECT_ROUNDS = 60;

// Up to N trips at the same time, one carrier each. Reservations (owner
// "haul:<seq>") keep source, storage and carrier apart between trips.
static const int HAUL_MAX_ACTIVE = 3;
HaulPlan      g_plans[HAUL_MAX_ACTIVE];
static const int HAUL_BLOCKED_MAX = 4;       // "output full" notices per round
static const int HAUL_ORPHAN_LINE_MAX = 3;   // "post missing" notices per round
static const int HAUL_BLOCKED_DEBOUNCE = 3;  // rounds in a row before the notice
static const int HAUL_NOTICE_MAX = 8;
static const int HAUL_MAX_NEEDS = 96;        // needs read per round
static const int HAUL_PROPOSALS_PER_ROUND = 3;
unsigned long g_round = 0;
unsigned long g_lastLog = 0;
unsigned long g_seq = 0;
bool          g_disabled = false;   // conservation violated: off for the session
double        g_lastNow = -1.0;     // the game clock went back = load
ls::domain::ReservationManager g_res;
ls::domain::RequestBook        g_book;
bool          g_bookReady = false;
// Posts no building of this world matches (rebuilt every round): nobody is
// sent to wait on empty ground.
std::set<std::string> g_orphanPosts;
// Sources that do not go down when units are taken (resource nodes of mods):
// gathering there is production work, not transport.
std::set<std::string> g_regenSources;
// Escoamento: producer -> round before which it is not tried again.
std::map<std::string, unsigned long> g_drainRetry;
// Stations that did not take an input straight from a carrier -> round
// before which they are not tried again.
std::map<std::string, unsigned long> g_noDirect;
std::vector<Stranded> g_stranded;
// What the log said last about product standing with no storage for it.
std::string g_drainNoRoomLogged;
// A vein (a producer the game gives no "full" state for): the units of its
// product, and the round they were first seen at that number.
struct StillMemo {
    int           units;
    unsigned long since;
};
std::map<std::string, StillMemo> g_still;
ls::domain::Debouncer g_blockedDeb(HAUL_BLOCKED_DEBOUNCE);
std::vector<LogisticsNotice> g_notices;
LogisticsView g_view;
// Last state logged per request id (the log tells every change once).
std::map<int, int> g_loggedState;
unsigned long g_loggedEnded = 0;

void addNotice(int kind, const std::string& a, const std::string& b, int n) {
    if (static_cast<int>(g_notices.size()) >= HAUL_NOTICE_MAX) {
        return;
    }
    LogisticsNotice x;
    x.kind = kind;
    x.a = a;
    x.b = b;
    x.n = n;
    g_notices.push_back(x);
}

void bookInit() {
    if (g_bookReady) {
        return;
    }
    ls::domain::RequestConfig cfg;
    cfg.batchMax = HAUL_BATCH_MAX;
    cfg.failRetryRounds = HAUL_FAIL_COOLDOWN;
    cfg.settleRounds = HAUL_DONE_COOLDOWN;
    g_book.setConfig(cfg);
    g_bookReady = true;
}

bool eligible(Character* c) {
    return c != 0 && c->isAnimal() == 0 && !c->isDead() && !c->isUnconcious()
        && c->canTakePlayerOrdersAtThisTime();
}

int activePlanCount() {
    int n = 0;
    for (int i = 0; i < HAUL_MAX_ACTIVE; ++i) {
        if (g_plans[i].active) {
            ++n;
        }
    }
    return n;
}

std::string taskKeyOf(const std::string& demandUid, const std::string& sid);

// O char e o carregador de alguma viagem ativa? (nunca redespachar/mexer)
bool porterOnTrip(Character* c) {
    if (c == 0) {
        return false;
    }
    for (int i = 0; i < HAUL_MAX_ACTIVE; ++i) {
        if (g_plans[i].active && g_plans[i].haulerHand.isValid()
            && g_plans[i].haulerHand.getCharacter() == c) {
            return true;
        }
    }
    return false;
}

// Why a carrier cannot take a trip now. allowJobs: outside "Agindo" the mod
// does not strip jobs by itself, so a carrier that still has jobs counts as
// free there (the jobs go when the player approves the trip).
int carrierStatusOf(PlayerInterface* pl, Character* c, bool allowJobs) {
    if (c == 0 || c->isDead() || c->isUnconcious()
        || !c->canTakePlayerOrdersAtThisTime()) {
        return CARRIER_DOWN;
    }
    if (porterOnTrip(c)) {
        return CARRIER_ON_TRIP;
    }
    if (!allowJobs && c->getPermajobCount() != 0) {
        return CARRIER_HAS_JOBS;   // the native AI would fight the whole trip
    }
    if (pl != 0) {
        hand sel = pl->selectedCharacter;
        if (sel.isValid() && sel.getCharacter() == c) {
            return CARRIER_SELECTED;
        }
    }
    CharBody* body = c->getBody();
    if (body != 0) {
        Tasker* action = body->getCurrentAction();
        if (action != 0
            && static_cast<int>(action->priority) >= static_cast<int>(TP_OBEDIENCE)) {
            return CARRIER_ORDERED;   // a direct order of the player is sacred
        }
    }
    MedicalSystem* med = c->getMedical();
    if (med != 0 && med->isReallyHungry()) {
        return CARRIER_HUNGRY;
    }
    return CARRIER_FREE;
}

// A carrier is a resident with the role Carregador (ADR-034, glossary).
bool isCarrier(Character* c) {
    return c != 0 && c->isAnimal() == 0 && core::isPorter(c)
        && core::isResident(c);
}

bool porterAvailable(PlayerInterface* pl, Character* c, bool allowJobs) {
    return eligible(c) && isCarrier(c)
        && carrierStatusOf(pl, c, allowJobs) == CARRIER_FREE;
}

const char* carrierStatusLog(int s) {
    switch (s) {
        case CARRIER_FREE:     return "livre";
        case CARRIER_ON_TRIP:  return "em viagem";
        case CARRIER_HAS_JOBS: return "ainda com cargos";
        case CARRIER_SELECTED: return "selecionado por voce";
        case CARRIER_ORDERED:  return "sob ordem direta sua";
        case CARRIER_HUNGRY:   return "faminto";
        default:               return "caido/sem ordens";
    }
}

// The key of a building: its uid, or its position when the game gave it
// none (buildings the player put up in a new game). adapters/BuildingKey.h.
std::string uidOf(Building* b) {
    return adapters::buildingKey(b);
}

double dist2(const Ogre::Vector3& a, const Ogre::Vector3& b);

// DEDICAR CARREGADORES (fix 17/07 "todos ocupados demais"): declarar
// carregador tirava-o dos cargos NOVOS (orquestrador/guarnicao/medico) mas
// os cargos ANTIGOS da campanha ficavam -> o carregador seguia operando
// maquina, nunca ociava, nunca ia ao posto. Um carregador e papel DEDICADO:
// aqui limpamos os permajobs dele (atras da cerca, capado). Reversivel: ao
// des-declarar, o orquestrador pode reempregar. Nunca mexe no carregador da
// viagem ativa. Idempotente (nada a fazer quando ja limpo).
void dedicatePorters(GameWorld* world, PlayerInterface* pl,
                     core::CoordMode mode, const core::WriteFence& fence) {
    static const int DED_MAX_EMIT  = 8;  // remocoes por rodada (todos os carreg.)
    static const int DED_MAX_SLOTS = 64; // guarda por char
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > HAUL_MAX_CHARS) {
        n = HAUL_MAX_CHARS;
    }
    int emitted = 0;
    for (uint32_t i = 0; i < n && emitted < DED_MAX_EMIT; ++i) {
        Character* c = chars[i];
        if (c == 0 || !core::isPorter(c) || !eligible(c)) {
            continue;
        }
        if (!core::isResident(c)) {
            continue; // ADR-034: the mod only gives jobs to residents
        }
        if (porterOnTrip(c)) {
            continue; // nao mexer em quem esta em viagem
        }
        if (c->getPermajobCount() <= 0) {
            continue; // ja dedicado (sem cargos)
        }
        int removed = 0, guard = 0;
        while (c->getPermajobCount() > 0 && guard < DED_MAX_SLOTS
               && emitted < DED_MAX_EMIT) {
            if (adapters::emitRemovePermajob(mode, fence, c, 0)
                    != adapters::EMIT_OK) {
                break;
            }
            ++removed; ++emitted; ++guard;
        }
        if (removed > 0) {
            std::ostringstream s;
            s << "CARREGADOR dedicado: \"" << c->getName() << "\" liberou "
              << removed << " cargo(s) de producao -- agora e so transporte "
              << "(volta ao posto quando ocioso).";
            diag::milestone(s.str());
        }
    }
}

// IDLE-RETURN (decisao do dono 17/07): carregador ocioso volta ao POSTO
// atribuido e espera -> fica pre-posicionado (e "livre mais perto da fonte"
// ja escolhe o posto certo). So mexe em quem esta OCIOSO e LONGE do posto;
// nunca no carregador da viagem ativa, nem sob ordem sua. Cap por rodada.
void returnIdlePortersToPosts(GameWorld* world, PlayerInterface* pl,
                              core::CoordMode mode, const core::WriteFence& fence) {
    static const int  RET_MAX_EMIT = 3;
    // At the post already: not sent again. In units of the game (6 m);
    // until 0.7.1 this was 8 units (0.8 m) and an idle carrier standing
    // beside the post was sent to its centre again every round.
    static const float RET_AT_POST_M =
        static_cast<float>(ls::domain::HAUL_ARRIVE_UNITS);
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > HAUL_MAX_CHARS) {
        n = HAUL_MAX_CHARS;
    }
    int emitted = 0;
    for (uint32_t i = 0; i < n && emitted < RET_MAX_EMIT; ++i) {
        Character* c = chars[i];
        if (c == 0 || !core::isPorter(c) || !eligible(c)) {
            continue;
        }
        if (!core::isResident(c)) {
            continue; // ADR-034: the mod only gives jobs to residents
        }
        // Nunca um carregador em viagem ativa.
        if (porterOnTrip(c)) {
            continue;
        }
        // Autoridade do jogador e sagrada.
        hand sel = pl->selectedCharacter;
        if (sel.isValid() && sel.getCharacter() == c) {
            continue;
        }
        CharBody* body = c->getBody();
        if (body == 0 || !body->isIdle()) {
            continue; // so quem esta parado (quem ja anda p/ casa nao e ocioso)
        }
        Tasker* action = body->getCurrentAction();
        if (action != 0
            && static_cast<int>(action->priority) >= static_cast<int>(TP_OBEDIENCE)) {
            continue;
        }
        float px, py, pz;
        if (!core::porterPostPos(hand(c), px, py, pz)) {
            continue; // sem posto atribuido: fica onde esta
        }
        if (g_orphanPosts.count(core::porterPostKey(hand(c))) != 0) {
            continue; // posto nao existe NESTE mundo: avisado no quadro;
                      // ninguem espera em terreno vazio (dir.20)
        }
        Ogre::Vector3 post(px, py, pz);
        if (dist2(c->getPosition(), post)
                <= static_cast<double>(RET_AT_POST_M) * RET_AT_POST_M) {
            continue; // ja no posto
        }
        if (adapters::emitPreposition(mode, fence, c, post) == adapters::EMIT_OK) {
            ++emitted;
        }
    }
    if (emitted > 0) {
        std::ostringstream s;
        s << "POSTO: " << emitted << " carregador(es) ocioso(s) enviado(s) de "
          << "volta ao posto (pre-posicionamento).";
        diag::milestone(s.str());
    }
}

double dist2(const Ogre::Vector3& a, const Ogre::Vector3& b) {
    double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

bool isStorageFunction(BuildingFunction fn) {
    return fn == BF_RESOURCE_STORAGE || fn == BF_GENERAL_STORAGE;
}

// Procedencia/identidade de item = stringID do GameData (compat por origem,
// I-31/I-32: funcao e id, nunca nome). Padrao provado na Poc026.
std::string sidOf(Item* it) {
    if (it == 0 || it->data == 0) {
        return std::string();
    }
    return it->data->stringID;
}

// Conta UNIDADES do item (por stringID) num inventario: soma Item::quantity
// [V, Item.h 0x12C] sobre getAllItems() [V, Inventory.h:227 -- referencia ao
// membro, NAO liberar]. Cap duro no scan.
int countBySid(Inventory* inv, const std::string& sid) {
    if (inv == 0 || sid.empty()) {
        return 0;
    }
    const lektor<Item*>& all = inv->getAllItems();
    uint32_t n = all.size();
    if (n > HAUL_MAX_ITEM_SCAN) {
        n = HAUL_MAX_ITEM_SCAN;
    }
    int total = 0;
    for (uint32_t i = 0; i < n; ++i) {
        Item* it = all[i];
        if (it != 0 && sidOf(it) == sid) {
            int q = it->quantity;
            total += (q > 0 ? q : 0);
        }
    }
    return total;
}

// Primeiro stack do item (por stringID) num inventario; 0 se ausente.
Item* findStackBySid(Inventory* inv, const std::string& sid) {
    if (inv == 0 || sid.empty()) {
        return 0;
    }
    const lektor<Item*>& all = inv->getAllItems();
    uint32_t n = all.size();
    if (n > HAUL_MAX_ITEM_SCAN) {
        n = HAUL_MAX_ITEM_SCAN;
    }
    for (uint32_t i = 0; i < n; ++i) {
        Item* it = all[i];
        if (it != 0 && sidOf(it) == sid && it->quantity > 0) {
            return it;
        }
    }
    return 0;
}

// Re-resolve um predio da base por uid (tick-scoped; NUNCA cacheado).
Building* buildingByUid(GameWorld* world, TownBase* town, const std::string& uid) {
    if (uid.empty()) {
        return 0;
    }
    Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
    Building* found = 0;
    lektor<RootObject*> results;
    world->getObjectsWithinSphere(results, center, radius, BUILDING,
                                  LS_M0_MAX_RESULTS, 0);
    for (uint32_t i = 0; i < results.size(); ++i) {
        RootObject* o = results[i];
        if (o == 0) {
            continue;
        }
        Building* b = static_cast<Building*>(o);
        if (b->getTown() == town && uidOf(b) == uid) {
            found = b;
            break;
        }
    }
    if (results.stuff != 0) {
        free(results.stuff);
        results.stuff = 0;
        results.count = 0;
        results.maxSize = 0;
    }
    return found;
}

std::string taskKeyOf(const std::string& demandUid, const std::string& sid) {
    return demandUid + "|" + sid;
}

// True while a station that refused a direct delivery is not tried again.
bool directBanned(const std::string& uid) {
    std::map<std::string, unsigned long>::iterator it = g_noDirect.find(uid);
    if (it == g_noDirect.end()) {
        return false;
    }
    if (g_round < it->second) {
        return true;
    }
    g_noDirect.erase(it);
    return false;
}

// A load stayed with the carrier: remembered, and taken to a storage when
// that carrier is free (planUnload). When it is an unload trip that failed,
// the next one waits, and after HAUL_UNLOAD_MAX_FAILS the load is left for
// the player.
void noteStranded(const HaulPlan& p, int qty, const std::string& avoidUid) {
    if (qty <= 0 || !p.haulerHand.isValid()) {
        return;
    }
    const int fails = p.unload ? p.unloadFails + 1 : 0;
    if (fails >= HAUL_UNLOAD_MAX_FAILS) {
        std::ostringstream s;
        s << "DESCARGA: " << fails << " tentativas de levar " << qty << "x \""
          << p.itemName << "\" de \"" << p.haulerName << "\" a um deposito "
          << "falharam -- a carga fica com ele; descarregue a mao.";
        diag::milestone(s.str());
        return;
    }
    const unsigned long retryAt = p.unload ? g_round + HAUL_FAIL_COOLDOWN : 0;
    for (size_t i = 0; i < g_stranded.size(); ++i) {
        if (g_stranded[i].h == p.haulerHand && g_stranded[i].sid == p.itemSid) {
            g_stranded[i].qty += qty;
            g_stranded[i].avoidUid = avoidUid;
            if (fails > g_stranded[i].fails) {
                g_stranded[i].fails = fails;
            }
            if (retryAt > g_stranded[i].retryAt) {
                g_stranded[i].retryAt = retryAt;
            }
            return;
        }
    }
    if (g_stranded.size() >= HAUL_MAX_STRANDED) {
        return;
    }
    Stranded x;
    x.h = p.haulerHand;
    x.name = p.haulerName;
    x.sid = p.itemSid;
    x.itemName = p.itemName;
    x.qty = qty;
    x.avoidUid = avoidUid;
    x.fails = fails;
    x.retryAt = retryAt;
    g_stranded.push_back(x);
}

// An end state frees everything (a failure never leaves a reservation
// behind). cooldownKey empty = nobody's fault (the player took the carrier):
// the request goes back to the chain with no penalty.
void abortHaul(HaulPlan& g_plan, const std::string& reason,
               const std::string& cooldownKey) {
    if (!g_plan.owner.empty()) {
        g_res.releaseOwner(g_plan.owner);
    }
    if (g_plan.drain && !cooldownKey.empty()) {
        g_drainRetry[g_plan.srcUid] = g_round + HAUL_FAIL_COOLDOWN;
    }
    bool ended = false;
    if (g_plan.requestId != 0) {
        if (cooldownKey.empty()) {
            g_book.tripReleased(g_plan.requestId, g_round);
        } else {
            ended = g_book.tripFailed(g_plan.requestId, g_round);
        }
    }
    std::ostringstream s;
    s << "HAUL #" << g_plan.seq << " ABORTADO (" << reason << "): \"" << g_plan.itemName
      << "\" " << g_plan.srcName << " -> " << g_plan.dstName
      << " carregador=\"" << g_plan.haulerName << "\" pedido #" << g_plan.requestId;
    if (g_plan.pickedUp > 0) {
        s << " | " << g_plan.pickedUp << " unidade(s) de \"" << g_plan.itemName
          << "\" ficam NO INVENTARIO dele -- se morto, recupere no corpo; se "
          << "vivo, o mod leva a um deposito quando ele estiver livre";
        addNotice(NOTICE_CARGO_WITH, g_plan.haulerName, g_plan.itemName,
                  g_plan.pickedUp);
        // A destination the carrier could not reach is not tried first
        // next time (cooldownKey empty = the player took him: no fault).
        noteStranded(g_plan, g_plan.pickedUp,
                     cooldownKey.empty() ? std::string() : g_plan.dstUid);
    }
    s << " -- reservas liberadas"
      << (cooldownKey.empty() ? "; o pedido volta para a fila sem espera."
                              : "; o pedido espera antes de tentar de novo.");
    diag::milestone(s.str());
    if (ended) {
        std::ostringstream e;
        e << "PEDIDO #" << g_plan.requestId << " IMPOSSIVEL: "
          << g_book.config().maxTripFailures << " viagens falharam seguidas ("
          << g_plan.itemName << " para " << g_plan.demandName
          << ") -- o mod desiste por um tempo.";
        diag::milestone(e.str());
    }
    g_plan = HaulPlan();
}

void publishView(bool running);

// Conservation violated: free EVERY trip and reservation before the feature
// dies for the session, and end the requests with the reason.
void disableHauling() {
    for (int i = 0; i < HAUL_MAX_ACTIVE; ++i) {
        if (g_plans[i].active) {
            if (!g_plans[i].owner.empty()) {
                g_res.releaseOwner(g_plans[i].owner);
            }
            if (g_plans[i].pickedUp > 0) {
                diag::milestone("HAUL: viagem encerrada pelo desligamento; a "
                                "carga fica com \"" + g_plans[i].haulerName
                                + "\" (dentro de inventario; nada se perde).");
                addNotice(NOTICE_CARGO_WITH, g_plans[i].haulerName,
                          g_plans[i].itemName, g_plans[i].pickedUp);
            }
            if (g_plans[i].requestId != 0) {
                g_book.tripReleased(g_plans[i].requestId, g_round);
            }
            g_plans[i] = HaulPlan();
        }
    }
    g_res.clear();
    g_book.cancelAll(ls::domain::RR_TURNED_OFF, g_round);
    g_disabled = true;
}

// Cold reset (load, rollback, lifecycle): everything is derived again from
// zero. An intention does not survive the world changing under it.
void coldReset(const char* why) {
    if (activePlanCount() > 0 || g_res.leaseCount() > 0
        || !g_book.open().empty()) {
        std::ostringstream s;
        s << "HAUL: reset frio (" << why << ") -- viagens, reservas e pedidos "
          << "descartados; tudo e lido de novo na proxima rodada.";
        diag::milestone(s.str());
    }
    for (int i = 0; i < HAUL_MAX_ACTIVE; ++i) {
        g_plans[i] = HaulPlan();
    }
    g_res.clear();
    g_book.clear();
    g_loggedState.clear();
    g_loggedEnded = 0;
    g_orphanPosts.clear();
    g_notices.clear();
    g_drainRetry.clear();
    g_noDirect.clear();
    g_stranded.clear();
    g_drainNoRoomLogged.clear();
    g_still.clear();
    // A one-shot click belongs to the world it was clicked in.
    core::runSwitchesMutable().haulOnce = false;
    publishView(false);
}

// ---- Transferencia scriptada (RISK-013): move ate `want` unidades de
// `sid` de src para dst, num UNICO tick. Devolve quantas unidades moveu.
// REGRA DE OURO: um Item* removido NUNCA fica solto -- ou entra no destino,
// ou VOLTA para a origem (dropOnFail=true na devolucao como ultima linha de
// defesa: chao conserva, destruir nunca). weightGuard: respeita a folga de
// carga de quem recebe (so faz sentido quando o destino e um personagem). ----
int scriptedTransfer(Inventory* src, Inventory* dst, const std::string& sid,
                     int want, Character* weightGuard) {
    if (src == 0 || dst == 0 || want <= 0) {
        return 0;
    }
    double carryNow = 0.0, carryMax = 0.0;
    if (weightGuard != 0) {
        carryNow = weightGuard->getTotalCarryWeight();
        CharStats* st = weightGuard->getStats();
        if (st != 0) {
            carryMax = st->getStat(_MaxCarryWeight, false);
        }
    }
    int moved = 0;
    for (int guard = 0; guard < HAUL_MAX_STACK_MOVES && moved < want; ++guard) {
        Item* it = findStackBySid(src, sid);
        if (it == 0) {
            break; // origem esgotou
        }
        int take = it->quantity;
        if (take > want - moved) {
            take = want - moved;
        }
        // REQ-LOG-004 / anti-deadlock: nunca passar da fracao segura de carga.
        if (weightGuard != 0 && carryMax > 0.0) {
            double unit = static_cast<double>(it->getItemWeightSingle());
            if (unit > 0.0) {
                double room = carryMax * HAUL_MAX_LOAD_RATIO - carryNow;
                int fit = static_cast<int>(room / unit);
                if (fit < take) {
                    take = fit;
                }
                if (take <= 0) {
                    break; // sem folga de peso: lote encerra aqui
                }
                carryNow += unit * static_cast<double>(take);
            }
        }
        if (take <= 0) {
            break;
        }
        // removeItemDontDestroy_returnsItem [V Inventory.h:172]: tira `take`
        // do stack sem destruir; returnCopyIfSomeLeft=true garante um Item*
        // representando o que saiu mesmo em remocao parcial.
        int srcQ0 = countBySid(src, sid);          // fonte ANTES deste remove
        Item* removed = src->removeItemDontDestroy_returnsItem(it, take, true);
        if (removed == 0) {
            break; // nada saiu -> nada a devolver; para o lote
        }
        // QUANTIDADE AUTORITATIVA = o que REALMENTE saiu da fonte (medido),
        // NAO removed->quantity: in-game 28/07 esse campo veio com a qtd do
        // STACK ORIGINAL, nao do `take`, criando unidades (fonte 83->78 mas
        // carregador 0->9 = +4 do nada). Medir o delta real fecha o furo nas
        // DUAS pontas (a adicao no destino E a devolucao a origem).
        int srcDelta = srcQ0 - countBySid(src, sid);
        int got = srcDelta > 0 ? srcDelta : take;  // fallback: o pedido
        {
            // Diagnostico ate CONFIRM-HAUL fechar: se remQty != srcReal, e o
            // campo do item mentindo; se inHaul (quadro externo) != soma dos
            // add, e o addItem ignorando o parametro de quantidade.
            std::ostringstream d;
            d << "HAUL xfer#" << guard << ": take=" << take << " remQty="
              << removed->quantity << " srcReal=" << srcDelta << " -> add=" << got;
            diag::milestone(d.str());
        }
        // addItem [V Inventory.h:149] dropOnFail=false destroyOnFail=false:
        // falhou = item continua conosco -> DEVOLVER a origem (qtd real).
        if (!dst->addItem(removed, got, false, false)) {
            if (!src->addItem(removed, got, false, false)) {
                // Ultima linha de defesa: devolve com dropOnFail=true (o jogo
                // solta no chao junto a origem -- conservado, nunca destruido).
                src->addItem(removed, got, true, false);
                diag::error("HAUL: devolucao a origem falhou; item posto no "
                            "chao junto a fonte (conservado).");
            }
            break; // destino recusou (cheio/incompativel): lote encerra
        }
        moved += got;
    }
    return moved;
}

// Deposito TIPADO para o item: alguma secao com veryLimitedSlot NAO-vazio
// aceita este GameData -- e um armazem FEITO para ele (sinal de tipo valido
// mesmo com estoque zero, que e exatamente quando o carregador trabalha).
// getAllSections/getVeryLimitedSlot retornam REFERENCIA a membro (nao liberar);
// isLimitedSlotCompatible [V] Inventory.h:75. Cap duro no scan.
bool typedForItem(Inventory* inv, GameData* gd) {
    if (inv == 0 || gd == 0) {
        return false;
    }
    lektor<InventorySection*>& secs = inv->getAllSections();
    uint32_t n = secs.size();
    if (n > 32) {
        n = 32;
    }
    for (uint32_t i = 0; i < n; ++i) {
        InventorySection* s = secs[i];
        if (s != 0 && s->getVeryLimitedSlot().size() > 0
            && s->isLimitedSlotCompatible(gd)) {
            return true;
        }
    }
    return false;
}

// A estacao declara o item como excedente? (getItemsWeWantRidOf; padrao de
// leitura+free do SnapshotBuilder). Fonte com excedente e prioridade: tirar
// dali AJUDA o produtor; tirar do buffer de outro consumidor e ultimo caso
// (evidencia 16/07: v1 drenou a agua da fazenda de cactos p/ a de trigo).
bool declaresSurplus(Building* b, const std::string& sid) {
    ProductionBuilding* pb = b->getProductionBuilding();
    if (pb == 0) {
        return false;
    }
    bool found = false;
    lektor<GameData*> rid;
    pb->getItemsWeWantRidOf(rid, false);
    uint32_t nr = rid.size();
    if (nr > 64) {
        nr = 64; // cap duro (laco nativo)
    }
    for (uint32_t i = 0; i < nr; ++i) {
        GameData* gd = rid[i];
        if (gd != 0 && sid == gd->stringID) {
            found = true;
            break;
        }
    }
    if (rid.stuff != 0) {
        free(rid.stuff);
        rid.stuff = 0;
        rid.count = 0;
        rid.maxSize = 0;
    }
    return found;
}

// ---- The base, read once per round. Pointers are valid in this tick only. ----
struct ScanBuilding {
    Building*     b;
    std::string   uid, name;
    Ogre::Vector3 pos;
    bool          storage, broken;
    Inventory*    inv;
    ProductionBuilding* pb;
    std::set<std::string>      consumes;  // items this station uses as input
    std::map<std::string, int> units;     // wanted items it holds
    // Escoamento (glossary): what it makes and how much of it stands here.
    bool          outside;      // a natural vein, outside the town
    std::string   handText;     // of an outside building: the text of its hand
    std::string   productSid, productName;
    int           productUnits;
    bool          full;         // the game stopped it: output full
    int           operators;    // people working it now
    ScanBuilding() : b(0), pos(0.0f, 0.0f, 0.0f), storage(false), broken(false),
                     inv(0), pb(0), outside(false), productUnits(0),
                     full(false), operators(0) {}
};

struct BaseScan {
    lektor<RootObject*>              results;
    std::vector<ScanBuilding>        buildings;
    std::map<std::string, GameData*> itemGD;
    ls::domain::BaseFacts            facts;
};

void openScan(GameWorld* world, TownBase* town, BaseScan& scan) {
    Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
    world->getObjectsWithinSphere(scan.results, center, radius, BUILDING,
                                  LS_M0_MAX_RESULTS, 0);
}

void closeScan(BaseScan& scan) {
    if (scan.results.stuff != 0) {
        free(scan.results.stuff);
        scan.results.stuff = 0;
        scan.results.count = 0;
        scan.results.maxSize = 0;
    }
}

// What a station asks for: the game's own lists. "Empty" is the floor
// (critical); "not full" is the ceiling (top-up). The range comes from the
// input slot (ConsumptionItem amount / maxCapacity).
void readNeeds(ScanBuilding& sb, bool critical, BaseScan& scan) {
    lektor<GameData*> need;
    if (critical) {
        sb.pb->getResourcesNeededBecauseEmpty(need);
    } else {
        sb.pb->getResourcesNeededBecauseNotFull(need);
    }
    uint32_t nn = need.size();
    if (nn > 64) {
        nn = 64;
    }
    int nci = sb.pb->getNumConsumtionItems();
    if (nci < 0) {
        nci = 0;
    }
    if (nci > 64) {
        nci = 64;
    }
    for (uint32_t k = 0; k < nn; ++k) {
        GameData* gd = need[k];
        if (gd == 0
            || static_cast<int>(scan.facts.needs.size()) >= HAUL_MAX_NEEDS) {
            continue;
        }
        ls::domain::NeedFact n;
        n.ownerKey = sb.uid;
        n.ownerName = sb.name;
        n.itemKey = gd->stringID;
        n.itemName = gd->name;
        n.critical = critical;
        n.x = sb.pos.x; n.y = sb.pos.y; n.z = sb.pos.z;
        n.have = 0;
        n.ceiling = HAUL_BATCH_MAX;
        for (int ci = 0; ci < nci; ++ci) {
            StorageBuilding::ConsumptionItem* cit = sb.pb->getConsumtionItems(ci);
            if (cit != 0 && cit->item == gd) {
                n.have = static_cast<int>(cit->amount);
                n.ceiling = cit->maxCapacity;
                break;
            }
        }
        if (n.itemKey.empty()) {
            continue;
        }
        scan.itemGD[n.itemKey] = gd;
        scan.facts.needs.push_back(n);
    }
    if (need.stuff != 0) {
        free(need.stuff);
        need.stuff = 0;
        need.count = 0;
        need.maxSize = 0;
    }
}

void readScan(PlayerInterface* pl, TownBase* town, bool allowJobs, BaseScan& scan) {
    // ---- Pass 1: stations, what they ask for, what they make. ----
    for (uint32_t i = 0; i < scan.results.size(); ++i) {
        RootObject* o = scan.results[i];
        if (o == 0) {
            continue;
        }
        Building* b = static_cast<Building*>(o);
        if (b->getTown() != town) {
            continue;
        }
        ScanBuilding sb;
        sb.b = b;
        if (!adapters::buildingComplete(b)) {
            continue;   // still a construction site
        }
        sb.uid = uidOf(b);
        UseableStuff* us = b->getUseableStuff();
        if (us == 0) {
            continue;
        }
        sb.name = b->getName();
        sb.pos = b->getPosition();
        sb.storage = isStorageFunction(b->getSpecialFunction());
        sb.broken = us->isBroken();
        sb.inv = us->getInventory();
        sb.pb = b->getProductionBuilding();
        if (b->getSpecialFunction() == BF_MINE_NATURAL) {
            // The game's list of the town may drop a vein between rounds
            // (Staffing sees the same): a trip finds it by its hand.
            sb.handText = b->getHandle().toString();
        }
        scan.facts.owners.insert(sb.uid);
        if (sb.pb != 0) {
            int nci = sb.pb->getNumConsumtionItems();
            if (nci < 0) {
                nci = 0;
            }
            if (nci > 64) {
                nci = 64;
            }
            for (int ci = 0; ci < nci; ++ci) {
                StorageBuilding::ConsumptionItem* cit = sb.pb->getConsumtionItems(ci);
                if (cit != 0 && cit->item != 0) {
                    sb.consumes.insert(cit->item->stringID);
                }
            }
            // Critical needs of every station first; the top-ups come in a
            // second pass (below), so the cap on needs never hides an empty
            // input behind inputs that are merely not full.
            readNeeds(sb, true, scan);
            sb.full = sb.pb->productionState
                      == ProductionBuilding::PRODUCTION_FULL;
            sb.operators = static_cast<int>(us->currentOperators.size());
            GameData* prod = sb.pb->getProductionItemData();
            if (prod != 0) {
                sb.productSid = prod->stringID;
                sb.productName = prod->name;
                if (scan.itemGD.find(sb.productSid) == scan.itemGD.end()) {
                    scan.itemGD[sb.productSid] = prod;
                }
                ls::domain::ProducerFact p;
                p.key = sb.uid;
                p.name = sb.name;
                p.itemKey = prod->stringID;
                p.operators = static_cast<int>(us->currentOperators.size());
                p.starved = sb.pb->productionState
                            == ProductionBuilding::PRODUCTION_STARVED;
                p.hasInputs = nci > 0;
                scan.facts.producers.push_back(p);
            }
        }
        scan.buildings.push_back(sb);
    }

    // The natural veins the residents have a job of the mod at: they are
    // outside the town, so the scan above does not see them, and the ore
    // mined there has to come to the base somehow (glossary: Escoamento).
    {
        const std::vector<core::JobRecord> jobs = core::jobRecords();
        int veins = 0;
        for (size_t j = 0; j < jobs.size() && veins < 16; ++j) {
            if (jobs[j].area != core::AREA_WORK || jobs[j].subject.empty()) {
                continue;
            }
            hand vh;
            vh.fromString(jobs[j].subject);
            Building* b = vh.getBuilding();
            if (b == 0 || b->getSpecialFunction() != BF_MINE_NATURAL
                || !adapters::buildingComplete(b)) {
                continue;
            }
            UseableStuff* us = b->getUseableStuff();
            if (us == 0) {
                continue;
            }
            const std::string uid = uidOf(b);
            bool have = false;
            for (size_t k = 0; k < scan.buildings.size() && !have; ++k) {
                have = scan.buildings[k].uid == uid;
            }
            if (have) {
                continue;
            }
            ScanBuilding sb;
            sb.b = b;
            sb.uid = uid;
            sb.name = b->getName();
            sb.pos = b->getPosition();
            sb.broken = us->isBroken();
            sb.inv = us->getInventory();
            sb.pb = b->getProductionBuilding();
            sb.outside = true;
            sb.handText = jobs[j].subject;
            sb.operators = static_cast<int>(us->currentOperators.size());
            if (sb.pb != 0) {
                sb.full = sb.pb->productionState
                          == ProductionBuilding::PRODUCTION_FULL;
                GameData* prod = sb.pb->getProductionItemData();
                if (prod != 0) {
                    sb.productSid = prod->stringID;
                    sb.productName = prod->name;
                    if (scan.itemGD.find(sb.productSid) == scan.itemGD.end()) {
                        scan.itemGD[sb.productSid] = prod;
                    }
                }
            }
            scan.buildings.push_back(sb);
            ++veins;
        }
    }

    for (size_t bi = 0; bi < scan.buildings.size(); ++bi) {
        if (scan.buildings[bi].pb != 0 && !scan.buildings[bi].outside) {
            readNeeds(scan.buildings[bi], false, scan);
        }
    }

    // ---- Pass 2: where the wanted items are. ----
    std::set<std::string> wanted;
    for (size_t i = 0; i < scan.facts.needs.size(); ++i) {
        wanted.insert(scan.facts.needs[i].itemKey);
    }
    for (size_t bi = 0; bi < scan.buildings.size(); ++bi) {
        ScanBuilding& sb = scan.buildings[bi];
        if (sb.inv == 0) {
            continue;
        }
        const lektor<Item*>& all = sb.inv->getAllItems();
        uint32_t n = all.size();
        if (n > HAUL_MAX_ITEM_SCAN) {
            n = HAUL_MAX_ITEM_SCAN;
        }
        // A vein the game gives no "product" for: what lies in it is the
        // ore -- the item with the most units.
        // (handText: every natural vein has it, in the town or outside.)
        const bool guessProduct = !sb.storage && !sb.handText.empty()
            && sb.productSid.empty();
        std::map<std::string, int> lying;
        std::map<std::string, GameData*> lyingGD;
        for (uint32_t i = 0; i < n; ++i) {
            Item* it = all[i];
            if (it == 0 || it->quantity <= 0) {
                continue;
            }
            const std::string sid = sidOf(it);
            if (sid.empty()) {
                continue;
            }
            if (wanted.count(sid) != 0) {
                sb.units[sid] += it->quantity;
            }
            if (!sb.storage && !sb.productSid.empty()
                && sid == sb.productSid) {
                sb.productUnits += it->quantity;
            }
            if (guessProduct) {
                lying[sid] += it->quantity;
                lyingGD[sid] = it->data;
            }
        }
        if (guessProduct) {
            for (std::map<std::string, int>::iterator l = lying.begin();
                 l != lying.end(); ++l) {
                GameData* gd = lyingGD[l->first];
                if (gd != 0 && l->second > sb.productUnits) {
                    sb.productSid = l->first;
                    sb.productName = gd->name;
                    sb.productUnits = l->second;
                    if (scan.itemGD.find(l->first) == scan.itemGD.end()) {
                        scan.itemGD[l->first] = gd;
                    }
                }
            }
        }
        if (!sb.storage && sb.pb == 0) {
            // A vein keeps its ore in itself and stops when it is full, and
            // the game gives no "full" state for it: no room for one more
            // unit, or the same units standing there for a minute
            // (domain::standsStill).
            if (sb.productSid.empty() || sb.productUnits <= 0) {
                g_still.erase(sb.uid);
            } else {
                StillMemo& m = g_still[sb.uid];
                if (m.since == 0 || m.units != sb.productUnits) {
                    m.units = sb.productUnits;
                    m.since = g_round;
                }
                GameData* pgd = scan.itemGD[sb.productSid];
                sb.full = ls::domain::standsStill(sb.productUnits,
                                                  g_round - m.since)
                    || (pgd != 0 && !sb.inv->hasRoomForItem(pgd));
            }
        }
        if (sb.storage) {
            // A storage MADE FOR the item: the operator of the station
            // that asks fetches it there by itself. Any other storage (a
            // general one): nobody fetches from it, so what it keeps is a
            // source for a trip (glossary: Deposito do item, Deposito geral).
            for (std::map<std::string, int>::iterator u = sb.units.begin();
                 u != sb.units.end(); ++u) {
                GameData* gd = scan.itemGD[u->first];
                if (gd != 0 && typedForItem(sb.inv, gd)) {
                    scan.facts.inStorage[u->first] += u->second;
                    continue;
                }
                if (sb.broken) {
                    continue;
                }
                const std::string itemRes = "item:" + u->first + "@" + sb.uid;
                g_res.setPhysical(itemRes, u->second);
                const int avail = g_res.available(itemRes);
                if (avail <= 0) {
                    continue;
                }
                ls::domain::SourceFact f;
                f.key = sb.uid;
                f.name = sb.name;
                f.itemKey = u->first;
                f.units = avail;
                f.surplus = true;   // stock nobody is waiting on
                f.x = sb.pos.x; f.y = sb.pos.y; f.z = sb.pos.z;
                scan.facts.sources.push_back(f);
            }
            if (!sb.broken) {
                for (std::set<std::string>::iterator w = wanted.begin();
                     w != wanted.end(); ++w) {
                    if (scan.facts.storageRoom.count(*w) != 0) {
                        continue;
                    }
                    GameData* gd = scan.itemGD[*w];
                    if (gd != 0 && typedForItem(sb.inv, gd)
                        && sb.inv->hasRoomForItem(gd)) {
                        scan.facts.storageRoom.insert(*w);
                    }
                }
            }
            continue;
        }
        if (g_regenSources.count(sb.uid) != 0) {
            continue;
        }
        for (std::map<std::string, int>::iterator u = sb.units.begin();
             u != sb.units.end(); ++u) {
            if (sb.consumes.count(u->first) != 0) {
                continue;   // its own input: never drained for another station
            }
            const std::string itemRes = "item:" + u->first + "@" + sb.uid;
            g_res.setPhysical(itemRes, u->second);
            const int avail = g_res.available(itemRes);
            if (avail <= 0) {
                continue;
            }
            ls::domain::SourceFact s;
            s.key = sb.uid;
            s.name = sb.name;
            s.itemKey = u->first;
            s.units = avail;
            s.surplus = declaresSurplus(sb.b, u->first);
            s.x = sb.pos.x; s.y = sb.pos.y; s.z = sb.pos.z;
            scan.facts.sources.push_back(s);
        }
    }

    // Entrega direta (glossary): with no storage made for the item, the
    // carrier puts it straight into the station that asked -- so a trip
    // has somewhere to go.
    for (size_t i = 0; i < scan.facts.needs.size(); ++i) {
        const ls::domain::NeedFact& nf = scan.facts.needs[i];
        if (directBanned(nf.ownerKey)) {
            continue;
        }
        GameData* gd = scan.itemGD[nf.itemKey];
        if (gd == 0) {
            continue;
        }
        for (size_t k = 0; k < scan.buildings.size(); ++k) {
            const ScanBuilding& st = scan.buildings[k];
            if (st.uid != nf.ownerKey) {
                continue;
            }
            if (!st.storage && !st.broken && st.inv != 0
                && st.inv->hasRoomForItem(gd)) {
                scan.facts.directRoom.insert(
                    ls::domain::requestKey(nf.ownerKey, nf.itemKey));
            }
            break;
        }
    }

    // ---- Carriers. ----
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t nc = chars.size();
    if (nc > HAUL_MAX_CHARS) {
        nc = HAUL_MAX_CHARS;
    }
    for (uint32_t i = 0; i < nc; ++i) {
        Character* c = chars[i];
        if (!isCarrier(c)) {
            continue;
        }
        ++scan.facts.carriersTotal;
        if (porterAvailable(pl, c, allowJobs)) {
            ++scan.facts.carriersFree;
        }
    }
    // A reading cut by a cap is not the whole base: nothing is closed as
    // "need met" on it.
    scan.facts.complete =
        static_cast<int>(scan.results.size()) < LS_M0_MAX_RESULTS
        && static_cast<int>(scan.facts.needs.size()) < HAUL_MAX_NEEDS;
}

ScanBuilding* scanFind(BaseScan& scan, const std::string& uid) {
    for (size_t i = 0; i < scan.buildings.size(); ++i) {
        if (scan.buildings[i].uid == uid) {
            return &scan.buildings[i];
        }
    }
    return 0;
}

// Result of trying to turn one READY request into a trip.
enum DispatchResult {
    DISPATCH_STARTED = 0,
    DISPATCH_PROPOSED,     // observing: it is a proposal now
    DISPATCH_NO_CARRIER,   // nobody free: stop trying this round
    DISPATCH_SKIPPED       // this request cannot go now; try the next one
};

DispatchResult dispatchOne(PlayerInterface* pl, core::CoordMode mode,
                           const core::WriteFence& fence, double now,
                           BaseScan& scan, const ls::domain::Request& r,
                           bool acting, bool forced, HaulPlan& g_plan) {
    ScanBuilding* src = scanFind(scan, r.sourceKey);
    GameData* itemGD = scan.itemGD[r.itemKey];
    if (src == 0 || itemGD == 0) {
        return DISPATCH_SKIPPED;
    }
    const int srcUnits = src->units[r.itemKey];
    if (srcUnits <= 0) {
        return DISPATCH_SKIPPED;
    }
    Ogre::Vector3 dpos(static_cast<float>(r.x), static_cast<float>(r.y),
                       static_cast<float>(r.z));

    // Destination: a storage MADE FOR the item with room (the operator of
    // the asker fetches from it by itself); first the ones of the asker's
    // own house (owner, 2026-12-06: the workshop keeps "um pouco do que ele
    // vai usar" in its own small storage; glossary: Estacao da casa), then
    // the nearest to who asked. With none: straight into the station that
    // asked (glossary: Entrega direta). Never a general storage -- nobody
    // would fetch the item there.
    const std::string askerHouse = houseOfBuilding(r.ownerKey);
    ScanBuilding* dst = 0;
    int dstTier = 0;
    bool dstHome = false;
    double dstD2 = 0.0;
    for (size_t i = 0; i < scan.buildings.size(); ++i) {
        ScanBuilding& sb = scan.buildings[i];
        if (!sb.storage || sb.broken || sb.inv == 0 || sb.uid == src->uid) {
            continue;
        }
        if (!sb.inv->hasRoomForItem(itemGD)) {
            continue;
        }
        if (!typedForItem(sb.inv, itemGD)) {
            continue;   // a general storage
        }
        const int tier = 2;
        const double d2 = dist2(sb.pos, dpos);
        const bool home = !askerHouse.empty()
            && houseOfBuilding(sb.uid) == askerHouse;
        bool better;
        if (dst == 0) {
            better = true;
        } else if (home != dstHome) {
            better = home;
        } else if (tier != dstTier) {
            better = tier > dstTier;
        } else {
            better = d2 < dstD2;
        }
        if (better) {
            dst = &sb;
            dstTier = tier;
            dstHome = home;
            dstD2 = d2;
        }
    }
    bool direct = false;
    if (dst == 0) {
        ScanBuilding* asker = scanFind(scan, r.ownerKey);
        const bool takes = asker != 0 && asker->inv != 0 && !asker->broken
            && asker->uid != src->uid
            && !directBanned(asker->uid)
            && asker->inv->hasRoomForItem(itemGD);
        if (ls::domain::inputDestination(false, takes)
                == ls::domain::INPUT_DIRECT) {
            dst = asker;
            direct = true;
        }
    }
    if (dst == 0) {
        return DISPATCH_SKIPPED;
    }

    // Carrier: idle first; then the one wearing a backpack (owner,
    // 2026-12-06: the carriers are "pessoas com MOCHILAS boas");
    // then the nearest to the source.
    // Character::hasABackpackOn()  Character.h:382
    const bool allowJobs = !acting;
    const std::string haulKey = ls::domain::requestKey(r.ownerKey, r.itemKey);
    // A trip the player approved is done by the person the proposal showed:
    // the carrier loses the other jobs, so it must be the one agreed to.
    std::string approvedCarrier;
    const bool approvedBefore = !acting && !forced
        && core::approvedHaulCarrier(haulKey, approvedCarrier);
    bool approvedOnTrip = false;
    Character* hauler = 0;
    double bestScore = 0.0;
    {
        lektor<Character*>& chars = pl->playerCharacters;
        uint32_t n = chars.size();
        if (n > HAUL_MAX_CHARS) {
            n = HAUL_MAX_CHARS;
        }
        for (uint32_t i = 0; i < n; ++i) {
            Character* c = chars[i];
            if (approvedBefore) {
                if (c == 0 || c->getName() != approvedCarrier) {
                    continue;
                }
                if (porterOnTrip(c)) {
                    approvedOnTrip = true;
                }
            }
            if (!porterAvailable(pl, c, allowJobs)) {
                continue;
            }
            const std::string wrk = "worker:" + hand(c).toString();
            g_res.setPhysical(wrk, 1);
            if (g_res.available(wrk) <= 0) {
                continue;
            }
            double d2 = dist2(c->getPosition(), src->pos);
            bool idle = false;
            CharBody* body = c->getBody();
            if (body != 0) {
                idle = body->isIdle();
            }
            const bool backpack = c->hasABackpackOn() != 0;
            double score = d2 + (idle ? 0.0 : 1.0e12)
                              + (backpack ? 0.0 : 1.0e10);
            if (hauler == 0 || score < bestScore) {
                hauler = c;
                bestScore = score;
            }
        }
    }
    if (hauler == 0) {
        if (approvedBefore) {
            // On another trip of ours: the approval waits for the carrier.
            // Anything else (taken by the player, down, role changed): the
            // plan shown is gone, so the proposal asks again.
            if (!approvedOnTrip) {
                core::unapproveHaul(haulKey);
            }
            return DISPATCH_SKIPPED;
        }
        g_book.noteCarriersBusy(r.id);
        return DISPATCH_NO_CARRIER;
    }

    const std::string itemRes = "item:" + r.itemKey + "@" + src->uid;
    const std::string capRes = "cap:" + dst->uid;
    const std::string wrkRes = "worker:" + hand(hauler).toString();
    g_res.setPhysical(itemRes, srcUnits);
    g_res.setPhysical(capRes, 1);
    g_res.setPhysical(wrkRes, 1);
    int batch = g_res.available(itemRes);
    if (batch > r.plannedQty && r.plannedQty > 0) {
        batch = r.plannedQty;
    }
    if (batch > HAUL_BATCH_MAX) {
        batch = HAUL_BATCH_MAX;
    }
    if (direct && r.quantity > 0 && batch > r.quantity) {
        batch = r.quantity;   // a station holds what it asked for, no more
    }
    if (batch <= 0 || g_res.available(capRes) <= 0) {
        return DISPATCH_SKIPPED;   // taken by a trip already running
    }
    const std::string haulerName = hauler->getName();

    // "Observando": the trip is a proposal until the player says yes.
    if (!acting && !forced) {
        const core::Why why = r.priority >= ls::domain::RQ_PRIORITY_CRITICAL
            ? core::Why(core::WHY_STATION_STARVED, r.quantity, 0)
            : core::Why(core::WHY_STOCK_LOW, r.have, r.ceiling);
        const core::ProposeResult pr = core::proposeHaul(
            haulKey, haulerName,
            r.itemName, batch, src->name, dst->name, why);
        if (pr == core::PROPOSE_RECORDED) {
            g_book.noteWaitingApproval(r.id);
            return DISPATCH_PROPOSED;
        }
        if (pr != core::PROPOSE_APPROVED) {
            return DISPATCH_SKIPPED;   // refused in this session, or list full
        }
    }

    // From here on it is a write the area may do ("Agindo") or the player
    // approved.
    adapters::ApprovedWrite approved;
    if (hauler->getPermajobCount() > 0) {
        // The carrier role is dedicated: the jobs go, so the native AI does
        // not pull the carrier away in the middle of the trip.
        int removed = 0;
        while (hauler->getPermajobCount() > 0 && removed < 64) {
            if (adapters::emitRemovePermajob(mode, fence, hauler, 0)
                    != adapters::EMIT_OK) {
                break;
            }
            ++removed;
        }
        std::ostringstream s;
        s << "CARREGADOR dedicado: \"" << haulerName << "\" liberou " << removed
          << " cargo(s) para fazer a viagem aprovada.";
        diag::milestone(s.str());
    }
    ++g_seq;
    std::ostringstream ow;
    ow << "haul:" << g_seq;
    const std::string owner = ow.str();
    {
        std::vector<ls::domain::ReservationRequest> reqs;
        double expiry = now + HAUL_LEASE_HOURS;
        reqs.push_back(ls::domain::ReservationRequest(itemRes, owner, batch, expiry));
        reqs.push_back(ls::domain::ReservationRequest(capRes, owner, 1, expiry));
        reqs.push_back(ls::domain::ReservationRequest(wrkRes, owner, 1, expiry));
        if (!g_res.acquireAtomic(reqs, now)) {
            --g_seq;
            return DISPATCH_SKIPPED;
        }
    }
    adapters::EmitResult er = adapters::emitPreposition(mode, fence, hauler, src->pos);
    if (er != adapters::EMIT_OK) {
        g_res.releaseOwner(owner);
        --g_seq;
        std::ostringstream s;
        s << "HAUL: emissao bloqueada (" << adapters::emitResultName(er)
          << ") -- o pedido #" << r.id << " tenta de novo na proxima rodada.";
        diag::log(s.str());
        return DISPATCH_SKIPPED;
    }

    g_plan = HaulPlan();
    g_plan.active = true;
    g_plan.phase = HP_GO_SRC;
    g_plan.itemSid = r.itemKey;
    g_plan.itemName = r.itemName;
    g_plan.srcUid = src->uid;   g_plan.srcName = src->name;
    g_plan.dstUid = dst->uid;   g_plan.dstName = dst->name;
    g_plan.demandUid = r.ownerKey;
    g_plan.demandName = r.ownerName;
    g_plan.haulerHand = hand(hauler);
    g_plan.haulerName = haulerName;
    g_plan.srcX = src->pos.x; g_plan.srcY = src->pos.y; g_plan.srcZ = src->pos.z;
    g_plan.dstX = dst->pos.x; g_plan.dstY = dst->pos.y; g_plan.dstZ = dst->pos.z;
    g_plan.batch = batch;
    g_plan.legStart = g_round;
    g_plan.topup = r.priority < ls::domain::RQ_PRIORITY_CRITICAL;
    g_plan.seq = g_seq;
    g_plan.owner = owner;
    g_plan.requestId = r.id;
    g_plan.srcHand = src->handText;
    g_plan.direct = direct;

    std::ostringstream s;
    s << "HAUL #" << g_seq << (g_plan.topup ? " (reposicao)" : "")
      << " PLANEJADO para o pedido #" << r.id << ": " << batch << "x \""
      << r.itemName << "\" [" << r.itemKey << "] de \"" << src->name << "\" ("
      << src->uid << ", " << srcUnits << " la) -> "
      << (direct ? "ENTREGA DIRETA na estacao \"" : "deposito \"") << dst->name
      << "\" (" << dst->uid
      << (direct ? ", nao ha deposito do item com espaco"
                 : (dstTier == 2 ? ", feito para o item" : ""))
      << (dstHome ? ", na casa de quem pediu" : "")
      << ") | quem pediu: \"" << r.ownerName << "\" | carregador: \""
      << haulerName << "\" ("
      << (hauler->hasABackpackOn() != 0 ? "com mochila" : "sem mochila")
      << ") | reservas OK; a caminho da fonte.";
    diag::milestone(s.str());
    // Last: r may point into the book, and this changes that entry.
    g_book.tripStarted(r.id, wrkRes, haulerName, dst->uid, dst->name, batch,
                       g_round);
    return DISPATCH_STARTED;
}

// ---- Posts the player declared that this world does not have. The mod
// remembers what was declared; the loaded world may not contain it. ----
void checkPosts(BaseScan& scan) {
    g_orphanPosts.clear();
    const std::vector<core::PostEntry> ps = core::posts();
    size_t np = ps.size();
    if (np > 32) {
        np = 32;
    }
    int lines = 0;
    for (size_t pi = 0; pi < np; ++pi) {
        bool found = false;
        Ogre::Vector3 ppos(ps[pi].x, ps[pi].y, ps[pi].z);
        for (uint32_t i = 0; i < scan.results.size() && !found; ++i) {
            RootObject* o = scan.results[i];
            if (o == 0) {
                continue;
            }
            Building* b = static_cast<Building*>(o);
            // Same uid, or same place (~6 m; a building does not walk).
            if (uidOf(b) == ps[pi].key
                || dist2(b->getPosition(), ppos) <= 36.0) {
                found = true;
            }
        }
        if (!found) {
            g_orphanPosts.insert(ps[pi].key);
            if (lines < HAUL_ORPHAN_LINE_MAX) {
                addNotice(NOTICE_POST_MISSING, ps[pi].name, std::string(), 0);
                ++lines;
            }
        }
    }
}

// ---- Stations stopped with the output full: the station finished the item
// and has nowhere to put it. PRODUCTION_FULL flickers, so only N rounds in a
// row count. ----
void checkBlockedProducers(BaseScan& scan) {
    std::vector<std::string> fullKeys;
    std::vector<std::string> fullNames;
    for (size_t i = 0; i < scan.buildings.size(); ++i) {
        const ScanBuilding& sb = scan.buildings[i];
        if (sb.pb == 0
            || sb.pb->productionState != ProductionBuilding::PRODUCTION_FULL) {
            continue;
        }
        fullKeys.push_back(sb.uid);
        fullNames.push_back(sb.name);
    }
    g_blockedDeb.observe(fullKeys);
    int emitted = 0;
    for (size_t i = 0; i < fullKeys.size() && emitted < HAUL_BLOCKED_MAX; ++i) {
        if (!g_blockedDeb.isStable(fullKeys[i])) {
            continue;
        }
        addNotice(NOTICE_OUTPUT_FULL, fullNames[i], std::string(), 0);
        ++emitted;
    }
}

// A free carrier for a trip that starts at `from`: idle first, then the
// one with a backpack, then the nearest. 0 = nobody.
Character* pickCarrier(PlayerInterface* pl, const Ogre::Vector3& from,
                       Character* only) {
    Character* best = 0;
    double bestScore = 0.0;
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > HAUL_MAX_CHARS) {
        n = HAUL_MAX_CHARS;
    }
    for (uint32_t i = 0; i < n; ++i) {
        Character* c = chars[i];
        if (only != 0 && c != only) {
            continue;
        }
        if (!porterAvailable(pl, c, false)) {
            continue;
        }
        const std::string wrk = "worker:" + hand(c).toString();
        g_res.setPhysical(wrk, 1);
        if (g_res.available(wrk) <= 0) {
            continue;
        }
        bool idle = false;
        CharBody* body = c->getBody();
        if (body != 0) {
            idle = body->isIdle();
        }
        const double score = dist2(c->getPosition(), from)
            + (idle ? 0.0 : 1.0e12)
            + (c->hasABackpackOn() != 0 ? 0.0 : 1.0e10);
        if (best == 0 || score < bestScore) {
            best = c;
            bestScore = score;
        }
    }
    return best;
}

// The best storage for a load: made for the item, else a general one that
// already keeps it, else a general one with room; in the layer the nearest
// to `from` (domain::storeTier / betterStore). 0 = no storage has room.
ScanBuilding* pickStore(BaseScan& scan, GameData* gd, const std::string& sid,
                        const Ogre::Vector3& from, const std::string& avoidUid,
                        int& tierOut, bool& itemStorageHasRoom, bool& busy) {
    ScanBuilding* dst = 0;
    int dstTier = ls::domain::STORE_NONE;
    double dstD2 = 0.0;
    itemStorageHasRoom = false;
    busy = false;   // a storage has room, and a trip is on its way to it
    for (size_t i = 0; i < scan.buildings.size(); ++i) {
        ScanBuilding& st = scan.buildings[i];
        if (!st.storage || st.broken || st.inv == 0 || st.uid == avoidUid) {
            continue;
        }
        const int tier = ls::domain::storeTier(st.inv->hasRoomForItem(gd),
                                               typedForItem(st.inv, gd),
                                               countBySid(st.inv, sid) > 0);
        if (tier == ls::domain::STORE_NONE) {
            continue;
        }
        if (tier == ls::domain::STORE_FOR_ITEM) {
            itemStorageHasRoom = true;
        }
        const std::string cap = "cap:" + st.uid;
        g_res.setPhysical(cap, 1);
        if (g_res.available(cap) <= 0) {
            busy = true;
            continue;   // another trip is on its way to it
        }
        const double d2 = dist2(st.pos, from);
        if (dst == 0 || ls::domain::betterStore(tier, d2, dstTier, dstD2)) {
            dst = &st;
            dstTier = tier;
            dstD2 = d2;
        }
    }
    tierOut = dstTier;
    return dst;
}

const char* storeTierText(int tier) {
    switch (tier) {
        case ls::domain::STORE_FOR_ITEM:      return "feito para o item";
        case ls::domain::STORE_GENERAL_KEEPS: return "geral, ja guarda o item";
        default:                              return "geral, com espaco";
    }
}

int freePlanSlot() {
    for (int k = 0; k < HAUL_MAX_ACTIVE; ++k) {
        if (!g_plans[k].active) {
            return k;
        }
    }
    return -1;
}

// A load that stayed with a carrier goes to a storage. Only while the area
// acts. True when a trip started.
bool planUnload(PlayerInterface* pl, core::CoordMode mode,
                const core::WriteFence& fence, double now, BaseScan& scan) {
    const int slot = freePlanSlot();
    if (slot < 0) {
        return false;
    }
    for (size_t i = 0; i < g_stranded.size();) {
        Stranded& x = g_stranded[i];
        Character* c = x.h.isValid() ? x.h.getCharacter() : 0;
        if (c == 0 || c->isDead() || !isCarrier(c)) {
            g_stranded.erase(g_stranded.begin() + i);   // not the mod's now
            continue;
        }
        Inventory* inv = c->getInventory();
        Item* stack = findStackBySid(inv, x.sid);
        const int has = countBySid(inv, x.sid);
        if (stack == 0 || stack->data == 0 || has <= 0) {
            g_stranded.erase(g_stranded.begin() + i);   // already unloaded
            continue;
        }
        if (g_round < x.retryAt
            || pickCarrier(pl, c->getPosition(), c) == 0) {
            ++i;    // the last try failed, or he is busy now: later
            continue;
        }
        int tier = 0;
        bool itemRoom = false, busy = false;
        ScanBuilding* dst = pickStore(scan, stack->data, x.sid,
                                      c->getPosition(), x.avoidUid, tier,
                                      itemRoom, busy);
        if (dst == 0) {
            // No other storage has room: next round the one that was
            // avoided counts again.
            x.avoidUid.clear();
            ++i;
            continue;
        }
        const int qty = has < x.qty ? has : x.qty;
        ++g_seq;
        std::ostringstream ow;
        ow << "haul:" << g_seq;
        const std::string owner = ow.str();
        const std::string capRes = "cap:" + dst->uid;
        const std::string wrkRes = "worker:" + hand(c).toString();
        {
            std::vector<ls::domain::ReservationRequest> reqs;
            const double expiry = now + HAUL_LEASE_HOURS;
            reqs.push_back(ls::domain::ReservationRequest(capRes, owner, 1, expiry));
            reqs.push_back(ls::domain::ReservationRequest(wrkRes, owner, 1, expiry));
            if (!g_res.acquireAtomic(reqs, now)) {
                --g_seq;
                ++i;
                continue;
            }
        }
        if (adapters::emitPreposition(mode, fence, c, dst->pos)
                != adapters::EMIT_OK) {
            g_res.releaseOwner(owner);
            --g_seq;
            ++i;
            continue;
        }
        HaulPlan& p = g_plans[slot];
        p = HaulPlan();
        p.active = true;
        p.phase = HP_GO_DST;
        p.unload = true;
        p.unloadFails = x.fails;
        p.itemSid = x.sid;
        p.itemName = x.itemName;
        p.srcName = "(carga que ficou com o carregador)";
        p.dstUid = dst->uid;    p.dstName = dst->name;
        p.demandName = "descarga";
        p.haulerHand = x.h;
        p.haulerName = x.name;
        p.dstX = dst->pos.x; p.dstY = dst->pos.y; p.dstZ = dst->pos.z;
        p.batch = qty;
        p.pickedUp = qty;
        p.legStart = g_round;
        p.seq = g_seq;
        p.owner = owner;
        std::ostringstream s;
        s << "DESCARGA #" << g_seq << " PLANEJADA: \"" << x.name << "\" leva "
          << qty << "x \"" << x.itemName << "\" que ficaram com ele ao "
          << "deposito \"" << dst->name << "\" (" << storeTierText(tier)
          << ").";
        diag::milestone(s.str());
        g_stranded.erase(g_stranded.begin() + i);
        return true;
    }
    return false;
}

// Escoamento (glossary): the product standing in a producer, or the ore in
// a vein, goes to a storage. Only while the area acts. True when a trip
// started.
bool planDrain(PlayerInterface* pl, core::CoordMode mode,
               const core::WriteFence& fence, double now, BaseScan& scan,
               bool throttle) {
    const int slot = freePlanSlot();
    if (slot < 0) {
        return false;
    }
    ScanBuilding* best = 0;
    ScanBuilding* bestDst = 0;
    int bestTier = 0, bestAvail = 0;
    bool bestFull = false;
    int noRoom = 0;
    std::string noRoomExample;
    for (size_t i = 0; i < scan.buildings.size(); ++i) {
        ScanBuilding& sb = scan.buildings[i];
        if (sb.storage || sb.broken || sb.inv == 0 || sb.productSid.empty()
            || sb.productUnits <= 0
            || sb.consumes.count(sb.productSid) != 0
            || g_regenSources.count(sb.uid) != 0) {
            continue;
        }
        std::map<std::string, unsigned long>::iterator rt =
            g_drainRetry.find(sb.uid);
        if (rt != g_drainRetry.end()) {
            if (g_round < rt->second) {
                continue;
            }
            g_drainRetry.erase(rt);
        }
        GameData* gd = scan.itemGD[sb.productSid];
        if (gd == 0) {
            continue;
        }
        const std::string itemRes = "item:" + sb.productSid + "@" + sb.uid;
        g_res.setPhysical(itemRes, sb.productUnits);
        const int avail = g_res.available(itemRes);
        if (avail <= 0) {
            continue;   // a trip is already taking it
        }
        int tier = 0;
        bool itemRoom = false, busy = false;
        ScanBuilding* dst = pickStore(scan, gd, sb.productSid, sb.pos,
                                      std::string(), tier, itemRoom, busy);
        // "Full" only after it stayed full for a few rounds: with a storage
        // made for the product the operator empties it by itself.
        // (A vein has no state to flicker: readScan already waited.)
        const bool full = sb.pb != 0
            ? (sb.full && g_blockedDeb.isStable(sb.uid))
            : sb.full;
        if (!ls::domain::shouldDrain(avail, full, itemRoom, sb.operators)) {
            continue;
        }
        if (dst == 0) {
            if (busy) {
                continue;   // room there is; a trip is going to it
            }
            if (noRoom++ == 0) {
                noRoomExample = "\"" + sb.productName + "\" em \"" + sb.name
                                + "\"";
            }
            continue;
        }
        if (best == 0 || (full != bestFull ? full : avail > bestAvail)) {
            best = &sb;
            bestDst = dst;
            bestTier = tier;
            bestAvail = avail;
            bestFull = full;
        }
    }
    {
        std::ostringstream s;
        if (noRoom > 0) {
            s << "ESCOAR: " << noRoom << " lugar(es) com produto parado e "
              << "NENHUM deposito com espaco para ele (ex.: " << noRoomExample
              << ") -- construa um deposito geral ou o deposito do item.";
        }
        if (s.str() != g_drainNoRoomLogged) {
            g_drainNoRoomLogged = s.str();
            if (!g_drainNoRoomLogged.empty()) {
                diag::milestone(g_drainNoRoomLogged);
            }
        }
    }
    if (best == 0) {
        return false;
    }
    Character* carrier = pickCarrier(pl, best->pos, 0);
    if (carrier == 0) {
        if (throttle) {
            std::ostringstream s;
            s << "ESCOAR: " << bestAvail << "x \"" << best->productName
              << "\" parado(s) em \"" << best->name << "\" e nenhum "
              << "carregador livre agora.";
            diag::log(s.str());
        }
        return false;
    }
    int batch = bestAvail;
    if (batch > ls::domain::DRAIN_BATCH_MAX) {
        batch = ls::domain::DRAIN_BATCH_MAX;
    }
    ++g_seq;
    std::ostringstream ow;
    ow << "haul:" << g_seq;
    const std::string owner = ow.str();
    const std::string itemRes = "item:" + best->productSid + "@" + best->uid;
    const std::string capRes = "cap:" + bestDst->uid;
    const std::string wrkRes = "worker:" + hand(carrier).toString();
    {
        std::vector<ls::domain::ReservationRequest> reqs;
        const double expiry = now + HAUL_LEASE_HOURS;
        reqs.push_back(ls::domain::ReservationRequest(itemRes, owner, batch, expiry));
        reqs.push_back(ls::domain::ReservationRequest(capRes, owner, 1, expiry));
        reqs.push_back(ls::domain::ReservationRequest(wrkRes, owner, 1, expiry));
        if (!g_res.acquireAtomic(reqs, now)) {
            --g_seq;
            return false;
        }
    }
    if (adapters::emitPreposition(mode, fence, carrier, best->pos)
            != adapters::EMIT_OK) {
        g_res.releaseOwner(owner);
        --g_seq;
        return false;
    }
    const std::string carrierName = carrier->getName();
    HaulPlan& p = g_plans[slot];
    p = HaulPlan();
    p.active = true;
    p.phase = HP_GO_SRC;
    p.drain = true;
    p.itemSid = best->productSid;
    p.itemName = best->productName;
    p.srcUid = best->uid;       p.srcName = best->name;
    p.srcHand = best->handText;
    p.dstUid = bestDst->uid;    p.dstName = bestDst->name;
    p.demandUid = best->uid;
    p.demandName = "escoamento";
    p.haulerHand = hand(carrier);
    p.haulerName = carrierName;
    p.srcX = best->pos.x; p.srcY = best->pos.y; p.srcZ = best->pos.z;
    p.dstX = bestDst->pos.x; p.dstY = bestDst->pos.y; p.dstZ = bestDst->pos.z;
    p.batch = batch;
    p.legStart = g_round;
    p.seq = g_seq;
    p.owner = owner;
    std::ostringstream s;
    s << "ESCOAR #" << g_seq << " PLANEJADO: " << batch << "x \""
      << best->productName << "\" de \"" << best->name << "\" ("
      << bestAvail << " la" << (bestFull ? ", parada por estar cheia" : "")
      << (best->outside ? ", veio fora da base" : "") << ") -> deposito \""
      << bestDst->name << "\" (" << storeTierText(bestTier)
      << ") | carregador: \"" << carrierName << "\" ("
      << (carrier->hasABackpackOn() != 0 ? "com mochila" : "sem mochila")
      << "); a caminho.";
    diag::milestone(s.str());
    return true;
}

// ---- Processa UMA viagem ativa (multi-viagem: chamada por plano/rodada).
// Mesmo corpo provado do fluxo single-haul; o parametro sombreia o antigo
// global de proposito (zero delta no codigo do caminho critico). ----
void processPlan(GameWorld* world, PlayerInterface* pl, TownBase* town,
                 core::CoordMode mode, const core::WriteFence& fence,
                 bool throttle, HaulPlan& g_plan) {
    // Re-resolver o carregador pelo HAND (identidade exata; ponteiro
    // tick-scoped, nunca guardado).
    Character* w = 0;
    if (g_plan.haulerHand.isValid()) {
        w = g_plan.haulerHand.getCharacter();
    }
    if (w == 0 || !eligible(w)) {
        // Morte com carga: aponta ONDE (dir.20 -- o corpo e saqueavel/some
        // com os itens; auditoria 27/07 derrubou o "nada se perde").
        if (w != 0 && w->isDead() && g_plan.pickedUp > 0) {
            Ogre::Vector3 bp = w->getPosition();
            std::ostringstream s;
            s << "CARGA EM RISCO: \"" << g_plan.haulerName << "\" morreu com "
              << g_plan.pickedUp << "x \"" << g_plan.itemName
              << "\" -- recupere no corpo em (" << static_cast<int>(bp.x)
              << ", " << static_cast<int>(bp.z) << ") antes que suma.";
            diag::milestone(s.str());
            addNotice(NOTICE_CARGO_ON_BODY, g_plan.haulerName,
                      g_plan.itemName, g_plan.pickedUp);
        }
        abortHaul(g_plan, "carregador indisponivel (sumiu/KO/morto)",
                  taskKeyOf(g_plan.demandUid, g_plan.itemSid));
        return;
    }
    // AUTORIDADE DO JOGADOR E SAGRADA -- tambem NO MEIO da viagem (inv.7.1.3;
    // licao 27/07: "Douglas" nao e avatar especial, e so o char que o dono
    // mais comanda -- e o mod re-emitia destino CONTRA a ordem dele, travava
    // e abortava feio). Ordem direta = CEDER na hora: solta reservas, SEM
    // cooldown na demanda (outro carregador assume na proxima rodada).
    {
        CharBody* body = w->getBody();
        if (body != 0) {
            Tasker* action = body->getCurrentAction();
            if (action != 0 && static_cast<int>(action->priority)
                                   >= static_cast<int>(TP_OBEDIENCE)) {
                abortHaul(g_plan, "cedida ao jogador (ordem direta sua)", "");
                return;
            }
        }
    }
    Ogre::Vector3 wp = w->getPosition();
    Ogre::Vector3 target = (g_plan.phase == HP_GO_SRC)
        ? Ogre::Vector3(g_plan.srcX, g_plan.srcY, g_plan.srcZ)
        : Ogre::Vector3(g_plan.dstX, g_plan.dstY, g_plan.dstZ);
    double d2 = dist2(wp, target);

    // PROGRESSO: aproximou desde o melhor ja visto? zera o contador de
    // travamento; senao, conta. So aborta se TRAVOU (pathing sem saida),
    // nunca por caminhada longa.
    if (d2 > ls::domain::HAUL_ARRIVE_UNITS * ls::domain::HAUL_ARRIVE_UNITS) {
        if (g_plan.legBestDist2 < 0.0 || d2 < g_plan.legBestDist2 - HAUL_PROGRESS_EPS) {
            g_plan.legBestDist2 = d2;
            g_plan.legStall = 0;
        } else {
            ++g_plan.legStall;
        }
    }
    // Arrived: close to the centre of the building, or standing still near
    // a big one whose centre cannot be reached (domain::tripArrived).
    if (!ls::domain::tripArrived(d2, g_plan.legStall)) {
        unsigned long onLeg = g_round - g_plan.legStart;
        if (g_plan.legStall > HAUL_LEG_STALL_MAX) {
            abortHaul(g_plan, "carregador travado (sem se aproximar; pathing sem rota)",
                      taskKeyOf(g_plan.demandUid, g_plan.itemSid));
            return;
        }
        if (onLeg > HAUL_LEG_HARD_CAP) {
            abortHaul(g_plan, "teto absoluto da perna (caminhada longa demais)",
                      taskKeyOf(g_plan.demandUid, g_plan.itemSid));
            return;
        }
        if (onLeg > 0 && (onLeg % HAUL_REEMIT_EVERY) == 0
            && g_plan.reEmits < HAUL_MAX_REEMITS) {
            // GOAP ocioso pode ter puxado o char: re-emitir converge.
            if (adapters::emitPreposition(mode, fence, w, target)
                    == adapters::EMIT_OK) {
                ++g_plan.reEmits;
                std::ostringstream s;
                s << "HAUL #" << g_plan.seq << ": destino re-emitido ("
                  << g_plan.reEmits << "/" << HAUL_MAX_REEMITS << ")";
                diag::log(s.str());
            }
        } else if (throttle) {
            std::ostringstream s;
            s << "HAUL #" << g_plan.seq << " ("
              << (g_plan.phase == HP_GO_SRC ? "rumo a fonte" : "rumo ao deposito")
              << "): dist2=" << d2 << " rodada-da-perna=" << onLeg
              << " travado=" << g_plan.legStall;
            diag::log(s.str());
            g_lastLog = g_round;
        }
        return;
    }

    // ---- Chegou. Transferencia scriptada NA MESMA rodada (cerca ja aberta). ----
    if (g_plan.phase == HP_GO_SRC) {
        Building* src = 0;
        if (!g_plan.srcHand.empty()) {
            // Outside the town (a natural vein): by its hand.
            hand sh;
            sh.fromString(g_plan.srcHand);
            src = sh.getBuilding();
            if (src != 0 && uidOf(src) != g_plan.srcUid) {
                src = 0;
            }
        } else {
            src = buildingByUid(world, town, g_plan.srcUid);
        }
        if (src == 0 || src->getUseableStuff() == 0) {
            abortHaul(g_plan, "fonte nao re-resolvida (mundo mudou)",
                      taskKeyOf(g_plan.demandUid, g_plan.itemSid));
            return;
        }
        Inventory* srcInv = src->getUseableStuff()->getInventory();
        Inventory* haulInv = w->getInventory();
        if (srcInv == 0 || haulInv == 0) {
            abortHaul(g_plan, "inventario ausente na coleta",
                      taskKeyOf(g_plan.demandUid, g_plan.itemSid));
            return;
        }
        int srcBefore = countBySid(srcInv, g_plan.itemSid);
        int haulBefore = countBySid(haulInv, g_plan.itemSid);
        if (srcBefore <= 0) {
            abortHaul(g_plan, "fonte esvaziou antes da coleta (corrida)",
                      taskKeyOf(g_plan.demandUid, g_plan.itemSid));
            return;
        }
        int moved = scriptedTransfer(srcInv, haulInv, g_plan.itemSid,
                                     g_plan.batch, w);
        int srcAfter = countBySid(srcInv, g_plan.itemSid);
        int haulAfter = countBySid(haulInv, g_plan.itemSid);
        int outSrc = srcBefore - srcAfter;
        int inHaul = haulAfter - haulBefore;
        if (outSrc != inHaul) {
            // FONTE REGENERANTE? Assinatura exata (caso real 27/07, arvore
            // "*Bigtree" de mod: fonte 100->100, carregador 0->8): a fonte
            // NAO desceu e o carregador recebeu ~o lote. Isso nao e perda nem
            // dupe de bau -- e um NO DE RECURSO que repoe na hora. Colher e
            // trabalho de PRODUCAO: risca a fonte do transporte p/ sempre,
            // ENTREGA a carga ja em maos (largar seria pior) e segue vivo.
            if (outSrc == 0 && inHaul > 0 && inHaul <= g_plan.batch * 2) {
                g_regenSources.insert(g_plan.srcUid);
                std::ostringstream s;
                s << "HAUL #" << g_plan.seq << ": fonte \"" << g_plan.srcName
                  << "\" e REGENERANTE (nao esvazia ao coletar) -- riscada do "
                  << "transporte; colheita e trabalho de producao. A carga de "
                  << inHaul << "x \"" << g_plan.itemName
                  << "\" segue para a entrega normalmente.";
                diag::milestone(s.str());
            } else {
                std::ostringstream s;
                s << "HAUL CONSERVACAO VIOLADA na coleta: fonte " << srcBefore
                  << "->" << srcAfter << " (saiu " << outSrc << ") vs carregador "
                  << haulBefore << "->" << haulAfter << " (entrou " << inHaul
                  << "). CARREGADOR DESATIVADO nesta sessao (degraded-safe); "
                  << "TODAS as viagens e reservas liberadas. Investigar antes de religar.";
                diag::error(s.str());
                disableHauling(); // libera TODOS os planos (nao so este)
                return;
            }
        }
        if (moved <= 0 || inHaul <= 0) {
            abortHaul(g_plan, "coleta nao moveu nada (sem folga de peso/stack)",
                      taskKeyOf(g_plan.demandUid, g_plan.itemSid));
            return;
        }
        g_plan.pickedUp = inHaul;
        g_plan.phase = HP_GO_DST;
        g_plan.legStart = g_round;
        g_plan.legBestDist2 = -1.0;
        g_plan.legStall = 0;
        g_plan.reEmits = 0;
        // A carga agora vive no inventario do carregador: solta a reserva do
        // ITEM na fonte (cap+worker ficam) -- senao um 2o plano veria a fonte
        // falsamente esgotada durante toda a perna de entrega (revisao 27/07).
        g_res.release("item:" + g_plan.itemSid + "@" + g_plan.srcUid, g_plan.owner);
        adapters::EmitResult r = adapters::emitPreposition(
            mode, fence, w, Ogre::Vector3(g_plan.dstX, g_plan.dstY, g_plan.dstZ));
        std::ostringstream s;
        s << "HAUL #" << g_plan.seq << " COLETA OK: " << inHaul << "x \""
          << g_plan.itemName << "\" (fonte " << srcBefore << "->" << srcAfter
          << ", carregador " << haulBefore << "->" << haulAfter
          << "; CONSERVACAO PROVADA) -- CONFIRM-HAUL-1. Rumo ao deposito \""
          << g_plan.dstName << "\" (emissao=" << adapters::emitResultName(r)
          << ").";
        diag::milestone(s.str());
        return;
    }

    // HP_GO_DST: entregar.
    {
        Building* dst = buildingByUid(world, town, g_plan.dstUid);
        if (dst == 0 || dst->getUseableStuff() == 0) {
            abortHaul(g_plan, "destino nao re-resolvido (mundo mudou); carga fica "
                      "com o carregador",
                      taskKeyOf(g_plan.demandUid, g_plan.itemSid));
            return;
        }
        Inventory* dstInv = dst->getUseableStuff()->getInventory();
        Inventory* haulInv = w->getInventory();
        if (dstInv == 0 || haulInv == 0) {
            abortHaul(g_plan, "inventario ausente na entrega",
                      taskKeyOf(g_plan.demandUid, g_plan.itemSid));
            return;
        }
        int haulBefore = countBySid(haulInv, g_plan.itemSid);
        int dstBefore = countBySid(dstInv, g_plan.itemSid);
        if (haulBefore <= 0) {
            g_plan.pickedUp = 0;    // nothing stays with him
            abortHaul(g_plan, "carregador chegou sem a carga (corrida)",
                      taskKeyOf(g_plan.demandUid, g_plan.itemSid));
            return;
        }
        int toDrop = haulBefore < g_plan.pickedUp ? haulBefore : g_plan.pickedUp;
        int moved = scriptedTransfer(haulInv, dstInv, g_plan.itemSid,
                                     toDrop, 0 /*sem trava de peso: deposito*/);
        int haulAfter = countBySid(haulInv, g_plan.itemSid);
        int dstAfter = countBySid(dstInv, g_plan.itemSid);
        int outHaul = haulBefore - haulAfter;
        int inDst = dstAfter - dstBefore;
        // What of THIS load stayed with the carrier (he may carry units of
        // his own of the same item: those are not the mod's).
        int left = g_plan.pickedUp - outHaul;
        if (left > haulAfter) {
            left = haulAfter;
        }
        if (left < 0) {
            left = 0;
        }
        if (g_plan.direct && moved > 0 && moved == outHaul && inDst < outHaul) {
            // Entrega direta: the station took the units (every one that
            // left the carrier was accepted by it) and already counts part
            // of them as input, not as items lying in it. Nothing was
            // created; what left the carrier is what was delivered.
            std::ostringstream s;
            s << "HAUL #" << g_plan.seq << " ENTREGA DIRETA: sairam " << outHaul
              << " do carregador e a estacao \"" << g_plan.dstName
              << "\" mostra " << inDst << " a mais no inventario (o resto ja "
              << "conta como insumo dela).";
            diag::milestone(s.str());
            inDst = outHaul;
        }
        if (outHaul != inDst) {
            std::ostringstream s;
            s << "HAUL CONSERVACAO VIOLADA na entrega: carregador " << haulBefore
              << "->" << haulAfter << " (saiu " << outHaul << ") vs deposito "
              << dstBefore << "->" << dstAfter << " (entrou " << inDst
              << "). CARREGADOR DESATIVADO nesta sessao (degraded-safe); "
              << "TODAS as viagens e reservas liberadas.";
            diag::error(s.str());
            disableHauling(); // libera TODOS os planos (nao so este)
            return;
        }
        // Terminal: libera reservas; cooldown curto p/ o estoque assentar.
        g_res.releaseOwner(g_plan.owner);
        if (g_plan.requestId != 0) {
            if (inDst > 0) {
                // The request waits a little, then the chain sees the
                // units in the storage (glossary: Pedido).
                g_book.tripDelivered(g_plan.requestId, inDst, g_round);
            } else {
                g_book.tripFailed(g_plan.requestId, g_round);
            }
        }
        if (inDst > 0) {
            core::addCounter(core::COUNTER_DELIVERIES, 1);
            core::addCounter(core::COUNTER_ITEMS_DELIVERED, inDst);
        }
        std::ostringstream s;
        if (moved > 0) {
            s << "HAUL #" << g_plan.seq << " COMPLETO: " << inDst << "x \""
              << g_plan.itemName << "\" entregue em \"" << g_plan.dstName
              << "\" (deposito " << dstBefore << "->" << dstAfter
              << "; conservacao provada nas duas pontas). ";
            if (g_plan.drain) {
                s << "Escoamento de \"" << g_plan.srcName << "\".";
            } else if (g_plan.unload) {
                s << "Era carga que tinha ficado com o carregador.";
            } else {
                s << (g_plan.direct ? "Entrega direta a \"" : "Quem pediu: \"")
                  << g_plan.demandName << "\".";
            }
            if (left > 0) {
                s << " | " << left << " unidade(s) FICARAM no inventario "
                  << "do carregador (o destino encheu no meio): o mod leva a "
                  << "outro deposito quando ele estiver livre.";
                addNotice(NOTICE_CARGO_WITH, g_plan.haulerName, g_plan.itemName,
                          left);
                noteStranded(g_plan, left, g_plan.dstUid);
            }
            diag::milestone(s.str());
        } else {
            if (g_plan.direct) {
                g_noDirect[g_plan.dstUid] = g_round + HAUL_NO_DIRECT_ROUNDS;
            }
            s << "HAUL #" << g_plan.seq << " FALHA na entrega: \""
              << g_plan.dstName << "\" recusou tudo"
              << (g_plan.direct ? " (a estacao nao aceitou o item direto do "
                                  "carregador: nao tento de novo nela por uns "
                                  "10 minutos)"
                                : " (encheu no caminho?)")
              << "; a carga (" << left << ") fica com \""
              << g_plan.haulerName << "\" e o mod a leva a um deposito quando "
              << "ele estiver livre.";
            diag::milestone(s.str());
            if (left > 0) {
                addNotice(NOTICE_CARGO_WITH, g_plan.haulerName,
                          g_plan.itemName, left);
            }
            noteStranded(g_plan, left, g_plan.dstUid);
            if (g_plan.drain) {
                g_drainRetry[g_plan.srcUid] = g_round + HAUL_FAIL_COOLDOWN;
            }
        }
        g_plan = HaulPlan();
        return;
    }
}

RequestLine lineOf(const ls::domain::Request& r, int depth) {
    RequestLine l;
    l.id = r.id;
    l.depth = depth;
    l.owner = r.ownerName;
    l.item = r.itemName;
    l.quantity = r.quantity;
    l.have = r.have;
    l.ceiling = r.ceiling;
    l.critical = r.priority >= ls::domain::RQ_PRIORITY_CRITICAL;
    l.state = r.state;
    l.resolver = r.resolver;
    l.reason = r.reason;
    l.reasonA = r.reasonA;
    l.source = r.sourceName;
    l.dest = r.destName;
    l.carrier = r.carrierName;
    l.deliveredQty = r.deliveredQty;
    return l;
}

void publishView(bool running) {
    g_view.running = running;
    g_view.disabled = g_disabled;
    g_view.open.clear();
    g_view.ended.clear();
    g_view.needsYou = g_book.needsYouCount(true);
    g_view.inTransit = g_book.countState(ls::domain::RQ_IN_TRANSIT);
    g_view.waitingApproval = 0;
    std::vector<ls::domain::RequestBook::Row> rows;
    g_book.tree(rows);
    const std::vector<ls::domain::Request>& open = g_book.open();
    for (size_t i = 0; i < rows.size(); ++i) {
        const ls::domain::Request& r = open[rows[i].index];
        if (r.reason == ls::domain::RR_WAITING_APPROVAL) {
            ++g_view.waitingApproval;
        }
        g_view.open.push_back(lineOf(r, rows[i].depth));
    }
    const std::vector<ls::domain::Request>& ended = g_book.ended();
    for (size_t i = 0; i < ended.size(); ++i) {
        g_view.ended.push_back(lineOf(ended[i], 0));
    }
    g_view.notices = g_notices;
    if (g_disabled) {
        LogisticsNotice x;
        x.kind = NOTICE_HAULING_DISABLED;
        g_view.notices.insert(g_view.notices.begin(), x);
    }
    ++g_view.revision;
}

void publishCarriers(PlayerInterface* pl, bool allowJobs) {
    g_view.carriers.clear();
    if (pl == 0) {
        return;
    }
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > HAUL_MAX_CHARS) {
        n = HAUL_MAX_CHARS;
    }
    for (uint32_t i = 0; i < n && g_view.carriers.size() < 64; ++i) {
        Character* c = chars[i];
        if (!isCarrier(c)) {
            continue;
        }
        CarrierLine l;
        l.h = c->getHandle();
        l.name = c->getName();
        l.status = carrierStatusOf(pl, c, allowJobs);
        l.postName = core::porterPostName(l.h);
        l.backpack = c->hasABackpackOn() != 0;
        for (int k = 0; k < HAUL_MAX_ACTIVE; ++k) {
            if (g_plans[k].active && g_plans[k].haulerHand.isValid()
                && g_plans[k].haulerHand.getCharacter() == c) {
                l.tripItem = g_plans[k].itemName;
                l.tripDest = g_plans[k].dstName;
                l.tripQty = g_plans[k].batch;
            }
        }
        g_view.carriers.push_back(l);
    }
}

// The log tells every change of a request once: born, new state, ended.
void logRequestChanges() {
    const std::vector<ls::domain::Request>& open = g_book.open();
    std::map<int, int> now;
    for (size_t i = 0; i < open.size(); ++i) {
        const ls::domain::Request& r = open[i];
        const int stamp = r.state * 100 + r.reason;
        now[r.id] = stamp;
        std::map<int, int>::iterator it = g_loggedState.find(r.id);
        if (it != g_loggedState.end() && it->second == stamp) {
            continue;
        }
        std::ostringstream s;
        s << "PEDIDO #" << r.id << (it == g_loggedState.end() ? " NOVO" : "")
          << ": \"" << r.ownerName << "\" pede " << r.quantity << "x \""
          << r.itemName << "\" (tem " << r.have << " de " << r.ceiling << "; "
          << (r.critical ? "critico" : "reposicao")
          << (r.priority >= ls::domain::RQ_PRIORITY_CRITICAL && !r.critical
                  ? ", prioridade herdada do pedido-pai" : "")
          << ") -> " << ls::domain::requestStateName(r.state)
          << " [resolvedor=" << ls::domain::requestResolverName(r.resolver)
          << " motivo=" << ls::domain::requestReasonName(r.reason)
          << " n=" << r.reasonA << "]";
        if (!r.sourceName.empty()) {
            s << " origem=\"" << r.sourceName << "\"";
        }
        if (r.parentId != 0) {
            s << " filho-de=#" << r.parentId;
        }
        diag::milestone(s.str());
    }
    g_loggedState.swap(now);
    const unsigned long total = g_book.endedTotal();
    if (total > g_loggedEnded) {
        const std::vector<ls::domain::Request>& ended = g_book.ended();
        unsigned long fresh = total - g_loggedEnded;
        if (fresh > ended.size()) {
            fresh = static_cast<unsigned long>(ended.size());
        }
        for (unsigned long i = fresh; i > 0; --i) {
            const ls::domain::Request& r = ended[static_cast<size_t>(i - 1)];
            std::ostringstream s;
            s << "PEDIDO #" << r.id << " FIM: \"" << r.ownerName << "\" / \""
              << r.itemName << "\" -> " << ls::domain::requestStateName(r.state)
              << " [motivo=" << ls::domain::requestReasonName(r.reason)
              << " n=" << r.reasonA << "; entregue pelo mod: "
              << r.deliveredQty << "]";
            diag::milestone(s.str());
        }
    }
    g_loggedEnded = total;
}

} // namespace

const LogisticsView& logisticsView() {
    return g_view;
}

void logisticsForgetWorld() {
    g_disabled = false;   // before the reset: it publishes the view
    coldReset("outro mundo ou tela inicial");
    g_regenSources.clear();
    g_lastNow = -1.0;
    g_view.carriers.clear();
}

void logisticsTick(GameWorld* world) {
    if (world == 0) {
        return;
    }
    bookInit();
    if (g_disabled) {
        publishView(false);
        return;
    }
    const core::RunSwitches& env = core::runSwitches();
    const bool on = env.haul;   // the area is not "Desligado"
    const bool acting = on
        && core::areaState(core::AREA_LOGISTICS) == core::AREA_ACTING;
    // A trip in flight is always finished (never leave a reservation or a
    // load hanging); with nothing in flight and the area off, nothing runs.
    if (activePlanCount() == 0 && !on && !env.haulOnce) {
        if (!g_book.open().empty()) {
            g_book.cancelAll(ls::domain::RR_TURNED_OFF, g_round);
            logRequestChanges();
            diag::milestone("PEDIDOS: a Logistica foi desligada -- pedidos "
                            "abertos cancelados.");
        }
        g_notices.clear();
        g_view.carriers.clear();
        publishView(false);
        return;
    }
    core::CoordMode mode = core::evaluateLifecycle(world, true);
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        // Nothing is read or written now, and nothing is thrown away: the
        // game raises its loading signal while it streams zones (11 times
        // in 30 minutes of travel, play session of 2026-12-06). A real load
        // arrives through logisticsForgetWorld() and through the clock
        // going back (below).
        return;
    }
    PlayerInterface* pl = world->player;
    if (pl == 0) {
        return;
    }
    core::WriteFence fence = core::evaluateWriteFence(world);
    ++g_round;
    bool throttle = (g_round - g_lastLog) >= 6;
    // The scripted transfer reads AND changes inventories (worker threads
    // touch them): the whole round needs the fence open and the queues clear.
    if (!core::writeGateOpen(mode, fence) || !fence.threadsClear) {
        return;
    }

    double now = world->getTimeStamp_inGameHours().getTotalHours();
    if (g_lastNow >= 0.0 && now + 0.001 < g_lastNow) {
        coldReset("relogio do jogo voltou (rollback/load)");
        g_lastNow = now;
        return;
    }
    g_lastNow = now;
    for (int i = 0; i < HAUL_MAX_ACTIVE; ++i) {
        if (g_plans[i].active) {
            g_res.touch(g_plans[i].owner, now + HAUL_LEASE_HOURS);
        }
    }
    g_res.expire(now);
    for (int i = 0; i < HAUL_MAX_ACTIVE; ++i) {
        if (g_plans[i].active && !g_res.ownerHasLeases(g_plans[i].owner)) {
            abortHaul(g_plans[i], "reserva perdida (recurso sumiu por fora)",
                      taskKeyOf(g_plans[i].demandUid, g_plans[i].itemSid));
        }
    }

    Character* anchor = 0;
    {
        lektor<Character*>& chars = pl->playerCharacters;
        uint32_t n = chars.size();
        if (n > HAUL_MAX_CHARS) {
            n = HAUL_MAX_CHARS;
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

    g_notices.clear();
    BaseScan scan;
    openScan(world, town, scan);
    // Posts first: who is sent back to a post depends on this round's answer.
    checkPosts(scan);

    {
        // Trips in flight were started by "Agindo" or approved by the player:
        // they are finished even when the area is only observing now.
        adapters::ApprovedWrite approved;
        if (acting || env.haulOnce) {
            if (core::porterCount() > 0) {
                dedicatePorters(world, pl, mode, fence);
            }
            if (core::postCount() > 0) {
                returnIdlePortersToPosts(world, pl, mode, fence);
            }
        }
        for (int i = 0; i < HAUL_MAX_ACTIVE; ++i) {
            if (g_disabled) {
                break;   // conservation was violated inside the loop
            }
            if (g_plans[i].active) {
                processPlan(world, pl, town, mode, fence, throttle, g_plans[i]);
            }
        }
    }
    if (g_disabled) {
        closeScan(scan);
        logRequestChanges();
        publishView(false);
        return;
    }

    // ---- Needs -> requests -> the chain. Read AFTER the trips of this
    // round moved their items, so the counts are the ones of now. ----
    readScan(pl, town, !acting, scan);
    {
        // A trip the player refused is not offered again while the area
        // only observes; "Agindo" (or the dev one-shot) does not ask.
        const bool asks = !acting && !env.haulOnce;
        const std::vector<ls::domain::Request>& open = g_book.open();
        for (size_t i = 0; i < open.size(); ++i) {
            g_book.setRefused(open[i].id, asks && core::haulRefused(
                ls::domain::requestKey(open[i].ownerKey, open[i].itemKey)));
        }
    }
    g_book.sync(scan.facts, g_round);

    // ---- At most one new trip per round; critical requests first; one
    // top-up trip at a time. ----
    if (on || env.haulOnce) {
        bool topupActive = false;
        for (int i = 0; i < HAUL_MAX_ACTIVE; ++i) {
            if (g_plans[i].active && g_plans[i].topup) {
                topupActive = true;
            }
        }
        std::vector<int> ready;
        {
            const std::vector<ls::domain::Request>& open = g_book.open();
            for (size_t i = 0; i < open.size(); ++i) {
                if (open[i].state == ls::domain::RQ_READY) {
                    ready.push_back(open[i].id);
                    // Still wanted and still possible: its proposal (approved
                    // or not) stays on the board even when this round cannot
                    // reach it (one trip per round, carrier on another trip).
                    core::keepHaul(ls::domain::requestKey(open[i].ownerKey,
                                                          open[i].itemKey));
                }
            }
        }
        bool started = false;
        for (size_t i = 0; i < ready.size() && !started; ++i) {
            int slot = -1;
            for (int k = 0; k < HAUL_MAX_ACTIVE; ++k) {
                if (!g_plans[k].active) {
                    slot = k;
                    break;
                }
            }
            if (slot < 0) {
                break;
            }
            const ls::domain::Request* r = g_book.find(ready[i]);
            if (r == 0 || r->state != ls::domain::RQ_READY) {
                continue;
            }
            if (topupActive && r->priority < ls::domain::RQ_PRIORITY_CRITICAL) {
                continue;
            }
            // A copy: starting the trip changes the entry in the book.
            const ls::domain::Request req = *r;
            const DispatchResult dr = dispatchOne(pl, mode, fence, now, scan,
                                                  req, acting, env.haulOnce,
                                                  g_plans[slot]);
            if (dr == DISPATCH_STARTED) {
                started = true;
            } else if (dr == DISPATCH_NO_CARRIER) {
                break;
            }
        }
        // With no trip for a request this round: a load left with a
        // carrier goes to a storage; then product standing in a producer
        // (glossary: Escoamento). Choices of the mod: only while it acts.
        if (acting && !started) {
            started = planUnload(pl, mode, fence, now, scan);
        }
        if (acting && !started) {
            started = planDrain(pl, mode, fence, now, scan, throttle);
        }
        if (env.haulOnce) {
            core::runSwitchesMutable().haulOnce = false;
            if (!started) {
                diag::milestone("HAUL (1 ciclo): nenhuma viagem saiu nesta "
                                "rodada -- veja as linhas PEDIDO acima pelo "
                                "motivo de cada pedido.");
            }
        }
    }

    checkBlockedProducers(scan);
    logRequestChanges();
    if (throttle) {
        std::ostringstream s;
        s << "PEDIDOS: " << g_book.open().size() << " aberto(s), "
          << g_book.countState(ls::domain::RQ_IN_TRANSIT) << " a caminho, "
          << g_book.needsYouCount(true) << " critico(s) que precisam de voce; "
          << scan.facts.carriersFree << "/" << scan.facts.carriersTotal
          << " carregador(es) livre(s); entregas desde o inicio do save: "
          << core::counter(core::COUNTER_DELIVERIES) << " ("
          << core::counter(core::COUNTER_ITEMS_DELIVERED) << " itens).";
        diag::log(s.str());
        g_lastLog = g_round;
    }
    publishView(true);
    publishCarriers(pl, !acting);
    closeScan(scan);
}

} // namespace features
} // namespace ls
