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
//   - a station with no house, or of a house with nobody living in it, goes
//     to the idle people without a work house: best skill, then the nearest;
//   - a job of the mod that no longer fits (role changed, moved to another
//     house, the house of the station got its own people) is taken back;
//   - Troca por habilidade: an idle person at least 5 points better than
//     the holder of a slot takes the place (area Agindo only).
// A base with no house function set behaves as in v2, plus the distance
// tie-break and the swap.
#include "features/Staffing.h"
#include "core/LsConfig.h"
#include "core/RunSwitches.h"
#include "core/Roster.h"
#include "core/Diagnostics.h"
#include "core/LifecycleGate.h"
#include "adapters/OrderEmitter.h"
#include "adapters/BuildingKey.h"
#include "core/SaveState.h"   // isResident (ADR-034)
#include "core/JobLedger.h"   // isVetoed (ADR-036), takeBackJob
#include "domain/HousePolicy.h"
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
static const int      ORG_MAX_TAKE_BACK   = 4;   // cargos devolvidos por rodada
static const unsigned long ORG_SWAP_COOLDOWN = 30; // rodadas entre trocas na
                                                   // mesma estacao (~5 min)

enum OrgPhase { ORG_CLEAR = 0, ORG_RUN };
OrgPhase      g_phase = ORG_CLEAR;
unsigned long g_round = 0;
unsigned long g_lastLog = 0;

// Quantos operadores JA atribuimos a cada predio (uid), nesta sessao. Substitui o
// antigo set booleano "staffado sim/nao" -- que era INCOMPATIVEL com multi-slot
// (R2): impedia a 2a/3a pessoa numa mina. A vaga efetiva de uma estacao =
// numOperatorsMax - max(currentOperators, o que NOS ja atribuimos). O max cobre a
// defasagem entre atribuir e o worker chegar fisicamente ao currentOperators (sem
// isso, super-atribuiria enquanto o worker faz pathing). Reset natural ao recarregar a DLL.
std::map<std::string, int> g_assignedTo;
// Round of the last "Troca por habilidade" at each station.
std::map<std::string, unsigned long> g_swappedAt;

// Candidata a receber operadores nesta rodada (lida atras da cerca de thread).
struct Cand {
    Building*   b;
    std::string uid;
    std::string name;
    std::string house;     // key of the house the station belongs to; "" = none
    bool        houseHasPeople; // that house has people living in it
    int         dt;        // TaskType default da estacao (getDefaultTask)
    int         statUsed;  // stat exigido (-1 = n/a)
    int         freeSlots; // vagas efetivas, ja descontando nativos + nossos
                           // (<= 0: cheia)
    int         tier;      // 3=produtiva 2=faminta 1=entupida 0=impossivel
    double      vein;      // riqueza do veio (desempate; -1 = n/a)
    double      dist2;     // distancia^2 ao centro da base (ultimo desempate)
    Ogre::Vector3 pos;
    Cand() : b(0), houseHasPeople(false), dt(0), statUsed(-1), freeSlots(0),
             tier(0), vein(-1.0), dist2(0.0), pos(0.0f, 0.0f, 0.0f) {}
};

// One person Work may use this round.
struct Worker {
    Character*  c;
    std::string handKey;
    std::string home;      // key of the house the person lives in; "" = none
    int         homeFn;    // domain::HouseFunction of that house
    bool        ofWorkHouse;
    int         jobs;      // permanent jobs now
    int         playerJobs;// of those, not given by the mod
    int         planned;   // jobs given or proposed in this round
    bool        resting;
    bool        builderPlanned; // Construction proposed the builder job
    bool        skip;      // the writer refused this person this round
    std::set<std::string> plannedAt;    // stations of this round
    Worker() : c(0), homeFn(0), ofWorkHouse(false), jobs(0), playerJobs(0),
               planned(0), resting(false), builderPlanned(false), skip(false) {}
};

// A station job the mod gave, with the station it is at.
struct HeldJob {
    core::JobRecord rec;
    int             cand;  // index of the station in the list of this round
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

// Is there a person of this house who could take one more of its jobs now?
bool houseHasFreeHand(const std::vector<Worker>& workers,
                      const std::string& house) {
    for (size_t w = 0; w < workers.size(); ++w) {
        const Worker& wk = workers[w];
        if (wk.home == house && wk.ofWorkHouse && !wk.resting
            && wk.playerJobs == 0
            && wk.jobs + wk.planned < domain::HOUSE_MAX_JOBS_PER_PERSON) {
            return true;
        }
    }
    return false;
}

// Books after the mod took a job back: the person has one job less. The
// slot is not counted as free in this round: the person may still be
// standing at the station.
void noteTakenBack(const Cand& cd, std::vector<Worker>& workers,
                   const std::string& workerKey) {
    if (!cd.uid.empty()) {
        std::map<std::string, int>::iterator it = g_assignedTo.find(cd.uid);
        if (it != g_assignedTo.end() && it->second > 0) {
            --it->second;
        }
    }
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
    // Limpou tudo: zera tambem a contabilidade das nossas atribuicoes (recomeco limpo).
    g_assignedTo.clear();
    g_swappedAt.clear();
}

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
    TownBase* town = anchor->getCurrentTownLocation();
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

    // 2) every production station of the base, with its NEED and its house.
    Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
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
        if (us == 0 || pb == 0) {
            continue; // so postos de producao operaveis
        }
        if (!us->needsOperating || us->isBroken()) {
            continue;
        }
        if (b->getTown() != town) {
            continue; // so a base (a town do anchor)
        }
        TaskType dt = us->getDefaultTask();
        if (dt == NULL_TASK) {
            continue;
        }
        if (!adapters::buildingComplete(b)) {
            continue; // em obra: ninguem opera ainda
        }
        // uid, or the position when the game gave the building no uid.
        std::string uid = adapters::buildingKey(b);

        // Vaga efetiva (R2): capacidade - max(ocupantes atuais, o que nos ja atribuimos).
        int cur = static_cast<int>(us->currentOperators.size());
        int ours = 0;
        if (!uid.empty()) {
            std::map<std::string, int>::iterator it = g_assignedTo.find(uid);
            if (it != g_assignedTo.end()) {
                ours = it->second;
                // DECAIMENTO (auditoria 27/07): o ledger era monotono -- morte,
                // remocao manual ou limpeza deixavam a estacao "cheia" p/ sempre
                // (ours nunca descia; occupied=max travava freeSlots<=0). Quando
                // a realidade mostra MENOS gente que o ledger, decai 1/rodada:
                // cobre o pathing (defasagem legitima de poucas rodadas) e se
                // auto-corrige apos qualquer perda em ~ours rodadas.
                if (cur < ours) {
                    --it->second;
                    ours = it->second;
                }
            }
        }
        int occupied = (cur > ours) ? cur : ours;

        // Tier de necessidade (R3): produtiva > faminta > entupida; a
        // impossivel fica na lista (tier 0) so para se saber de que casa e.
        int tier;
        switch (pb->productionState) {
            case ProductionBuilding::PRODUCTION_NORMAL:     tier = 3; break;
            case ProductionBuilding::PRODUCTION_STARVED:    tier = 2; break;
            case ProductionBuilding::PRODUCTION_FULL:       tier = 1; break;
            case ProductionBuilding::PRODUCTION_IMPOSSIBLE: tier = 0; break;
            default:                                        tier = 3; break; // operavel
        }

        Cand cd;
        cd.b = b;
        cd.uid = uid;
        cd.name = b->getName();
        cd.house = houseOfBuilding(uid);
        cd.houseHasPeople = !cd.house.empty()
            && core::houseResidentCount(cd.house) > 0;
        cd.dt = static_cast<int>(dt);
        cd.statUsed = static_cast<int>(us->getStatUsed());
        cd.freeSlots = us->numOperatorsMax - occupied;
        cd.tier = tier;
        cd.vein = pb->getMiningResourceLevel();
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
    std::sort(cands.begin(), cands.end(), CandMoreNeedy());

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
            HeldJob hj;
            hj.rec = jobs[j];
            hj.cand = -1;
            for (size_t ci = 0; ci < cands.size(); ++ci) {
                if (cands[ci].b == sb) {
                    hj.cand = static_cast<int>(ci);
                    break;
                }
            }
            if (hj.cand >= 0) {
                stationJobs.push_back(hj);
            }
        }
    }

    // 3) jobs of the mod that no longer fit the person: the role changed, the
    //    person moved to another house, or the house of the station now has
    //    its own people. The first two follow directly from what the player
    //    did on the board, so they are written also while the area observes.
    //    The third is a choice of the mod: only while the area acts.
    const bool observing = adapters::isObserving();
    int takenBack = 0;
    for (size_t j = 0; j < stationJobs.size() && takenBack < ORG_MAX_TAKE_BACK;
         ++j) {
        const core::JobRecord& rec = stationJobs[j].rec;
        const int ci = stationJobs[j].cand;
        hand h;
        h.fromString(rec.worker);
        Character* c = h.getCharacter();
        if (c == 0 || !core::isResidentHand(h) || isSelectedByPlayer(pl, c)) {
            continue;   // gone, out of the mod, or under the player's hand
        }
        const char* why = 0;
        if (!core::mayWorkIn(c, core::AREA_WORK)) {
            why = "o papel da pessoa nao e mais de trabalho";
        } else {
            const std::string home = core::homeOfHand(h);
            const int cls = domain::classifyWorker(
                home, core::houseFunction(home), cands[ci].house);
            if (cls == domain::WORKER_NOT_ALLOWED) {
                why = "a pessoa mora noutra casa de trabalho";
            } else if (!observing && cls == domain::WORKER_FLOATING
                       && cands[ci].houseHasPeople
                       && houseHasFreeHand(workers, cands[ci].house)) {
                why = "a casa da estacao tem moradores para ela";
            }
        }
        if (why == 0) {
            continue;
        }
        adapters::ApprovedWrite approved;
        if (core::takeBackJob(world, rec)) {
            ++takenBack;
            noteTakenBack(cands[ci], workers, rec.worker);
            diag::milestone(std::string("ORG devolve: \"") + rec.workerName
                            + "\" sai de \"" + cands[ci].name + "\" -- " + why);
            stationJobs[j].rec.worker.clear(); // no longer a holder
        }
    }

    // 4) ENCHE cada estacao ate a capacidade (concentracao), na ordem da
    //    necessidade.
    int assigned = 0, proposed = 0;
    for (size_t ci = 0; ci < cands.size() && assigned < ORG_MAX_ASSIGN; ++ci) {
        Cand& cd = cands[ci];
        if (cd.tier == 0) {
            continue; // cadeia quebrada: um operador so ficaria parado
        }
        while (cd.freeSlots > 0 && assigned < ORG_MAX_ASSIGN) {
            int best = -1;
            domain::PickCandidate bestPick;
            for (size_t w = 0; w < workers.size(); ++w) {
                Worker& wk = workers[w];
                if (wk.resting || wk.builderPlanned || wk.skip) {
                    continue;
                }
                const int cls = domain::classifyWorker(wk.home, wk.homeFn,
                                                       cd.house);
                if (cd.houseHasPeople) {
                    // A station of a house with people: only they take it,
                    // and they share the stations of the house.
                    if (cls != domain::WORKER_OF_HOUSE || wk.playerJobs > 0
                        || wk.jobs + wk.planned
                               >= domain::HOUSE_MAX_JOBS_PER_PERSON) {
                        continue;
                    }
                } else {
                    // Anybody without a work house, idle.
                    if (cls != domain::WORKER_FLOATING
                        || wk.jobs + wk.planned != 0) {
                        continue;
                    }
                }
                if (holds(stationJobs, wk.handKey, static_cast<int>(ci))
                    || wk.plannedAt.count(cd.uid) != 0) {
                    continue;   // already at this station
                }
                // ADR-036: a veto forbids this person at this station
                // (job removed by hand, or proposal refused): next best one.
                if (core::isVetoed(wk.c, cd.b, static_cast<TaskType>(cd.dt))) {
                    continue;
                }
                const domain::PickCandidate pick(
                    skillOf(wk.c, cd.statUsed), wk.jobs + wk.planned,
                    dist2Of(wk.c->getPosition(), cd.pos));
                const bool better = best < 0
                    || (cd.houseHasPeople
                            ? domain::betterHousePick(pick, bestPick)
                            : domain::betterFloatingPick(pick, bestPick));
                if (better) {
                    best = static_cast<int>(w);
                    bestPick = pick;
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
            const core::Why why = cd.houseHasPeople
                ? core::Why(core::WHY_HOUSE_STATION,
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
                if (!cd.uid.empty()) {
                    g_assignedTo[cd.uid] += 1;
                }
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
                  << (cd.houseHasPeople
                          ? "morador da casa da estacao"
                          : (cd.house.empty() ? "estacao sem casa"
                                              : "casa sem moradores"))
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
    //    itself, and never twice in a row at the same station. The slot is
    //    only vacated here: next round the best idle person takes it.
    if (!adapters::isObserving() && takenBack < ORG_MAX_TAKE_BACK) {
        int bestJob = -1, bestCand = -1, bestGain = 0;
        std::string bestName;
        int bestIdleSkill = 0, bestHolderSkill = 0;
        for (size_t w = 0; w < workers.size(); ++w) {
            const Worker& wk = workers[w];
            if (wk.resting || wk.builderPlanned || wk.skip || wk.ofWorkHouse
                || wk.jobs + wk.planned != 0) {
                continue;   // only idle people without a work house
            }
            for (size_t j = 0; j < stationJobs.size(); ++j) {
                const core::JobRecord& rec = stationJobs[j].rec;
                if (rec.worker.empty() || rec.worker == wk.handKey) {
                    continue;
                }
                const int ci = stationJobs[j].cand;
                if (cands[ci].houseHasPeople
                    || cands[ci].statUsed < 0 || cands[ci].tier == 0) {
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
                    bestIdleSkill = idleSkill;
                    bestHolderSkill = holderSkill;
                }
            }
        }
        if (bestJob >= 0
            && core::takeBackJob(world, stationJobs[bestJob].rec)) {
            ++takenBack;
            g_swappedAt[cands[bestCand].uid] = g_round;
            noteTakenBack(cands[bestCand], workers,
                          stationJobs[bestJob].rec.worker);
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
    g_assignedTo.clear();
    g_swappedAt.clear();
}

} // namespace features
} // namespace ls
