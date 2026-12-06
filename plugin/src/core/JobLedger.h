// Living Settlements -- core/JobLedger.h
// The jobs the mod gave, and what follows from knowing them (glossary,
// section 24 of the vision document: Cargo do mod, Veto, Devolver ao jogo).
//
//   - The single writer (adapters/OrderEmitter) tells this module about every
//     permanent job it adds or removes. The list is kept in the save
//     (core/SaveState).
//   - Veto (ADR-036): once per round the list is compared with the jobs the
//     people really have. A job of the mod that is gone, and that the mod
//     did not remove itself, was removed by the player: it becomes a veto
//     and the features do not give it again. A refused proposal is a veto
//     too. Vetoes are listed in the menu and can be undone.
//   - Give back ("Devolver ao jogo"): removes the jobs of the mod, of one
//     person or of everyone, and nothing else.
//
// Three guards keep a veto from being created by mistake (the review trigger
// of ADR-036):
//   1. a job only counts as "removed by hand" after this module saw it in
//      place at least once since the world was loaded;
//   2. many jobs gone in the same round is a mass event (a clean-up, a load
//      that lost jobs): the entries are dropped without vetoes;
//   3. no veto when the place of the job no longer exists.
//
// Main thread only.
#ifndef LS_CORE_JOBLEDGER_H
#define LS_CORE_JOBLEDGER_H

#include "core/SaveState.h"   // JobRecord

#include <kenshi/Enums.h>     // TaskType

#include <string>

class GameWorld;
class Character;
class RootObject;
class hand;

namespace ls {
namespace core {

// ---- called by the single writer ----
// Around Character::addJob: before remembers the permanent jobs of the
// person, after finds the one that appeared and records it.
void ledgerBeforeAdd(Character* worker);
void ledgerAfterAdd(int area, Character* worker, RootObject* subject,
                    TaskType emitTask);
// Right before Character::removePermajob(slot): the mod itself removes this
// job, so it is not a veto.
void ledgerNoteRemoving(Character* worker, int slot);
// After Character::addJob put back a job that was only taken out to change
// the order of the list (between ledgerBeforeAdd and this call): if the job
// taken out was a job of the mod, it is one again.
void ledgerAfterRestore(Character* worker);

// ---- called by the tick host ----
// Once per round while the mod is operating: finds jobs removed by hand.
void ledgerRound(GameWorld* world);
// Title screen or another world: forget what was seen in the previous one.
void ledgerForgetWorld();
// Once per round, outside any area: carries out a pending "give back".
void giveBackTick(GameWorld* world);

// ---- called by the features that take a job of the mod back ----
// Removes ONE job of the mod through the single writer (so it is not a
// veto). True when the job was removed. False when the person or the job
// is not there any more, or the writer did not write (area observing,
// fence closed): the caller tries again in another round.
bool takeBackJob(GameWorld* world, const JobRecord& job);

// ---- called by the features when they choose who to use ----
// True when a veto forbids this person on this job at this place. Cheap
// when there is no veto.
bool isVetoed(Character* worker, RootObject* subject, TaskType task);

// ---- called by the menu ----
void requestGiveBackAll();
void requestGiveBackOf(const hand& worker, const char* nameForLog);
bool giveBackPending();
int  modJobCountOf(const hand& worker);

} // namespace core
} // namespace ls

#endif // LS_CORE_JOBLEDGER_H
