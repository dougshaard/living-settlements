// Living Settlements -- core/SaveState.h
// The mod state, kept INSIDE the save (ADR-032). Started as the POC of step
// 0.4; step 0.5 added the area states, the base confirmation and the menu
// language (docs/refatoracao-2026-12/16-plano-consolidado.md).
//
// What is kept (schema 2):
//   residents       -- "Morador" (ADR-034), as the text of each character's
//                      hand (ADR-024 is still a proposal; this is its POC);
//   area states     -- Desligado / Observando / Agindo for each area (ADR-035);
//   base confirmed  -- the player pressed "Confirmar e comecar" in the menu;
//   language        -- menu language chosen in Ajustes (ADR-037);
//   save counter    -- how many times this save was written.
//
// How (pattern of the official WorldStates example):
//   save -> hook on FactionManager::saveGameState: one GameData record of our
//           own type is created in the save container;
//   load -> hook on GameWorld::loadAllPlatoons: the record is read back from
//           GameWorld::savedata.
//
// Threading: the two hooks may run outside the main thread, so they never log
// and never touch the game beyond their own record; they hand results to the
// main thread, which logs them in saveStateFrame(). Every other function here
// is main thread only.
#ifndef LS_CORE_SAVESTATE_H
#define LS_CORE_SAVESTATE_H

class GameWorld;
class Character;
class hand;

namespace ls {
namespace core {

// Glossary (vision document, section 24): Area, Desligado, Observando, Agindo.
enum Area {
    AREA_WORK = 0,
    AREA_LOGISTICS = 1,
    AREA_DEFENSE = 2,
    AREA_HEALTH = 3,
    AREA_COUNT = 4
};

enum AreaState {
    AREA_OFF = 0,        // Desligado: does not run
    AREA_OBSERVING = 1,  // Observando: must not change the game
    AREA_ACTING = 2      // Agindo: acts on its own
};

enum LanguageSetting {
    LANG_FOLLOW_GAME = 0,
    LANG_PT_BR = 1,
    LANG_EN = 2
};

// Installs the save and load hooks. Call once in startPlugin. A failure does
// not stop the plugin: the mod just does not persist anything.
bool installSaveStateHooks();

// The state every area starts in when a world has no record of the mod.
// Call once in startPlugin, before any world exists.
void setAreaDefaults(const AreaState defaults[AREA_COUNT]);

// Every frame (cheap): logs what the hooks did since the last frame.
// Returns true when another world just became the current one (a save was
// loaded, or a loading ended without a save: new game), so the caller can
// drop what it remembers of the previous world.
bool saveStateFrame(GameWorld* world);

// Every round: after a load, resolves each saved hand back to a character
// and logs the result (the ADR-024 evidence).
void saveStateRound(GameWorld* world);

// The title screen is up: no world is loaded, so the state of the previous
// world is dropped. The language choice is kept (it belongs to the player,
// not to a world).
void resetStateForTitle();

// ---- residents (ADR-034) ----
// Marks or unmarks; returns true when the character is a resident afterwards.
bool toggleResident(Character* c);
bool toggleResidentHand(const hand& h, const char* nameForLog);
bool isResident(Character* c);
bool isResidentHand(const hand& h);
int  residentCount();

// ---- areas (ADR-035) ----
AreaState areaState(Area a);
void setAreaState(Area a, AreaState s);
const char* areaLogName(Area a);
const char* areaStateLogName(AreaState s);

// ---- base confirmation ----
bool baseConfirmed();
void setBaseConfirmed(bool confirmed);

// ---- menu language (ADR-037) ----
LanguageSetting languageSetting();
void setLanguageSetting(LanguageSetting l);

// Grows by one on every change of the state (clicks, load, reset). The menu
// repaints when it sees a new value.
unsigned int stateRevision();

} // namespace core
} // namespace ls

#endif // LS_CORE_SAVESTATE_H
