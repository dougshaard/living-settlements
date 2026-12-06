// Living Settlements -- pocs/Poc032_TerritoryProbe.h
// Step 0.1 (docs/refatoracao-2026-12/16-plano-consolidado.md): read-only
// territory probe. Every POC round it logs how many player bases exist and
// the name of each one, plus where the reference character is standing.
//
// Glossary (vision document, section 24):
//   territory           -- place where the mod is allowed to act
//   player base         -- town owned by the player's faction (ADR-033)
//   reference character -- first player character able to take orders
//
// READ ONLY: no job, order, item or state of the game is changed here.
#ifndef LS_POCS_POC032_TERRITORYPROBE_H
#define LS_POCS_POC032_TERRITORYPROBE_H

class GameWorld;

namespace ls {
namespace pocs {

struct TerritoryStatus {
    // false when the world could not be read this round (no player, no
    // faction or no town list). The other fields are then meaningless.
    bool known;
    // Number of towns the game returns for the player's faction.
    int  playerBaseCount;
    // True only when the reference character's current town is one of them.
    bool referenceInPlayerBase;
};

// Call once per POC round, main thread only (ADR-014).
TerritoryStatus poc032TerritoryProbe(GameWorld* world);

} // namespace pocs
} // namespace ls

#endif // LS_POCS_POC032_TERRITORYPROBE_H
