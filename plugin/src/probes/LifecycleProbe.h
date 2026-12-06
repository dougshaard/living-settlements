// Living Settlements -- probes/LifecycleProbe.h
// (formerly pocs/Poc021_LifecycleProbe.h; moved in step 0.3, logic unchanged)
// Marco 2: prova de H1/H2 (seguranca da escrita). Chamado em TODO tick
// (dentro do hook, ANTES do guard de pausa/throttle), faz EDGE-LOG dos
// sinais de ciclo de vida -- isLoadingFromASaveGame / gameResetting /
// isPaused / allThreadQueuesAreClear -- para responder: o mainLoop dispara
// durante save/load/reset? em que ordem os sinais mudam? So LEITURA de
// flags primitivos (o mais seguro que existe). Fonte: design secao 10 M2,
// hipoteses H1/H2/H_THREAD.
#ifndef LS_PROBES_LIFECYCLEPROBE_H
#define LS_PROBES_LIFECYCLEPROBE_H

class GameWorld;

namespace ls {
namespace probes {

// Chamar por tick (o proprio probe faz throttle por mudanca de estado).
void lifecycleProbe(GameWorld* world);

} // namespace probes
} // namespace ls

#endif // LS_PROBES_LIFECYCLEPROBE_H
