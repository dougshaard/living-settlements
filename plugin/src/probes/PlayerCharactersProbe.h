// Living Settlements — probes/PlayerCharactersProbe.h
// (formerly pocs/Poc001_EnumerarPersonagens.h; moved in step 0.3, logic unchanged)
// POC-001 (obrigatório): "Listar personagens do jogador e seus estados
// relevantes sem crash." Também exercita, em modo leitura, os insumos de
// POC-006 (ação corrente via CharBody/Tasker) e POC-007 (autoridade:
// canTakePlayerOrdersAtThisTime — FACT-011).
#ifndef LS_PROBES_PLAYERCHARACTERSPROBE_H
#define LS_PROBES_PLAYERCHARACTERSPROBE_H

class GameWorld;

namespace ls {
namespace probes {

// Percorre player->playerCharacters e registra nome, posição, estado
// (inconsciente/ocioso), ação corrente (TaskType + descrição) e o gate
// de autoridade. Chamado pelo TickHost na main thread (ADR-014).
void playerCharactersProbe(GameWorld* world);

} // namespace probes
} // namespace ls

#endif // LS_PROBES_PLAYERCHARACTERSPROBE_H
