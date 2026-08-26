// Living Settlements -- tests/unit/test_taskboard.cpp
// Testes de TaskBoard (classificacao de lacunas + lanes + servedBy) e
// WorkerPool (filtro de despachaveis). Dominio puro.
//
//   (uma linha) g++ -std=c++03 -Wall -Wextra -I../../plugin/src
//   ../../plugin/src/domain/WorkModel.cpp
//   ../../plugin/src/domain/OperatorReconciler.cpp
//   ../../plugin/src/domain/TaskBoard.cpp
//   ../../plugin/src/domain/WorkerPool.cpp
//   test_taskboard.cpp -o test_taskboard
#include "domain/WorkModel.h"
#include "domain/TaskBoard.h"
#include "domain/WorkerPool.h"
#include "domain/OperatorReconciler.h"

#include <iostream>
#include <vector>
#include <cstddef>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

static StationView makeStation(const StationId& id, bool needsOp, int maxOp,
                               int prodState, bool powerOk, bool broken,
                               bool dontNeedWork, int statUsed,
                               int workClass = WC_PRODUCTION) {
    StationView s;
    s.id = id; s.needsOperating = needsOp; s.operatorsMax = maxOp;
    s.productionState = prodState; s.powerOk = powerOk; s.broken = broken;
    s.dontNeedWork = dontNeedWork; s.statUsed = statUsed;
    s.workClass = workClass;
    // Por padrao a estacao foi OBSERVADA nesta rodada (thread-safe); testes de
    // rodada nao-observada desligam pontualmente (inv.21 / F1).
    s.operatorsObserved = true; s.prodObserved = true;
    return s;
}

static WorkerView makeIdleWorker(const WorkerId& id) {
    WorkerView w;
    w.id = id; w.name = id;
    w.isIdle = true;
    w.canTakeOrders = true;   // autorizavel por padrao; testes desligam pontualmente
    return w;
}

static int countType(const std::vector<Gap>& g, GapType t) {
    int n = 0;
    for (std::size_t i = 0; i < g.size(); ++i) if (g[i].type == t) ++n;
    return n;
}

static void test_gaps_classification() {
    WorldSnapshot snap;
    snap.readGateOpen = true;

    // s1: posto NORMAL sem operador com vaga -> UNMANNED (lane OPERATOR).
    snap.stations.push_back(makeStation("s1", true, 2, PROD_NORMAL, true, false, false, 7));
    // s2: quebrado -> REPAIR (lane BUILD), antes de qualquer coisa.
    snap.stations.push_back(makeStation("s2", true, 1, PROD_NORMAL, true, true, false, 7));
    // s3: STARVED -> lane LOGISTICS, nunca operador.
    snap.stations.push_back(makeStation("s3", true, 1, PROD_STARVED, true, false, false, 7));
    // s4: precisa operar mas ja esta CHEIO -> sem lacuna.
    StationView s4 = makeStation("s4", true, 1, PROD_NORMAL, true, false, false, 7);
    s4.operatorsNow.push_back("someone");
    snap.stations.push_back(s4);
    // s5: vaga livre mas dispensada (dontNeedWork) -> sem lacuna.
    snap.stations.push_back(makeStation("s5", true, 2, PROD_NORMAL, true, false, true, 7));
    // s6: UNMANNED, mas um permajob ja mira -> servedBy setado.
    snap.stations.push_back(makeStation("s6", true, 2, PROD_NORMAL, true, false, false, 9));
    // s7: precisa operar, livre, NORMAL, mas e TREINO -> NAO vira lacuna OPERATOR.
    snap.stations.push_back(makeStation("s7", true, 2, PROD_NORMAL, true, false, false, 9, WC_TRAINING));

    // Worker cujo permajob mira s6 (serve a maquina).
    WorkerView wperma; wperma.id = "wperma";
    PermajobView pj; pj.verb = WV_OPERATE_MACHINERY; pj.roleMachineId = "s6";
    wperma.permajobs.push_back(pj);
    snap.workers.push_back(wperma);

    std::vector<Gap> gaps;
    buildGaps(snap, gaps);

    CHECK_EQ(countType(gaps, GAP_UNMANNED), 2);   // s1 e s6
    CHECK_EQ(countType(gaps, GAP_REPAIR), 1);     // s2
    CHECK_EQ(countType(gaps, GAP_STARVED), 1);    // s3
    // s4 (cheio) e s5 (dispensado) nao geram lacuna nenhuma.
    CHECK_EQ(gaps.size(), static_cast<std::size_t>(4));

    // Acha a lacuna de s1 e valida chave/lane/stat.
    bool foundS1 = false, foundS6 = false;
    for (std::size_t i = 0; i < gaps.size(); ++i) {
        if (gaps[i].targetPostId == "s1") {
            foundS1 = true;
            CHECK_EQ(gaps[i].lane, static_cast<int>(LANE_OPERATOR));
            CHECK_EQ(gaps[i].requiredStat, 7);
            CHECK_EQ(gaps[i].verb, static_cast<int>(WV_OPERATE_MACHINERY));
            // A chave carrega o TIPO da lacuna ("g0" = GAP_UNMANNED): condicoes
            // distintas da mesma estacao nunca colidem.
            CHECK_EQ(gaps[i].key, makeTaskKey("s1", WV_OPERATE_MACHINERY, "g0:cap:s1"));
            CHECK(gaps[i].servedBy.empty());
        }
        if (gaps[i].targetPostId == "s6") {
            foundS6 = true;
            CHECK_EQ(gaps[i].servedBy, std::string("wperma")); // short-circuit
        }
    }
    CHECK(foundS1);
    CHECK(foundS6);
    // s7 (treino) nao deve gerar lacuna alguma (refinamento pos-1o run).
    for (std::size_t i = 0; i < gaps.size(); ++i) {
        CHECK(gaps[i].targetPostId != "s7");
    }

    // operatorGaps: so OPERATOR nao-servidas -> apenas s1 (s6 esta servida).
    std::vector<Gap> ops;
    operatorGaps(gaps, ops);
    CHECK_EQ(ops.size(), static_cast<std::size_t>(1));
    if (!ops.empty()) CHECK_EQ(ops[0].targetPostId, std::string("s1"));
}

static void test_read_gate_closed() {
    WorldSnapshot snap;         // readGateOpen = false por padrao (fail-closed)
    snap.stations.push_back(makeStation("s1", true, 2, PROD_NORMAL, true, false, false, 7));
    snap.workers.push_back(makeIdleWorker("w1"));

    std::vector<Gap> gaps;
    buildGaps(snap, gaps);
    CHECK(gaps.empty());        // gate fechado => nada acionavel

    std::vector<std::size_t> pool;
    buildPool(snap, 0.0, pool);
    CHECK(pool.empty());
}

static void test_worker_pool() {
    WorldSnapshot snap;
    snap.readGateOpen = true;

    WorkerView w1 = makeIdleWorker("w1");                 // despachavel
    snap.workers.push_back(w1);

    WorkerView w2 = makeIdleWorker("w2"); w2.isAnimal = true;         // animal
    snap.workers.push_back(w2);

    WorkerView w3 = makeIdleWorker("w3");                              // tem permajob
    PermajobView pj; pj.verb = WV_OPERATE_MACHINERY; pj.roleMachineId = "sX";
    w3.permajobs.push_back(pj);
    snap.workers.push_back(w3);

    WorkerView w4 = makeIdleWorker("w4"); w4.underDirectOrder = true; // ordem direta
    snap.workers.push_back(w4);

    WorkerView w5 = makeIdleWorker("w5"); w5.selectedByPlayer = true; // selecionado
    snap.workers.push_back(w5);

    WorkerView w6 = makeIdleWorker("w6"); w6.medical.isUnconcious = true; // KO
    snap.workers.push_back(w6);

    WorkerView w7 = makeIdleWorker("w7"); w7.hungerBand = HUNGER_KO;  // KO de fome
    snap.workers.push_back(w7);

    WorkerView w8 = makeIdleWorker("w8"); w8.isIdle = false;          // ocupado
    snap.workers.push_back(w8);

    std::vector<std::size_t> pool;
    buildPool(snap, 0.0, pool);
    CHECK_EQ(pool.size(), static_cast<std::size_t>(1)); // so w1
    if (!pool.empty()) CHECK_EQ(snap.workers[pool[0]].id, std::string("w1"));

    // Predicado unitario direto.
    CHECK(isDispatchable(w1));
    CHECK(!isDispatchable(w2));
    CHECK(!isDispatchable(w3));
    CHECK(!isDispatchable(w4));
    CHECK(!isDispatchable(w5));
    CHECK(!isDispatchable(w6));
    CHECK(!isDispatchable(w7));
    CHECK(!isDispatchable(w8));
}

static void test_pool_proximity() {
    WorldSnapshot snap; snap.readGateOpen = true;
    snap.baseX = 0.0; snap.baseY = 0.0; snap.baseZ = 0.0;
    WorkerView perto = makeIdleWorker("perto"); perto.posX = 10.0;
    WorkerView longe = makeIdleWorker("longe"); longe.posX = 1000.0;
    snap.workers.push_back(perto);
    snap.workers.push_back(longe);

    std::vector<std::size_t> pool;
    buildPool(snap, 100.0, pool);                 // raio 100m: exclui o longe
    CHECK_EQ(pool.size(), static_cast<std::size_t>(1));
    if (!pool.empty()) CHECK_EQ(snap.workers[pool[0]].id, std::string("perto"));

    buildPool(snap, 0.0, pool);                   // sem filtro -> ambos
    CHECK_EQ(pool.size(), static_cast<std::size_t>(2));
}

// F1 / inv.21: numa rodada nao observada (thread-adiada), uma mina que SERIA
// UNMANNED nao pode virar lacuna (operatorsNow vazio + PROD_UNKNOWN parecem
// "vaga" mas nao sao). Fecha a briga-por-slot.
static void test_unobserved_suppresses_operator_gap() {
    WorldSnapshot snap; snap.readGateOpen = true;
    StationView s = makeStation("m1", true, 2, PROD_NORMAL, true, false, false, 7);
    s.operatorsObserved = false;      // rodada nao observada
    s.prodObserved = false;
    s.productionState = PROD_UNKNOWN;  // o que o adapter deixaria
    snap.stations.push_back(s);

    std::vector<Gap> gaps;
    buildGaps(snap, gaps);
    CHECK(gaps.empty());              // nao observado => nada acionavel

    // Observada de novo: volta a gerar a lacuna.
    snap.stations[0].operatorsObserved = true;
    snap.stations[0].prodObserved = true;
    snap.stations[0].productionState = PROD_NORMAL;
    buildGaps(snap, gaps);
    CHECK_EQ(gaps.size(), static_cast<std::size_t>(1));
    if (!gaps.empty()) CHECK_EQ(static_cast<int>(gaps[0].type),
                                static_cast<int>(GAP_UNMANNED));
}

// Secao 9: o verbo da lacuna OPERATOR vem de defaultVerb (getDefaultTask),
// nao hardcodado. Um forno/refinaria declara outro verbo -> a TaskKey usa ele.
static void test_default_verb_used() {
    WorldSnapshot snap; snap.readGateOpen = true;
    StationView s = makeStation("r1", true, 1, PROD_NORMAL, true, false, false, 7);
    s.defaultVerb = WV_FILL_MACHINE;
    snap.stations.push_back(s);

    std::vector<Gap> gaps;
    buildGaps(snap, gaps);
    CHECK_EQ(gaps.size(), static_cast<std::size_t>(1));
    if (!gaps.empty()) {
        CHECK_EQ(gaps[0].verb, static_cast<int>(WV_FILL_MACHINE));
        CHECK_EQ(gaps[0].key, makeTaskKey("r1", WV_FILL_MACHINE, "g0:cap:r1"));
    }
}

// Parte 5: buildStockGaps agrega needs em lacunas LOGISTICS. Critico e topup
// dedup (Empty subset NotFull); estacao nao observada nao contribui (inv.21).
static void test_stock_gaps() {
    WorldSnapshot snap; snap.readGateOpen = true;
    StationView p1 = makeStation("p1", false, 0, PROD_NORMAL, true, false, false, -1);
    p1.needsCritical.push_back(ItemNeed("item:iron", 1));
    p1.needsTopup.push_back(ItemNeed("item:iron", 1));     // duplica critico
    p1.needsTopup.push_back(ItemNeed("item:copper", 1));
    snap.stations.push_back(p1);
    StationView p2 = makeStation("p2", false, 0, PROD_NORMAL, true, false, false, -1);
    p2.prodObserved = false;                               // nao observada
    p2.needsCritical.push_back(ItemNeed("item:fuel", 1));
    snap.stations.push_back(p2);

    std::vector<Gap> sg;
    buildStockGaps(snap, sg);
    CHECK_EQ(countType(sg, GAP_PULL_CRITICAL), 1);         // iron
    CHECK_EQ(countType(sg, GAP_PULL_TOPUP), 1);            // copper (iron nao duplica)
    CHECK_EQ(sg.size(), static_cast<std::size_t>(2));      // fuel de p2 nao entra
    for (std::size_t i = 0; i < sg.size(); ++i) {
        CHECK_EQ(sg[i].lane, static_cast<int>(LANE_LOGISTICS));
        CHECK(sg[i].targetPostId == std::string("p1"));
        if (sg[i].type == GAP_PULL_CRITICAL) CHECK(sg[i].itemKey == std::string("item:iron"));
        if (sg[i].type == GAP_PULL_TOPUP)    CHECK(sg[i].itemKey == std::string("item:copper"));
    }

    // Gate de leitura fechado -> nenhuma lacuna de estoque.
    WorldSnapshot closed;   // readGateOpen = false
    closed.stations.push_back(p1);
    std::vector<Gap> sg2;
    buildStockGaps(closed, sg2);
    CHECK(sg2.empty());
}

// GAP_FULL (saida ENTUPIDA) e GAP_STARVED (falta INSUMO) sao condicoes opostas
// da mesma estacao: verbo proprio para cada uma e TaskKeys que nunca colidem.
static void test_full_vs_starved_no_collision() {
    WorldSnapshot a; a.readGateOpen = true;
    a.stations.push_back(makeStation("m1", true, 1, PROD_STARVED, true, false, false, 7));
    std::vector<Gap> ga;
    buildGaps(a, ga);
    CHECK_EQ(ga.size(), static_cast<std::size_t>(1));

    WorldSnapshot b; b.readGateOpen = true;
    b.stations.push_back(makeStation("m1", true, 1, PROD_FULL, true, false, false, 7));
    std::vector<Gap> gb;
    buildGaps(b, gb);
    CHECK_EQ(gb.size(), static_cast<std::size_t>(1));

    if (!ga.empty() && !gb.empty()) {
        CHECK_EQ(ga[0].verb, static_cast<int>(WV_DELIVER_RESOURCES)); // entregar
        CHECK_EQ(gb[0].verb, static_cast<int>(WV_EMPTY_OUTPUTS));     // esvaziar
        CHECK(ga[0].key != gb[0].key);   // mesma estacao, condicao oposta
    }
}

// Acha a lacuna de um posto (no maximo uma por posto).
static const Gap* gapOf(const std::vector<Gap>& gaps, const StationId& id) {
    for (std::size_t i = 0; i < gaps.size(); ++i) {
        if (gaps[i].targetPostId == id) return &gaps[i];
    }
    return 0;
}

// Precedencia declarada em TaskBoard.cpp: broken > sem energia > STARVED >
// FULL > IMPOSSIBLE > OPERATOR. So se exercita com sinais SIMULTANEOS -- cada
// posto abaixo casa com mais de uma regra e a primeira tem que vencer.
static void test_precedencia_de_sinais() {
    WorldSnapshot snap; snap.readGateOpen = true;
    // e1: quebrado E sem energia E STARVED -> REPAIR vence tudo.
    snap.stations.push_back(makeStation("e1", true, 1, PROD_STARVED, false, true, false, 7));
    // e2: sem energia E STARVED -> energia vence (lane POWER).
    snap.stations.push_back(makeStation("e2", true, 1, PROD_STARVED, false, false, false, 7));
    // e3: IMPOSSIBLE com vaga de operador livre -> IMPOSSIBLE (lane LOGISTICS).
    snap.stations.push_back(makeStation("e3", true, 1, PROD_IMPOSSIBLE, true, false, false, 7));
    // e4: FULL com vaga de operador livre -> FULL vence a lane OPERATOR.
    snap.stations.push_back(makeStation("e4", true, 1, PROD_FULL, true, false, false, 7));

    std::vector<Gap> gaps;
    buildGaps(snap, gaps);
    CHECK_EQ(gaps.size(), static_cast<std::size_t>(4)); // uma por posto, nunca duas
    CHECK_EQ(countType(gaps, GAP_UNMANNED), 0);         // nenhuma lacuna de operador

    const Gap* e1 = gapOf(gaps, "e1");
    CHECK(e1 != 0);
    if (e1) {
        CHECK_EQ(static_cast<int>(e1->type), static_cast<int>(GAP_REPAIR));
        CHECK_EQ(e1->lane, static_cast<int>(LANE_BUILD));
    }
    const Gap* e2 = gapOf(gaps, "e2");
    CHECK(e2 != 0);
    if (e2) {
        CHECK_EQ(static_cast<int>(e2->type), static_cast<int>(GAP_IMPOSSIBLE));
        CHECK_EQ(e2->lane, static_cast<int>(LANE_POWER)); // energia, nao logistica
    }
    const Gap* e3 = gapOf(gaps, "e3");
    CHECK(e3 != 0);
    if (e3) {
        CHECK_EQ(static_cast<int>(e3->type), static_cast<int>(GAP_IMPOSSIBLE));
        CHECK_EQ(e3->lane, static_cast<int>(LANE_LOGISTICS));
    }
    const Gap* e4 = gapOf(gaps, "e4");
    CHECK(e4 != 0);
    if (e4) {
        CHECK_EQ(static_cast<int>(e4->type), static_cast<int>(GAP_FULL));
        CHECK_EQ(e4->lane, static_cast<int>(LANE_LOGISTICS));
        CHECK_EQ(e4->verb, static_cast<int>(WV_EMPTY_OUTPUTS));
    }

    // Sem o sinal, o MESMO posto vira lacuna de operador: prova que e a
    // precedencia (e nao outra condicao) quem suprime a lane OPERATOR.
    snap.stations[3].productionState = PROD_NORMAL;
    buildGaps(snap, gaps);
    const Gap* e4b = gapOf(gaps, "e4");
    CHECK(e4b != 0);
    if (e4b) CHECK_EQ(static_cast<int>(e4b->type), static_cast<int>(GAP_UNMANNED));
}

// Posto multi-operador: a lacuna vale por TODAS as vagas livres (senao o mod
// nunca passa de 1 operador por posto).
static void test_operator_gap_vacancies() {
    WorldSnapshot snap; snap.readGateOpen = true;
    StationView tres = makeStation("m3", true, 3, PROD_NORMAL, true, false, false, 7);
    tres.operatorsNow.push_back("nativo");        // 1 ocupada -> 2 livres
    snap.stations.push_back(tres);
    snap.stations.push_back(makeStation("m1", true, 1, PROD_NORMAL, true, false, false, 7));

    std::vector<Gap> gaps;
    buildGaps(snap, gaps);
    CHECK_EQ(gaps.size(), static_cast<std::size_t>(2));
    for (std::size_t i = 0; i < gaps.size(); ++i) {
        if (gaps[i].targetPostId == "m3") CHECK_EQ(gaps[i].vacancies, 2);
        if (gaps[i].targetPostId == "m1") CHECK_EQ(gaps[i].vacancies, 1);
    }
}

int main() {
    test_gaps_classification();
    test_full_vs_starved_no_collision();
    test_precedencia_de_sinais();
    test_operator_gap_vacancies();
    test_read_gate_closed();
    test_worker_pool();
    test_pool_proximity();
    test_unobserved_suppresses_operator_gap();
    test_default_verb_used();
    test_stock_gaps();

    std::cout << g_checks << " verificacoes, " << g_fails << " falhas\n";
    if (g_fails == 0) { std::cout << "OK\n"; return 0; }
    return 1;
}
