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
// While the area acts, a carrier does not walk for one item: he takes a
// Rota (glossary) -- several jobs in one walk (requests, Escoamento, loads
// that stayed with him, loose items on the ground), picked and ordered by
// domain/CarrierRoute. Several carriers are on a route at the same time.
// The single trip stays for what the player has to approve.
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
#include "domain/CarrierRoute.h"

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

// ---- Coleta do chao (glossary) ----
static const int           GROUND_SCAN_MAX   = 256;  // loose items read
static const unsigned long GROUND_MAX_ROUNDS = 12;   // 2 min to pick it up
static const int           GROUND_MAX_REEMITS = 2;
static const int           GROUND_POOL_MAX   = 16;   // offered to the routes per round
static const int           GROUND_MAX_FAILS  = 3;    // then left for the player

// ---- Rota (glossary; the rules are in domain/CarrierRoute.h) ----
// Carriers on a route at the same time, and routes that may start in one
// round (owner, 2026-12-07: "parece que tudo esta linear demais, um
// personagem por vez").
static const int ROUTE_MAX_ACTIVE    = 6;
static const int ROUTE_NEW_PER_ROUND = 3;
// Carriers that may be on their way to the same storage. A storage that
// fills on the way is not a loss: the load stays with the carrier and goes
// to another storage in his next route.
static const int STORE_MAX_TRIPS     = 3;
// Rounds after a stop on the ground in which the game's own pick-up order
// may still be the carrier's action: it is not read as an order of the
// player.
static const unsigned long ROUTE_ORDER_GRACE = 2;

enum LegKind {
    LEG_REQUEST = 0,   // a station asked for it
    LEG_DRAIN,         // Escoamento
    LEG_UNLOAD,        // a load that stayed with the carrier
    LEG_GROUND         // Coleta do chao
};
enum LegState {
    LEG_WAITING = 0,   // not picked up yet
    LEG_ABOARD,        // with the carrier
    LEG_DONE,          // dropped
    LEG_FAILED         // given up
};

// One job of a route: so many units of one item, from one place to another.
// Only stable ids (uid, name, stringID): no pointer of the game lives here.
struct RouteLeg {
    int         kind, state;
    std::string sid, itemName;
    std::string srcUid, srcName;
    std::string dstUid, dstName;
    bool        direct;        // Entrega direta: the drop is the asker
    int         want;          // units planned
    int         aboard;        // units of this job with the carrier now
    int         delivered;
    int         requestId;     // 0 = none, or the book was already told
    std::string demandName;
    int         unloadFails;   // of a LEG_UNLOAD: the tries before this one
    std::string avoidUid;      // the storage that did not take it
    int         dstAtPick;     // units in the destination at the pick-up;
                               // -1 = not read
    RouteLeg() : kind(LEG_REQUEST), state(LEG_WAITING), direct(false),
                 want(0), aboard(0), delivered(0), requestId(0),
                 unloadFails(0), dstAtPick(-1) {}
};

struct RouteStopRt {
    bool             pickup;
    bool             ground;     // a loose item: the game does the picking
    std::string      key;        // uid of the building; of a loose item, the
                                 // text of its hand
    std::string      name;
    std::string      handText;   // of a natural vein
    hand             itemHand;   // of a loose item
    float            x, y, z;
    std::vector<int> legs;
    RouteStopRt() : pickup(true), ground(false), x(0.0f), y(0.0f), z(0.0f) {}
};

struct Route {
    bool          active;
    unsigned long seq;
    hand          carrier;
    std::string   carrierName;
    std::string   owner;         // of the reservations ("route:<seq>")
    std::vector<RouteLeg>    legs;
    std::vector<RouteStopRt> stops;
    size_t        at;            // the stop he is going to
    unsigned long legStart;
    double        legBest;       // smallest dist2 seen on the way (-1 = new)
    unsigned long legStall;
    int           reEmits;
    bool          needEmit;      // the order to go did not get through
    bool          groundAsked;   // the pick-up order was given
    int           groundBefore;  // units he had of the item before it
    unsigned long obeyFrom;      // round from which a high-priority action
                                 // is read as an order of the player again
    bool          full;          // a pickup did not fit: no more pickups
    Route() : active(false), seq(0), at(0), legStart(0), legBest(-1.0),
              legStall(0), reEmits(0), needEmit(false), groundAsked(false),
              groundBefore(0), obeyFrom(0), full(false) {}
};

// A loose item the carriers did not manage to pick up.
struct GroundMemo {
    unsigned long retryAt;   // round before which it is not tried again
    int           fails;
    GroundMemo() : retryAt(0), fails(0) {}
};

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
Route g_routes[ROUTE_MAX_ACTIVE];
// Until a carrier picks an item up from the ground for the first time in
// this session, the game's pick-up order is not proven: a route takes one
// loose item at most, and none while a station is waiting for something.
bool g_groundProven = false;
// Loose item (text of its hand) -> what the carriers tried with it.
std::map<std::string, GroundMemo> g_groundRetry;
std::string g_groundLogged;
// The reading of the ground search (line CHAO (leitura)).
static const unsigned long GROUND_READ_EVERY = 30;   // ~5 min
std::string   g_groundReadLogged;
int           g_groundReadLoose = -1;
unsigned long g_groundReadRound = 0;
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

int activeRouteCount() {
    int n = 0;
    for (int i = 0; i < ROUTE_MAX_ACTIVE; ++i) {
        if (g_routes[i].active) {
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
    // On a route (glossary: Rota).
    for (int i = 0; i < ROUTE_MAX_ACTIVE; ++i) {
        if (g_routes[i].active && g_routes[i].carrier.isValid()
            && g_routes[i].carrier.getCharacter() == c) {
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
    static const int  RET_MAX_EMIT = 8;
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
// that carrier is free (his next route). When it is an unload that failed,
// the next one waits, and after HAUL_UNLOAD_MAX_FAILS the load is left for
// the player.
// tried = false: the unload was never attempted (the route ended before
// its drop) -- that is not a failed try and the load does not wait.
void noteStranded(const HaulPlan& p, int qty, const std::string& avoidUid,
                  bool tried = true) {
    if (qty <= 0 || !p.haulerHand.isValid()) {
        return;
    }
    const int fails = p.unload ? p.unloadFails + (tried ? 1 : 0) : 0;
    if (fails >= HAUL_UNLOAD_MAX_FAILS) {
        std::ostringstream s;
        s << "DESCARGA: " << fails << " tentativas de levar " << qty << "x \""
          << p.itemName << "\" de \"" << p.haulerName << "\" a um deposito "
          << "falharam -- a carga fica com ele; descarregue a mao.";
        diag::milestone(s.str());
        return;
    }
    const unsigned long retryAt =
        (p.unload && tried) ? g_round + HAUL_FAIL_COOLDOWN : 0;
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
    for (int i = 0; i < ROUTE_MAX_ACTIVE; ++i) {
        Route& r = g_routes[i];
        if (!r.active) {
            continue;
        }
        for (size_t k = 0; k < r.legs.size(); ++k) {
            const RouteLeg& l = r.legs[k];
            if (l.state == LEG_ABOARD && l.aboard > 0) {
                diag::milestone("ROTA: encerrada pelo desligamento; a carga "
                                "fica com \"" + r.carrierName
                                + "\" (dentro de inventario; nada se perde).");
                addNotice(NOTICE_CARGO_WITH, r.carrierName, l.itemName,
                          l.aboard);
            }
            if (l.requestId != 0) {
                g_book.tripReleased(l.requestId, g_round);
            }
        }
        r = Route();
    }
    g_res.clear();
    g_book.cancelAll(ls::domain::RR_TURNED_OFF, g_round);
    g_disabled = true;
}

// Cold reset (load, rollback, lifecycle): everything is derived again from
// zero. An intention does not survive the world changing under it.
void coldReset(const char* why) {
    if (activePlanCount() > 0 || activeRouteCount() > 0
        || g_res.leaseCount() > 0 || !g_book.open().empty()) {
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
    for (int i = 0; i < ROUTE_MAX_ACTIVE; ++i) {
        g_routes[i] = Route();
    }
    g_groundRetry.clear();
    g_groundLogged.clear();
    g_groundReadLogged.clear();
    g_groundReadLoose = -1;
    g_groundReadRound = 0;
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

// Where what a request asks for is taken to: a storage MADE FOR the item
// with room (the operator of the asker fetches from it by itself); first
// the ones of the asker's own house (owner, 2026-12-06: the workshop keeps
// "um pouco do que ele vai usar" in its own small storage; glossary:
// Estacao da casa), then the nearest to who asked. With none: straight into
// the station that asked (glossary: Entrega direta). Never a general
// storage -- nobody would fetch the item there. 0 = nowhere now.
ScanBuilding* pickRequestDest(BaseScan& scan, const ls::domain::Request& r,
                              ScanBuilding* src, GameData* itemGD,
                              bool& direct, bool& dstHome) {
    Ogre::Vector3 dpos(static_cast<float>(r.x), static_cast<float>(r.y),
                       static_cast<float>(r.z));
    const std::string askerHouse = houseOfBuilding(r.ownerKey);
    ScanBuilding* dst = 0;
    dstHome = false;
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
        const double d2 = dist2(sb.pos, dpos);
        const bool home = !askerHouse.empty()
            && houseOfBuilding(sb.uid) == askerHouse;
        bool better;
        if (dst == 0) {
            better = true;
        } else if (home != dstHome) {
            better = home;
        } else {
            better = d2 < dstD2;
        }
        if (better) {
            dst = &sb;
            dstHome = home;
            dstD2 = d2;
        }
    }
    direct = false;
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
    return dst;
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
    // Destination: a storage made for the item, else straight into the
    // station that asked (pickRequestDest).
    bool direct = false;
    bool dstHome = false;
    ScanBuilding* dst = pickRequestDest(scan, r, src, itemGD, direct, dstHome);
    if (dst == 0) {
        return DISPATCH_SKIPPED;
    }
    const int dstTier = direct ? 0 : 2;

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

// A free carrier for a walk that starts at `from`: idle first, then the
// one with a backpack, then the nearest. 0 = nobody. skip: carriers (text
// of the hand) already tried this round.
Character* pickCarrier(PlayerInterface* pl, const Ogre::Vector3& from,
                       Character* only, const std::set<std::string>* skip) {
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
        const std::string ctext = hand(c).toString();
        if (skip != 0 && skip->count(ctext) != 0) {
            continue;
        }
        const std::string wrk = "worker:" + ctext;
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
        g_res.setPhysical(cap, STORE_MAX_TRIPS);
        if (g_res.available(cap) <= 0) {
            busy = true;
            continue;   // enough carriers are on their way to it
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

// ============================================================
// Rota (glossary): one carrier, several jobs in one walk. The rules (which
// jobs, which order) are domain::buildRoute; here they meet the game.
// Only while the area acts. A trip the player has to approve stays the
// single trip above (dispatchOne / processPlan).
// ============================================================

int freeRouteSlot() {
    for (int k = 0; k < ROUTE_MAX_ACTIVE; ++k) {
        if (!g_routes[k].active) {
            return k;
        }
    }
    return -1;
}

//   Item::getItemWeightSingle()   Item.h:27
double unitWeightIn(Inventory* inv, const std::string& sid) {
    Item* st = findStackBySid(inv, sid);
    return st != 0 ? static_cast<double>(st->getItemWeightSingle()) : 0.0;
}

// ---- Coleta do chao (glossary): loose items lying in the base. ----

// Lying on the ground: in nobody's inventory and worn by nobody.
//   InventoryItemBase::isInInventory  Item.h:68, isEquipped :78, quantity :80
//   Item::isPhysical()                Item.h:137
//   Item::getInventoryWeAreIn()       Item.h:186
bool looseOnGround(Item* it) {
    return it != 0 && !it->isInInventory && !it->isEquipped
        && it->isPhysical() && it->quantity > 0 && it->data != 0
        && !it->getInventoryWeAreIn().isValid();
}

// May the base take this loose item? Nobody's, or of the player's faction;
// never what belongs to another faction (that is stealing).
//   RootObjectBase::getFaction()            RootObjectBase.h:52
//   InventoryItemBase::getProperOwner()     Item.h:58
bool groundItemIsOurs(Item* it, Faction* mine) {
    Faction* f = it->getFaction();
    if (f != 0 && f != mine) {
        return false;
    }
    const hand& po = it->getProperOwner();
    if (po.isValid()) {
        RootObjectBase* ob = po.getRootObjectBase();
        if (ob == 0 || ob->getFaction() != mine) {
            return false;
        }
    }
    return true;
}

// A pick-up that did not happen: the item waits longer each time, and after
// GROUND_MAX_FAILS it is left for the player.
void groundFailed(const std::string& key) {
    if (g_groundRetry.size() > 256) {
        // Forget the waits that are over; what was left for the player
        // stays remembered.
        for (std::map<std::string, GroundMemo>::iterator it =
                 g_groundRetry.begin(); it != g_groundRetry.end();) {
            if (it->second.fails < GROUND_MAX_FAILS
                && g_round >= it->second.retryAt) {
                g_groundRetry.erase(it++);
            } else {
                ++it;
            }
        }
        if (g_groundRetry.size() > 1024) {
            g_groundRetry.clear();
        }
    }
    GroundMemo& m = g_groundRetry[key];
    ++m.fails;
    m.retryAt = g_round
        + HAUL_FAIL_COOLDOWN * static_cast<unsigned long>(m.fails);
}

// A carrier is already on his way to this loose item.
bool groundOnRoute(const std::string& key) {
    for (int i = 0; i < ROUTE_MAX_ACTIVE; ++i) {
        const Route& r = g_routes[i];
        if (!r.active) {
            continue;
        }
        for (size_t k = r.at; k < r.stops.size(); ++k) {
            if (r.stops[k].ground && r.stops[k].key == key) {
                return true;
            }
        }
    }
    return false;
}

// ---- The end of a job and of a route ----

// The request behind a job is told its trip failed (once).
void legBookFailed(RouteLeg& l) {
    if (l.requestId == 0) {
        return;
    }
    const int id = l.requestId;
    l.requestId = 0;
    if (g_book.tripFailed(id, g_round)) {
        std::ostringstream e;
        e << "PEDIDO #" << id << " IMPOSSIVEL: "
          << g_book.config().maxTripFailures << " viagens falharam seguidas ("
          << l.itemName << " para " << l.demandName
          << ") -- o mod desiste por um tempo.";
        diag::milestone(e.str());
    }
}

// A job that will not be done in this route. What is already with the
// carrier stays his until the route ends (endRoute).
void failLeg(const Route& r, RouteLeg& l, const std::string& why) {
    l.state = LEG_FAILED;
    legBookFailed(l);
    if (l.kind == LEG_DRAIN) {
        g_drainRetry[l.srcUid] = g_round + HAUL_FAIL_COOLDOWN;
    }
    std::ostringstream s;
    s << "ROTA #" << r.seq << ": trabalho cancelado (" << why << "): "
      << l.want << "x \"" << l.itemName << "\" de \"" << l.srcName
      << "\" para \"" << l.dstName << "\".";
    diag::milestone(s.str());
}

// A job given back with no penalty: nothing was wrong with it, this
// carrier could not take it now.
void releaseLeg(const Route& r, RouteLeg& l, const std::string& why) {
    l.state = LEG_FAILED;
    if (l.requestId != 0) {
        g_book.tripReleased(l.requestId, g_round);
        l.requestId = 0;
    }
    std::ostringstream s;
    s << "ROTA #" << r.seq << ": trabalho devolvido a fila (" << why << "): "
      << l.want << "x \"" << l.itemName << "\" de \"" << l.srcName
      << "\" para \"" << l.dstName << "\".";
    diag::milestone(s.str());
}

void strandLeg(const Route& r, const RouteLeg& l, int qty,
               const std::string& avoidUid, bool tried) {
    HaulPlan load;
    load.haulerHand = r.carrier;
    load.haulerName = r.carrierName;
    load.itemSid = l.sid;
    load.itemName = l.itemName;
    load.unload = l.kind == LEG_UNLOAD;
    load.unloadFails = l.unloadFails;
    noteStranded(load, qty, avoidUid, tried);
}

// An end state frees everything. reason empty = every stop was visited.
// fault: something went wrong at the stop the route was at -- the jobs of
// that stop wait before they are tried again; every other job goes back
// with no penalty.
void endRoute(Route& r, const std::string& reason, bool fault) {
    if (!r.owner.empty()) {
        g_res.releaseOwner(r.owner);
    }
    Character* w = r.carrier.isValid() ? r.carrier.getCharacter() : 0;
    const bool dead = w != 0 && w->isDead();
    Inventory* inv = w != 0 ? w->getInventory() : 0;
    int units = 0, drops = 0;
    std::ostringstream cargo;
    bool anyCargo = false;
    // The route ends on a stop on the ground and the item is already with
    // him (picked up since the last round): it is cargo of the route.
    if (inv != 0 && r.at < r.stops.size() && r.stops[r.at].ground
        && r.groundAsked && !r.stops[r.at].legs.empty()) {
        RouteLeg& g = r.legs[static_cast<size_t>(r.stops[r.at].legs[0])];
        const int has = countBySid(inv, g.sid);
        if (g.state == LEG_WAITING && has > r.groundBefore) {
            g.aboard = has - r.groundBefore;
            g.state = LEG_ABOARD;
            g_groundProven = true;
        }
    }
    for (size_t i = 0; i < r.legs.size(); ++i) {
        RouteLeg& l = r.legs[i];
        units += l.delivered;
        if (l.delivered > 0) {
            ++drops;
        }
        if (l.state != LEG_WAITING && l.state != LEG_ABOARD) {
            continue;
        }
        bool here = false;
        if (r.at < r.stops.size()) {
            const std::vector<int>& sl = r.stops[r.at].legs;
            for (size_t k = 0; k < sl.size() && !here; ++k) {
                here = sl[k] == static_cast<int>(i);
            }
        }
        if (l.requestId != 0) {
            if (fault && here) {
                legBookFailed(l);
            } else {
                g_book.tripReleased(l.requestId, g_round);
                l.requestId = 0;
            }
        }
        if (fault && here && l.state == LEG_WAITING && l.kind == LEG_DRAIN) {
            g_drainRetry[l.srcUid] = g_round + HAUL_FAIL_COOLDOWN;
        }
        if (l.state != LEG_ABOARD || l.aboard <= 0) {
            continue;
        }
        int left = l.aboard;
        if (inv != 0) {
            const int has = countBySid(inv, l.sid);
            if (left > has) {
                left = has;
            }
        }
        if (left <= 0) {
            continue;
        }
        cargo << (anyCargo ? ", " : "") << left << "x \"" << l.itemName
              << "\"";
        anyCargo = true;
        if (dead) {
            addNotice(NOTICE_CARGO_ON_BODY, r.carrierName, l.itemName, left);
        } else {
            addNotice(NOTICE_CARGO_WITH, r.carrierName, l.itemName, left);
            // A failed try of an unload only when its drop was tried.
            const bool tried = !l.avoidUid.empty() || (fault && here);
            strandLeg(r, l, left,
                      !l.avoidUid.empty() ? l.avoidUid
                          : (fault && here ? l.dstUid : std::string()),
                      tried);
        }
    }
    std::ostringstream s;
    s << "ROTA #" << r.seq;
    if (reason.empty()) {
        s << " COMPLETA";
    } else {
        s << " ENCERRADA (" << reason << ")";
    }
    s << ": \"" << r.carrierName << "\" entregou " << units
      << " unidade(s) em " << drops << " entrega(s)";
    if (!reason.empty()) {
        s << "; reservas liberadas; "
          << (fault ? "o que estava na parada atual espera antes de tentar "
                      "de novo, o resto volta para a fila."
                    : "os trabalhos voltam para a fila sem espera.");
    } else {
        s << ".";
    }
    if (anyCargo) {
        if (dead) {
            Ogre::Vector3 bp = w->getPosition();
            s << " CARGA EM RISCO: ele morreu com " << cargo.str()
              << " -- recupere no corpo em (" << static_cast<int>(bp.x)
              << ", " << static_cast<int>(bp.z) << ") antes que suma.";
        } else {
            s << " Ficaram com ele: " << cargo.str() << " -- o mod leva a "
              << "um deposito quando ele estiver livre.";
        }
    }
    diag::milestone(s.str());
    r = Route();
}

// ---- Walking the stops ----

bool stopHasWork(const Route& r, const RouteStopRt& s) {
    if (s.pickup && r.full) {
        return false;   // the jobs go back with no penalty when it ends
    }
    for (size_t k = 0; k < s.legs.size(); ++k) {
        const RouteLeg& l = r.legs[static_cast<size_t>(s.legs[k])];
        if (s.pickup ? l.state == LEG_WAITING
                     : (l.state == LEG_ABOARD && l.aboard > 0
                        && l.avoidUid.empty())) {
            return true;
        }
    }
    return false;
}

// The stop on the ground the route is at: gives the game's own order to
// pick the item up. False = this item cannot be picked up (the job is
// marked failed; the caller goes on to the next stop).
bool beginGround(core::CoordMode mode, const core::WriteFence& fence,
                 Route& r, Character* w) {
    RouteStopRt& s = r.stops[r.at];
    RouteLeg& l = r.legs[static_cast<size_t>(s.legs[0])];
    Item* it = s.itemHand.isValid() ? s.itemHand.getItem() : 0;
    if (!looseOnGround(it)) {
        failLeg(r, l, "o item nao esta mais no chao (alguem pegou antes)");
        return false;
    }
    Inventory* inv = w->getInventory();
    //   Inventory::hasRoomForItem(GameData*)   Inventory.h:170
    if (inv == 0 || !inv->hasRoomForItem(it->data)) {
        releaseLeg(r, l, "o carregador nao tem espaco no inventario para "
                         "ele");
        return false;
    }
    r.groundBefore = countBySid(inv, l.sid);
    const Ogre::Vector3 ip = it->getPosition();
    s.x = ip.x; s.y = ip.y; s.z = ip.z;
    r.groundAsked =
        adapters::emitPickup(mode, fence, w, it, ip) == adapters::EMIT_OK;
    return true;
}

// Sends the carrier to the next stop that still has work; ends the route
// when there is none.
void goToStop(core::CoordMode mode, const core::WriteFence& fence, Route& r,
              Character* w) {
    for (int guard = 0; guard < ls::domain::ROUTE_MAX_STOPS + 2; ++guard) {
        while (r.at < r.stops.size() && !stopHasWork(r, r.stops[r.at])) {
            ++r.at;
        }
        if (r.at >= r.stops.size()) {
            endRoute(r, std::string(), false);
            return;
        }
        r.legStart = g_round;
        r.legBest = -1.0;
        r.legStall = 0;
        r.reEmits = 0;
        r.needEmit = false;
        r.groundAsked = false;
        RouteStopRt& s = r.stops[r.at];
        if (!s.ground) {
            r.needEmit = adapters::emitPreposition(
                mode, fence, w, Ogre::Vector3(s.x, s.y, s.z))
                != adapters::EMIT_OK;
            return;
        }
        if (beginGround(mode, fence, r, w)) {
            return;
        }
        ++r.at;
    }
    endRoute(r, std::string(), false);
}

bool atNextStop(const Route& r, Character* w) {
    if (!r.active || r.at >= r.stops.size() || r.stops[r.at].ground) {
        return false;
    }
    const RouteStopRt& s = r.stops[r.at];
    return dist2(w->getPosition(), Ogre::Vector3(s.x, s.y, s.z))
        <= ls::domain::HAUL_ARRIVE_UNITS * ls::domain::HAUL_ARRIVE_UNITS;
}

Building* stopBuilding(GameWorld* world, TownBase* town,
                       const RouteStopRt& s) {
    if (!s.handText.empty()) {
        // A natural vein: the game's list of the town may not have it.
        hand sh;
        sh.fromString(s.handText);
        Building* b = sh.getBuilding();
        if (b != 0 && uidOf(b) == s.key) {
            return b;
        }
    }
    return buildingByUid(world, town, s.key);
}

// The carrier is at a stop on the ground: did the item arrive in his
// inventory? True = the stop is over and he already stands at the next one.
bool groundStep(core::CoordMode mode, const core::WriteFence& fence,
                Route& r, Character* w) {
    RouteStopRt& s = r.stops[r.at];
    RouteLeg& l = r.legs[static_cast<size_t>(s.legs[0])];
    Inventory* inv = w->getInventory();
    const int has = countBySid(inv, l.sid);
    if (r.groundAsked && has > r.groundBefore) {
        l.aboard = has - r.groundBefore;
        l.state = LEG_ABOARD;
        g_groundProven = true;
        g_groundRetry.erase(s.key);
        std::ostringstream m;
        m << "ROTA #" << r.seq << " parada " << (r.at + 1) << "/"
          << r.stops.size() << " COLETA DO CHAO OK: \"" << r.carrierName
          << "\" pegou " << l.aboard << "x \"" << l.itemName << "\" (tinha "
          << r.groundBefore << ", tem " << has << ").";
        diag::milestone(m.str());
        r.obeyFrom = g_round + ROUTE_ORDER_GRACE;
        ++r.at;
        goToStop(mode, fence, r, w);
        return atNextStop(r, w);
    }
    Item* it = s.itemHand.isValid() ? s.itemHand.getItem() : 0;
    const unsigned long on = g_round - r.legStart;
    const bool gone = !looseOnGround(it);
    CharBody* body = w->getBody();
    const bool idle = body != 0 && body->isIdle();
    // The order was given again GROUND_MAX_REEMITS times and he still
    // stands there: the game is not doing it. No use waiting the 2 minutes.
    const bool ignored = r.groundAsked && idle && on >= 3 && (on % 3) == 0
        && r.reEmits >= GROUND_MAX_REEMITS;
    if (!gone && (ignored || on > GROUND_MAX_ROUNDS) && !idle
        && dist2(w->getPosition(), it->getPosition())
               > ls::domain::HAUL_NEAR_UNITS * ls::domain::HAUL_NEAR_UNITS) {
        // Busy somewhere else, far from the item: something took him (an
        // order of the player given and deselected between two rounds, or
        // a goal of the game). Not the item's fault, and no order of the
        // mod is put over what he is doing.
        endRoute(r, "o carregador foi fazer outra coisa durante a coleta do "
                    "chao (ordem sua?)", false);
        return false;
    }
    if (gone || ignored || on > GROUND_MAX_ROUNDS) {
        if (!gone) {
            groundFailed(s.key);
            // The pick-up order must not stay standing: he is told to stay
            // where he is, and the next stop (if any) replaces that.
            adapters::emitPreposition(mode, fence, w, w->getPosition());
        }
        failLeg(r, l, gone ? "o item nao esta mais no chao (alguem pegou "
                             "antes)"
                           : (ignored ? "o carregador recebeu a ordem de "
                                        "pegar 3 vezes e ficou parado"
                                      : "o carregador nao pegou o item em "
                                        "2 minutos"));
        r.obeyFrom = g_round + ROUTE_ORDER_GRACE;
        ++r.at;
        goToStop(mode, fence, r, w);
        return atNextStop(r, w);
    }
    if (!r.groundAsked) {
        // The order did not get through when the stop began.
        r.groundBefore = has;
        r.groundAsked = adapters::emitPickup(mode, fence, w, it,
                                             it->getPosition())
            == adapters::EMIT_OK;
        return false;
    }
    // Standing still with the item still there: the order was lost (the
    // game's own goals may have pulled him). Given again, twice at most.
    if (on >= 3 && (on % 3) == 0 && idle
        && r.reEmits < GROUND_MAX_REEMITS) {
        if (adapters::emitPickup(mode, fence, w, it, it->getPosition())
                == adapters::EMIT_OK) {
            ++r.reEmits;
        }
    }
    return false;
}

// One step of a route. True = a stop was finished and the carrier already
// stands at the next one (it is done in this same round).
bool routeStep(GameWorld* world, PlayerInterface* pl, TownBase* town,
               core::CoordMode mode, const core::WriteFence& fence,
               bool throttle, Route& r) {
    Character* w = r.carrier.isValid() ? r.carrier.getCharacter() : 0;
    if (w == 0 || !eligible(w)) {
        endRoute(r, "carregador indisponivel (sumiu/KO/morto)", true);
        return false;
    }
    if (r.at >= r.stops.size()) {
        endRoute(r, std::string(), false);
        return false;
    }
    // The authority of the player is sacred, in the middle of a route too.
    // On a stop on the ground the carrier's action is the game's own
    // pick-up order, which the mod cannot tell from one of the player:
    // there, the sign is the player selecting him.
    {
        //   PlayerInterface::isObjectSelected(RootObject*)
        //                                       PlayerInterface.h:151
        //   PlayerInterface::selectedCharacter  PlayerInterface.h:190
        bool selected = pl->isObjectSelected(w);
        hand sel = pl->selectedCharacter;
        if (sel.isValid() && sel.getCharacter() == w) {
            selected = true;
        }
        if (r.stops[r.at].ground || g_round < r.obeyFrom) {
            if (selected) {
                endRoute(r, "cedida ao jogador (voce selecionou o "
                            "carregador)", false);
                return false;
            }
        } else {
            CharBody* body = w->getBody();
            Tasker* action = body != 0 ? body->getCurrentAction() : 0;
            if (action != 0 && static_cast<int>(action->priority)
                                   >= static_cast<int>(TP_OBEDIENCE)) {
                endRoute(r, "cedida ao jogador (ordem direta sua)", false);
                return false;
            }
        }
    }
    if (r.stops[r.at].ground) {
        return groundStep(mode, fence, r, w);
    }

    RouteStopRt& s = r.stops[r.at];
    const Ogre::Vector3 target(s.x, s.y, s.z);
    if (r.needEmit
        && adapters::emitPreposition(mode, fence, w, target)
               == adapters::EMIT_OK) {
        r.needEmit = false;
    }
    const double d2 = dist2(w->getPosition(), target);
    if (d2 > ls::domain::HAUL_ARRIVE_UNITS * ls::domain::HAUL_ARRIVE_UNITS) {
        if (r.legBest < 0.0 || d2 < r.legBest - HAUL_PROGRESS_EPS) {
            r.legBest = d2;
            r.legStall = 0;
        } else {
            ++r.legStall;
        }
    }
    if (!ls::domain::tripArrived(d2, r.legStall)) {
        const unsigned long onLeg = g_round - r.legStart;
        if (r.legStall > HAUL_LEG_STALL_MAX) {
            endRoute(r, "carregador travado a caminho de \"" + s.name
                        + "\" (sem se aproximar; pathing sem rota)", true);
            return false;
        }
        if (onLeg > HAUL_LEG_HARD_CAP) {
            endRoute(r, "teto absoluto da caminhada ate \"" + s.name + "\"",
                     true);
            return false;
        }
        if (onLeg > 0 && (onLeg % HAUL_REEMIT_EVERY) == 0
            && r.reEmits < HAUL_MAX_REEMITS) {
            if (adapters::emitPreposition(mode, fence, w, target)
                    == adapters::EMIT_OK) {
                ++r.reEmits;
            }
        } else if (throttle) {
            std::ostringstream m;
            m << "ROTA #" << r.seq << " (parada " << (r.at + 1) << "/"
              << r.stops.size() << ", rumo a \"" << s.name << "\"): dist2="
              << d2 << " rodada-da-perna=" << onLeg << " travado="
              << r.legStall;
            diag::log(m.str());
        }
        return false;
    }

    // ---- Arrived. Every job of this stop, in this same round. ----
    Building* b = stopBuilding(world, town, s);
    UseableStuff* us = b != 0 ? b->getUseableStuff() : 0;
    Inventory* binv = us != 0 ? us->getInventory() : 0;
    Inventory* hinv = w->getInventory();
    for (size_t k = 0; k < s.legs.size(); ++k) {
        RouteLeg& l = r.legs[static_cast<size_t>(s.legs[k])];
        if (s.pickup) {
            if (l.state != LEG_WAITING) {
                continue;
            }
            if (binv == 0 || hinv == 0) {
                failLeg(r, l, "a fonte nao foi encontrada (o mundo mudou)");
                continue;
            }
            const int srcBefore = countBySid(binv, l.sid);
            const int haulBefore = countBySid(hinv, l.sid);
            // The units were set aside for this job until now.
            g_res.release("item:" + l.sid + "@" + s.key, r.owner);
            if (srcBefore <= 0) {
                failLeg(r, l, "a fonte esvaziou antes da coleta");
                continue;
            }
            const int moved = scriptedTransfer(binv, hinv, l.sid, l.want, w);
            const int srcAfter = countBySid(binv, l.sid);
            const int haulAfter = countBySid(hinv, l.sid);
            const int outSrc = srcBefore - srcAfter;
            const int inHaul = haulAfter - haulBefore;
            if (outSrc != inHaul) {
                if (outSrc == 0 && inHaul > 0 && inHaul <= l.want * 2) {
                    // A resource node that refills at once (a mod's tree):
                    // gathering there is production work, not transport.
                    g_regenSources.insert(s.key);
                    std::ostringstream m;
                    m << "ROTA #" << r.seq << ": fonte \"" << s.name
                      << "\" e REGENERANTE (nao esvazia ao coletar) -- "
                      << "riscada do transporte. A carga de " << inHaul
                      << "x \"" << l.itemName << "\" segue para a entrega.";
                    diag::milestone(m.str());
                } else {
                    std::ostringstream m;
                    m << "ROTA CONSERVACAO VIOLADA na coleta em \"" << s.name
                      << "\": fonte " << srcBefore << "->" << srcAfter
                      << " (saiu " << outSrc << ") vs carregador "
                      << haulBefore << "->" << haulAfter << " (entrou "
                      << inHaul << "). CARREGADOR DESATIVADO nesta sessao; "
                      << "TODAS as viagens e reservas liberadas.";
                    diag::error(m.str());
                    disableHauling();
                    return false;
                }
            }
            if (moved <= 0 || inHaul <= 0) {
                if (srcAfter == srcBefore) {
                    // The source is whole: it did not fit in the carrier
                    // (the route counts weight, not the grid of the
                    // inventory). Nobody's fault; he picks nothing more up
                    // in this route and goes on to the drops.
                    r.full = true;
                    releaseLeg(r, l, "nao coube no carregador");
                } else {
                    failLeg(r, l, "a coleta nao moveu nada");
                }
                continue;
            }
            l.aboard = inHaul;
            l.state = LEG_ABOARD;
            // What the destination holds now: at the drop the mod can tell
            // "somebody stored it on the way" from "the load was lost".
            {
                Building* db = buildingByUid(world, town, l.dstUid);
                UseableStuff* dus = db != 0 ? db->getUseableStuff() : 0;
                Inventory* dinv = dus != 0 ? dus->getInventory() : 0;
                l.dstAtPick = dinv != 0 ? countBySid(dinv, l.sid) : -1;
            }
            std::ostringstream m;
            m << "ROTA #" << r.seq << " parada " << (r.at + 1) << "/"
              << r.stops.size() << " COLETA OK em \"" << s.name << "\": "
              << inHaul << "x \"" << l.itemName << "\" (fonte " << srcBefore
              << "->" << srcAfter << ", carregador " << haulBefore << "->"
              << haulAfter << "); vai para \"" << l.dstName << "\".";
            diag::milestone(m.str());
            continue;
        }

        // A drop.
        if (l.state != LEG_ABOARD || l.aboard <= 0 || !l.avoidUid.empty()) {
            continue;
        }
        if (binv == 0 || hinv == 0) {
            legBookFailed(l);
            l.avoidUid = s.key;   // stays with him until the route ends
            std::ostringstream m;
            m << "ROTA #" << r.seq << ": destino \"" << s.name
              << "\" nao foi encontrado (o mundo mudou); " << l.aboard
              << "x \"" << l.itemName << "\" ficam com o carregador.";
            diag::milestone(m.str());
            continue;
        }
        const int haulBefore = countBySid(hinv, l.sid);
        const int dstBefore = countBySid(binv, l.sid);
        if (haulBefore <= 0) {
            // Play session of 0.7.4: "Wee" took 1 stone at the mine, walked
            // to the stone storage and "arrived without the load" -- the
            // stone was in the storage: the character stored it by the
            // game's own rule before the mod's round. That is a delivery.
            const int was = l.aboard;
            l.aboard = 0;
            if (was > 0 && l.dstAtPick >= 0
                && dstBefore - l.dstAtPick >= was) {
                l.delivered += was;
                core::addCounter(core::COUNTER_DELIVERIES, 1);
                core::addCounter(core::COUNTER_ITEMS_DELIVERED, was);
                if (l.requestId != 0) {
                    g_book.tripDelivered(l.requestId, was, g_round);
                    l.requestId = 0;
                }
                l.state = LEG_DONE;
                std::ostringstream m;
                m << "ROTA #" << r.seq << " parada " << (r.at + 1) << "/"
                  << r.stops.size() << " ENTREGA JA FEITA em \"" << s.name
                  << "\": " << was << "x \"" << l.itemName
                  << "\" ja estavam la quando o coletor chegou (destino "
                  << l.dstAtPick << "->" << dstBefore << " desde a coleta; o "
                  << "personagem guardou pelo proprio jogo). Contado como "
                  << "entregue.";
                diag::milestone(m.str());
            } else {
                // Nobody knows where it went. A failed trip: it waits
                // before the next try and gives up after a few (a job
                // handed back at once would repeat for ever when the
                // game stores the load somewhere else).
                failLeg(r, l, "o coletor chegou sem a carga e ela nao "
                              "esta no destino");
            }
            continue;
        }
        const int toDrop = haulBefore < l.aboard ? haulBefore : l.aboard;
        const int moved = scriptedTransfer(hinv, binv, l.sid, toDrop, 0);
        const int haulAfter = countBySid(hinv, l.sid);
        const int dstAfter = countBySid(binv, l.sid);
        const int outHaul = haulBefore - haulAfter;
        int inDst = dstAfter - dstBefore;
        if (l.direct && moved > 0 && moved == outHaul && inDst < outHaul) {
            // Entrega direta: the station took the units and already
            // counts part of them as input, not as items lying in it.
            inDst = outHaul;
        }
        if (outHaul != inDst) {
            std::ostringstream m;
            m << "ROTA CONSERVACAO VIOLADA na entrega em \"" << s.name
              << "\": carregador " << haulBefore << "->" << haulAfter
              << " (saiu " << outHaul << ") vs destino " << dstBefore << "->"
              << dstAfter << " (entrou " << inDst << "). CARREGADOR "
              << "DESATIVADO nesta sessao; TODAS as viagens e reservas "
              << "liberadas.";
            diag::error(m.str());
            disableHauling();
            return false;
        }
        int left = l.aboard - outHaul;
        if (left > haulAfter) {
            left = haulAfter;
        }
        if (left < 0) {
            left = 0;
        }
        l.aboard = left;
        std::ostringstream m;
        m << "ROTA #" << r.seq << " parada " << (r.at + 1) << "/"
          << r.stops.size();
        if (inDst > 0) {
            l.delivered += inDst;
            core::addCounter(core::COUNTER_DELIVERIES, 1);
            core::addCounter(core::COUNTER_ITEMS_DELIVERED, inDst);
            if (l.requestId != 0) {
                g_book.tripDelivered(l.requestId, inDst, g_round);
                l.requestId = 0;
            }
            m << " ENTREGA OK em \"" << s.name << "\": " << inDst << "x \""
              << l.itemName << "\" (destino " << dstBefore << "->"
              << dstAfter << (l.direct ? ", entrega direta" : "") << "). ";
            if (l.kind == LEG_DRAIN) {
                m << "Escoamento de \"" << l.srcName << "\".";
            } else if (l.kind == LEG_UNLOAD) {
                m << "Era carga que tinha ficado com o carregador.";
            } else if (l.kind == LEG_GROUND) {
                m << "Veio do chao.";
            } else {
                m << "Quem pediu: \"" << l.demandName << "\".";
            }
        } else {
            legBookFailed(l);
            if (l.direct) {
                g_noDirect[s.key] = g_round + HAUL_NO_DIRECT_ROUNDS;
            }
            if (l.kind == LEG_DRAIN) {
                g_drainRetry[l.srcUid] = g_round + HAUL_FAIL_COOLDOWN;
            }
            m << " FALHA na entrega: \"" << s.name << "\" recusou "
              << toDrop << "x \"" << l.itemName << "\""
              << (l.direct ? " (a estacao nao aceitou o item direto do "
                             "carregador: nao tento de novo nela por uns 10 "
                             "minutos)."
                           : " (encheu no caminho?).");
        }
        if (left > 0) {
            l.avoidUid = s.key;   // stays with him until the route ends
            m << " | " << left << " unidade(s) ficam com o carregador.";
        } else {
            l.state = LEG_DONE;
        }
        diag::milestone(m.str());
    }
    if (!s.pickup) {
        // Done here: other carriers may come to this place now.
        g_res.release("cap:" + s.key, r.owner);
    }
    ++r.at;
    goToStop(mode, fence, r, w);
    return atNextStop(r, w);
}

void processRoute(GameWorld* world, PlayerInterface* pl, TownBase* town,
                  core::CoordMode mode, const core::WriteFence& fence,
                  bool throttle, Route& r) {
    for (int guard = 0; guard < ls::domain::ROUTE_MAX_STOPS + 2; ++guard) {
        if (!r.active || g_disabled) {
            return;
        }
        if (!routeStep(world, pl, town, mode, fence, throttle, r)) {
            return;
        }
    }
}

// ---- The jobs there are to do (read once per round) ----

struct PoolJob {
    int           kind;        // LegKind
    int           priority;    // domain::RoutePriority
    std::string   sid, itemName;
    ScanBuilding* src;         // 0: the ground, or cargo he already has
    ScanBuilding* dst;
    hand          itemHand;    // of a loose item
    std::string   itemKey;     // the text of that hand
    Ogre::Vector3 pickPos;
    bool          direct, full;
    int           requestId;
    std::string   demandName;
    int           units;
    double        unitWeight;
    int           tier;        // of the storage it goes to
    int           unloadFails;
    int           strandedIndex;   // of a LEG_UNLOAD: into g_stranded
    PoolJob() : kind(LEG_REQUEST), priority(0), src(0), dst(0),
                pickPos(0.0f, 0.0f, 0.0f), direct(false), full(false),
                requestId(0), units(0), unitWeight(0.0), tier(0),
                unloadFails(0), strandedIndex(-1) {}
};

// Requests the chain says a trip can serve now.
void collectRequestJobs(BaseScan& scan, std::vector<PoolJob>& pool,
                        std::map<std::string, int>& claimed) {
    const std::vector<ls::domain::Request>& open = g_book.open();
    for (size_t i = 0; i < open.size(); ++i) {
        const ls::domain::Request& r = open[i];
        if (r.state != ls::domain::RQ_READY) {
            continue;
        }
        core::keepHaul(ls::domain::requestKey(r.ownerKey, r.itemKey));
        ScanBuilding* src = scanFind(scan, r.sourceKey);
        std::map<std::string, GameData*>::iterator g =
            scan.itemGD.find(r.itemKey);
        if (src == 0 || src->inv == 0 || g == scan.itemGD.end()
            || g->second == 0) {
            continue;
        }
        std::map<std::string, int>::iterator u = src->units.find(r.itemKey);
        const int srcUnits = u != src->units.end() ? u->second : 0;
        if (srcUnits <= 0) {
            continue;
        }
        bool direct = false, home = false;
        ScanBuilding* dst = pickRequestDest(scan, r, src, g->second, direct,
                                            home);
        if (dst == 0) {
            continue;
        }
        const std::string capRes = "cap:" + dst->uid;
        g_res.setPhysical(capRes, direct ? 1 : STORE_MAX_TRIPS);
        if (g_res.available(capRes) <= 0) {
            continue;   // carriers are already on their way to it
        }
        const std::string itemRes = "item:" + r.itemKey + "@" + src->uid;
        g_res.setPhysical(itemRes, srcUnits);
        int units = g_res.available(itemRes) - claimed[itemRes];
        if (r.plannedQty > 0 && units > r.plannedQty) {
            units = r.plannedQty;
        }
        if (units > HAUL_BATCH_MAX) {
            units = HAUL_BATCH_MAX;
        }
        if (direct && r.quantity > 0 && units > r.quantity) {
            units = r.quantity;   // a station holds what it asked for
        }
        if (units <= 0) {
            continue;
        }
        claimed[itemRes] += units;
        PoolJob j;
        j.kind = LEG_REQUEST;
        j.priority = r.priority >= ls::domain::RQ_PRIORITY_CRITICAL
            ? ls::domain::ROUTE_PRIO_CRITICAL : ls::domain::ROUTE_PRIO_REQUEST;
        j.sid = r.itemKey;
        j.itemName = r.itemName;
        j.src = src;
        j.dst = dst;
        j.pickPos = src->pos;
        j.direct = direct;
        j.requestId = r.id;
        j.demandName = r.ownerName;
        j.units = units;
        j.unitWeight = unitWeightIn(src->inv, r.itemKey);
        j.tier = ls::domain::STORE_FOR_ITEM;
        pool.push_back(j);
    }
}

// Escoamento (glossary): the product standing in a producer, or the ore in
// a vein, goes to a storage.
void collectDrainJobs(BaseScan& scan, std::vector<PoolJob>& pool,
                      std::map<std::string, int>& claimed) {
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
        std::map<std::string, GameData*>::iterator g =
            scan.itemGD.find(sb.productSid);
        if (g == scan.itemGD.end() || g->second == 0) {
            continue;
        }
        const std::string itemRes = "item:" + sb.productSid + "@" + sb.uid;
        g_res.setPhysical(itemRes, sb.productUnits);
        const int avail = g_res.available(itemRes) - claimed[itemRes];
        if (avail <= 0) {
            continue;   // a carrier is already taking it
        }
        int tier = 0;
        bool itemRoom = false, busy = false;
        ScanBuilding* dst = pickStore(scan, g->second, sb.productSid, sb.pos,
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
                continue;   // room there is; carriers are going to it
            }
            if (noRoom++ == 0) {
                noRoomExample = "\"" + sb.productName + "\" em \"" + sb.name
                                + "\"";
            }
            continue;
        }
        int units = avail;
        if (units > ls::domain::DRAIN_BATCH_MAX) {
            units = ls::domain::DRAIN_BATCH_MAX;
        }
        claimed[itemRes] += units;
        PoolJob j;
        j.kind = LEG_DRAIN;
        j.priority = full ? ls::domain::ROUTE_PRIO_REQUEST
                          : ls::domain::ROUTE_PRIO_DRAIN;
        j.sid = sb.productSid;
        j.itemName = sb.productName;
        j.src = &sb;
        j.dst = dst;
        j.pickPos = sb.pos;
        j.full = full;
        j.demandName = "escoamento";
        j.units = units;
        j.unitWeight = unitWeightIn(sb.inv, sb.productSid);
        j.tier = tier;
        pool.push_back(j);
    }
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

// Coleta do chao (glossary): loose items of the base that have a storage
// to go to. Only plain items: a weapon or a piece of armour on the ground
// is not told apart from the carrier's own once it is in his inventory.
//   GameWorld::getObjectsWithinSphere(..., itemType, ...)   GameWorld.h:119
void collectGroundJobs(GameWorld* world, TownBase* town, BaseScan& scan,
                       Faction* mine, std::vector<PoolJob>& pool) {
    if (mine == 0) {
        return;
    }
    Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        const float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
    int loose = 0, notOurs = 0, noStore = 0, waiting = 0, givenUp = 0;
    int onRoute = 0, offered = 0, noIdentity = 0, gameSaysGround = 0;
    // What the game's search gave back, before any rule of the mod (play
    // session of 0.7.4: items were dropped in the base and no CHAO line
    // came out, so nothing said whether the search or the rules hid them).
    int raw = 0, rawItem = 0, inInv = 0, equipped = 0, notPhysical = 0;
    int inContainer = 0, noQuantity = 0;
    std::string example;
    // The storage for an item is looked for once per round, not per stack.
    std::map<std::string, ScanBuilding*> storeOf;
    std::map<std::string, int> tierOf;
    lektor<RootObject*> res;
    world->getObjectsWithinSphere(res, center, radius, ITEM, GROUND_SCAN_MAX,
                                  0);
    for (uint32_t i = 0; i < res.size(); ++i) {
        RootObject* o = res[i];
        if (o == 0) {
            continue;
        }
        ++raw;
        if (o->getDataType() != ITEM) {
            continue;
        }
        ++rawItem;
        Item* it = static_cast<Item*>(o);
        if (!looseOnGround(it)) {
            if (it->isInInventory) {
                ++inInv;
            } else if (it->isEquipped) {
                ++equipped;
            } else if (!it->isPhysical()) {
                ++notPhysical;
            } else if (it->quantity <= 0 || it->data == 0) {
                ++noQuantity;
            } else {
                ++inContainer;
            }
            continue;
        }
        const std::string sid = sidOf(it);
        if (sid.empty()) {
            continue;
        }
        ++loose;
        //   InventoryItemBase::onGround()   Item.h:56 -- the game's own
        //   answer, logged beside the mod's to compare in the first test.
        if (it->onGround()) {
            ++gameSaysGround;
        }
        if (example.empty()) {
            std::ostringstream e;
            e << it->quantity << "x \"" << it->data->name << "\"";
            example = e.str();
        }
        if (!groundItemIsOurs(it, mine)) {
            ++notOurs;
            continue;
        }
        const hand ih = it->getHandle();
        // The route finds the item again by its hand: one that does not
        // lead back to the item cannot be a stop.
        if (!ih.isValid() || ih.getItem() != it) {
            ++noIdentity;
            continue;
        }
        const std::string key = ih.toString();
        std::map<std::string, GroundMemo>::iterator rt =
            g_groundRetry.find(key);
        if (rt != g_groundRetry.end()) {
            if (rt->second.fails >= GROUND_MAX_FAILS) {
                ++givenUp;
                continue;
            }
            if (g_round < rt->second.retryAt) {
                ++waiting;
                continue;
            }
        }
        if (groundOnRoute(key)) {
            ++onRoute;
            continue;
        }
        if (offered >= GROUND_POOL_MAX) {
            continue;
        }
        std::map<std::string, ScanBuilding*>::iterator so = storeOf.find(sid);
        if (so == storeOf.end()) {
            int tier = 0;
            bool itemRoom = false, busy = false;
            ScanBuilding* dst = pickStore(scan, it->data, sid,
                                          it->getPosition(), std::string(),
                                          tier, itemRoom, busy);
            storeOf[sid] = dst;
            tierOf[sid] = dst != 0 ? tier : (busy ? -1 : 0);
            so = storeOf.find(sid);
        }
        if (so->second == 0) {
            if (tierOf[sid] == 0) {
                ++noStore;
            }
            continue;
        }
        PoolJob j;
        j.kind = LEG_GROUND;
        j.priority = ls::domain::ROUTE_PRIO_GROUND;
        j.sid = sid;
        j.itemName = it->data->name;
        j.dst = so->second;
        j.itemHand = ih;
        j.itemKey = key;
        j.pickPos = it->getPosition();
        j.demandName = "chao";
        j.units = it->quantity;
        j.unitWeight = static_cast<double>(it->getItemWeightSingle());
        j.tier = tierOf[sid];
        pool.push_back(j);
        ++offered;
    }
    if (res.stuff != 0) {
        free(res.stuff);
        res.stuff = 0;
        res.count = 0;
        res.maxSize = 0;
    }
    {
        std::ostringstream r;
        r << "CHAO (leitura): a busca do jogo por itens na base (raio de uns "
          << static_cast<int>(radius / 10.0f) << " m) devolveu " << raw
          << " objeto(s), " << rawItem << " do tipo item; soltos no chao="
          << loose << "; descartados: em inventario=" << inInv
          << ", equipados=" << equipped << ", sem corpo no mundo="
          << notPhysical << ", dentro de um recipiente=" << inContainer
          << ", sem quantidade=" << noQuantity;
        r << ".";
        // The counts of what sits in inventories move all the time: the
        // line comes out when the loose count changes, and now and then.
        if (loose != g_groundReadLoose
            || g_round - g_groundReadRound >= GROUND_READ_EVERY) {
            if (r.str() != g_groundReadLogged) {
                g_groundReadLogged = r.str();
                diag::milestone(g_groundReadLogged);
            }
            g_groundReadLoose = loose;
            g_groundReadRound = g_round;
        }
    }
    std::ostringstream s;
    if (loose > 0) {
        s << "CHAO: " << loose << " item(ns) solto(s) na base (ex.: "
          << example << "); de outra faccao (nao pego)=" << notOurs
          << ", sem deposito com espaco=" << noStore
          << ", esperando para tentar de novo=" << waiting
          << ", deixados para voce (" << GROUND_MAX_FAILS
          << " tentativas falharam)=" << givenUp
          << ", com um carregador a caminho=" << onRoute
          << ", sem identidade que o mod consiga seguir=" << noIdentity
          << "; o jogo diz 'no chao' para " << gameSaysGround << " deles"
          << (g_groundProven ? "." : "; a ordem de pegar ainda nao foi "
                                     "provada nesta sessao: um item por "
                                     "rota, e so sem pedido esperando.");
    }
    if (s.str() != g_groundLogged) {
        g_groundLogged = s.str();
        if (!g_groundLogged.empty()) {
            diag::milestone(g_groundLogged);
        }
    }
}

// Loads the mod no longer has to care about: the carrier is gone, changed
// role, or does not have the item any more.
void pruneStranded() {
    for (size_t i = 0; i < g_stranded.size();) {
        Stranded& x = g_stranded[i];
        Character* c = x.h.isValid() ? x.h.getCharacter() : 0;
        if (c == 0 || c->isDead() || !isCarrier(c)
            || countBySid(c->getInventory(), x.sid) <= 0) {
            g_stranded.erase(g_stranded.begin() + i);
            continue;
        }
        ++i;
    }
}

// Starts the route of one carrier out of the pool. True when it started;
// the jobs it took leave the pool.
bool startRoute(core::CoordMode mode, const core::WriteFence& fence,
                double now, BaseScan& scan, int slot, Character* c,
                std::vector<PoolJob>& pool) {
    const hand ch = hand(c);
    const Ogre::Vector3 cpos = c->getPosition();
    Inventory* cinv = c->getInventory();
    if (cinv == 0) {
        return false;
    }
    // His jobs: the loads that stayed with him, then the shared ones.
    std::vector<PoolJob> jobs;
    std::vector<int> origin;   // index into the pool; -1 = his own load
    for (size_t i = 0; i < g_stranded.size(); ++i) {
        Stranded& x = g_stranded[i];
        if (!(x.h == ch) || g_round < x.retryAt) {
            continue;
        }
        Item* stack = findStackBySid(cinv, x.sid);
        const int has = countBySid(cinv, x.sid);
        if (stack == 0 || stack->data == 0 || has <= 0) {
            continue;
        }
        int tier = 0;
        bool itemRoom = false, busy = false;
        ScanBuilding* dst = pickStore(scan, stack->data, x.sid, cpos,
                                      x.avoidUid, tier, itemRoom, busy);
        if (dst == 0) {
            // No other storage has room: next round the one that was
            // avoided counts again.
            x.avoidUid.clear();
            continue;
        }
        PoolJob j;
        j.kind = LEG_UNLOAD;
        j.priority = ls::domain::ROUTE_PRIO_REQUEST;
        j.sid = x.sid;
        j.itemName = x.itemName;
        j.dst = dst;
        j.pickPos = cpos;
        j.demandName = "descarga";
        j.units = has < x.qty ? has : x.qty;
        j.tier = tier;
        j.unloadFails = x.fails;
        j.strandedIndex = static_cast<int>(i);
        jobs.push_back(j);
        origin.push_back(-1);
    }
    bool requestWaiting = false;
    for (size_t i = 0; i < pool.size(); ++i) {
        requestWaiting = requestWaiting
            || (pool[i].units > 0 && pool[i].kind == LEG_REQUEST);
    }
    int groundTaken = 0;
    for (size_t i = 0; i < pool.size(); ++i) {
        if (pool[i].units <= 0 || pool[i].dst == 0) {
            continue;
        }
        if (g_res.available("cap:" + pool[i].dst->uid) <= 0) {
            continue;   // routes started this round filled the way to it
        }
        if (pool[i].kind == LEG_GROUND) {
            if (!g_groundProven && (requestWaiting || groundTaken >= 1)) {
                continue;
            }
            Item* it = pool[i].itemHand.getItem();
            if (it == 0 || it->data == 0
                || !cinv->hasRoomForItem(it->data)) {
                continue;   // no room in THIS carrier for it
            }
            ++groundTaken;
        }
        jobs.push_back(pool[i]);
        origin.push_back(static_cast<int>(i));
    }
    if (jobs.empty()) {
        return false;
    }

    std::vector<ls::domain::RouteJob> dj(jobs.size());
    for (size_t i = 0; i < jobs.size(); ++i) {
        const PoolJob& j = jobs[i];
        ls::domain::RouteJob& d = dj[i];
        d.priority = j.priority;
        d.onBoard = j.kind == LEG_UNLOAD;
        if (j.kind == LEG_GROUND) {
            // The game picks the whole stack up: one unit that weighs it all.
            d.pickKey = "g:" + j.itemKey;
            d.units = 1;
            d.unitWeight = j.unitWeight * static_cast<double>(j.units);
        } else {
            d.pickKey = j.src != 0 ? j.src->uid : std::string();
            d.units = j.units;
            d.unitWeight = j.unitWeight;
        }
        d.px = j.pickPos.x; d.py = j.pickPos.y; d.pz = j.pickPos.z;
        d.dropKey = j.dst->uid;
        d.dx = j.dst->pos.x; d.dy = j.dst->pos.y; d.dz = j.dst->pos.z;
    }
    ls::domain::RouteLimits limits;
    {
        // REQ-LOG-004: never past the safe share of what he can carry.
        double carryMax = 0.0;
        CharStats* st = c->getStats();
        if (st != 0) {
            carryMax = st->getStat(_MaxCarryWeight, false);
        }
        if (carryMax > 0.0) {
            double room = carryMax * HAUL_MAX_LOAD_RATIO
                - c->getTotalCarryWeight();
            limits.freeWeight = room > 0.0 ? room : 0.0;
        } else {
            // What he can carry is not known: one job, as a single trip.
            limits.maxJobs = 1;
        }
    }
    const ls::domain::RoutePlan plan =
        ls::domain::buildRoute(cpos.x, cpos.y, cpos.z, dj, limits);
    if (plan.empty()) {
        return false;
    }

    // Reservations: the carrier, the units of every pickup, and one place
    // on the way to every drop. (A loose item is kept apart by
    // groundOnRoute.)
    ++g_seq;
    std::ostringstream ow;
    ow << "route:" << g_seq;
    const std::string owner = ow.str();
    const std::string wrkRes = "worker:" + ch.toString();
    {
        std::map<std::string, int> want;
        g_res.setPhysical(wrkRes, 1);
        want[wrkRes] = 1;
        for (size_t i = 0; i < jobs.size(); ++i) {
            if (plan.units[i] <= 0) {
                continue;
            }
            const PoolJob& j = jobs[i];
            if (j.kind != LEG_GROUND && j.src != 0) {
                want["item:" + j.sid + "@" + j.src->uid] += plan.units[i];
            }
            want["cap:" + j.dst->uid] = 1;
        }
        std::vector<ls::domain::ReservationRequest> reqs;
        const double expiry = now + HAUL_LEASE_HOURS;
        for (std::map<std::string, int>::iterator q = want.begin();
             q != want.end(); ++q) {
            reqs.push_back(ls::domain::ReservationRequest(
                q->first, owner, q->second, expiry));
        }
        if (!g_res.acquireAtomic(reqs, now)) {
            --g_seq;
            return false;
        }
    }

    Route& r = g_routes[slot];
    r = Route();
    r.active = true;
    r.seq = g_seq;
    r.carrier = ch;
    r.carrierName = c->getName();
    r.owner = owner;
    std::vector<int> legOf(jobs.size(), -1);
    std::vector<int> strandedTaken;
    for (size_t i = 0; i < jobs.size(); ++i) {
        if (plan.units[i] <= 0) {
            continue;
        }
        const PoolJob& j = jobs[i];
        RouteLeg l;
        l.kind = j.kind;
        l.state = j.kind == LEG_UNLOAD ? LEG_ABOARD : LEG_WAITING;
        l.sid = j.sid;
        l.itemName = j.itemName;
        if (j.src != 0) {
            l.srcUid = j.src->uid;
            l.srcName = j.src->name;
        } else {
            l.srcName = j.kind == LEG_GROUND ? "o chao" : "o carregador";
        }
        l.dstUid = j.dst->uid;
        l.dstName = j.dst->name;
        l.direct = j.direct;
        l.want = j.kind == LEG_GROUND ? j.units : plan.units[i];
        l.aboard = j.kind == LEG_UNLOAD ? l.want : 0;
        l.requestId = j.requestId;
        l.demandName = j.demandName;
        l.unloadFails = j.unloadFails;
        legOf[i] = static_cast<int>(r.legs.size());
        r.legs.push_back(l);
        // What was taken leaves the pool. A request goes whole to one
        // carrier (the book follows one trip per request); what is left of
        // a producer's product may go with another carrier.
        if (origin[i] >= 0) {
            PoolJob& p = pool[static_cast<size_t>(origin[i])];
            p.units = j.kind == LEG_DRAIN ? p.units - plan.units[i] : 0;
        } else {
            strandedTaken.push_back(j.strandedIndex);
        }
    }
    for (size_t si = 0; si < plan.stops.size(); ++si) {
        const ls::domain::RouteStop& ps = plan.stops[si];
        RouteStopRt s;
        s.pickup = ps.pickup;
        for (size_t k = 0; k < ps.jobs.size(); ++k) {
            const size_t ji = static_cast<size_t>(ps.jobs[k]);
            if (ji >= jobs.size() || legOf[ji] < 0) {
                continue;
            }
            const PoolJob& j = jobs[ji];
            if (s.legs.empty()) {
                if (ps.pickup && j.kind == LEG_GROUND) {
                    s.ground = true;
                    s.key = j.itemKey;
                    s.name = j.itemName;
                    s.itemHand = j.itemHand;
                    s.x = j.pickPos.x; s.y = j.pickPos.y; s.z = j.pickPos.z;
                } else {
                    const ScanBuilding* at = ps.pickup ? j.src : j.dst;
                    if (at == 0) {
                        continue;
                    }
                    s.key = at->uid;
                    s.name = at->name;
                    s.handText = at->handText;
                    s.x = at->pos.x; s.y = at->pos.y; s.z = at->pos.z;
                }
            }
            s.legs.push_back(legOf[ji]);
        }
        if (!s.legs.empty()) {
            r.stops.push_back(s);
        }
    }
    // The loads this route took are its own now (highest index first).
    for (size_t k = strandedTaken.size(); k > 0; --k) {
        const int idx = strandedTaken[k - 1];
        if (idx >= 0 && static_cast<size_t>(idx) < g_stranded.size()) {
            g_stranded.erase(g_stranded.begin() + idx);
        }
    }

    std::ostringstream path;
    for (size_t si = 0; si < r.stops.size(); ++si) {
        const RouteStopRt& s = r.stops[si];
        path << (si == 0 ? "" : "; ") << (si + 1) << ") "
             << (s.ground ? "pegar do chao "
                          : (s.pickup ? "pegar " : "deixar "));
        bool direct = false;
        for (size_t k = 0; k < s.legs.size(); ++k) {
            const RouteLeg& l = r.legs[static_cast<size_t>(s.legs[k])];
            path << (k == 0 ? "" : " + ") << l.want << "x \"" << l.itemName
                 << "\"";
            direct = direct || l.direct;
        }
        if (!s.ground) {
            path << " em \"" << s.name << "\"";
            if (!s.pickup && direct) {
                path << " (entrega direta)";
            }
        }
    }
    std::ostringstream m;
    m << "ROTA #" << r.seq << " PLANEJADA: \"" << r.carrierName << "\" ("
      << (c->hasABackpackOn() != 0 ? "com mochila" : "sem mochila")
      << "), " << r.legs.size() << " trabalho(s) em " << r.stops.size()
      << " parada(s), caminho de uns "
      << static_cast<int>(plan.length / 10.0) << " m: " << path.str() << ".";
    diag::milestone(m.str());
    for (size_t i = 0; i < r.legs.size(); ++i) {
        const RouteLeg& l = r.legs[i];
        if (l.requestId != 0) {
            g_book.tripStarted(l.requestId, wrkRes, r.carrierName, l.dstUid,
                               l.dstName, l.want, g_round);
        }
    }
    goToStop(mode, fence, r, c);
    return true;
}

// The routes that start this round: first the carriers that still have a
// load with them, then the best carrier for the most urgent job left.
// Returns how many started.
int planRoutes(GameWorld* world, PlayerInterface* pl, TownBase* town,
               core::CoordMode mode, const core::WriteFence& fence,
               double now, BaseScan& scan, Faction* mine, bool throttle) {
    std::vector<PoolJob> pool;
    {
        std::map<std::string, int> claimed;
        collectRequestJobs(scan, pool, claimed);
        collectDrainJobs(scan, pool, claimed);
    }
    collectGroundJobs(world, town, scan, mine, pool);
    pruneStranded();
    int started = 0;
    std::set<std::string> tried;
    for (int n = 0; n < ROUTE_NEW_PER_ROUND * 3
                    && started < ROUTE_NEW_PER_ROUND; ++n) {
        const int slot = freeRouteSlot();
        if (slot < 0) {
            break;
        }
        Character* c = 0;
        for (size_t i = 0; i < g_stranded.size() && c == 0; ++i) {
            const Stranded& x = g_stranded[i];
            Character* cc = x.h.isValid() ? x.h.getCharacter() : 0;
            if (cc == 0 || g_round < x.retryAt
                || tried.count(x.h.toString()) != 0) {
                continue;
            }
            c = pickCarrier(pl, cc->getPosition(), cc, 0);
        }
        if (c == 0) {
            int top = -1;
            for (size_t i = 0; i < pool.size(); ++i) {
                if (pool[i].units > 0
                    && (top < 0 || pool[i].priority
                                       > pool[static_cast<size_t>(top)].priority)) {
                    top = static_cast<int>(i);
                }
            }
            if (top < 0) {
                break;   // nothing left to do
            }
            c = pickCarrier(pl, pool[static_cast<size_t>(top)].pickPos, 0,
                            &tried);
            if (c == 0) {
                int waitingJobs = 0;
                for (size_t i = 0; i < pool.size(); ++i) {
                    if (pool[i].units <= 0) {
                        continue;
                    }
                    ++waitingJobs;
                    if (pool[i].requestId != 0) {
                        g_book.noteCarriersBusy(pool[i].requestId);
                    }
                }
                if (throttle && started == 0) {
                    std::ostringstream s;
                    s << "ROTAS: " << waitingJobs << " trabalho(s) esperando "
                      << "e nenhum carregador livre agora ("
                      << activeRouteCount() << " em rota).";
                    diag::log(s.str());
                }
                break;
            }
        }
        tried.insert(hand(c).toString());
        if (startRoute(mode, fence, now, scan, slot, c, pool)) {
            ++started;
        }
    }
    return started;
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
        for (int k = 0; k < ROUTE_MAX_ACTIVE; ++k) {
            const Route& r = g_routes[k];
            if (!r.active || !r.carrier.isValid()
                || r.carrier.getCharacter() != c) {
                continue;
            }
            // The job he is on now, and how many more wait in the route.
            int more = 0;
            bool first = true;
            for (size_t j = 0; j < r.legs.size(); ++j) {
                const RouteLeg& g = r.legs[j];
                if (g.state != LEG_WAITING && g.state != LEG_ABOARD) {
                    continue;
                }
                if (first) {
                    l.tripItem = g.itemName;
                    l.tripDest = g.dstName;
                    l.tripQty = g.aboard > 0 ? g.aboard : g.want;
                    first = false;
                } else {
                    ++more;
                }
            }
            if (more > 0) {
                std::ostringstream t;
                t << l.tripItem << " +" << more;
                l.tripItem = t.str();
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
    if (activePlanCount() == 0 && activeRouteCount() == 0 && !on
        && !env.haulOnce) {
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
    for (int i = 0; i < ROUTE_MAX_ACTIVE; ++i) {
        if (g_routes[i].active) {
            g_res.touch(g_routes[i].owner, now + HAUL_LEASE_HOURS);
        }
    }
    g_res.expire(now);
    for (int i = 0; i < ROUTE_MAX_ACTIVE; ++i) {
        if (g_routes[i].active && !g_res.ownerHasLeases(g_routes[i].owner)) {
            endRoute(g_routes[i], "reserva perdida (recurso sumiu por fora)",
                     false);
        }
    }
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
        for (int i = 0; i < ROUTE_MAX_ACTIVE; ++i) {
            if (g_disabled) {
                break;
            }
            if (g_routes[i].active) {
                processRoute(world, pl, town, mode, fence, throttle,
                             g_routes[i]);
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

    if (acting) {
        // ---- The area acts: routes (glossary: Rota). Up to
        // ROUTE_NEW_PER_ROUND carriers leave in a round, each with every
        // job that fits one walk. ----
        planRoutes(world, pl, town, mode, fence, now, scan,
                   anchor->getFaction(), throttle);
        if (env.haulOnce) {
            core::runSwitchesMutable().haulOnce = false;
        }
    } else if (on || env.haulOnce) {
        // ---- The area observes: one trip per round, proposed to the
        // player; critical requests first; one top-up trip at a time. ----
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
