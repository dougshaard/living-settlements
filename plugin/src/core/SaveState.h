// Living Settlements -- core/SaveState.h
// Step 0.4 (docs/refatoracao-2026-12/16-plano-consolidado.md): POC of the
// mod state living INSIDE the save (ADR-032) and of character identity by
// hand (ADR-024, still a proposal -- this POC is the evidence it asks for).
//
// What is kept: the list of residents ("Morador", ADR-034), as the text of
// each character's hand, plus a save counter. Nothing else yet.
//
// How (pattern of the official WorldStates example):
//   save -> hook on FactionManager::saveGameState: one GameData record of our
//           own type is created in the save container;
//   load -> hook on GameWorld::loadAllPlatoons: the record is read back from
//           GameWorld::savedata.
//
// Threading: the two hooks may run outside the main thread, so they never log
// and never touch the game beyond their own record; they hand results to the
// main thread, which logs them in saveStateFrame().
//
// NOTE: no feature reads the residents yet. Marking a resident changes
// nothing in the game; it only proves the state survives save and load.
#ifndef LS_CORE_SAVESTATE_H
#define LS_CORE_SAVESTATE_H

class GameWorld;
class Character;

namespace ls {
namespace core {

// Installs the save and load hooks. Call once in startPlugin. A failure does
// not stop the plugin: the mod just does not persist anything.
bool installSaveStateHooks();

// Main thread, every frame (cheap): logs what the hooks did since the last
// frame and empties the state when a new game starts.
void saveStateFrame(GameWorld* world);

// Main thread, every POC round: after a load, resolves each saved hand back
// to a character and logs the result (the ADR-024 evidence).
void saveStateRound(GameWorld* world);

// Main thread. Marks or unmarks a character as resident; returns true when
// the character is a resident after the call.
bool toggleResident(Character* c);

int residentCount();

} // namespace core
} // namespace ls

#endif // LS_CORE_SAVESTATE_H
