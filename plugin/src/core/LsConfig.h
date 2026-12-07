// Living Settlements -- core/LsConfig.h
// Compile-time constants of the mod. Nothing here is read from a file: what
// the player decides lives in the save (core/SaveState, ADR-029 and ADR-032).
//
// 1.0.0: the constants of the old probes (POC-001/002/003, the "Marco 0"
// work snapshot, the stock policy in shadow, the job-hook and AI-task
// experiments) left with them. What is here is used by the code.
#ifndef LS_CORE_LSCONFIG_H
#define LS_CORE_LSCONFIG_H

namespace ls {

// Identity
static const char* const LS_NAME = "LivingSettlements";
static const char* const LS_VERSION = "1.1.0";

// The mod state inside the save (ADR-032). When true the plugin hooks
// FactionManager::saveGameState and GameWorld::loadAllPlatoons and writes
// ONE record of its own into every save. Set to false to play without
// touching saves.
static const bool LS_ENABLE_SAVE_STATE = true;

// One round of the mod every this many seconds of real time accumulated in
// the tick (the game paused does not count).
static const float LS_ROUND_SECONDS = 10.0f;

// The base, as the features read it: the floor of its radius in units of
// the game (TownBase::getRadius() widens it; about 10 units are 1 metre)
// and the cap of buildings read in one search.
static const float  LS_M0_RADIUS = 128.0f;
static const int    LS_M0_MAX_RESULTS = 512;

// The life-cycle probe (probes/LifecycleProbe): logs, on a change only, the
// game's signals of save, load and reset, and every LS_M2_SUMMARY_TICKS
// ticks how often the thread queues were clear. Kept ON on purpose: those
// lines are the breadcrumbs used to read a crash and the evidence that the
// write fence is right.
static const bool   LS_PROBE_LIFECYCLE = true;
static const int    LS_M2_SUMMARY_TICKS = 1800;

// The old one-shot mode of the staffing feature ("clear every job of
// everybody, then staff"). OFF: the feature runs continuously, by the state
// of the area Trabalho. Kept because features/Staffing.cpp still reads it.
static const bool  LS_ENABLE_ORGANIZER = false;

// The log. Path relative to the working directory of the game's process
// (the folder Kenshi is installed in).
static const char* const LS_LOG_FILE = "living_settlements.log";

} // namespace ls

#endif // LS_CORE_LSCONFIG_H
