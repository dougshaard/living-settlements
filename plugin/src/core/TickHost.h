// Living Settlements — core/TickHost.h
// ADR-014: ponto de hook ÚNICO do coordenador, na main thread do jogo
// (GameWorld::mainLoop_GPUSensitiveStuff). Todo acesso a estado do jogo
// (leitura e, nas etapas futuras, emissão de ordens) acontece aqui.
// Nunca ler/mutar estado de worker thread (RISK-011).
//
// ADR-013: a observação é por polling — este tick é o "relógio" do
// coordenador; o WorldSnapshot e o diffing serão pendurados aqui.
#ifndef LS_CORE_TICKHOST_H
#define LS_CORE_TICKHOST_H

#include <string>
#include <vector>

class GameWorld;

namespace ls {
namespace core {

// Instala o hook do tick via KenshiLib::AddHook na variante _NV_ do
// mainLoop (GetRealAddress não funciona com virtuais — core/Functions.h).
// Retorna false se o hook falhou (o plugin degrada para no-op logado,
// GOAL-006).
bool installTickHook();

// Where the mod stands in the current world (glossary, section 24 of the
// vision document: Dormente, Base encontrada, Base confirmada, Operando).
enum ModPhase {
    PHASE_NO_WORLD = 0,   // no round yet in this world
    PHASE_NO_BASE,        // Dormente: the player owns no base
    PHASE_BASE_FOUND,     // a base exists, not confirmed in the menu yet
    PHASE_AWAY,           // Dormente: confirmed, reference character elsewhere
    PHASE_OPERATING       // Operando: confirmed and the reference is in it
};

// What the territory reading and the gate decided last, for the menu to
// show. roundSeen is false until the first reading in the current world.
struct GateView {
    bool roundSeen;
    bool open;             // reference character stands in a player base
    int  playerBaseCount;
    ModPhase phase;        // computed from the above and the confirmation
    std::vector<std::string> baseNames;
    std::string referenceName;
    std::string referenceTown;
    unsigned long round;   // number of the last round
    GateView() : roundSeen(false), open(false), playerBaseCount(0),
                 phase(PHASE_NO_WORLD), round(0) {}
};
GateView gateView();

// The menu asks for a fresh territory reading; it happens on the next frame
// on the main thread, paused or not. Read only.
void requestTerritoryRefresh();

// The title screen is up: forget the gate of the previous world and drop
// its mod state (core/SaveState).
void onTitleScreen();

// Copies the area states (core/SaveState) into the feature toggles
// (core/RunSwitches). Called every round and right after a click in the menu.
void applyAreaStates();

} // namespace core
} // namespace ls

#endif // LS_CORE_TICKHOST_H
