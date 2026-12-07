// Living Settlements — core/TickHost.cpp
#include "core/TickHost.h"
#include "core/Diagnostics.h"
#include "core/LsConfig.h"
#include "probes/PlayerCharactersProbe.h"
#include "probes/SettlementProbe.h"
#include "probes/ThreatProbe.h"
#include "probes/WorkSnapshotProbe.h"
#include "probes/LifecycleProbe.h"
#include "probes/AiTaskProbe.h"
#include "features/Staffing.h"
#include "features/Garrison.h"
#include "features/Patrols.h"
#include "features/CombatStance.h"
#include "features/Logistics.h"
#include "features/BaseSurvey.h"
#include "features/Houses.h"
#include "features/Construction.h"
#include "features/DevKit.h"
#include "features/ClearJobs.h"
#include "features/Medics.h"
#include "core/Territory.h"
#include "core/SaveState.h"
#include "core/Proposals.h"
#include "core/JobLedger.h"
#include "core/LifecycleGate.h"
#include "adapters/OrderEmitter.h"
#include "ui/BuildingPanel.h"
#include "ui/ControlPanel.h"
#include "core/RunSwitches.h"
#include "core/Roster.h"

#include <core/Functions.h>   // KenshiLib::AddHook / GetRealAddress
#include <kenshi/GameWorld.h> // GameWorld::_NV_mainLoop_GPUSensitiveStuff, isPaused
#include <kenshi/ModInfo.h>   // censo de mods ativos (compat por origem)

#include <sstream>
#include <string>
#include <vector>

namespace ls {
namespace core {

namespace {

// Trampolim original do mainLoop (preenchido por AddHook).
void (*g_mainLoopOrig)(GameWorld* thisptr, float time) = 0;

// Acumulador de tempo entre rodadas de POC. Estado tocado apenas
// pela main thread (ADR-014).
float g_accumSeconds = 0.0f;
unsigned long g_tickCount = 0;
unsigned long g_lastRoundTick = 0;
unsigned long g_pocRound = 0;

// A UNIDADE do parametro 'time' do mainLoop NAO e documentada em nenhum
// header/exemplo (suposicao: segundos reais). Guarda de sanidade:
// exigir tambem um minimo de ticks entre rodadas, e logar o acumulado
// observado — o timestamp [HH:MM:SS] do log valida ou refuta a
// hipotese de unidade no primeiro run.
static const unsigned long LS_MIN_TICKS_BETWEEN_ROUNDS = 60;

// Censo de MODS ativos, one-shot por sessao (Fase A; base da camada de
// compatibilidade): nome + arquivo de cada mod carregado. O arquivo casa com
// o sufixo do stringID de todo GameData -> da a ORIGEM de qualquer item/
// predio ("de qual mod veio"). Leitura de config (lista montada no boot do
// jogo, nao mutada em worker thread). Cap duro de linhas.
bool g_modCensusDone = false;

// Territory gate (step 0.2). The decision is taken once per round from the
// territory probe; these two only remember the last state so the log line
// is written on a change, not every round.
bool g_gateLogged = false;
bool g_gateOpen = false;
int  g_gateBaseCount = 0;
// Step 0.5: why the mod is or is not acting, logged on a change. -1 = not
// decided yet in this world.
int  g_gateReason = -1;
std::vector<std::string> g_gateBaseNames;
std::string g_gateRefName;
std::string g_gateRefTown;
bool g_territoryRefreshRequested = false;

// One area around one feature call. The single writer learns which area is
// asking (so the jobs it gives are remembered with their area) and whether
// the area is "Observando" (ADR-035): then it records proposals instead of
// writing. The destructor closes the area even if the feature throws.
struct AreaScope {
    Area area;
    bool observing;
    explicit AreaScope(Area a)
        : area(a), observing(LS_ENABLE_SAVE_STATE
                             && areaState(a) != AREA_ACTING) {
        // Fail-closed: only "Agindo" lets the feature write. (The feature
        // is not even called while "Desligado"; if the state changed in the
        // middle of a round, it still cannot write.)
        if (observing) {
            proposalsBeginRound(area);
        } else {
            proposalsClearArea(area);
        }
        adapters::beginArea(static_cast<int>(area), observing);
    }
    ~AreaScope() {
        adapters::endArea();
        if (observing) {
            proposalsEndRound(area);
        }
    }
};

// Safe to read the world now? Fail-closed during a load or a reset (reading
// then is an access violation no try/catch stops; core/LifecycleGate.h).
bool worldReadable(GameWorld* world) {
    return evaluateLifecycle(world, false) != MODE_SKIP;
}

// Forgets what was learned about the current world: title screen, or another
// world just became current. Proposals, refusals and the roster mirror hold
// hands of the previous world.
void forgetWorld() {
    g_gateLogged = false;
    g_gateOpen = false;
    g_gateBaseCount = 0;
    g_gateReason = -1;
    g_gateBaseNames.clear();
    g_gateRefName.clear();
    g_gateRefTown.clear();
    g_territoryRefreshRequested = false;
    core::clearRoster();
    core::proposalsClearAll();
    core::ledgerForgetWorld();
    features::logisticsForgetWorld();
    features::baseSurveyForgetWorld();
    features::housesForgetWorld();
    features::constructionForgetWorld();
    features::resetStaffingAssignments();
    features::patrolsForgetWorld();
    features::combatStanceForgetWorld();
    features::devKitForgetWorld();
    core::forgetActiveBase();
    // A click of the previous world must not act on this one.
    runSwitchesMutable().clearJobs = false;
    runSwitchesMutable().haulOnce = false;
}

static const int GATE_NO_BASE = 0;
static const int GATE_AWAY = 1;
static const int GATE_NOT_CONFIRMED = 2;
static const int GATE_OPERATING = 3;

// Reads the territory, stores it for the menu and logs the gate on a change.
// Returns true when the features may act: the reference character stands in
// a player base (ADR-033) AND the player confirmed the base in the menu.
bool updateTerritoryGate(GameWorld* world) {
    core::TerritoryStatus territory;
    try {
        territory = core::readTerritory(world);
    } catch (...) {
        territory = core::TerritoryStatus();
        diag::error("TERRITORIO (sonda) lancou excecao C++ -- abortada");
    }
    // Unknown territory counts as closed.
    const bool inBase = territory.known && territory.referenceInPlayerBase;
    const bool hasBase = territory.known && territory.playerBaseCount > 0;
    const bool confirmed = LS_ENABLE_SAVE_STATE ? core::baseConfirmed() : true;
    int reason = GATE_NO_BASE;
    if (!hasBase) {
        reason = GATE_NO_BASE;
    } else if (!confirmed) {
        reason = GATE_NOT_CONFIRMED;
    } else if (!inBase) {
        reason = GATE_AWAY;
    } else {
        reason = GATE_OPERATING;
    }
    if (reason != g_gateReason) {
        switch (reason) {
            case GATE_OPERATING:
                diag::milestone("PORTAO: personagem de referencia em base do "
                                "jogador confirmada: mod acordado");
                break;
            case GATE_NOT_CONFIRMED:
                diag::milestone("PORTAO: base encontrada, ainda nao confirmada "
                                "no menu: mod esperando");
                break;
            case GATE_AWAY:
                diag::milestone("PORTAO: personagem de referencia fora das "
                                "bases do jogador: mod dormindo");
                break;
            default:
                diag::milestone("PORTAO: sem base do jogador: mod dormindo");
                break;
        }
        g_gateReason = reason;
    }
    g_gateLogged = true;
    g_gateOpen = inBase;
    g_gateBaseCount = territory.known ? territory.playerBaseCount : 0;
    g_gateBaseNames = territory.baseNames;
    g_gateRefName = territory.referenceName;
    g_gateRefTown = territory.referenceTown;
    return reason == GATE_OPERATING;
}

void logModCensus(GameWorld* world) {
    lektor<ModInfo*>& mods = world->activeMods;
    uint32_t n = mods.size();
    std::ostringstream h;
    h << "MODS ativos: " << n << " (arquivo do mod = sufixo do stringID de "
      << "todo item/predio; e a chave de compatibilidade por origem)";
    diag::milestone(h.str());
    if (n > 128) {
        n = 128;
    }
    for (uint32_t i = 0; i < n; ++i) {
        ModInfo* m = mods[i];
        if (m == 0) {
            continue;
        }
        std::ostringstream s;
        s << "    mod[" << i << "] \"" << m->name << "\" arquivo=" << m->file
          << (m->isBaseMod ? " [base]" : "")
          << (m->isWorkshop ? " [workshop]" : "");
        diag::log(s.str());
    }
}

void runPocRound(GameWorld* world, float accumulated) {
    ++g_pocRound;
    std::ostringstream head;
    head << "---- rodada de POCs #" << g_pocRound
         << " (tick " << g_tickCount
         << ", acumulado=" << accumulated
         << " 'time-units' em " << (g_tickCount - g_lastRoundTick)
         << " ticks) ----";
    g_lastRoundTick = g_tickCount;
    diag::log(head.str());

    // Espelho do roster p/ a aba Carregadores (leitura barata, main thread;
    // a GUI nunca le o mundo -- so este espelho).
    try {
        core::refreshRoster(world);
    } catch (...) {
        diag::error("espelho do roster lancou excecao C++ -- ignorado");
    }

    // try/catch cobre exceções C++ do nosso próprio código (std::bad_alloc
    // etc). NÃO captura access violation do jogo (isso exigiria /EHa);
    // um AV aqui é sinal de premissa errada sobre a API e DEVE derrubar
    // cedo na prova técnica, não ser engolido (PRINC-006).
    if (LS_PROBE_PLAYER_CHARACTERS) {
        try {
            probes::playerCharactersProbe(world);
        } catch (...) {
            diag::error("POC-001 lancou excecao C++ -- POC-001 abortada; "
                        "seguindo para a proxima POC");
        }
    }
    if (LS_PROBE_SETTLEMENT) {
        try {
            probes::settlementProbe(world);
        } catch (...) {
            diag::error("POC-002 lancou excecao C++ -- POC-002 abortada");
        }
    }
    if (LS_PROBE_THREAT) {
        try {
            probes::threatProbe(world);
        } catch (...) {
            diag::error("POC-003 lancou excecao C++ -- POC-003 abortada");
        }
    }
    // Steps 0.1, 0.2 and 0.5: territory reading and TERRITORY GATE. Runs
    // every round, before anything that writes. Everything below that
    // writes to the game runs only while the reference character stands in
    // a player base (ADR-033) that the player confirmed in the menu. Not
    // gated: the read-only probes and the manual "clear all jobs" button.
    const bool gateOpen = worldReadable(world) && updateTerritoryGate(world);
    // Step 0.5: the area states decide which features are on (ADR-035).
    // This also drops the proposals of the areas that are not Observando.
    if (LS_ENABLE_SAVE_STATE) {
        core::applyAreaStates();
        if (!gateOpen) {
            // Not operating: what the areas proposed is no longer current.
            for (int a = 0; a < AREA_COUNT; ++a) {
                core::proposalsClearArea(static_cast<Area>(a));
            }
        }
    }

    // Jobs of the mod (glossary: Cargo do mod). Outside any area: first a
    // pending "give back", then the search for jobs removed by hand (ADR-036).
    // "Give back" is the player's own order and only removes jobs the mod
    // gave: it runs wherever the world can be read (also away from the base
    // or before the base is confirmed), behind its own lifecycle and fence
    // checks. The search for removed jobs needs the mod operating.
    if (LS_ENABLE_SAVE_STATE && worldReadable(world)) {
        try {
            core::residentsRound(world);
            core::giveBackTick(world);
            if (gateOpen) {
                core::ledgerRound(world);
            }
        } catch (...) {
            diag::error("CARGOS DO MOD lancou excecao C++ -- ignorado");
        }
        diag::flush();
    }

    // Step 0.4: after a load, resolve the saved residents back to characters.
    if (LS_ENABLE_SAVE_STATE) {
        try {
            core::saveStateRound(world);
        } catch (...) {
            diag::error("ESTADO (rodada) lancou excecao C++ -- ignorado");
        }
    }
    if (LS_PROBE_WORK_SNAPSHOT) {
        try {
            probes::workSnapshotProbe(world);
        } catch (...) {
            diag::error("POC-020 (Marco 0) lancou excecao C++ -- abortada");
        }
    }
    if (LS_ENABLE_AIPROBE) {
        try {
            probes::aiTaskProbe(world);
        } catch (...) {
            diag::error("AIPROBE (read-only) lancou excecao C++ -- abortada");
        }
    }
    // Limpeza de cargos ANTES do organizador/guarnicao: a rodada que zera o
    // roster ja e a rodada que comeca a recompor a cidade (1 clique).
    if (runSwitches().clearJobs) {
        try {
            features::clearJobsTick(world);
        } catch (...) {
            diag::error("LIMPEZA de cargos lancou excecao C++ -- abortada");
        }
    }
    // Enquanto uma limpeza esta em curso (clearJobs armado), organizador e
    // guarnicao PAUSAM: senao dao cargo a quem acabou de ser limpo e a rodada
    // seguinte da limpeza apaga (churn observado 17/07 num roster de 792
    // cargos, 4 rodadas). A limpeza desarma sozinha ao concluir.
    // Medicos ANTES do orquestrador: o papel reivindica os melhores
    // candidatos (kit/skill) antes da producao consumir os livres.
    // Os flush() apos cada bloco sao MIGALHAS DE PAO: um crash silencioso no
    // meio da rodada (27/07: CTD sem dump) perde o buffer -- com flush por
    // bloco, o ultimo bloco presente no log aponta o culpado.
    if (worldReadable(world) && g_gateOpen) {
        // Read-only survey of the base for the menu pages. It runs whatever
        // the state of the areas and also before the base is confirmed (the
        // reference character standing in a player base is enough), so the
        // pages have content from the start.
        try {
            features::baseSurveyTick(world);
        } catch (...) {
            diag::error("LEVANTAMENTO DA BASE lancou excecao C++ -- abortado");
        }
        diag::flush();
        // The houses and what is inside each one (glossary: Casa, Funcao do
        // predio). Read only; Work and Logistics ask it which house a
        // station or a storage belongs to, so it runs before them.
        try {
            features::housesTick(world);
        } catch (...) {
            diag::error("CASAS lancou excecao C++ -- abortado");
        }
        diag::flush();
    }
    if (gateOpen && runSwitches().medicRole && !runSwitches().clearJobs) {
        try {
            AreaScope scope(AREA_HEALTH);
            features::medicsTick(world);
        } catch (...) {
            diag::error("MEDICOS lancou excecao C++ -- abortado");
        }
        diag::flush();
    }
    if (gateOpen && (LS_ENABLE_ORGANIZER || runSwitches().orchestrator)
        && !runSwitches().clearJobs) {
        // Builders first: while there is a construction site, the best
        // builders are taken before the stations are filled.
        // ONE scope for the two features of the area: the scope counts a
        // round of the area's proposals, and two scopes would age them
        // twice per round.
        try {
            AreaScope scope(AREA_WORK);
            try {
                features::constructionTick(world);
            } catch (...) {
                diag::error("OBRAS lancou excecao C++ -- abortado");
            }
            diag::flush();
            try {
                features::staffingTick(world);
            } catch (...) {
                diag::error("ORGANIZADOR lancou excecao C++ -- abortado");
            }
        } catch (...) {
            diag::error("TRABALHO (area) lancou excecao C++ -- abortado");
        }
        diag::flush();
    }
    if (gateOpen && runSwitches().garrison && !runSwitches().clearJobs) {
        try {
            // ONE scope for the two features of the area (as in Work).
            // The rounds first: a turret a patrolling guard gives back is
            // manned again by the garrison in the same round.
            AreaScope scope(AREA_DEFENSE);
            // Who fights first (glossary: Postura de combate): the rounds
            // and the turrets below are for the guards.
            try {
                features::combatStanceTick(world);
            } catch (...) {
                diag::error("POSTURA lancou excecao C++ -- abortada");
            }
            try {
                features::patrolsTick(world);
            } catch (...) {
                diag::error("PATRULHA lancou excecao C++ -- abortada");
            }
            diag::flush();
            try {
                features::garrisonTick(world);
            } catch (...) {
                diag::error("GUARNICAO lancou excecao C++ -- abortada");
            }
        } catch (...) {
            diag::error("DEFESA (area) lancou excecao C++ -- abortada");
        }
        diag::flush();
    }
    // Carregador: chamada INCONDICIONAL -- a POC decide (um haul ativo precisa
    // terminar/abortar mesmo com o toggle desligado no meio; ociosa sai barato).
    // Territory gate: the call is unconditional only INSIDE a player base.
    if (gateOpen) {
        try {
            // The scope makes the single writer refuse writes while the area
            // is not "Agindo"; trips the player approved go through
            // adapters::ApprovedWrite inside the feature.
            AreaScope scope(AREA_LOGISTICS);
            features::logisticsTick(world);
        } catch (...) {
            diag::error("CARREGADOR lancou excecao C++ -- abortado");
        }
    }
    diag::flush();
    // Mod census, once per session, as soon as an area is on.
    if (!g_modCensusDone && (runSwitches().garrison || runSwitches().orchestrator)) {
        try {
            logModCensus(world);
        } catch (...) {
            diag::error("censo de mods lancou excecao C++ -- ignorado");
        }
        g_modCensusDone = true;
    }
    // Menu and dev panel repainted at the END of the round (dir.20: the GUI
    // does not lie): they show the territory, the gate and the proposals
    // this round just produced, not the ones of ten seconds ago.
    try {
        ui::refreshControlPanelCaptions();
    } catch (...) {
        diag::error("refresh do painel lancou excecao C++ -- ignorado");
    }

    diag::flush();
}

// Detour do mainLoop. Contrato (ADR-014): estamos na main thread do jogo;
// fazemos nosso trabalho e devolvemos o controle ao loop original
// (mesmo padrão do exemplo CharacterHighlight).
void mainLoopHook(GameWorld* thisptr, float time) {
    ++g_tickCount;

    // Probe de ciclo de vida (M2): TODO tick, ANTES do guard de pausa/
    // throttle -- e o unico jeito de observar os sinais durante um save/
    // load/reset (que podem nao coincidir com uma rodada de POC). So le
    // flags primitivos e edge-loga; nunca pode derrubar o tick.
    if (LS_PROBE_LIFECYCLE && thisptr != 0) {
        try {
            probes::lifecycleProbe(thisptr);
        } catch (...) {
            diag::error("POC-021 (probe M2) lancou excecao C++ -- ignorada");
        }
    }

    // Step 0.4: report what the save and load hooks did (they never log
    // themselves) and empty the state when a new game starts. Every frame,
    // before the pause guard: saving and loading happen while paused.
    if (LS_ENABLE_SAVE_STATE && thisptr != 0) {
        try {
            if (core::saveStateFrame(thisptr)) {
                // Another world: forget the previous one and read this one
                // as soon as it can be read (below), even while paused.
                forgetWorld();
                g_territoryRefreshRequested = true;
                // The menu sees "no world" once, so a base found in the
                // world that was just loaded opens it.
                ui::refreshControlPanelCaptions();
            }
        } catch (...) {
            diag::error("ESTADO (frame) lancou excecao C++ -- ignorado");
        }
    }

    // Painel por predio (teste): poll por FRAME, ANTES do gate de pausa, p/
    // abrir a janela mesmo com o jogo pausado (Kenshi deixa clicar pausado).
    // Barato: so age quando a selecao muda p/ um predio novo. Nunca derruba.
    // Step 0.5: a fresh reading of territory and roster was asked for (the
    // menu's "look again" button, or another world just became current).
    // Read only, so it may run while paused -- but never during a load or a
    // reset: the request stays pending until the world can be read.
    if (g_territoryRefreshRequested && thisptr != 0 && worldReadable(thisptr)) {
        g_territoryRefreshRequested = false;
        try {
            core::refreshRoster(thisptr);
            updateTerritoryGate(thisptr);
            ui::refreshControlPanelCaptions();
        } catch (...) {
            diag::error("TERRITORIO (releitura) lancou excecao C++ -- ignorada");
        }
        diag::flush();
    }

    if (thisptr != 0) {
        try {
            ui::pollBuildingSelection(thisptr);
        } catch (...) {
            diag::error("PAINEL-PREDIO lancou excecao C++ -- ignorado");
        }
        // Which house the player clicked, for the page "Casas" of the menu.
        // Never during a load or a reset: it resolves the selected object.
        try {
            if (worldReadable(thisptr)) {
                features::housesFrame(thisptr);
            }
        } catch (...) {
            diag::error("CASAS (clique) lancou excecao C++ -- ignorado");
        }
        // Test kit of the dev tools: does nothing unless that window is
        // open or one of its buttons was clicked. Also runs while paused.
        try {
            features::devKitFrame(thisptr, ui::devToolsOpen());
            ui::refreshDevKit();
        } catch (...) {
            diag::error("KIT DE TESTE lancou excecao C++ -- ignorado");
        }
    }

    // Guardas: mundo ausente ou pausado => nada a observar neste tick.
    // (isPaused: o jogador pausou; não gastamos orçamento de POC.)
    if (thisptr != 0 && !thisptr->isPaused()) {
        g_accumSeconds += time;
        if (g_accumSeconds >= LS_POC_INTERVAL_SECONDS
            && (g_tickCount - g_lastRoundTick) >= LS_MIN_TICKS_BETWEEN_ROUNDS) {
            float accumulated = g_accumSeconds;
            g_accumSeconds = 0.0f;
            runPocRound(thisptr, accumulated);
        }
    }

    g_mainLoopOrig(thisptr, time);
}

} // namespace

GateView gateView() {
    GateView v;
    v.roundSeen = g_gateLogged;
    v.open = g_gateOpen;
    v.playerBaseCount = g_gateBaseCount;
    v.baseNames = g_gateBaseNames;
    v.referenceName = g_gateRefName;
    v.referenceTown = g_gateRefTown;
    v.round = g_pocRound;
    const bool confirmed = LS_ENABLE_SAVE_STATE ? core::baseConfirmed() : true;
    if (!g_gateLogged) {
        v.phase = PHASE_NO_WORLD;
    } else if (g_gateBaseCount <= 0) {
        v.phase = PHASE_NO_BASE;
    } else if (!confirmed) {
        v.phase = PHASE_BASE_FOUND;
    } else if (!g_gateOpen) {
        v.phase = PHASE_AWAY;
    } else {
        v.phase = PHASE_OPERATING;
    }
    return v;
}

void requestTerritoryRefresh() {
    g_territoryRefreshRequested = true;
}

void onTitleScreen() {
    forgetWorld();
    if (LS_ENABLE_SAVE_STATE) {
        core::resetStateForTitle();
        applyAreaStates();
    }
}

void applyAreaStates() {
    if (!LS_ENABLE_SAVE_STATE) {
        return; // without the state module the toggles are poc.txt's
    }
    // Proposals belong to "Observando" only: an area that is Desligado or
    // Agindo has none on the board (approved ones included).
    for (int a = 0; a < AREA_COUNT; ++a) {
        if (areaState(static_cast<Area>(a)) != AREA_OBSERVING) {
            core::proposalsClearArea(static_cast<Area>(a));
        }
    }
    RunSwitches& e = runSwitchesMutable();
    // Work, defense and health also run while Observando: the feature
    // decides and the single writer turns each job into a proposal instead
    // of writing (see AreaScope). Logistics also runs while Observando: it
    // keeps the requests and offers each trip as a proposal; a trip only
    // starts when the area is Agindo or the player approved it.
    e.orchestrator = (areaState(AREA_WORK) != AREA_OFF);
    e.haul         = (areaState(AREA_LOGISTICS) != AREA_OFF);
    e.garrison     = (areaState(AREA_DEFENSE) != AREA_OFF);
    e.medicRole    = (areaState(AREA_HEALTH) != AREA_OFF);
}

bool installTickHook() {
    // Variante _NV_ obrigatória: GetRealAddress não resolve virtuais
    // (core/Functions.h). Padrão idêntico ao exemplo oficial.
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&GameWorld::_NV_mainLoop_GPUSensitiveStuff),
            &mainLoopHook,
            &g_mainLoopOrig)) {
        diag::error("falha ao instalar o hook do tick (mainLoop_GPUSensitiveStuff)");
        return false;
    }
    diag::milestone("hook do tick instalado (main thread, ADR-014)");
    return true;
}

} // namespace core
} // namespace ls
