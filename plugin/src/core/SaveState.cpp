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
static const int   SAVE_SCHEMA    = 1;
static const int   MAX_RESIDENTS  = 256;

void (*g_saveOrig)(FactionManager* thisptr, GameDataContainer* container) = 0;
void (*g_loadOrig)(GameWorld* thisptr) = 0;

// ---- everything below is shared between the hooks and the main thread ----
CRITICAL_SECTION g_cs;
bool g_csReady = false;

struct Lock {
    Lock()  { EnterCriticalSection(&g_cs); }
    ~Lock() { LeaveCriticalSection(&g_cs); }
};

std::vector<std::string> g_residents; // hand::toString() of each resident
int  g_saveCount = 0;                 // how many times this save was written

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

std::string residentKey(int i) {
    std::ostringstream k;
    k << "resident_" << i;
    return k.str();
}

void saveHook(FactionManager* thisptr, GameDataContainer* container) {
    if (g_csReady && container != 0) {
        std::vector<std::string> residents;
        int number = 0;
        {
            Lock l;
            residents = g_residents;
            number = ++g_saveCount;
        }
        bool created = false;
        try {
            GameData* d = container->createNewData(
                static_cast<itemType>(SAVE_ITEM_TYPE),
                std::string(SAVE_SID), std::string(SAVE_NAME));
            if (d != 0) {
                created = true;
                const int n = static_cast<int>(residents.size());
                d->add(std::string("schema"), SAVE_SCHEMA, std::string(), false);
                d->add(std::string("save_count"), number, std::string(), false);
                d->add(std::string("resident_count"), n, std::string(), false);
                for (int i = 0; i < n; ++i) {
                    d->addString(residentKey(i), residents[i], std::string(), false);
                }
            }
        } catch (...) {
            created = false;
        }
        {
            Lock l;
            ++g_evSaves;
            g_evSaveResidents = static_cast<int>(residents.size());
            g_evSaveNumber = number;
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
        }
    } catch (...) {
        found = false;
        residents.clear();
    }
    {
        Lock l;
        g_residents.swap(residents);
        g_saveCount = number;
        g_evLoaded = true;
        g_evLoadFound = found;
        g_evLoadResidents = static_cast<int>(g_residents.size());
        g_evLoadDeclared = declared;
        g_evLoadNumber = number;
        g_evLoadSchema = schema;
        g_loadHookFired = true;
        g_resolvePending = found;
    }
}

} // namespace

bool installSaveStateHooks() {
    InitializeCriticalSection(&g_cs);
    g_csReady = true;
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

void saveStateFrame(GameWorld* world) {
    if (!g_csReady || world == 0) {
        return;
    }
    int saves = 0, saveResidents = 0, saveNumber = 0;
    bool saveNoRecord = false;
    bool loaded = false, loadFound = false;
    int loadResidents = 0, loadDeclared = 0, loadNumber = 0, loadSchema = 0;
    bool clearedForNewGame = false;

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
        // Loading just ended and the load hook never ran: it was a new game
        // (or a world without saved platoons). The state in memory belongs
        // to the previous world, so it is emptied (ADR-032: each save has
        // its own).
        if (g_wasLoading && !loading) {
            if (!g_loadHookFired
                && (!g_residents.empty() || g_saveCount != 0)) {
                g_residents.clear();
                g_saveCount = 0;
                clearedForNewGame = true;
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
              << " morador(es))";
        } else {
            s << "ESTADO: save sem registro do mod -- estado vazio";
        }
        diag::milestone(s.str());
    }
    if (clearedForNewGame) {
        diag::milestone("ESTADO: mundo novo sem leitura de save -- estado zerado");
    }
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
        residents = g_residents;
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

bool toggleResident(Character* c) {
    if (!g_csReady || c == 0) {
        return false;
    }
    const std::string key = c->getHandle().toString();
    bool nowResident = false;
    int total = 0;
    {
        Lock l;
        bool removed = false;
        for (size_t i = 0; i < g_residents.size(); ++i) {
            if (g_residents[i] == key) {
                g_residents.erase(g_residents.begin() + i);
                removed = true;
                break;
            }
        }
        if (!removed && static_cast<int>(g_residents.size()) < MAX_RESIDENTS) {
            g_residents.push_back(key);
            nowResident = true;
        }
        total = static_cast<int>(g_residents.size());
    }
    std::ostringstream s;
    s << "ESTADO: \"" << c->getName() << "\" [" << key << "] "
      << (nowResident ? "marcado como morador" : "deixou de ser morador")
      << " (" << total << " no total; vale depois de salvar)";
    diag::milestone(s.str());
    return nowResident;
}

int residentCount() {
    if (!g_csReady) {
        return 0;
    }
    Lock l;
    return static_cast<int>(g_residents.size());
}

} // namespace core
} // namespace ls
