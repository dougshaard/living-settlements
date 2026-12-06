// Living Settlements — core/TickHost.cpp
#include "core/TickHost.h"
#include "core/Diagnostics.h"
#include "core/LsConfig.h"
#include "probes/PlayerCharactersProbe.h"
#include "probes/SettlementProbe.h"
#include "probes/ThreatProbe.h"
#include "pocs/Poc011_EmitirOrdem.h"
#include "probes/WorkSnapshotProbe.h"
#include "probes/LifecycleProbe.h"
#include "pocs/Poc022_H11.h"
#include "probes/AiTaskProbe.h"
#include "features/Staffing.h"
#include "pocs/Poc026_Medico.h"
#include "pocs/Poc027_Torre.h"
#include "features/Garrison.h"
#include "features/Logistics.h"
#include "features/ClearJobs.h"
#include "features/Medics.h"
#include "core/Territory.h"
#include "core/SaveState.h"
#include "ui/BuildingPanel.h"
#include "ui/ControlPanel.h"
#include "core/PocEnv.h"
#include "core/Porters.h"

#include <core/Functions.h>   // KenshiLib::AddHook / GetRealAddress
#include <kenshi/GameWorld.h> // GameWorld::_NV_mainLoop_GPUSensitiveStuff, isPaused
#include <kenshi/ModInfo.h>   // censo de mods ativos (compat por origem)

#include <sstream>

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
    // Rotulos do painel sempre frescos (dir.20: GUI nao mente; o clique
    // deixou de ser a unica atualizacao -- "Carregadores: 0" com 10
    // persistidos foi bug real de 27/07).
    try {
        ui::refreshControlPanelCaptions();
    } catch (...) {
        diag::error("refresh do painel lancou excecao C++ -- ignorado");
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
    // Step 0.1: territory probe (read only). Runs every round, before
    // anything that writes, so step 0.2 can gate on its answer.
    core::TerritoryStatus territory;
    territory.known = false;
    territory.playerBaseCount = 0;
    territory.referenceInPlayerBase = false;
    try {
        territory = core::readTerritory(world);
    } catch (...) {
        territory.known = false;
        diag::error("TERRITORIO (sonda) lancou excecao C++ -- abortada");
    }
    // Step 0.2: TERRITORY GATE (ADR-033). Everything below that writes to
    // the game runs only while the reference character stands in a player
    // base. Unknown territory counts as closed. Not gated: the read-only
    // POCs and the manual "clear all jobs" button.
    const bool gateOpen = territory.known && territory.referenceInPlayerBase;
    if (!g_gateLogged || gateOpen != g_gateOpen) {
        if (gateOpen) {
            diag::milestone("PORTAO: personagem de referencia em base do "
                            "jogador: mod acordado");
        } else if (territory.known && territory.playerBaseCount > 0) {
            diag::milestone("PORTAO: personagem de referencia fora das bases "
                            "do jogador: mod dormindo");
        } else {
            diag::milestone("PORTAO: sem base do jogador: mod dormindo");
        }
        g_gateLogged = true;
        g_gateOpen = gateOpen;
    }
    g_gateBaseCount = territory.known ? territory.playerBaseCount : 0;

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
    if (LS_ENABLE_H11 && gateOpen) {
        try {
            pocs::poc022H11Tick(world);
        } catch (...) {
            diag::error("POC-H11 (1a escrita) lancou excecao C++ -- abortada");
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
    if (pocEnv().clearJobs) {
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
    if (gateOpen && pocEnv().medicRole && !pocEnv().clearJobs) {
        try {
            features::medicsTick(world);
        } catch (...) {
            diag::error("MEDICOS lancou excecao C++ -- abortado");
        }
        diag::flush();
    }
    if (gateOpen && (LS_ENABLE_ORGANIZER || pocEnv().orchestrator)
        && !pocEnv().clearJobs) {
        try {
            features::staffingTick(world);
        } catch (...) {
            diag::error("ORGANIZADOR lancou excecao C++ -- abortado");
        }
        diag::flush();
    }
    if (gateOpen && pocEnv().garrison && !pocEnv().clearJobs) {
        try {
            features::garrisonTick(world);
        } catch (...) {
            diag::error("GUARNICAO lancou excecao C++ -- abortada");
        }
        diag::flush();
    }
    // Carregador: chamada INCONDICIONAL -- a POC decide (um haul ativo precisa
    // terminar/abortar mesmo com o toggle desligado no meio; ociosa sai barato).
    // Territory gate: the call is unconditional only INSIDE a player base.
    if (gateOpen) {
        try {
            features::logisticsTick(world);
        } catch (...) {
            diag::error("CARREGADOR lancou excecao C++ -- abortado");
        }
    }
    diag::flush();
    // Fase A: POCs por toggles (default OFF; ver core/PocEnv.h). A checagem
    // fina (flag + worker + cerca) vive dentro de cada POC.
    if (!g_modCensusDone && (pocEnv().medEnabled || pocEnv().turEnabled
                             || pocEnv().garrison || pocEnv().orchestrator)) {
        try {
            logModCensus(world);
        } catch (...) {
            diag::error("censo de mods lancou excecao C++ -- ignorado");
        }
        g_modCensusDone = true;
    }
    // POCs LEGADAS de observacao: GATE MUTUO com os papeis (auditoria 27/07).
    // A 026 emitia um JOB_MEDIC que o censo da 031 CONTAVA (deficit falso-zero
    // sob baixas); a 027 guarnecia por fora do ledger da 028 (torre em dobro).
    // Com o papel ativo, a POC legada correspondente NAO roda.
    if (gateOpen && pocEnv().medEnabled && !pocEnv().medicRole) {
        try {
            pocs::poc026MedicoTick(world);
        } catch (...) {
            diag::error("POC-MED-1 lancou excecao C++ -- abortada");
        }
    }
    if (gateOpen && pocEnv().turEnabled && !pocEnv().garrison) {
        try {
            pocs::poc027TorreTick(world);
        } catch (...) {
            diag::error("POC-TUR-1 lancou excecao C++ -- abortada");
        }
    }
    if (LS_ENABLE_POC011 && gateOpen) {
        try {
            pocs::poc011Tick(world);
        } catch (...) {
            diag::error("POC-011 lancou excecao C++ -- POC-011 abortada");
        }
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
            core::saveStateFrame(thisptr);
        } catch (...) {
            diag::error("ESTADO (frame) lancou excecao C++ -- ignorado");
        }
    }

    // Painel por predio (teste): poll por FRAME, ANTES do gate de pausa, p/
    // abrir a janela mesmo com o jogo pausado (Kenshi deixa clicar pausado).
    // Barato: so age quando a selecao muda p/ um predio novo. Nunca derruba.
    if (thisptr != 0) {
        try {
            ui::pollBuildingSelection(thisptr);
        } catch (...) {
            diag::error("PAINEL-PREDIO lancou excecao C++ -- ignorado");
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
    return v;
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
