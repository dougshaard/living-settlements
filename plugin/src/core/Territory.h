// Living Settlements -- core/Territory.h
// (formerly pocs/Poc032_TerritoryProbe.h; moved in step 0.3, logic unchanged)
// Read-only reading of the player's territory (steps 0.1 and 0.2 of
// docs/refatoracao-2026-12/16-plano-consolidado.md). Every round it logs how
// many player bases exist and the name of each one, plus where the reference
// character is standing. The territory gate in TickHost decides on its answer,
// which is why it lives in core/ and is always on, unlike the probes.
//
// Glossary (vision document, section 24):
//   territory           -- place where the mod is allowed to act
//   player base         -- town owned by the player's faction (ADR-033)
//   reference character -- first player character able to take orders
//                          who stands in a player base (0.7.1; before, the
//                          first of the list wherever it stood)
//
// READ ONLY: no job, order, item or state of the game is changed here.
#ifndef LS_CORE_TERRITORY_H
#define LS_CORE_TERRITORY_H

#include <string>
#include <vector>

class GameWorld;
class TownBase;

namespace ls {
namespace core {

struct TerritoryStatus {
    // false when the world could not be read this round (no player, no
    // faction or no town list). The other fields are then meaningless.
    bool known;
    // Number of towns the game returns for the player's faction.
    int  playerBaseCount;
    // True only when the reference character's current town is one of them.
    bool referenceInPlayerBase;
    // For the menu (step 0.5): name of each base, capped, and the reference
    // character with the town the game says it is in ("" = none).
    std::vector<std::string> baseNames;
    std::string referenceName;
    std::string referenceTown;
    TerritoryStatus() : known(false), playerBaseCount(0),
                        referenceInPlayerBase(false) {}
};

// Call once per POC round, main thread only (ADR-014).
TerritoryStatus readTerritory(GameWorld* world);

// The base the mod works in: the player base the reference character stood
// in at the last readTerritory (0 = none). Every feature of a round asks
// this, so they all work in the same base as the gate. Valid only inside
// the round that read it.
TownBase* activeBase();
void forgetActiveBase();

} // namespace core
} // namespace ls

#endif // LS_CORE_TERRITORY_H
