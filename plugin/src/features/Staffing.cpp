// Living Settlements -- features/Staffing.cpp
// (formerly pocs/Poc025_Organizador.cpp; moved in step 0.3, logic unchanged)
// ASCII-only. So API verificada. Escreve APENAS via OrderEmitter, atras da cerca.
// GUARDRAILS: nenhum laco sobre contagem nativa sem cap duro (o hang e pior que o crash).
//
// O CEREBRO (v2 -- feedback R2/R3/R4 do dono): a alocacao deixa de ser "1 por predio,
// pega o que da". Agora, atras da cerca de thread (inv.21):
//   R2 multi-slot   -- enche cada estacao ate numOperatorsMax (minas tem 3), nao 1.
//   R3 concentracao -- ranqueia as estacoes por NECESSIDADE (produtiva > faminta >
//                      entupida; maior capacidade livre; veio mais rico) e ENCHE a de
//                      maior retorno ate a capacidade antes de passar a proxima, em vez
//                      de espalhar 1 em cada.
//   R4 skill-aware  -- para cada vaga, escolhe o worker OCIOSO de MAIOR skill no stat
//                      exigido pela estacao (UseableStuff::getStatUsed). Leigos sobram
//                      para os postos menos criticos (ou ficam de fora), nao viram
//                      mineiro sem forca.
// Limitacao honesta: a escolha e gulosa por-estacao (nao uma atribuicao global otima);
// e uma melhora clara sobre o v1, nao o otimo teorico. Ver docs/design/cerebro-declarativo.md sec.7.
//
// v3 (owner, 2026-12-06: "Funcao do predio"; glossary, section 24 of the
// vision document): the rules of who works where are in domain/HousePolicy.
//   - the people of a house with a work function take the stations of that
//     house, and only those; they share them (up to 4 jobs each);
//   - a station with no house, or one no person of its house can take now
//     (nobody lives there, all at the limit, a veto, jobs the player gave),
//     goes to the idle people without a work house: best skill, then the
//     nearest;
//   - a job of the mod that no longer fits (role changed, moved to another
//     house) is taken back; a floating person leaves a station of a house
//     only when a person of that house can take that very slot (one job
//     taken back per slot the house can really fill, area Agindo only);
//   - Troca por habilidade: an idle person at least 5 points better than
//     the holder of a slot takes the place (area Agindo only).
// A base with no house function set behaves as in v2, plus the distance
// tie-break and the swap.
//
// Profissao (owner, 2026-12-06; glossary): a Minerador or a Refinador is a
// worker with no house who takes only the stations of that trade, and comes
// before the free people at them. Mines are filled the nearest to the centre
// of the base first, and for the miners the list also has the natural veins
// around the base, within the miner reach (domain::MINER_REACH_FACTOR).
//
// 0.7.1 (owner's play session of 0.7.0, 2026-12-06):
//   - a mine is a mine of ORE (adapters/MineKind.h): the Well and the farms
//     have the same building function and are ordinary stations again;
//   - a Minerador holds ONE mine, and the miners get together: every slot
//     of the nearest mine is filled before the next one is opened; a miner
//     with several mines gives back all but the nearest, and one alone at a
//     far mine moves to a nearer one with a free slot (area Agindo only);
//   - a natural vein is for the miners only, wherever the game says it
//     belongs (the game counted some veins as part of the town, and they
//     vanished from the list);
//   - research benches are stations too. They have no ProductionBuilding
//     (ResearchBuilding : UseableStuff, Building/ResearchBuilding.h:25), so
//     the scan never saw them. A bench asks for a person while the game's
//     research queue has something (Research::current, Research.h:89, of
//     PlayerInterface::technology, PlayerInterface.h:185), and comes first.
#include "features/Staffing.h"
#include "core/LsConfig.h"
#include "core/RunSwitches.h"
#include "core/Roster.h"
#include "core/Diagnostics.h"
#include "core/Territory.h"
#include "core/LifecycleGate.h"
#include "adapters/OrderEmitter.h"
#include "adapters/BuildingKey.h"
#include "adapters/MineKind.h"       // buildingMinesOre
#include "core/SaveState.h"   // isResident (ADR-034)
#include "core/JobLedger.h"   // isVetoed (ADR-036), takeBackJob
#include "domain/HousePolicy.h"
#include "domain/VeinList.h"
#include "features/Construction.h"   // constructionPlansFor
#include "features/Houses.h"         // houseOfBuilding

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/CharBody.h>
#include <kenshi/CharStats.h>
#include <kenshi/MedicalSystem.h>
#include <kenshi/Town.h>
#include <kenshi/InstanceID.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Building/UseableStuff.h>
#include <kenshi/Building/ProductionBuilding.h>
#include <kenshi/Research.h>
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

// Caps duros (guardrail do hang).
static const uint32_t ORG_MAX_CHARS       = 512; // personagens do jogador a varrer
static const int      ORG_MAX_CLEAR_PER   = 128; // remocoes por personagem
static const int      ORG_MAX_AVAIL       = 256; // ociosos coletados por rodada
static const int      ORG_MAX_STATIONS    = 512; // estacoes candidatas por rodada
static const int      ORG_MAX_ASSIGN      = 64;  // atribuicoes por rodada
static const int      ORG_MAX_TAKE_BACK   = 16;  // cargos devolvidos por rodada
static const unsigned long ORG_SWAP_COOLDOWN = 30; // rodadas entre trocas na
                                                   // mesma estacao (~5 min)
static const unsigned long ORG_SWAP_PAUSE = 1;     // rounds without any swap
                                                   // after one
static const unsigned long ORG_VACATED_HOLD = 6;   // rounds a vacated slot is
                                                   // kept for the house (~1 min)
static const unsigned long ORG_RESEARCH_IDLE = 6;  // rounds with nothing to
                                                   // research before the
                                                   // researcher is freed

enum OrgPhase { ORG_CLEAR = 0, ORG_RUN };
OrgPhase      g_phase = ORG_CLEAR;
unsigned long g_round = 0;
unsigned long g_lastLog = 0;

// Occupancy of a station = max(people standing at it now, jobs of the mod at
// it by the ledger). The ledger covers the gap between giving the job and the
// person arriving and, since one person of a house may hold several jobs and
// stands at one station at a time, the stations the holder is away from.
// (Until 0.6.2 a counter of this session did it and decayed whenever the
// station looked emptier than the counter: with several jobs per person that
// reopened every slot whose holder was elsewhere.)
// Round of the last "Troca por habilidade" at each station.
std::map<std::string, unsigned long> g_swappedAt;
// Round of the last swap anywhere (0 = none yet), and the idle person it was
// made for: no other swap for that person until the person is placed.
unsigned long g_lastSwapRound = 0;
std::map<std::string, unsigned long> g_swapWaiting;    // person -> round
// Station -> round in which a slot was vacated there for a person of its
// house (step 3c). For a while that slot is kept for the house: a floating
// person does not take it back just because the resident was under the
// player's hand, or resting, in one round.
std::map<std::string, unsigned long> g_vacatedFor;
// What the log said last about the veins around the base, about what each
// "mine" of the game is, and about research.
std::string g_veinsLogged;
std::string g_minesLogged;
std::string g_researchLogged;
// The natural veins seen around the base in this world (the text of their
// hands). The game does not list every vein in every round (play sessions
// of 2026-12-06: 9 veins listed, later 4, the base unchanged), and a vein
// that leaves the list must not leave the mod's sight while a miner still
// has a job at it.
// Glossary: Lista de veios. Read from the save the first round after a
// world is loaded; written to it when it changes.
domain::VeinList g_veins;
bool g_veinsLoaded = false;
int  g_veinsNotListed = 0;
bool g_veinsChecked = false;
bool g_veinsFullLogged = false;
// What the log said last about a check of the list.
std::string g_veinsCheckLogged;

void forgetVeinList() {
    g_veins.clear();
    g_veinsLoaded = false;
    g_veinsNotListed = 0;
    g_veinsChecked = false;
    g_veinsFullLogged = false;
    g_veinsCheckLogged.clear();
}

void loadVeinList() {
    if (g_veinsLoaded) {
        return;
    }
    g_veinsLoaded = true;
    const std::vector<core::VeinRecord> saved = core::veinRecords();
    std::vector<domain::VeinEntry> es;
    for (size_t i = 0; i < saved.size(); ++i) {
        domain::VeinEntry e;
        e.key = saved[i].key;
        e.name = saved[i].name;
        e.x = saved[i].x; e.y = saved[i].y; e.z = saved[i].z;
        es.push_back(e);
    }
    g_veins.load(es);
    if (!es.empty()) {
        std::ostringstream s;
        s << "VEIOS: lista lida do save: " << g_veins.size() << " veio(s).";
        diag::milestone(s.str());
    }
}

void saveVeinListIfChanged() {
    if (!g_veins.takeChanged()) {
        return;
    }
    const std::vector<domain::VeinEntry>& es = g_veins.entries();
    std::vector<core::VeinRecord> out;
    for (size_t i = 0; i < es.size(); ++i) {
        core::VeinRecord r;
        r.key = es[i].key;
        r.name = es[i].name;
        r.x = static_cast<float>(es[i].x);
        r.y = static_cast<float>(es[i].y);
        r.z = static_cast<float>(es[i].z);
        out.push_back(r);
    }
    core::replaceVeinRecords(out);
}

// The veins the game lists around the base now go into the list. Returns
// them (the caller frees nothing: the lektor is freed here).
void listVeinsNow(GameWorld* world, const Ogre::Vector3& center, float reach,
                  std::vector<Building*>& listed, bool& cut) {
    lektor<RootObject*> veins;
    world->getObjectsWithinSphere(veins, center, reach, BUILDING,
                                  LS_M0_MAX_RESULTS, 0);
    cut = static_cast<int>(veins.size()) >= LS_M0_MAX_RESULTS;
    for (uint32_t i = 0; i < veins.size(); ++i) {
        RootObject* o = veins[i];
        if (o == 0) {
            continue;
        }
        Building* b = static_cast<Building*>(o);
        if (b->getSpecialFunction() != BF_MINE_NATURAL) {
            continue;
        }
        listed.push_back(b);
        const Ogre::Vector3 p = b->getPosition();
        const bool wasFull = g_veins.full();
        g_veins.noteListed(b->getHandle().toString(), b->getName(),
                           p.x, p.y, p.z, g_round);
        if (wasFull && !g_veins.has(b->getHandle().toString())
            && !g_veinsFullLogged) {
            g_veinsFullLogged = true;
            std::ostringstream s;
            s << "VEIOS: a lista esta cheia (" << g_veins.size()
              << "); veios novos nao entram.";
            diag::milestone(s.str());
        }
    }
    if (veins.stuff != 0) {
        free(veins.stuff);
        veins.stuff = 0;
        veins.count = 0;
        veins.maxSize = 0;
    }
    g_veinsNotListed = g_veins.notListedAt(g_round);
}

// The periodic check (glossary: Lista de veios): every vein of the list is
// looked for by its identity; the ones not found three checks in a row
// leave the list. A check that finds NONE of them does not count: the
// place the veins are in may not be loaded now (the reference character is
// far from the base), and that is not the veins being gone.
void checkVeinList() {
    const std::vector<domain::VeinEntry> es = g_veins.entries();   // a copy
    std::vector<bool> ok(es.size(), false);
    int found = 0;
    for (size_t i = 0; i < es.size(); ++i) {
        hand vh;
        vh.fromString(es[i].key);
        Building* b = vh.getBuilding();
        ok[i] = b != 0 && b->getSpecialFunction() == BF_MINE_NATURAL;
        if (ok[i]) {
            ++found;
        }
    }
    const bool counts = found > 0 || es.empty();
    if (counts) {
        for (size_t i = 0; i < es.size(); ++i) {
            g_veins.noteChecked(es[i].key, ok[i]);
        }
    }
    std::vector<domain::VeinEntry> lost;
    g_veins.endCheck(g_round, lost);
    g_veinsChecked = true;
    g_veinsNotListed = g_veins.notListedAt(g_round);
    // The log tells a check when what it found changed, or a vein left.
    std::ostringstream s;
    s << "VEIOS: lista conferida -- " << es.size() << " veio(s) na lista, "
      << found << " achado(s) agora, " << g_veinsNotListed
      << " que o jogo nao listou nesta rodada";
    if (!counts) {
        s << "; NENHUM achado: a conferencia nao conta (o lugar pode nao "
          << "estar carregado agora)";
    }
    const std::string summary = s.str();
    if (!lost.empty()) {
        s << "; " << lost.size() << " saiu(ram) da lista (nao achado(s) em "
          << domain::VEIN_MAX_MISSES << " conferencias seguidas): ";
        for (size_t i = 0; i < lost.size() && i < 4; ++i) {
            s << (i > 0 ? ", " : "") << "\"" << lost[i].name << "\" ("
              << static_cast<int>(lost[i].x) << ", "
              << static_cast<int>(lost[i].z) << ")";
        }
    }
    if (lost.empty() && summary == g_veinsCheckLogged) {
        return;
    }
    g_veinsCheckLogged = summary;
    s << ". Conferencia a cada " << domain::VEIN_CHECK_EVERY << " rodadas.";
    diag::milestone(s.str());
}
// Rounds in a row with nothing in the game's research queue.
unsigned long g_researchIdle = 0;
// Research bench -> round in which somebody was taken off another station
// to research at it (step 3g): not again for a while.
std::map<std::string, unsigned long> g_researchPulled;

// Candidata a receber operadores nesta rodada (lida atras da cerca de thread).
struct Cand {
    Building*   b;
    std::string uid;
    std::string name;
    std::string house;     // key of the house the station belongs to; "" = none
    int         trade;     // domain::StationTrade: the profession it is for
    std::string group;     // who comes first at it: the house, else the
                           // people of the trade ("prof:N"); "" = nobody
    bool        outside;   // a natural vein: for the miners only
    bool        research;  // a research bench
    int         incoming;  // miners being moved to it in this round
    bool        houseHasPeople; // a person Work may use lives in that house
    int         dt;        // TaskType default da estacao (getDefaultTask)
    int         statUsed;  // stat exigido (-1 = n/a)
    int         maxSlots;  // numOperatorsMax
    int         cur;       // people standing at it now
    int         held;      // jobs of the mod at it, by the ledger
    int         freed;     // jobs taken back at it in this round
    int         freeSlots; // vagas efetivas, ja descontando nativos + nossos
                           // (<= 0: cheia)
    int         tier;      // 3=produtiva 2=faminta 1=entupida 0=impossivel
    double      vein;      // riqueza do veio (desempate; -1 = n/a)
    double      dist2;     // distancia^2 ao centro da base (ultimo desempate)
    Ogre::Vector3 pos;
    Cand() : b(0), trade(0), outside(false), research(false), incoming(0),
             houseHasPeople(false), dt(0),
             statUsed(-1), maxSlots(0),
             cur(0), held(0), freed(0), freeSlots(0),
             tier(0), vein(-1.0), dist2(0.0), pos(0.0f, 0.0f, 0.0f) {}
};

// One person Work may use this round.
struct Worker {
    Character*  c;
    std::string handKey;
    std::string home;      // key of the house the person lives in; "" = none
    int         homeFn;    // domain::HouseFunction of that house
    bool        ofWorkHouse;
    int         prof;      // domain::Profession (none when ofWorkHouse)
    std::string group;     // the stations the person comes first at: the
                           // house lived in, else "prof:N"; "" = none
    int         jobs;      // permanent jobs now
    int         playerJobs;// of those, not given by the mod
    int         planned;   // jobs given or proposed in this round
    int         reserved;  // slots being vacated for this person (step 3)
    bool        resting;
    bool        builderPlanned; // Construction proposed the builder job
    bool        skip;      // the writer refused this person this round
    std::set<std::string> plannedAt;    // stations of this round
    Worker() : c(0), homeFn(0), ofWorkHouse(false), prof(0), jobs(0),
               playerJobs(0),
               planned(0), reserved(0), resting(false), builderPlanned(false),
               skip(false) {}
};

// A station job the mod gave, with the station it is at.
struct HeldJob {
    core::JobRecord rec;
    Building*       at;    // the station, as the record's place resolves
    int             cand;  // index of the station in the list of this round
};

// What a house can still take of its own stations in this round.
struct HouseRoom {
    int cap;        // jobs its people can still take
    int unclaimed;  // slots of its stations nobody holds, by the ledger
    int freed;      // slots vacated in this round
    HouseRoom() : cap(0), unclaimed(0), freed(0) {}
};

// Ordena por NECESSIDADE (maior primeiro): produtiva antes de faminta; maior
// capacidade livre (concentrar nas estacoes que comportam mais); veio mais rico;
// por fim mais perto do centro. Determinismo total (sem empates ambiguos por ptr).
struct CandMoreNeedy {
    bool operator()(const Cand& a, const Cand& c) const {
        if (a.tier != c.tier)             return a.tier > c.tier;
        if (a.freeSlots != c.freeSlots)   return a.freeSlots > c.freeSlots;
        if (a.vein != c.vein)             return a.vein > c.vein;
        if (a.dist2 != c.dist2)           return a.dist2 < c.dist2;
        return a.uid < c.uid;             // desempate estavel final
    }
};

// The mines among themselves (owner, 2026-12-06): the nearest to the centre
// of the base first, whatever the vein and the free slots, so the miners
// stay close.
struct MineNearest {
    bool operator()(const Cand& a, const Cand& c) const {
        if (a.tier != c.tier)             return a.tier > c.tier;
        if (a.dist2 != c.dist2)           return a.dist2 < c.dist2;
        return a.uid < c.uid;
    }
};

// After the sort by need: the places the mines got in the list stay places
// of mines, and the mines are put in them nearest first. (Comparing a mine
// with another by distance and with the other stations by free slots, in
// one comparator, would not be an order.)
void putMinesNearestFirst(std::vector<Cand>& cands) {
    std::vector<size_t> at;
    std::vector<Cand> mines;
    for (size_t ci = 0; ci < cands.size(); ++ci) {
        if (cands[ci].trade == domain::TRADE_MINE) {
            at.push_back(ci);
            mines.push_back(cands[ci]);
        }
    }
    if (mines.size() < 2) {
        return;
    }
    std::sort(mines.begin(), mines.end(), MineNearest());
    for (size_t k = 0; k < at.size(); ++k) {
        cands[at[k]] = mines[k];
    }
}

bool eligible(Character* c) {
    return c != 0 && c->isAnimal() == 0 && !c->isDead() && !c->isUnconcious()
        && c->canTakePlayerOrdersAtThisTime();
}

// Diretriz 12(c) (medico-profissao): ferido relevante DESCANSA antes de
// voltar ao trabalho -- o orquestrador nao escala quem precisa de cuidados.
// Scores pre-calculados pelo jogo (escritos em fase threaded -> chamar SO
// com filas limpas, inv.21). Limiar v1 heuristico: arranhao (<0.15) nao
// tira ninguem do batente; ferida de verdade sim, ate o medico/descanso
// zerarem o score.
static const float ORG_REST_WOUND_THRESHOLD = 0.15f;

bool needsRestBeforeWork(Character* c) {
    MedicalSystem* med = c->getMedical();
    if (med == 0) {
        return false;
    }
    return (med->needsFirstAidScoreTotal_fleshy
            + med->needsFirstAidScoreTotal_robot) > ORG_REST_WOUND_THRESHOLD;
}

// R1: o char que o jogador tem SELECIONADO nao deve receber cargo -- enquanto
// selecionado, o Kenshi trata como controle manual e nao executa o permajob sozinho
// (o char so "anda" ao deselecionar). Casa com WorkerView::isAuthorizableTarget() do
// nucleo. Usa o selectedCharacter singular (confiavel p/ selecao AO VIVO; multi-select
// via caixa nao e coberto -- o probe R1-SEL confirma o mecanismo antes de refinar).
bool isSelectedByPlayer(PlayerInterface* pl, Character* c) {
    if (pl == 0 || c == 0) {
        return false;
    }
    hand sel = pl->selectedCharacter;
    return sel.isValid() && sel.getCharacter() == c;
}

Character* firstEligible(PlayerInterface* pl) {
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > ORG_MAX_CHARS) {
        n = ORG_MAX_CHARS;
    }
    for (uint32_t i = 0; i < n; ++i) {
        if (eligible(chars[i])) {
            return chars[i];
        }
    }
    return 0;
}

// Skill do char no stat exigido pela estacao. Config do personagem (CharStats), NAO
// mutada em worker thread -> leitura segura sempre (o SnapshotBuilder ja le assim, fora
// do ramo threadSafe). -1 = desconhecido / estacao sem stat exigido.
int skillOf(Character* c, int statUsed) {
    if (c == 0 || statUsed < 0) {
        return -1;
    }
    CharStats* st = c->getStats();
    if (st == 0) {
        return -1;
    }
    float lvl = st->getStat(static_cast<StatsEnumerated>(statUsed), false);
    return static_cast<int>(lvl);
}

double dist2Of(const Ogre::Vector3& a, const Ogre::Vector3& b) {
    const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

// Does this person hold a job of the mod at this station?
bool holds(const std::vector<HeldJob>& jobs, const std::string& worker,
           int cand) {
    for (size_t j = 0; j < jobs.size(); ++j) {
        if (jobs[j].cand == cand && jobs[j].rec.worker == worker) {
            return true;
        }
    }
    return false;
}

// The profession a station is for (glossary: Minerador, Refinador), from the
// function the game gives the building: Enums.h:123-153 (BF_MINE,
// BF_REFINERY, BF_MINE_NATURAL), Building::getSpecialFunction() (virtual,
// Building/Building.h:204). A mine is a mine of ore: the Well and the farms
// have BF_MINE too (adapters/MineKind.h).
int tradeOf(Building* b) {
    if (adapters::buildingMinesOre(b)) {
        return domain::TRADE_MINE;
    }
    const BuildingFunction f = b->getSpecialFunction();
    if (f == BF_REFINERY) {
        return domain::TRADE_REFINERY;
    }
    return domain::TRADE_NONE;
}

int tierOf(ProductionBuilding* pb) {
    if (pb == 0) {
        return 3;   // nothing says it is stopped
    }
    switch (pb->productionState) {
        case ProductionBuilding::PRODUCTION_NORMAL:     return 3;
        case ProductionBuilding::PRODUCTION_STARVED:    return 2;
        case ProductionBuilding::PRODUCTION_FULL:       return 1;
        case ProductionBuilding::PRODUCTION_IMPOSSIBLE: return 0;
        default:                                        return 3;
    }
}

// May this person take one more job at this station as one of its own
// people -- of the house it belongs to or, with no house, of its trade --
// now? (`skip`, the writer's refusal of this round, is the caller's.)
bool housePersonCanTake(const Worker& wk, const Cand& cd, int ci,
                        const std::vector<HeldJob>& jobs) {
    if (wk.group.empty() || wk.group != cd.group) {
        return false;   // not of the house, nor of the trade, of the station
    }
    if (wk.resting || wk.builderPlanned || wk.playerJobs > 0) {
        return false;
    }
    if (wk.jobs + wk.planned + wk.reserved >= domain::maxJobsFor(wk.prof)) {
        return false;   // a miner: one mine; the others: up to four jobs
    }
    if (holds(jobs, wk.handKey, ci) || wk.plannedAt.count(cd.uid) != 0) {
        return false;   // already at this station
    }
    // ADR-036: a veto forbids this person at this station.
    return !core::isVetoed(wk.c, cd.b, static_cast<TaskType>(cd.dt));
}

// Is a slot of the stations of this profession open for this person now?
// Only a station that can work (producing or waiting for an input): a mine
// full of ore pulls nobody (glossary: Trabalho avulso).
bool tradeSlotOpen(const std::string& group, Character* c,
                   const std::vector<Cand>& cands) {
    if (group.empty()) {
        return false;
    }
    for (size_t k = 0; k < cands.size(); ++k) {
        const Cand& o = cands[k];
        if (o.group != group || o.tier < 2 || o.freeSlots - o.incoming <= 0) {
            continue;
        }
        if (core::isVetoed(c, o.b, static_cast<TaskType>(o.dt))) {
            continue;
        }
        return true;
    }
    return false;
}

// Books after the mod took a job back: the person has one job less. The
// slot is not counted as free in this round: the person may still be
// standing at the station.
void noteTakenBack(std::vector<Worker>& workers, const std::string& workerKey) {
    for (size_t w = 0; w < workers.size(); ++w) {
        if (workers[w].handKey == workerKey && workers[w].jobs > 0) {
            --workers[w].jobs;
        }
    }
}

// FASE 1: remove TODOS os permajobs de TODOS os chars do jogador (one-shot).
void clearAllJobs(PlayerInterface* pl, core::CoordMode mode,
                  const core::WriteFence& fence, int& charsHit, int& totalCleared) {
    charsHit = 0; totalCleared = 0;
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t nc = chars.size();
    if (nc > ORG_MAX_CHARS) {
        nc = ORG_MAX_CHARS;
    }
    for (uint32_t i = 0; i < nc; ++i) {
        Character* c = chars[i];
        if (!eligible(c)) {
            continue;
        }
        int removed = 0;
        for (int k = 0; k < ORG_MAX_CLEAR_PER; ++k) {
            if (c->getPermajobCount() <= 0) {
                break;
            }
            // remove sempre o slot 0 (a lista desce); gated no OrderEmitter.
            if (adapters::emitRemovePermajob(mode, fence, c, 0) != adapters::EMIT_OK) {
                break; // cerca fechou / nao-autoridade -> para neste char
            }
            ++removed;
        }
        if (removed > 0) {
            ++charsHit;
            totalCleared += removed;
        }
    }
    // Limpou tudo: zera tambem a contabilidade das trocas (recomeco limpo).
    g_swappedAt.clear();
    g_swapWaiting.clear();
    g_vacatedFor.clear();
    g_lastSwapRound = 0;
    g_veinsLogged.clear();
    forgetVeinList();
    g_minesLogged.clear();
    g_researchLogged.clear();
    g_researchIdle = 0;
    g_researchPulled.clear();
}

// The stations that go first in the order: a research bench with something
// to research (one person, and research unlocks everything else).
struct ResearchFirst {
    bool operator()(const Cand& c) const {
        return c.research && c.tier != 0;
    }
};

} // namespace

void staffingTick(GameWorld* world) {
    // MODO CONTINUO (LS_ORCHESTRATOR=1, produto): roda TODA rodada, NUNCA
    // limpa cargos existentes -- so cobre vaga com ocioso-livre (0 cargos),
    // por necessidade e skill. O modo experimento antigo (LS_ENABLE_ORGANIZER,
    // compile-time) mantem a fase de limpeza one-shot.
    bool continuous = core::runSwitches().orchestrator;
    if ((!LS_ENABLE_ORGANIZER && !continuous) || world == 0) {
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
    Character* anchor = firstEligible(pl);
    if (anchor == 0) {
        return;
    }
    // The base the territory gate found this round (the reference
    // character's): the same one for every feature.
    TownBase* town = core::activeBase();
    if (town == 0) {
        return;
    }
    core::WriteFence fence = core::evaluateWriteFence(world);
    ++g_round;
    if (!core::writeGateOpen(mode, fence)) {
        if (g_round - g_lastLog >= 6) {
            diag::log("ORG: aguardando a cerca de escrita abrir (save/load/filas)");
            g_lastLog = g_round;
        }
        return;
    }

    // ---- FASE 1: LIMPAR TUDO (one-shot; SO no modo experimento antigo) ----
    if (g_phase == ORG_CLEAR) {
        if (continuous) {
            g_phase = ORG_RUN; // produto: aditivo, jamais limpa o que existe
        } else {
            int charsHit = 0, totalCleared = 0;
            clearAllJobs(pl, mode, fence, charsHit, totalCleared);
            std::ostringstream s;
            s << "ORG CLEAR: removidos " << totalCleared << " cargos de " << charsHit
              << " personagens. Agora o cerebro organiza a producao da base.";
            diag::milestone(s.str());
            g_phase = ORG_RUN;
            return;
        }
    }

    // ---- FASE 2: ORGANIZAR (idempotente) ----
    // Since "Funcao do predio" (owner, 2026-12-06): the people of a house
    // work the stations of that house and share them; everybody else takes
    // the stations left, the best skill first and then the nearest; a job
    // of the mod that no longer fits the person is taken back; an idle
    // person clearly better than the holder of a slot takes the place.
    //
    // 1) the people Work may use this round.
    std::vector<Worker> workers;
    int skippedSelected = 0;
    int skippedResting = 0;
    {
        lektor<Character*>& chars = pl->playerCharacters;
        uint32_t nc = chars.size();
        if (nc > ORG_MAX_CHARS) {
            nc = ORG_MAX_CHARS;
        }
        for (uint32_t i = 0; i < nc
                          && static_cast<int>(workers.size()) < ORG_MAX_AVAIL;
             ++i) {
            Character* c = chars[i];
            if (!eligible(c)) {
                continue;
            }
            if (!core::mayWorkIn(c, core::AREA_WORK)) {
                continue; // ADR-034: only residents, and only the roles
                          // Livre and Trabalhador. A hauler is never staffed:
                          // tug of war with the trip (real bug, 2026-07-27).
            }
            if (isSelectedByPlayer(pl, c)) {
                ++skippedSelected; // R1: nao mexer em quem o jogador esta comandando
                continue;
            }
            Worker w;
            w.c = c;
            const hand h = c->getHandle();
            w.handKey = h.toString();
            w.home = core::homeOfHand(h);
            w.homeFn = core::houseFunction(w.home);
            w.ofWorkHouse = !w.home.empty() && domain::isWorkHouse(w.homeFn);
            w.prof = w.ofWorkHouse ? 0 : core::professionOfHand(h);
            w.group = w.ofWorkHouse
                ? w.home : core::patrolTargetOfProfession(w.prof);
            w.jobs = c->getPermajobCount();
            w.playerJobs = w.jobs - core::modJobCountOf(h);
            if (w.playerJobs < 0) {
                w.playerJobs = 0;
            }
            // Diretriz 12(c): ferido descansa antes de trabalhar. Leitura
            // threaded -> so quando as filas estao limpas.
            w.resting = fence.threadsClear && needsRestBeforeWork(c);
            w.builderPlanned = constructionPlansFor(c);
            workers.push_back(w);
        }
    }

    // GATE DE THREAD (inv.21): a fase de atribuicao le currentOperators (std::set
    // mutado na WORKER THREAD do Kenshi). Ler durante a mutacao = data race = access
    // violation (foi a causa do crash). A cerca `open` so garante save/load; a leitura
    // de membros de worker-thread exige `threadsClear`. Adiar quando as filas nao estao
    // limpas (a passada e idempotente).
    if (!fence.threadsClear) {
        if (g_round - g_lastLog >= 10) {
            diag::log("ORG: filas nao-limpas -- adiando a organizacao (inv.21, "
                      "seguranca de thread p/ ler currentOperators).");
            g_lastLog = g_round;
        }
        return;
    }

    // The house of each station comes from the reading "Casas" of this very
    // round. When that reading did not happen (busy queues at that instant,
    // first rounds after a load) the map is old or empty, and acting on it
    // would take jobs back from the people of a house at their own stations.
    if (!housesReadThisRound()) {
        if (g_round - g_lastLog >= 10) {
            diag::log("ORG: a leitura das casas nao e desta rodada -- adiando "
                      "a organizacao.");
            g_lastLog = g_round;
        }
        return;
    }
    // A reading cut by a cap may miss the house of a station: then no job is
    // taken back because of houses.
    const bool housesCut = housesView().incomplete;
    // The houses with at least one person Work may use this round.
    std::set<std::string> peopledHouses;
    for (size_t w = 0; w < workers.size(); ++w) {
        if (workers[w].ofWorkHouse) {
            peopledHouses.insert(workers[w].home);
        }
    }

    // 2) every production station of the base, with its NEED and its house.
    Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
    // The game's research queue (Research::current, a member): how many
    // researches wait or run. -1 = the game gave no research object.
    int researchQueue = -1;
    if (pl->technology != 0) {
        researchQueue = static_cast<int>(pl->technology->current.size());
    }
    if (researchQueue > 0) {
        g_researchIdle = 0;
    } else {
        ++g_researchIdle;
    }
    std::set<std::string> mineKinds;     // for the log: what each "mine" is
    std::string benchNotes;              // for the log: the research benches
    int benches = 0;
    std::vector<Cand> cands;
    lektor<RootObject*> results;
    world->getObjectsWithinSphere(results, center, radius, BUILDING,
                                  LS_M0_MAX_RESULTS, 0);
    for (uint32_t i = 0; i < results.size()
                      && static_cast<int>(cands.size()) < ORG_MAX_STATIONS; ++i) {
        RootObject* o = results[i];
        if (o == 0) {
            continue;
        }
        Building* b = static_cast<Building*>(o);
        UseableStuff* us = b->getUseableStuff();
        ProductionBuilding* pb = b->getProductionBuilding();
        if (us == 0) {
            continue;
        }
        // A research bench is no ProductionBuilding (ResearchBuilding :
        // UseableStuff); the game's class of the building says what it is
        // (BCTYPE_RESEARCH, Building/Building.h:21).
        const bool research = pb == 0
            && b->getBuildingClass() == BCTYPE_RESEARCH;
        if (pb == 0 && !research) {
            continue; // so postos de producao operaveis (e as bancadas)
        }
        if (us->isBroken()) {
            continue;
        }
        if (!research && !us->needsOperating) {
            continue;
        }
        if (b->getTown() != town) {
            continue; // so a base (a town do anchor)
        }
        TaskType dt = us->getDefaultTask();
        if (research && adapters::buildingComplete(b)) {
            // What the game says of each bench, for the log (NOT seen
            // running in the game before 0.7.1).
            ++benches;
            if (benches <= 4) {
                std::ostringstream n;
                n << (benchNotes.empty() ? "" : "; ") << "\"" << b->getName()
                  << "\" vagas=" << us->numOperatorsMax << " tarefa="
                  << static_cast<int>(dt) << " gente_agora="
                  << us->currentOperators.size()
                  << " precisaOperador=" << (us->needsOperating ? "sim" : "nao")
                  << " jogoDizSemTrabalhoAgora="
                  << (us->dontNeedWorkRightNow() ? "sim" : "nao");
                benchNotes += n.str();
            }
        }
        if (dt == NULL_TASK) {
            continue;
        }
        if (!adapters::buildingComplete(b)) {
            continue; // em obra: ninguem opera ainda
        }
        if (research && us->numOperatorsMax <= 0) {
            continue;
        }
        {
            const BuildingFunction bf = b->getSpecialFunction();
            if (bf == BF_MINE || bf == BF_MINE_NATURAL) {
                std::ostringstream k;
                k << "\"" << b->getName() << "\": ";
                if (b->getBuildingClass() == BCTYPE_FARM) {
                    k << "fazenda (estacao comum)";
                } else {
                    k << "recurso " << adapters::worldResourceOf(b)
                      << (adapters::buildingMinesOre(b)
                              ? " (mina de minerio)" : " (estacao comum)");
                }
                mineKinds.insert(k.str());
            }
        }
        // uid, or the position when the game gave the building no uid.
        std::string uid = adapters::buildingKey(b);

        // People standing at the station now (the jobs of the mod at it are
        // counted below, from the ledger).
        const int cur = static_cast<int>(us->currentOperators.size());

        // Tier de necessidade (R3): produtiva > faminta > entupida; a
        // impossivel fica na lista (tier 0) so para se saber de que casa e.
        // A research bench: a person only while there is something to
        // research.
        const int tier = research ? (researchQueue > 0 ? 3 : 0) : tierOf(pb);

        Cand cd;
        cd.b = b;
        cd.uid = uid;
        cd.name = b->getName();
        cd.house = houseOfBuilding(uid);
        cd.trade = tradeOf(b);
        cd.research = research;
        cd.group = !cd.house.empty()
            ? cd.house : core::patrolTargetOfProfession(cd.trade);
        // A natural vein is for the miners only, also when the game counts
        // it as part of the town.
        cd.outside = cd.house.empty() && cd.trade == domain::TRADE_MINE
            && b->getSpecialFunction() == BF_MINE_NATURAL;
        cd.houseHasPeople = !cd.house.empty()
            && peopledHouses.count(cd.house) != 0;
        cd.dt = static_cast<int>(dt);
        cd.statUsed = static_cast<int>(us->getStatUsed());
        cd.maxSlots = us->numOperatorsMax;
        cd.cur = cur;
        cd.freeSlots = cd.maxSlots - cur;   // minus the ledger, below
        cd.tier = tier;
        cd.vein = pb != 0 ? pb->getMiningResourceLevel() : -1.0;
        cd.pos = b->getPosition();
        double ddx = cd.pos.x - center.x, ddy = cd.pos.y - center.y,
               ddz = cd.pos.z - center.z;
        cd.dist2 = ddx * ddx + ddy * ddy + ddz * ddz;
        cands.push_back(cd);
    }
    if (results.stuff != 0) { // so o array de RootObject*; os Building* seguem validos.
        free(results.stuff);
        results.stuff = 0;
        results.count = 0;
        results.maxSize = 0;
    }
    {
        std::string kinds;
        for (std::set<std::string>::const_iterator it = mineKinds.begin();
             it != mineKinds.end(); ++it) {
            kinds += (kinds.empty() ? "" : "; ") + *it;
        }
        if (!kinds.empty()) {
            kinds = "MINAS: o que o jogo marca como mina na base -- " + kinds;
            if (kinds != g_minesLogged) {
                g_minesLogged = kinds;
                diag::milestone(g_minesLogged);
            }
        }
        std::ostringstream r;
        r << "PESQUISA: " << benches << " bancada(s) pronta(s) na base";
        if (!benchNotes.empty()) {
            r << " (" << benchNotes << ")";
        }
        r << "; fila de pesquisa do jogo: ";
        if (researchQueue < 0) {
            r << "desconhecida";
        } else {
            r << researchQueue << " item(ns)";
        }
        if (benches > 0 && r.str() != g_researchLogged) {
            g_researchLogged = r.str();
            diag::milestone(g_researchLogged);
        }
    }
    // The natural veins around the base, for the Mineradores only (owner,
    // 2026-12-06): "sempre priorizar minerar proximo da base". Only veins
    // (BF_MINE_NATURAL: a mine somebody built outside our base is not ours),
    // only within the miner reach, and the sort below puts every mine in the
    // order of its distance to the centre. Read only when the base has a
    // miner, or while somebody still has a job of the mod at a vein (so
    // that job can be taken back when the person is no longer a miner).
    // Seen in the game (0.7.0): the veins have operator slots and take
    // permanent jobs, and the game counts some of them as part of the town
    // after a while -- so the town of a vein is not asked here: every vein
    // within reach that the scan of the base did not already list.
    {
        loadVeinList();
        bool anyMiner = false;
        for (size_t w = 0; w < workers.size() && !anyMiner; ++w) {
            anyMiner = workers[w].prof == domain::PROF_MINER;
        }
        if (!anyMiner) {
            const std::vector<core::JobRecord> jobs = core::jobRecords();
            for (size_t j = 0; j < jobs.size() && !anyMiner; ++j) {
                if (jobs[j].area != core::AREA_WORK
                    || jobs[j].subject.empty()) {
                    continue;
                }
                hand sh;
                sh.fromString(jobs[j].subject);
                Building* sb = sh.getBuilding();
                anyMiner = sb != 0
                           && sb->getSpecialFunction() == BF_MINE_NATURAL;
            }
        }
        if (anyMiner) {
            const float reach =
                radius * static_cast<float>(domain::MINER_REACH_FACTOR);
            int seen = 0, taken = 0, noUse = 0, noTask = 0, unfinished = 0;
            int notOre = 0;
            int remembered = 0;     // of the seen: not in the game's list now
            std::string names;
            // The veins to look at: the ones the game lists around the
            // base now, the other ones of the list the mod keeps
            // (glossary: Lista de veios), and the ones somebody has a job
            // of the mod at.
            std::vector<Building*> look;
            bool cut = false;
            listVeinsNow(world, center, reach, look, cut);
            if (g_veins.checkDue(g_round)) {
                checkVeinList();
            }
            saveVeinListIfChanged();
            const size_t listedNow = look.size();
            {
                std::set<std::string> more;
                {
                    const std::vector<domain::VeinEntry>& es =
                        g_veins.entries();
                    for (size_t e = 0; e < es.size(); ++e) {
                        more.insert(es[e].key);
                    }
                }
                const std::vector<core::JobRecord> jobs = core::jobRecords();
                for (size_t j = 0; j < jobs.size(); ++j) {
                    if (jobs[j].area == core::AREA_WORK
                        && !jobs[j].subject.empty()) {
                        more.insert(jobs[j].subject);
                    }
                }
                for (std::set<std::string>::const_iterator it = more.begin();
                     it != more.end(); ++it) {
                    hand vh;
                    vh.fromString(*it);
                    Building* b = vh.getBuilding();
                    if (b == 0 || b->getSpecialFunction() != BF_MINE_NATURAL) {
                        continue;
                    }
                    if (std::find(look.begin(), look.end(), b) == look.end()) {
                        look.push_back(b);
                    }
                }
            }
            for (size_t i = 0; i < look.size()
                            && static_cast<int>(cands.size()) < ORG_MAX_STATIONS;
                 ++i) {
                Building* b = look[i];
                bool listed = false;    // by the scan of the base, above
                for (size_t k = 0; k < cands.size() && !listed; ++k) {
                    listed = cands[k].b == b;
                }
                if (listed) {
                    continue;
                }
                const Ogre::Vector3 bp = b->getPosition();
                const double d2 = dist2Of(bp, center);
                if (!domain::withinMinerReach(d2, radius)) {
                    continue;
                }
                ++seen;
                if (i >= listedNow) {
                    ++remembered;
                }
                if (!adapters::buildingMinesOre(b)) {
                    ++notOre;   // the same rule as the scan of the base
                    continue;
                }
                UseableStuff* us = b->getUseableStuff();
                if (us == 0 || us->isBroken() || us->numOperatorsMax <= 0) {
                    ++noUse;
                    continue;
                }
                const TaskType dt = us->getDefaultTask();
                if (dt == NULL_TASK) {
                    ++noTask;
                    continue;
                }
                if (!adapters::buildingComplete(b)) {
                    ++unfinished;
                    continue;
                }
                ProductionBuilding* pb = b->getProductionBuilding();
                Cand cd;
                cd.b = b;
                cd.uid = adapters::buildingKey(b);
                cd.name = b->getName();
                cd.trade = domain::TRADE_MINE;
                cd.group = core::patrolTargetOfProfession(domain::PROF_MINER);
                cd.outside = true;
                cd.dt = static_cast<int>(dt);
                cd.statUsed = static_cast<int>(us->getStatUsed());
                cd.maxSlots = us->numOperatorsMax;
                cd.cur = static_cast<int>(us->currentOperators.size());
                cd.freeSlots = cd.maxSlots - cd.cur;
                cd.tier = tierOf(pb);
                cd.vein = pb != 0 ? pb->getMiningResourceLevel() : -1.0;
                cd.pos = bp;
                cd.dist2 = d2;
                cands.push_back(cd);
                if (++taken <= 4) {
                    if (!names.empty()) {
                        names += ", ";
                    }
                    names += cd.name;
                }
            }
            std::ostringstream s;
            s << "MINERADORES: veios naturais ao redor da base, ate "
              << static_cast<int>(reach) << " unidades do centro (raio da "
                 "base " << static_cast<int>(radius) << "; ~10 unidades = 1 "
                 "metro): " << seen << " visto(s), "
              << taken << " aproveitavel(is)";
            if (!names.empty()) {
                s << " (" << names << ")";
            }
            s << "; sem vaga de operador=" << noUse << ", sem tarefa="
              << noTask << ", incompleto(s)=" << unfinished
              << ", nao e minerio=" << notOre
              << "; " << remembered << " deles o jogo nao listou agora "
                 "(estao na lista de veios do mod, com " << g_veins.size()
              << " veio(s))"
              << (cut ? "; LEITURA CORTADA pelo limite de predios" : "");
            if (s.str() != g_veinsLogged) {
                g_veinsLogged = s.str();
                diag::milestone(g_veinsLogged);
            }
        } else if (g_veins.checkDue(g_round)) {
            // No miner: the list is still kept (owner, 2026-12-07: "confira
            // de tempos em tempos"), at the pace of the periodic check.
            const float reach =
                radius * static_cast<float>(domain::MINER_REACH_FACTOR);
            std::vector<Building*> listed;
            bool cut = false;
            listVeinsNow(world, center, reach, listed, cut);
            checkVeinList();
            saveVeinListIfChanged();
        }
    }

    // The station jobs the mod gave: who holds what. The place of a job is
    // kept as the text of a hand; it is matched to a station by the object
    // it resolves to, not by the text.
    std::vector<HeldJob> stationJobs;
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
            for (size_t ci = 0; ci < cands.size(); ++ci) {
                if (cands[ci].b == sb) {
                    HeldJob hj;
                    hj.rec = jobs[j];
                    hj.at = sb;
                    hj.cand = -1;       // set after the sort
                    stationJobs.push_back(hj);
                    ++cands[ci].held;
                    break;
                }
            }
        }
    }
    // Vaga efetiva (R2): capacidade - max(quem esta la agora, cargos do mod
    // na estacao pelo livro).
    for (size_t ci = 0; ci < cands.size(); ++ci) {
        Cand& cd = cands[ci];
        const int occupied = (cd.cur > cd.held) ? cd.cur : cd.held;
        cd.freeSlots = cd.maxSlots - occupied;
    }
    std::sort(cands.begin(), cands.end(), CandMoreNeedy());
    std::stable_partition(cands.begin(), cands.end(), ResearchFirst());
    putMinesNearestFirst(cands);
    for (size_t j = 0; j < stationJobs.size(); ++j) {
        for (size_t ci = 0; ci < cands.size(); ++ci) {
            if (cands[ci].b == stationJobs[j].at) {
                stationJobs[j].cand = static_cast<int>(ci);
                break;
            }
        }
    }

    // What each house can still take of its own stations: the jobs its
    // people have room for, and the slots nobody holds (by the ledger, so a
    // slot vacated a moment ago counts even while somebody still stands
    // there).
    std::map<std::string, HouseRoom> rooms;
    for (size_t w = 0; w < workers.size(); ++w) {
        const Worker& wk = workers[w];
        if (wk.group.empty() || wk.resting || wk.builderPlanned
            || wk.playerJobs > 0) {
            continue;
        }
        const int left = domain::maxJobsFor(wk.prof) - wk.jobs - wk.planned;
        if (left > 0) {
            rooms[wk.group].cap += left;
        }
    }
    for (size_t ci = 0; ci < cands.size(); ++ci) {
        const Cand& cd = cands[ci];
        if (!cd.group.empty() && cd.tier != 0 && cd.maxSlots > cd.held) {
            rooms[cd.group].unclaimed += cd.maxSlots - cd.held;
        }
    }

    // 3) jobs of the mod that no longer fit the person.
    //    (a) the role is not a work role any more, or (b) the person now
    //    lives in another work house: both follow directly from what the
    //    player did on the board, so they are written also while the area
    //    observes.
    //    (c) a floating person at a station of a house, when a person of
    //    that house can take that very slot: a choice of the mod, so only
    //    while the area acts, and never more jobs than the house can really
    //    fill -- per station (people able to take it > slots already free
    //    there) and per house (room of its people > slots already free).
    //    (d) a Minerador with more than one mine keeps the nearest; (e) a
    //    Minerador at a mine moves to a nearer one with a free slot, so the
    //    miners work together; (f) the researcher is freed when the game
    //    has had nothing to research for a while; (g) with research waiting
    //    and nobody free, the best free person leaves a station for the
    //    bench. Choices of the mod: only while the area acts.
    const bool observing = adapters::isObserving();
    int takenBack = 0;
    // (h) Jobs of the mod at a place the base does not list this round: a
    //     vein beyond the miner reach or one that cannot be worked. The
    //     person would walk far for it, or stand there. (Play session of
    //     0.7.1: every miner still held three or four far veins of 0.7.0.)
    {
        const std::vector<core::JobRecord> jobs = core::jobRecords();
        for (size_t j = 0; j < jobs.size() && takenBack < ORG_MAX_TAKE_BACK;
             ++j) {
            const core::JobRecord& rec = jobs[j];
            if (rec.area != core::AREA_WORK || rec.subject.empty()) {
                continue;
            }
            hand sh;
            sh.fromString(rec.subject);
            Building* sb = sh.getBuilding();
            if (sb == 0) {
                continue;   // the place is gone: the ledger deals with it
            }
            bool listed = false;
            for (size_t ci = 0; ci < cands.size() && !listed; ++ci) {
                listed = cands[ci].b == sb;
            }
            if (listed) {
                continue;
            }
            hand h;
            h.fromString(rec.worker);
            Character* c = h.getCharacter();
            if (c == 0 || !core::isResidentHand(h)
                || isSelectedByPlayer(pl, c)) {
                continue;
            }
            const bool vein = sb->getSpecialFunction() == BF_MINE_NATURAL;
            const char* why = 0;
            bool ownChoice = false;
            if (!core::mayWorkIn(c, core::AREA_WORK)) {
                why = "o papel da pessoa nao e mais de trabalho";
            } else if (vein
                       && core::professionOfHand(h) != domain::PROF_MINER) {
                why = "veio natural: so para quem e Minerador";
            } else if (vein && !observing) {
                why = "veio que a base nao usa (fora do alcance ou sem vaga "
                      "de operador): o minerador fica perto";
                ownChoice = true;
            }
            if (why == 0) {
                continue;
            }
            bool done = false;
            if (ownChoice) {
                done = core::takeBackJob(world, rec);
            } else {
                adapters::ApprovedWrite approved;
                done = core::takeBackJob(world, rec);
            }
            if (done) {
                ++takenBack;
                noteTakenBack(workers, rec.worker);
                diag::milestone(std::string("ORG devolve: \"") + rec.workerName
                                + "\" sai de \"" + rec.subjectName + "\" -- "
                                + why);
            }
        }
    }
    for (size_t j = 0; j < stationJobs.size() && takenBack < ORG_MAX_TAKE_BACK;
         ++j) {
        const core::JobRecord& rec = stationJobs[j].rec;
        const int ci = stationJobs[j].cand;
        if (ci < 0) {
            continue;
        }
        Cand& cd = cands[ci];
        hand h;
        h.fromString(rec.worker);
        Character* c = h.getCharacter();
        if (c == 0 || !core::isResidentHand(h) || isSelectedByPlayer(pl, c)) {
            continue;   // gone, out of the mod, or under the player's hand
        }
        const char* why = 0;
        int makeRoomFor = -1;   // (c): the person of the house the slot is for
        bool ownChoice = false; // (d), (e), (f): written only while acting
        int moveTo = -1;        // (e): the mine the miner goes to
        if (!core::mayWorkIn(c, core::AREA_WORK)) {
            why = "o papel da pessoa nao e mais de trabalho";
        } else if (cd.outside
                   && core::professionOfHand(h) != domain::PROF_MINER) {
            // Follows from the drag that took the profession away, like
            // (a) and (b): nobody but a miner works a natural vein.
            why = "veio natural: so para quem e Minerador";
        } else if (cd.research && !observing && researchQueue == 0
                   && g_researchIdle >= ORG_RESEARCH_IDLE) {
            why = "nada na fila de pesquisa do jogo: a pessoa fica livre de "
                  "novo";
            ownChoice = true;
        } else if (!housesCut) {
            const std::string home = core::homeOfHand(h);
            const int homeFn = core::houseFunction(home);
            const int cls = domain::classifyWorkerOf(
                home, homeFn, core::professionOfHand(h), cd.house, cd.trade);
            const int prof = core::professionOfHand(h);
            const bool ofWorkHouse = !home.empty()
                && domain::isWorkHouse(homeFn);
            // Trabalho avulso (glossary): a person with a profession at a
            // common station, while the profession has no slot for them.
            const bool oddJob = cls == domain::WORKER_NOT_ALLOWED
                && !ofWorkHouse && prof != domain::PROF_NONE
                && cd.house.empty() && cd.trade == domain::TRADE_NONE;
            if (oddJob) {
                if (!observing) {
                    const std::string grp =
                        core::patrolTargetOfProfession(prof);
                    bool holdsTrade = false;
                    for (size_t k = 0; k < stationJobs.size() && !holdsTrade;
                         ++k) {
                        const int oc = stationJobs[k].cand;
                        holdsTrade = oc >= 0
                            && stationJobs[k].rec.worker == rec.worker
                            && cands[oc].group == grp;
                    }
                    if (domain::oddJobEnds(prof, holdsTrade,
                                           tradeSlotOpen(grp, c, cands))) {
                        why = "ha vaga na profissao da pessoa: o trabalho "
                              "avulso termina";
                        ownChoice = true;
                    }
                }
            } else if (cls == domain::WORKER_NOT_ALLOWED) {
                why = ofWorkHouse
                    ? "a pessoa mora noutra casa de trabalho"
                    : "a profissao da pessoa nao e a desta estacao";
            } else if (cls == domain::WORKER_OF_TRADE && !observing
                       && cd.trade == domain::TRADE_MINE) {
                // (d) one mine per miner: the best placed of the ones held
                // (the list has the mines nearest first).
                int keep = ci;
                for (size_t k = 0; k < stationJobs.size(); ++k) {
                    const int oc = stationJobs[k].cand;
                    if (oc >= 0 && oc < keep
                        && stationJobs[k].rec.worker == rec.worker
                        && cands[oc].trade == domain::TRADE_MINE
                        && cands[oc].house.empty()) {
                        keep = oc;
                    }
                }
                if (keep != ci) {
                    why = "um minerador fica com uma mina so: a mais proxima "
                          "das que tinha";
                    ownChoice = true;
                } else {
                    // (e) together at the nearest mine. Only a miner who
                    // can be given the other mine right now.
                    bool movable = false;
                    for (size_t w = 0; w < workers.size(); ++w) {
                        const Worker& wk = workers[w];
                        if (wk.handKey == rec.worker) {
                            // ... and whose only job is this mine: with
                            // another one the miner could not be given
                            // the nearer mine (one mine per miner).
                            movable = !wk.resting && !wk.builderPlanned
                                && !wk.skip && wk.playerJobs == 0
                                && wk.jobs + wk.planned + wk.reserved == 1;
                            break;
                        }
                    }
                    for (size_t k = 0; movable && k < cands.size(); ++k) {
                        const Cand& o = cands[k];
                        if (static_cast<int>(k) == ci
                            || o.trade != domain::TRADE_MINE
                            || !o.house.empty()) {
                            continue;
                        }
                        if (!domain::minerShouldMove(
                                cd.tier, cd.dist2, o.tier, o.dist2,
                                o.freeSlots - o.incoming)) {
                            continue;
                        }
                        if (holds(stationJobs, rec.worker,
                                  static_cast<int>(k))
                            || core::isVetoed(c, o.b,
                                              static_cast<TaskType>(o.dt))) {
                            continue;
                        }
                        UseableStuff* ou = o.b->getUseableStuff();
                        if (ou == 0 || !ou->isFreeSlot(h)) {
                            continue;
                        }
                        moveTo = static_cast<int>(k);
                        break;
                    }
                    if (moveTo >= 0) {
                        why = "ha vaga numa mina mais perto do centro da "
                              "base: os mineradores trabalham juntos";
                        ownChoice = true;
                    }
                }
            } else if (cls == domain::WORKER_FLOATING && !observing
                       && !cd.group.empty() && cd.tier != 0) {
                const HouseRoom& room = rooms[cd.group];
                // The slots nobody holds that the group would fill before
                // displacing somebody here. For the miners that is only the
                // mines at least as near as this one (they fill the nearest
                // first): free veins farther out must not keep a free
                // person at a mine closer to the base.
                int unclaimed = room.unclaimed;
                // A free person at a mine placed before this one goes first:
                // the miner belongs at the best placed mine, whatever the
                // order of the jobs in the ledger.
                bool betterPlaced = false;
                if (cd.house.empty() && cd.trade == domain::TRADE_MINE) {
                    // "Before" is the order step 4 fills the mines in (the
                    // list: working ones first, then the nearest).
                    unclaimed = 0;
                    for (size_t k = 0; k < cands.size()
                                       && static_cast<int>(k) <= ci; ++k) {
                        const Cand& o = cands[k];
                        if (o.group == cd.group && o.tier != 0
                            && o.maxSlots > o.held) {
                            unclaimed += o.maxSlots - o.held;
                        }
                    }
                    for (size_t k = 0; k < stationJobs.size() && !betterPlaced;
                         ++k) {
                        const int oc = stationJobs[k].cand;
                        if (oc < 0 || oc >= ci
                            || stationJobs[k].rec.worker.empty()
                            || cands[oc].group != cd.group
                            || cands[oc].tier == 0) {
                            continue;
                        }
                        hand oh;
                        oh.fromString(stationJobs[k].rec.worker);
                        Character* other = oh.getCharacter();
                        betterPlaced = other != 0 && core::isResidentHand(oh)
                            && !isSelectedByPlayer(pl, other)
                            && core::professionOfHand(oh)
                                   != domain::PROF_MINER;
                    }
                }
                if (!betterPlaced
                    && room.cap - unclaimed - room.freed > 0) {
                    int able = 0;
                    int ableRoom = 0;   // jobs those people can still take
                    for (size_t w = 0; w < workers.size(); ++w) {
                        const Worker& wk = workers[w];
                        if (wk.skip
                            || !housePersonCanTake(wk, cd, ci, stationJobs)) {
                            continue;
                        }
                        ++able;
                        ableRoom += domain::maxJobsFor(wk.prof)
                                    - wk.jobs - wk.planned;
                        if (makeRoomFor < 0
                            || wk.jobs + wk.planned + wk.reserved
                                   < workers[makeRoomFor].jobs
                                         + workers[makeRoomFor].planned
                                         + workers[makeRoomFor].reserved) {
                            makeRoomFor = static_cast<int>(w);
                        }
                    }
                    const int freeByLedger =
                        cd.maxSlots > cd.held ? cd.maxSlots - cd.held : 0;
                    // The whole house may have room that the people able
                    // to take THIS station do not have (the others already
                    // hold it, or are vetoed here).
                    if (able > freeByLedger + cd.freed
                        && ableRoom - unclaimed - room.freed > 0) {
                        why = cd.house.empty()
                            ? "alguem com a profissao desta estacao pode pegar "
                              "esta vaga"
                            : "um morador da casa da estacao pode pegar esta "
                              "vaga";
                    } else {
                        makeRoomFor = -1;
                    }
                }
            }
        }
        if (why == 0) {
            continue;
        }
        bool done = false;
        if (makeRoomFor >= 0 || ownChoice) {
            done = core::takeBackJob(world, rec);       // (c)-(f): acting only
        } else {
            adapters::ApprovedWrite approved;           // (a), (b)
            done = core::takeBackJob(world, rec);
        }
        if (done) {
            ++takenBack;
            noteTakenBack(workers, rec.worker);
            ++cd.freed;
            if (!cd.group.empty()) {
                ++rooms[cd.group].freed;
            }
            if (makeRoomFor >= 0) {
                ++workers[makeRoomFor].reserved;
                g_vacatedFor[cd.uid] = g_round;
            }
            if (moveTo >= 0) {
                ++cands[moveTo].incoming;
            }
            diag::milestone(std::string("ORG devolve: \"") + rec.workerName
                            + "\" sai de \"" + cd.name + "\" -- " + why);
            stationJobs[j].rec.worker.clear(); // no longer a holder
        }
    }
    // (g) A research bench with something to research and nobody free to
    //     take it. In a base at work everybody has a job, so "the best
    //     free person" alone would leave research undone (the owner's
    //     complaint of 2026-12-06). The free person (no work house, no
    //     profession) with the best skill for the bench leaves the one
    //     station held, and step 4 below gives that person the bench. A
    //     choice of the mod: only while the area acts, one per round, and
    //     not again for the same bench for a while.
    if (!observing && takenBack < ORG_MAX_TAKE_BACK) {
        for (size_t bi = 0; bi < cands.size(); ++bi) {
            const Cand& bench = cands[bi];
            if (!bench.research || bench.tier == 0 || bench.freeSlots <= 0) {
                continue;
            }
            std::map<std::string, unsigned long>::const_iterator rp =
                g_researchPulled.find(bench.uid);
            if (rp != g_researchPulled.end()
                && g_round - rp->second < ORG_SWAP_COOLDOWN) {
                continue;
            }
            const TaskType benchTask = static_cast<TaskType>(bench.dt);
            bool someoneFree = false;
            for (size_t w = 0; w < workers.size() && !someoneFree; ++w) {
                const Worker& wk = workers[w];
                someoneFree = !wk.resting && !wk.builderPlanned && !wk.skip
                    && wk.jobs + wk.planned == 0
                    && domain::classifyWorkerOf(wk.home, wk.homeFn, wk.prof,
                                                bench.house, bench.trade)
                           == domain::WORKER_FLOATING
                    && !core::isVetoed(wk.c, bench.b, benchTask);
            }
            if (someoneFree) {
                continue;   // step 4 gives the bench to that person
            }
            int bestJob = -1, bestSkill = -1;
            for (size_t j = 0; j < stationJobs.size(); ++j) {
                const core::JobRecord& rec = stationJobs[j].rec;
                const int oc = stationJobs[j].cand;
                if (rec.worker.empty() || oc < 0 || cands[oc].research) {
                    continue;
                }
                for (size_t w = 0; w < workers.size(); ++w) {
                    const Worker& wk = workers[w];
                    if (wk.handKey != rec.worker) {
                        continue;
                    }
                    // Only a free person whose one job is this station.
                    if (wk.group.empty() && !wk.resting && !wk.builderPlanned
                        && !wk.skip && wk.playerJobs == 0 && wk.jobs == 1
                        && wk.planned == 0 && wk.reserved == 0
                        && !core::isVetoed(wk.c, bench.b, benchTask)) {
                        const int skill = skillOf(wk.c, bench.statUsed);
                        if (bestJob < 0 || skill > bestSkill) {
                            bestJob = static_cast<int>(j);
                            bestSkill = skill;
                        }
                    }
                    break;
                }
            }
            if (bestJob >= 0) {
                const core::JobRecord rec = stationJobs[bestJob].rec;
                Cand& from = cands[stationJobs[bestJob].cand];
                if (core::takeBackJob(world, rec)) {
                    ++takenBack;
                    g_researchPulled[bench.uid] = g_round;
                    noteTakenBack(workers, rec.worker);
                    ++from.freed;
                    if (!from.group.empty()) {
                        ++rooms[from.group].freed;
                    }
                    std::ostringstream s;
                    s << "ORG devolve: \"" << rec.workerName << "\" sai de \""
                      << from.name << "\" -- ha pesquisa na fila e ninguem "
                         "livre: vai para \"" << bench.name
                      << "\" quem tem a melhor habilidade entre os livres ("
                      << bestSkill << ")";
                    diag::milestone(s.str());
                    stationJobs[bestJob].rec.worker.clear();
                }
            }
            break;  // one bench per round
        }
    }
    for (size_t w = 0; w < workers.size(); ++w) {
        // Only step 3 counts with it -- except for a miner a slot was
        // vacated for: with one mine per miner, taking another mine in
        // this very round would only be undone in the next one. The miner
        // waits one round for the slot.
        if (workers[w].prof != domain::PROF_MINER) {
            workers[w].reserved = 0;
        }
    }

    // 4) ENCHE cada estacao ate a capacidade (concentracao), na ordem da
    //    necessidade. A station of a house goes first to the people of that
    //    house, who share its stations; when none of them can take it, and
    //    for a station with no house, to the idle people without a work
    //    house.
    int assigned = 0, proposed = 0;
    for (size_t ci = 0; ci < cands.size() && assigned < ORG_MAX_ASSIGN; ++ci) {
        Cand& cd = cands[ci];
        if (cd.tier == 0) {
            continue; // cadeia quebrada: um operador so ficaria parado
        }
        while (cd.freeSlots > 0 && assigned < ORG_MAX_ASSIGN) {
            int best = -1;
            bool viaHouse = false;
            bool bestOdd = false;     // Trabalho avulso (glossary)
            bool houseWaits = false;  // a person of the house could take it,
                                      // but the writer refused them this round
            domain::PickCandidate bestPick;
            if (!cd.group.empty()) {
                for (size_t w = 0; w < workers.size(); ++w) {
                    const Worker& wk = workers[w];
                    if (!housePersonCanTake(wk, cd, static_cast<int>(ci),
                                            stationJobs)) {
                        continue;
                    }
                    if (wk.skip) {
                        houseWaits = true;
                        continue;
                    }
                    const domain::PickCandidate pick(
                        skillOf(wk.c, cd.statUsed), wk.jobs + wk.planned,
                        dist2Of(wk.c->getPosition(), cd.pos));
                    if (best < 0 || domain::betterHousePick(pick, bestPick)) {
                        best = static_cast<int>(w);
                        bestPick = pick;
                    }
                }
                viaHouse = best >= 0;
            }
            if (best < 0 && !houseWaits && !cd.group.empty()) {
                std::map<std::string, unsigned long>::iterator vf =
                    g_vacatedFor.find(cd.uid);
                if (vf != g_vacatedFor.end()) {
                    if (g_round - vf->second < ORG_VACATED_HOLD) {
                        houseWaits = true;  // kept for the house a little
                    } else {
                        g_vacatedFor.erase(vf);
                    }
                }
            }
            if (best < 0 && !houseWaits) {
                for (size_t w = 0; w < workers.size(); ++w) {
                    const Worker& wk = workers[w];
                    if (wk.resting || wk.builderPlanned || wk.skip) {
                        continue;
                    }
                    // Anybody without a work house, idle.
                    if (wk.jobs + wk.planned != 0) {
                        continue;
                    }
                    // ... or somebody with a profession that has no slot
                    // for them now (Trabalho avulso).
                    bool odd = false;
                    if (domain::classifyWorkerOf(wk.home, wk.homeFn, wk.prof,
                                                 cd.house, cd.trade)
                            != domain::WORKER_FLOATING) {
                        odd = !wk.ofWorkHouse && wk.reserved == 0
                            && wk.playerJobs == 0
                            && domain::mayTakeOddJob(
                                   wk.prof, wk.jobs + wk.planned,
                                   tradeSlotOpen(wk.group, wk.c, cands),
                                   cd.trade, !cd.house.empty());
                        if (!odd) {
                            continue;
                        }
                    }
                    if (cd.outside) {
                        continue;   // a natural vein: only the miners,
                                    // above
                    }
                    if (holds(stationJobs, wk.handKey, static_cast<int>(ci))
                        || wk.plannedAt.count(cd.uid) != 0) {
                        continue;   // already at this station
                    }
                    // ADR-036: a veto forbids this person at this station
                    // (job removed by hand, or proposal refused): next best.
                    if (core::isVetoed(wk.c, cd.b,
                                       static_cast<TaskType>(cd.dt))) {
                        continue;
                    }
                    const domain::PickCandidate pick(
                        skillOf(wk.c, cd.statUsed), 0,
                        dist2Of(wk.c->getPosition(), cd.pos));
                    // A free person before an odd job; then the pick.
                    if (best < 0 || (bestOdd && !odd)
                        || (bestOdd == odd
                            && domain::betterFloatingPick(pick, bestPick))) {
                        best = static_cast<int>(w);
                        bestPick = pick;
                        bestOdd = odd;
                    }
                }
            }
            if (best < 0) {
                break; // ninguem para esta estacao -> a proxima
            }
            Worker& wk = workers[best];
            hand wh(wk.c); // Character* -> RootObjectBase*
            UseableStuff* us = cd.b->getUseableStuff();
            if (us == 0 || !us->isFreeSlot(wh)) {
                // guarda final por-worker: sem vaga real p/ este worker nesta estacao.
                // Nao consome o worker; encerra esta estacao (a contagem discorda do nativo).
                break;
            }
            const core::Why why = viaHouse
                ? core::Why(cd.house.empty() ? core::WHY_TRADE_STATION
                                             : core::WHY_HOUSE_STATION,
                            cd.statUsed < 0 ? -1 : bestPick.skill, bestPick.jobs)
                : core::Why(core::WHY_STATION_VACANT,
                            cd.statUsed < 0 ? -1 : bestPick.skill, cd.freeSlots);
            adapters::EmitResult r =
                adapters::emitAddPermajob(mode, fence, wk.c, cd.b,
                                          static_cast<TaskType>(cd.dt), cd.pos,
                                          why);
            if (r == adapters::EMIT_OK) {
                ++wk.planned;
                wk.plannedAt.insert(cd.uid);
                --cd.freeSlots;
                ++assigned;
                std::ostringstream s;
                s << "  ORG staff: \"" << wk.c->getName() << "\" (skill=";
                if (cd.statUsed < 0) {
                    s << "n/a";
                } else {
                    s << bestPick.skill;
                }
                s << ") -> predio " << (cd.uid.empty() ? std::string("?") : cd.uid)
                  << " tier=" << cd.tier << " vaga_restante=" << cd.freeSlots
                  << " task=" << cd.dt << " \"" << cd.name << "\" -- "
                  << (viaHouse
                          ? (cd.house.empty() ? "e a profissao da pessoa"
                                              : "morador da casa da estacao")
                          : (cd.house.empty()
                                 ? (cd.trade != domain::TRADE_NONE
                                        ? "estacao sem casa, e ninguem da "
                                          "profissao pode pegar esta vaga agora"
                                        : (bestOdd
                                               ? "trabalho avulso: nao ha "
                                                 "vaga na profissao da pessoa "
                                                 "agora"
                                               : "estacao sem casa"))
                                 : (cd.houseHasPeople
                                        ? "nenhum morador da casa pode pegar "
                                          "esta vaga agora"
                                        : "casa sem moradores")))
                  << ", cargos que ja tinha=" << bestPick.jobs;
                diag::log(s.str());
            } else if (r == adapters::EMIT_PROPOSED) {
                // Observando (ADR-035): became a proposal. Person and slot
                // count as planned for this round; nothing was written.
                ++wk.planned;
                wk.plannedAt.insert(cd.uid);
                --cd.freeSlots;
                ++proposed;
            } else {
                // worker problematico (nao-autoridade): fora desta rodada
                // (nao trava a estacao).
                wk.skip = true;
            }
        }
    }

    // 5) TROCA POR HABILIDADE (glossary): an idle person clearly better than
    //    the holder of a slot. One per round, only when the area acts by
    //    itself, never twice in a row at the same station, a pause after
    //    any swap, and no second swap for the same idle person before that
    //    person is placed. The slot is only vacated here: next round the
    //    best idle person takes it.
    for (std::map<std::string, unsigned long>::iterator sw =
             g_swapWaiting.begin(); sw != g_swapWaiting.end();) {
        bool stillIdle = false;
        for (size_t w = 0; w < workers.size(); ++w) {
            if (workers[w].handKey == sw->first) {
                stillIdle = workers[w].jobs + workers[w].planned == 0;
                break;
            }
        }
        if (!stillIdle || g_round - sw->second >= ORG_SWAP_COOLDOWN) {
            g_swapWaiting.erase(sw++);
        } else {
            ++sw;
        }
    }
    const bool swapPaused = g_lastSwapRound != 0
        && g_round - g_lastSwapRound < ORG_SWAP_PAUSE;
    if (!adapters::isObserving() && !swapPaused
        && takenBack < ORG_MAX_TAKE_BACK) {
        int bestJob = -1, bestCand = -1, bestGain = 0;
        std::string bestName, bestKey;
        int bestIdleSkill = 0, bestHolderSkill = 0;
        for (size_t w = 0; w < workers.size(); ++w) {
            const Worker& wk = workers[w];
            if (wk.resting || wk.builderPlanned || wk.skip
                || !wk.group.empty()
                || wk.jobs + wk.planned != 0
                || g_swapWaiting.count(wk.handKey) != 0) {
                continue;   // only idle people without a work house
            }
            for (size_t j = 0; j < stationJobs.size(); ++j) {
                const core::JobRecord& rec = stationJobs[j].rec;
                if (rec.worker.empty() || rec.worker == wk.handKey) {
                    continue;
                }
                const int ci = stationJobs[j].cand;
                if (ci < 0 || cands[ci].statUsed < 0 || cands[ci].tier == 0
                    || cands[ci].outside) {
                    continue;
                }
                std::map<std::string, unsigned long>::const_iterator sw =
                    g_swappedAt.find(cands[ci].uid);
                if (sw != g_swappedAt.end()
                    && g_round - sw->second < ORG_SWAP_COOLDOWN) {
                    continue;
                }
                hand hh;
                hh.fromString(rec.worker);
                Character* holder = hh.getCharacter();
                if (holder == 0 || !eligible(holder)
                    || isSelectedByPlayer(pl, holder)
                    || !core::mayWorkIn(holder, core::AREA_WORK)) {
                    continue;
                }
                if (housesCut && cands[ci].house.empty()) {
                    // The reading of the houses was cut: this station may
                    // belong to the house the holder lives in.
                    const std::string holderHome = core::homeOfHand(hh);
                    if (!holderHome.empty()
                        && domain::isWorkHouse(
                               core::houseFunction(holderHome))) {
                        continue;
                    }
                }
                if (!cands[ci].group.empty()) {
                    // A person of the house at a station of the house is
                    // never swapped out by somebody from outside; and when
                    // a person of the house can take the slot, it would go
                    // to them, not to the idle one.
                    const std::string holderHome = core::homeOfHand(hh);
                    if (domain::classifyWorkerOf(
                            holderHome, core::houseFunction(holderHome),
                            core::professionOfHand(hh), cands[ci].house,
                            cands[ci].trade) != domain::WORKER_FLOATING) {
                        continue;
                    }
                    bool houseTakes = false;
                    for (size_t x = 0; x < workers.size() && !houseTakes; ++x) {
                        houseTakes = housePersonCanTake(workers[x], cands[ci],
                                                        ci, stationJobs);
                    }
                    if (houseTakes) {
                        continue;
                    }
                }
                if (core::isVetoed(wk.c, cands[ci].b,
                                   static_cast<TaskType>(cands[ci].dt))) {
                    continue;
                }
                const int idleSkill = skillOf(wk.c, cands[ci].statUsed);
                const int holderSkill = skillOf(holder, cands[ci].statUsed);
                if (!domain::shouldSwap(idleSkill, holderSkill)) {
                    continue;
                }
                const int gain = idleSkill - holderSkill;
                if (bestJob < 0 || gain > bestGain) {
                    bestJob = static_cast<int>(j);
                    bestCand = ci;
                    bestGain = gain;
                    bestName = wk.c->getName();
                    bestKey = wk.handKey;
                    bestIdleSkill = idleSkill;
                    bestHolderSkill = holderSkill;
                }
            }
        }
        if (bestJob >= 0
            && core::takeBackJob(world, stationJobs[bestJob].rec)) {
            ++takenBack;
            g_swappedAt[cands[bestCand].uid] = g_round;
            g_lastSwapRound = g_round;
            g_swapWaiting[bestKey] = g_round;
            noteTakenBack(workers, stationJobs[bestJob].rec.worker);
            std::ostringstream s;
            s << "ORG troca: \"" << stationJobs[bestJob].rec.workerName
              << "\" (skill=" << bestHolderSkill << ") sai de \""
              << cands[bestCand].name << "\" para dar lugar a \"" << bestName
              << "\" (skill=" << bestIdleSkill << "), que esta livre";
            diag::milestone(s.str());
        }
    }

    int idle = 0, withVacancy = 0;
    for (size_t w = 0; w < workers.size(); ++w) {
        if (workers[w].jobs + workers[w].planned == 0) {
            ++idle;
        }
        if (workers[w].resting) {
            ++skippedResting;
        }
    }
    for (size_t ci = 0; ci < cands.size(); ++ci) {
        if (cands[ci].tier != 0 && cands[ci].freeSlots > 0) {
            ++withVacancy;
        }
    }
    if (assigned > 0 || takenBack > 0) {
        std::ostringstream s;
        s << "ORG RUN #" << g_round << ": " << assigned << " operadores alocados"
          << ", " << takenBack << " cargo(s) devolvido(s) nesta rodada ("
          << workers.size() << " pessoas de trabalho, " << idle
          << " ainda sem cargo; " << cands.size() << " estacoes, " << withVacancy
          << " ainda com vaga; casa primeiro, depois habilidade e distancia";
        if (skippedSelected > 0) {
            s << "; pulou " << skippedSelected << " selecionado(s) [R1]";
        }
        if (skippedResting > 0) {
            s << "; " << skippedResting << " ferido(s) em DESCANSO [dir.12c]";
        }
        s << ").";
        diag::milestone(s.str());
    } else if (g_round - g_lastLog >= 10) {
        std::ostringstream s;
        s << "ORG RUN #" << g_round << ": 0 alocacoes (" << workers.size()
          << " pessoas de trabalho, " << idle << " sem cargo; " << cands.size()
          << " estacoes, " << withVacancy << " com vaga; " << proposed
          << " proposta(s)).";
        diag::log(s.str());
        g_lastLog = g_round;
    }
}

void resetStaffingAssignments() {
    g_swappedAt.clear();
    g_swapWaiting.clear();
    g_vacatedFor.clear();
    g_lastSwapRound = 0;
    g_veinsLogged.clear();
    forgetVeinList();
    g_minesLogged.clear();
    g_researchLogged.clear();
    g_researchIdle = 0;
    g_researchPulled.clear();
}

VeinListView veinListView() {
    VeinListView v;
    v.total = static_cast<int>(g_veins.size());
    v.notListed = g_veinsNotListed;
    v.checked = g_veinsChecked;
    return v;
}

} // namespace features
} // namespace ls
