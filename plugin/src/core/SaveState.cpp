// Living Settlements -- core/SaveState.cpp
#include "core/SaveState.h"
#include "core/Diagnostics.h"

#include <kenshi/GameWorld.h>       // savedata (:99), isLoadingFromASaveGame (:136),
                                    // loadAllPlatoons (:231)
#include <kenshi/GameDataManager.h> // GameDataContainer::createNewData (:26), getData (:27)
#include <kenshi/GameData.h>        // add(int) / addString, idata / sdata
#include <kenshi/Faction.h>         // FactionManager::saveGameState (Faction.h:176)
#include <kenshi/Character.h>
#include <kenshi/RootObjectBase.h>  // getHandle (:63), getName (:32)
#include <kenshi/util/hand.h>       // toString, fromString, getCharacter
#include <kenshi/Enums.h>           // itemType

#include <core/Functions.h>         // KenshiLib::AddHook / GetRealAddress

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>                // CRITICAL_SECTION

#include <sstream>
#include <string>
#include <vector>

namespace ls {
namespace core {

namespace {

// Our own GameData type. The official example asks mods to pick a number
// between 1100 and 55000 so types do not clash.
static const int   SAVE_ITEM_TYPE = 47301;
static const char* SAVE_SID       = "LS_STATE";
static const char* SAVE_NAME      = "LivingSettlements state";
static const int   SAVE_SCHEMA    = 2;   // 1 = residents only (step 0.4)
static const int   MAX_RESIDENTS  = 256;

void (*g_saveOrig)(FactionManager* thisptr, GameDataContainer* container) = 0;
void (*g_loadOrig)(GameWorld* thisptr) = 0;

// Everything the mod remembers about one world.
struct ModState {
    std::vector<std::string> residents; // hand::toString() of each resident
    int  area[AREA_COUNT];              // AreaState
    bool confirmed;                     // base confirmed in the menu
    int  saveCount;                     // how many times this save was written
};

// ---- everything below is shared between the hooks and the main thread ----
CRITICAL_SECTION g_cs;
bool g_csReady = false;

struct Lock {
    Lock()  { EnterCriticalSection(&g_cs); }
    ~Lock() { LeaveCriticalSection(&g_cs); }
};

ModState g_state;
int  g_language = LANG_FOLLOW_GAME;   // kept across worlds in one session
int  g_defaults[AREA_COUNT] = { AREA_OBSERVING, AREA_OBSERVING,
                                AREA_OBSERVING, AREA_OBSERVING };
unsigned int g_revision = 0;

// Reports from the hooks, read and cleared by saveStateFrame().
int  g_evSaves = 0;
int  g_evSaveResidents = 0;
int  g_evSaveNumber = 0;
bool g_evSaveNoRecord = false;
bool g_evLoaded = false;
bool g_evLoadFound = false;
int  g_evLoadResidents = 0;
int  g_evLoadDeclared = 0;
int  g_evLoadNumber = 0;
int  g_evLoadSchema = 0;
bool g_loadHookFired = false;         // since loading last ended
bool g_resolvePending = false;
// ---- end of shared state ----

bool g_wasLoading = false;            // main thread only

// Call with the lock held.
void resetWorldStateLocked() {
    g_state.residents.clear();
    for (int i = 0; i < AREA_COUNT; ++i) {
        g_state.area[i] = g_defaults[i];
    }
    g_state.confirmed = false;
    g_state.saveCount = 0;
    ++g_revision;
}

// Call with the lock held.
bool worldStateIsDefaultLocked() {
    if (!g_state.residents.empty() || g_state.confirmed
        || g_state.saveCount != 0) {
        return false;
    }
    for (int i = 0; i < AREA_COUNT; ++i) {
        if (g_state.area[i] != g_defaults[i]) {
            return false;
        }
    }
    return true;
}

std::string residentKey(int i) {
    std::ostringstream k;
    k << "resident_" << i;
    return k.str();
}

std::string areaKey(int i) {
    std::ostringstream k;
    k << "area_" << i;
    return k.str();
}

int clampAreaState(int v, int fallback) {
    if (v == AREA_OFF || v == AREA_OBSERVING || v == AREA_ACTING) {
        return v;
    }
    return fallback;
}

void saveHook(FactionManager* thisptr, GameDataContainer* container) {
    if (g_csReady && container != 0) {
        ModState copy;
        int language = LANG_FOLLOW_GAME;
        {
            Lock l;
            ++g_state.saveCount;
            copy = g_state;
            language = g_language;
        }
        bool created = false;
        try {
            GameData* d = container->createNewData(
                static_cast<itemType>(SAVE_ITEM_TYPE),
                std::string(SAVE_SID), std::string(SAVE_NAME));
            if (d != 0) {
                created = true;
                const int n = static_cast<int>(copy.residents.size());
                d->add(std::string("schema"), SAVE_SCHEMA, std::string(), false);
                d->add(std::string("save_count"), copy.saveCount, std::string(), false);
                d->add(std::string("resident_count"), n, std::string(), false);
                for (int i = 0; i < n; ++i) {
                    d->addString(residentKey(i), copy.residents[i], std::string(), false);
                }
                for (int i = 0; i < AREA_COUNT; ++i) {
                    d->add(areaKey(i), copy.area[i], std::string(), false);
                }
                d->add(std::string("base_confirmed"), copy.confirmed ? 1 : 0,
                       std::string(), false);
                d->add(std::string("language"), language, std::string(), false);
            }
        } catch (...) {
            created = false;
        }
        {
            Lock l;
            ++g_evSaves;
            g_evSaveResidents = static_cast<int>(copy.residents.size());
            g_evSaveNumber = copy.saveCount;
            if (!created) {
                g_evSaveNoRecord = true;
            }
        }
    }
    g_saveOrig(thisptr, container);
}

void loadHook(GameWorld* thisptr) {
    g_loadOrig(thisptr);
    if (!g_csReady || thisptr == 0) {
        return;
    }
    std::vector<std::string> residents;
    bool found = false;
    int number = 0;
    int declared = 0;
    int schema = 0;
    int area[AREA_COUNT];
    bool areaSeen[AREA_COUNT];
    for (int i = 0; i < AREA_COUNT; ++i) {
        area[i] = AREA_OBSERVING;
        areaSeen[i] = false;
    }
    bool confirmed = false;
    int  language = -1; // -1 = the record has no language key
    try {
        GameData* d = thisptr->savedata.getData(std::string(SAVE_SID));
        if (d != 0 && static_cast<int>(d->type) == SAVE_ITEM_TYPE) {
            found = true;
            auto it = d->idata.find(std::string("schema"));
            if (it != d->idata.end()) {
                schema = it->second;
            }
            it = d->idata.find(std::string("save_count"));
            if (it != d->idata.end()) {
                number = it->second;
            }
            it = d->idata.find(std::string("resident_count"));
            if (it != d->idata.end()) {
                declared = it->second;
            }
            int n = declared;
            if (n > MAX_RESIDENTS) {
                n = MAX_RESIDENTS;
            }
            for (int i = 0; i < n; ++i) {
                auto s = d->sdata.find(residentKey(i));
                if (s != d->sdata.end()) {
                    residents.push_back(s->second);
                }
            }
            for (int i = 0; i < AREA_COUNT; ++i) {
                it = d->idata.find(areaKey(i));
                if (it != d->idata.end()) {
                    area[i] = it->second;
                    areaSeen[i] = true;
                }
            }
            it = d->idata.find(std::string("base_confirmed"));
            if (it != d->idata.end()) {
                confirmed = (it->second != 0);
            }
            it = d->idata.find(std::string("language"));
            if (it != d->idata.end()) {
                language = it->second;
            }
        }
    } catch (...) {
        found = false;
        residents.clear();
        confirmed = false;
        language = -1;
        for (int i = 0; i < AREA_COUNT; ++i) {
            areaSeen[i] = false;
        }
    }
    {
        Lock l;
        // The loaded world replaces whatever was in memory, record or not.
        resetWorldStateLocked();
        if (found) {
            g_state.residents.swap(residents);
            for (int i = 0; i < AREA_COUNT; ++i) {
                if (areaSeen[i]) {
                    g_state.area[i] = clampAreaState(area[i], g_defaults[i]);
                }
            }
            g_state.confirmed = confirmed;
            g_state.saveCount = number;
            if (language == LANG_FOLLOW_GAME || language == LANG_PT_BR
                || language == LANG_EN) {
                g_language = language;
            }
        }
        g_evLoaded = true;
        g_evLoadFound = found;
        g_evLoadResidents = static_cast<int>(g_state.residents.size());
        g_evLoadDeclared = declared;
        g_evLoadNumber = number;
        g_evLoadSchema = schema;
        g_loadHookFired = true;
        g_resolvePending = found;
    }
}

void describeAreas(std::ostringstream& s) {
    for (int i = 0; i < AREA_COUNT; ++i) {
        s << (i == 0 ? "" : ", ") << areaLogName(static_cast<Area>(i)) << "="
          << areaStateLogName(areaState(static_cast<Area>(i)));
    }
}

} // namespace

const char* areaLogName(Area a) {
    switch (a) {
        case AREA_WORK:      return "Trabalho";
        case AREA_LOGISTICS: return "Logistica";
        case AREA_DEFENSE:   return "Defesa";
        case AREA_HEALTH:    return "Saude";
        default:             return "?";
    }
}

const char* areaStateLogName(AreaState s) {
    switch (s) {
        case AREA_OFF:       return "Desligado";
        case AREA_OBSERVING: return "Observando";
        case AREA_ACTING:    return "Agindo";
        default:             return "?";
    }
}

bool installSaveStateHooks() {
    InitializeCriticalSection(&g_cs);
    g_csReady = true;
    {
        Lock l;
        resetWorldStateLocked();
    }
    bool ok = true;
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&FactionManager::saveGameState),
            &saveHook, &g_saveOrig)) {
        diag::error("ESTADO: falha ao instalar o hook de gravacao "
                    "(FactionManager::saveGameState)");
        ok = false;
    }
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&GameWorld::loadAllPlatoons),
            &loadHook, &g_loadOrig)) {
        diag::error("ESTADO: falha ao instalar o hook de leitura "
                    "(GameWorld::loadAllPlatoons)");
        ok = false;
    }
    if (ok) {
        diag::milestone("ESTADO: hooks de gravacao e leitura do save instalados");
    }
    return ok;
}

void setAreaDefaults(const AreaState defaults[AREA_COUNT]) {
    if (!g_csReady) {
        // Called before the hooks: the critical section does not exist yet
        // and no other thread knows this module. Plain writes are safe.
        for (int i = 0; i < AREA_COUNT; ++i) {
            g_defaults[i] = clampAreaState(defaults[i], AREA_OBSERVING);
            g_state.area[i] = g_defaults[i];
        }
    } else {
        Lock l;
        for (int i = 0; i < AREA_COUNT; ++i) {
            g_defaults[i] = clampAreaState(defaults[i], AREA_OBSERVING);
        }
        resetWorldStateLocked();
    }
    std::ostringstream s;
    s << "ESTADO: areas num mundo sem registro do mod comecam em: ";
    for (int i = 0; i < AREA_COUNT; ++i) {
        s << (i == 0 ? "" : ", ") << areaLogName(static_cast<Area>(i)) << "="
          << areaStateLogName(static_cast<AreaState>(g_defaults[i]));
    }
    diag::log(s.str());
}

bool saveStateFrame(GameWorld* world) {
    if (!g_csReady || world == 0) {
        return false;
    }
    int saves = 0, saveResidents = 0, saveNumber = 0;
    bool saveNoRecord = false;
    bool loaded = false, loadFound = false;
    int loadResidents = 0, loadDeclared = 0, loadNumber = 0, loadSchema = 0;
    bool endedWithoutLoad = false;

    const bool loading = world->isLoadingFromASaveGame();
    {
        Lock l;
        saves = g_evSaves;               g_evSaves = 0;
        saveResidents = g_evSaveResidents;
        saveNumber = g_evSaveNumber;
        saveNoRecord = g_evSaveNoRecord; g_evSaveNoRecord = false;
        loaded = g_evLoaded;             g_evLoaded = false;
        loadFound = g_evLoadFound;
        loadResidents = g_evLoadResidents;
        loadDeclared = g_evLoadDeclared;
        loadNumber = g_evLoadNumber;
        loadSchema = g_evLoadSchema;
        // Loading just ended and the load hook never ran. Only logged: the
        // state of a previous world is dropped at the title screen
        // (resetStateForTitle), which is the signal known to be reliable.
        if (g_wasLoading && !loading) {
            if (!g_loadHookFired) {
                endedWithoutLoad = true;
            }
            g_loadHookFired = false;
        }
    }
    g_wasLoading = loading;

    if (saves > 0) {
        std::ostringstream s;
        s << "ESTADO: gravado no save (gravacao #" << saveNumber << ", "
          << saveResidents << " morador(es)"
          << (saves > 1 ? "; hook chamado mais de uma vez" : "") << ")";
        if (saveNoRecord) {
            s << " -- ATENCAO: o jogo nao criou o registro";
        }
        diag::milestone(s.str());
    }
    if (loaded) {
        std::ostringstream s;
        if (loadFound) {
            s << "ESTADO: lido do save (schema " << loadSchema << ", gravacao #"
              << loadNumber << ", " << loadResidents << " de " << loadDeclared
              << " morador(es), base "
              << (baseConfirmed() ? "confirmada" : "nao confirmada") << "; ";
            describeAreas(s);
            s << ")";
        } else {
            s << "ESTADO: save sem registro do mod -- estado inicial (";
            describeAreas(s);
            s << ")";
        }
        diag::milestone(s.str());
    }
    if (endedWithoutLoad) {
        diag::log("ESTADO: carregamento terminou sem leitura de save "
                  "(jogo novo) -- estado inicial mantido");
    }
    return loaded || endedWithoutLoad;
}

void saveStateRound(GameWorld* world) {
    if (!g_csReady || world == 0) {
        return;
    }
    std::vector<std::string> residents;
    {
        Lock l;
        if (!g_resolvePending) {
            return;
        }
        g_resolvePending = false;
        residents = g_state.residents;
    }
    int resolved = 0;
    for (size_t i = 0; i < residents.size(); ++i) {
        hand h;
        h.fromString(residents[i]);
        Character* c = h.getCharacter();
        std::ostringstream s;
        s << "ESTADO: morador [" << residents[i] << "] -> ";
        if (c != 0) {
            ++resolved;
            s << "\"" << c->getName() << "\"";
        } else {
            s << "NAO RESOLVIDO";
        }
        diag::log(s.str());
    }
    std::ostringstream s;
    s << "ESTADO: " << resolved << " de " << residents.size()
      << " morador(es) do save reencontrados pelo hand";
    diag::milestone(s.str());
}

void resetStateForTitle() {
    if (!g_csReady) {
        return;
    }
    bool hadSomething = false;
    {
        Lock l;
        hadSomething = !worldStateIsDefaultLocked();
        resetWorldStateLocked();
        g_loadHookFired = false;
        g_resolvePending = false;
    }
    if (hadSomething) {
        diag::milestone("ESTADO: tela de titulo -- estado do mundo anterior "
                        "descartado (cada save tem o seu)");
    }
}

bool toggleResidentHand(const hand& h, const char* nameForLog) {
    if (!g_csReady || !h.isValid()) {
        return false;
    }
    const std::string key = h.toString();
    bool nowResident = false;
    int total = 0;
    {
        Lock l;
        bool removed = false;
        for (size_t i = 0; i < g_state.residents.size(); ++i) {
            if (g_state.residents[i] == key) {
                g_state.residents.erase(g_state.residents.begin() + i);
                removed = true;
                break;
            }
        }
        if (!removed
            && static_cast<int>(g_state.residents.size()) < MAX_RESIDENTS) {
            g_state.residents.push_back(key);
            nowResident = true;
        }
        total = static_cast<int>(g_state.residents.size());
        ++g_revision;
    }
    std::ostringstream s;
    s << "ESTADO: \"" << (nameForLog != 0 ? nameForLog : "?") << "\" [" << key
      << "] " << (nowResident ? "marcado como morador" : "deixou de ser morador")
      << " (" << total << " no total; vale depois de salvar)";
    diag::milestone(s.str());
    return nowResident;
}

bool toggleResident(Character* c) {
    if (c == 0) {
        return false;
    }
    const std::string name = c->getName();
    return toggleResidentHand(c->getHandle(), name.c_str());
}

bool isResidentHand(const hand& h) {
    if (!g_csReady || !h.isValid()) {
        return false;
    }
    const std::string key = h.toString();
    Lock l;
    for (size_t i = 0; i < g_state.residents.size(); ++i) {
        if (g_state.residents[i] == key) {
            return true;
        }
    }
    return false;
}

bool isResident(Character* c) {
    if (c == 0) {
        return false;
    }
    if (!g_csReady) {
        // State module off (LS_ENABLE_SAVE_STATE = false): there is no way
        // to mark anyone, so the features behave as before step 0.5.
        return true;
    }
    return isResidentHand(c->getHandle());
}

int residentCount() {
    if (!g_csReady) {
        return 0;
    }
    Lock l;
    return static_cast<int>(g_state.residents.size());
}

AreaState areaState(Area a) {
    if (a < 0 || a >= AREA_COUNT) {
        return AREA_OFF;
    }
    if (!g_csReady) {
        return static_cast<AreaState>(g_state.area[a]);
    }
    Lock l;
    return static_cast<AreaState>(g_state.area[a]);
}

void setAreaState(Area a, AreaState s) {
    if (!g_csReady || a < 0 || a >= AREA_COUNT) {
        return;
    }
    const int v = clampAreaState(s, AREA_OFF);
    int before = 0;
    {
        Lock l;
        before = g_state.area[a];
        g_state.area[a] = v;
        if (before != v) {
            ++g_revision;
        }
    }
    if (before != v) {
        std::ostringstream m;
        m << "AREA: " << areaLogName(a) << " -> "
          << areaStateLogName(static_cast<AreaState>(v)) << " (era "
          << areaStateLogName(static_cast<AreaState>(before))
          << "; vale depois de salvar)";
        diag::milestone(m.str());
    }
}

bool baseConfirmed() {
    if (!g_csReady) {
        return false;
    }
    Lock l;
    return g_state.confirmed;
}

void setBaseConfirmed(bool confirmed) {
    if (!g_csReady) {
        return;
    }
    bool changed = false;
    {
        Lock l;
        changed = (g_state.confirmed != confirmed);
        g_state.confirmed = confirmed;
        if (changed) {
            ++g_revision;
        }
    }
    if (changed) {
        diag::milestone(confirmed
            ? "ESTADO: base confirmada no menu (vale depois de salvar)"
            : "ESTADO: confirmacao da base desfeita (vale depois de salvar)");
    }
}

LanguageSetting languageSetting() {
    if (!g_csReady) {
        return LANG_FOLLOW_GAME;
    }
    Lock l;
    return static_cast<LanguageSetting>(g_language);
}

void setLanguageSetting(LanguageSetting v) {
    if (!g_csReady) {
        return;
    }
    if (v != LANG_FOLLOW_GAME && v != LANG_PT_BR && v != LANG_EN) {
        return;
    }
    Lock l;
    if (g_language != v) {
        g_language = v;
        ++g_revision;
    }
}

unsigned int stateRevision() {
    if (!g_csReady) {
        return 0;
    }
    Lock l;
    return g_revision;
}

} // namespace core
} // namespace ls
