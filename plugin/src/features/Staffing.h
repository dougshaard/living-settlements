// Living Settlements -- features/Staffing.h
// (formerly pocs/Poc025_Organizador.h; moved in step 0.3, logic unchanged)
// Teste "cerebro organiza a base": (1) LIMPA todos os cargos de todos os chars do
// jogador (one-shot), (2) staffa os trabalhadores ociosos nos postos de PRODUCAO
// da base (idempotente). Tudo atras da cerca de escrita provada, via OrderEmitter.
// So o primitivo de producao (addJob shift=TRUE) esta provado -> so re-organiza
// producao (medico/haul/combate limpos NAO sao recriados; precisam de outros primitivos).
#ifndef LS_FEATURES_STAFFING_H
#define LS_FEATURES_STAFFING_H

#include <string>
#include <vector>

class GameWorld;

namespace ls {
namespace features {

void staffingTick(GameWorld* world);

// Forgets what Staffing remembers between rounds (the swaps made, the slots
// kept for a house). Called when all jobs are cleared and when the world
// changes. The occupancy of a station comes from the job ledger
// (core/JobLedger), which those two events reset by themselves.
void resetStaffingAssignments();

// The list of veins the mod keeps (glossary: Lista de veios), for the menu.
struct VeinListView {
    int  total;       // veins in the list
    int  notListed;   // of them: the game did not list at the last reading
    bool checked;     // the periodic check ran at least once
    VeinListView() : total(0), notListed(0), checked(false) {}
};
VeinListView veinListView();

} // namespace features
} // namespace ls

#endif // LS_FEATURES_STAFFING_H
