// Living Settlements -- probes/AiTaskProbe.h
// (formerly pocs/Poc023_AITaskProbe.h; moved in step 0.3, logic unchanged)
// Read-only: despeja o sistema de tarefas da IA (jobs/permajobs) do personagem
// selecionado -> revela o TaskType REAL que o painel de jobs do Kenshi usa
// (resolve o misterio do H11: addJob caiu em `jobs`, nao `permajobs`). ZERO escrita.
#ifndef LS_PROBES_AITASKPROBE_H
#define LS_PROBES_AITASKPROBE_H

class GameWorld;

namespace ls {
namespace probes {

void aiTaskProbe(GameWorld* world);

} // namespace probes
} // namespace ls

#endif // LS_PROBES_AITASKPROBE_H
