// Living Settlements — main.cpp
// Entry point do plugin RE_Kenshi/KenshiLib.
//
// Contrato do loader (RE_Kenshi/Plugins.cpp): o RE_Kenshi resolve o
// export MSVC-mangled "?startPlugin@@YAXXZ" — ou seja, a função DEVE
// ser exatamente `__declspec(dllexport) void startPlugin()` SEM
// extern "C" (o mangling faz parte do contrato).
//
// Sequência (fail-closed, ADR-011):
//   1. diagnóstico (POC-010) — sempre disponível, mesmo reprovado;
//   2. version gate (FACT-017) — reprovou => plugin vira no-op logado;
//   3. hook único do tick na main thread (ADR-014).
//
// AVISO de ciclo de vida: startPlugin roda cedo no processo; o global
// `ou` (Globals.h) pode ainda ser nulo aqui. NENHUM estado de jogo é
// tocado neste ponto — só dentro do tick hook (padrão dos exemplos).
#include "core/LsConfig.h"
#include "core/Diagnostics.h"
#include "core/VersionGate.h"
#include "core/TickHost.h"
#include "core/PocEnv.h"
#include "core/SaveState.h"
#include "ui/ControlPanel.h"
#include "probes/JobHookProbe.h"

#include <string>

__declspec(dllexport) void startPlugin() {
    std::string banner = std::string(ls::LS_NAME) + " " + ls::LS_VERSION
        + " (Etapa 0 -- prova tecnica, POC-001/002/010)";
    ls::diag::init(banner);

    // Fase A: registra o que as env-vars de POC dizem (1a coisa a conferir
    // quando "a flag nao pegou" -- env e lida do processo do jogo).
    ls::core::logPocEnv();

    if (!ls::core::versionGateAllowsHooks()) {
        // Fail-closed: sem hooks; o log registra o motivo (REQ-CORE-008).
        return;
    }

    if (!ls::core::installTickHook()) {
        // Degradação graciosa (GOAL-006): sem tick, sem POCs — mas o
        // jogo segue intacto.
        return;
    }

    // EXPERIMENTO: hook das funcoes da UI de jobs (atras de LS_ENABLE_JOBHOOK).
    // Falha aqui NAO derruba o plugin -- so nao capturamos a chamada.
    ls::probes::installJobHooks();

    // Step 0.4: mod state inside the save. A failure here does not stop
    // the plugin; the mod just does not persist anything.
    if (ls::LS_ENABLE_SAVE_STATE) {
        // Step 0.5: in a world without a record of the mod, an area starts
        // in Agindo if poc.txt turns it on and in Observando otherwise
        // (ADR-028 is still a proposal; "Observando" is the plan's assumption).
        const ls::core::PocEnvState& env = ls::core::pocEnv();
        ls::core::AreaState defaults[ls::core::AREA_COUNT];
        defaults[ls::core::AREA_WORK] = env.orchestrator
            ? ls::core::AREA_ACTING : ls::core::AREA_OBSERVING;
        defaults[ls::core::AREA_LOGISTICS] = env.haul
            ? ls::core::AREA_ACTING : ls::core::AREA_OBSERVING;
        defaults[ls::core::AREA_DEFENSE] = env.garrison
            ? ls::core::AREA_ACTING : ls::core::AREA_OBSERVING;
        defaults[ls::core::AREA_HEALTH] = env.medicRole
            ? ls::core::AREA_ACTING : ls::core::AREA_OBSERVING;
        ls::core::setAreaDefaults(defaults);
        ls::core::installSaveStateHooks();
        ls::core::applyAreaStates();
    }

    // GUI v1 (diretriz 14): painel de controle com toggles ao vivo. Falha
    // nao derruba o plugin (poc.txt segue valendo como default de boot).
    ls::ui::installControlPanel();

    ls::diag::milestone("plugin inicializado; rodadas de POC a cada "
                        "intervalo configurado (LsConfig.h)");
    ls::diag::flush();
}
