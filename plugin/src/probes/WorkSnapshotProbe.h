// Living Settlements -- probes/WorkSnapshotProbe.h
// (formerly pocs/Poc020_RetratoTrabalho.h; moved in step 0.3, logic unchanged)
// Marco 0: POC de leitura (OBSERVE_ONLY) do nucleo de trabalho.
// Gate de leitura fail-closed -> SnapshotBuilder -> dominio em SOMBRA
// (reserva 5.1, debounce, ledger, assignment) -> retrato + painel Por-Que.
// ZERO escrita. Fonte: design secao 10, Marco 0.
#ifndef LS_PROBES_WORKSNAPSHOTPROBE_H
#define LS_PROBES_WORKSNAPSHOTPROBE_H

class GameWorld;

namespace ls {
namespace probes {

void workSnapshotProbe(GameWorld* world);

} // namespace probes
} // namespace ls

#endif // LS_PROBES_WORKSNAPSHOTPROBE_H
