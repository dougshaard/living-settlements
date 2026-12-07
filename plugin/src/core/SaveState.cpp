// Living Settlements -- core/SaveState.cpp
#include "core/SaveState.h"
#include "core/Diagnostics.h"
#include "domain/HousePolicy.h"
#include "domain/EquipPolicy.h"     // HouseFunction, roleOfHouse

#include <kenshi/GameWorld.h>       // savedata (:99), isLoadingFromASaveGame (:136),
                                    // loadAllPlatoons (:231)
#include <kenshi/GameDataManager.h> // GameDataContainer::createNewData (:26), getData (:27)
#include <kenshi/GameData.h>        // add(int) (:114), addString (:108), idata / sdata
#include <kenshi/Faction.h>         // FactionManager::saveGameState (Faction.h:176)
#include <kenshi/Character.h>
#include <kenshi/PlayerInterface.h> // playerCharacters (:249)
#include <kenshi/util/lektor.h>
#include <kenshi/RootObjectBase.h>  // getHandle (:63), getName (:32)
#include <kenshi/util/hand.h>       // toString, fromString, getCharacter
#include <kenshi/Enums.h>           // itemType

#include <core/Functions.h>         // KenshiLib::AddHook / GetRealAddress

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>                // CRITICAL_SECTION

#include <cstdint>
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
// 1 = residents only (step 0.4); 2 = + areas, base, language (step 0.5);
// 3 = + roles, posts, jobs of the mod, vetoes, counters.
// (0.7.4 added the list of veins under keys of its own: a save without
// them reads as an empty list, so the number did not change.)
static const int   SAVE_SCHEMA    = 3;
static const int   MAX_RESIDENTS  = 256;
static const int   MAX_POSTS      = 32;
static const int   MAX_HOUSES     = 64;
static const int   MAX_JOBS       = 512;
static const int   MAX_VETOES     = 256;
static const int   MAX_VEINS      = 96;

void (*g_saveOrig)(FactionManager* thisptr, GameDataContainer* container) = 0;
void (*g_loadOrig)(GameWorld* thisptr) = 0;

struct ResidentRec {
    std::string hand;   // hand::toString()
    int         role;   // Role
    std::string post;   // post key of a hauler; "" = none
    std::string home;   // key of the house the person lives in; "" = none
    int         prof;   // domain::Profession; only a Trabalhador with no house
    std::string patrol; // patrol target of a Guarda; "" = none
    int         guardClass; // domain::GuardClass; only counts for a Guarda
    bool        noEquip;    // the mod does not dress this guard
    ResidentRec() : role(ROLE_FREE), prof(0), guardClass(0), noEquip(false) {}
};

static_assert(GUARD_CLASSES == static_cast<int>(ls::domain::CLASS_COUNT)
              && LOADOUT_SLOTS
                  == static_cast<int>(ls::domain::LOAD_SLOT_COUNT),
              "core::GUARD_CLASSES / LOADOUT_SLOTS must follow domain/"
              "EquipPolicy");

// domain::HouseRole is written with the numbers of Role.
static_assert(static_cast<int>(ls::domain::HOUSE_ROLE_WORKER)
                  == static_cast<int>(ROLE_WORKER)
              && static_cast<int>(ls::domain::HOUSE_ROLE_CARRIER)
                  == static_cast<int>(ROLE_CARRIER)
              && static_cast<int>(ls::domain::HOUSE_ROLE_GUARD)
                  == static_cast<int>(ROLE_GUARD)
              && static_cast<int>(ls::domain::HOUSE_ROLE_MEDIC)
                  == static_cast<int>(ROLE_MEDIC),
              "domain::HouseRole must use the numbers of core::Role");

// Everything the mod remembers about one world.
struct ModState {
    std::vector<ResidentRec> residents;
    std::vector<PostRecord>  posts;
    std::vector<HouseRecord> houses;
    std::vector<JobRecord>   jobs;
    std::vector<VetoRecord>  vetoes;
    std::vector<VeinRecord>  veins;
    int  area[AREA_COUNT];              // AreaState
    int  counters[COUNTER_COUNT];
    bool confirmed;                     // base confirmed in the menu
    bool buildingPanel;                 // building window opens on a click
    int  saveCount;                     // how many times this save was written
    // Standard equipment: [class][place] = stringID and name of the piece.
    std::string loadSid[GUARD_CLASSES][LOADOUT_SLOTS];
    std::string loadName[GUARD_CLASSES][LOADOUT_SLOTS];
    bool craftDemand;                   // ask the workshops for what is missing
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
int  g_evLoadPosts = 0;
int  g_evLoadHouses = 0;
int  g_evLoadJobs = 0;
int  g_evLoadVetoes = 0;
bool g_loadHookFired = false;         // since loading last ended
bool g_resolvePending = false;
// ---- end of shared state ----

bool g_wasLoading = false;            // main thread only

void resetState(ModState& st) {
    st.residents.clear();
    st.posts.clear();
    st.houses.clear();
    st.jobs.clear();
    st.vetoes.clear();
    st.veins.clear();
    for (int i = 0; i < AREA_COUNT; ++i) {
        st.area[i] = AREA_OBSERVING;    // ADR-028
    }
    for (int i = 0; i < COUNTER_COUNT; ++i) {
        st.counters[i] = 0;
    }
    st.confirmed = false;
    st.buildingPanel = false;
    st.saveCount = 0;
    for (int c = 0; c < GUARD_CLASSES; ++c) {
        for (int p = 0; p < LOADOUT_SLOTS; ++p) {
            st.loadSid[c][p].clear();
            st.loadName[c][p].clear();
        }
    }
    st.craftDemand = true;
}

// Call with the lock held.
void resetWorldStateLocked() {
    resetState(g_state);
    ++g_revision;
}

// Call with the lock held.
bool worldStateIsDefaultLocked() {
    if (!g_state.residents.empty() || !g_state.posts.empty()
        || !g_state.houses.empty()
        || !g_state.jobs.empty() || !g_state.vetoes.empty()
        || g_state.confirmed || g_state.saveCount != 0) {
        return false;
    }
    for (int i = 0; i < AREA_COUNT; ++i) {
        if (g_state.area[i] != AREA_OBSERVING) {
            return false;
        }
    }
    return true;
}

// Call with the lock held. -1 = not a resident.
int findResidentLocked(const std::string& key) {
    for (size_t i = 0; i < g_state.residents.size(); ++i) {
        if (g_state.residents[i].hand == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// Call with the lock held. -1 = the house has no function.
int findHouseLocked(const std::string& key) {
    for (size_t i = 0; i < g_state.houses.size(); ++i) {
        if (g_state.houses[i].key == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// Call with the lock held. Is this building a declared post of carriers?
// (A Warehouse is one only while the list of posts had room for it.)
bool postExistsLocked(const std::string& key) {
    for (size_t i = 0; i < g_state.posts.size(); ++i) {
        if (g_state.posts[i].key == key) {
            return true;
        }
    }
    return false;
}

// Call with the lock held. Function of the house a resident lives in.
int homeFunctionLocked(const ResidentRec& r) {
    if (r.home.empty()) {
        return ls::domain::HOUSE_NONE;
    }
    const int i = findHouseLocked(r.home);
    return i >= 0 ? g_state.houses[i].fn : ls::domain::HOUSE_NONE;
}

std::string keyOf(const char* prefix, int i, const char* suffix) {
    std::ostringstream k;
    k << prefix << i << suffix;
    return k.str();
}

int clampAreaState(int v) {
    if (v == AREA_OFF || v == AREA_OBSERVING || v == AREA_ACTING) {
        return v;
    }
    return AREA_OBSERVING;
}

int clampRole(int v) {
    return (v >= 0 && v < ROLE_COUNT) ? v : ROLE_FREE;
}

// ---- writing one record (save hook) ----
void putInt(GameData* d, const std::string& k, int v) {
    d->add(k, v, std::string(), false);
}

void putStr(GameData* d, const std::string& k, const std::string& v) {
    d->addString(k, v, std::string(), false);
}

void writeRecord(GameData* d, const ModState& st, int language) {
    putInt(d, "schema", SAVE_SCHEMA);
    putInt(d, "save_count", st.saveCount);
    putInt(d, "base_confirmed", st.confirmed ? 1 : 0);
    putInt(d, "building_panel", st.buildingPanel ? 1 : 0);
    putInt(d, "language", language);
    for (int i = 0; i < AREA_COUNT; ++i) {
        putInt(d, keyOf("area_", i, ""), st.area[i]);
    }
    for (int i = 0; i < COUNTER_COUNT; ++i) {
        putInt(d, keyOf("counter_", i, ""), st.counters[i]);
    }
    const int nr = static_cast<int>(st.residents.size());
    putInt(d, "resident_count", nr);
    for (int i = 0; i < nr; ++i) {
        putStr(d, keyOf("resident_", i, ""), st.residents[i].hand);
        putInt(d, keyOf("resident_", i, "_role"), st.residents[i].role);
        if (!st.residents[i].post.empty()) {
            putStr(d, keyOf("resident_", i, "_post"), st.residents[i].post);
        }
        if (st.residents[i].prof != 0) {
            putInt(d, keyOf("resident_", i, "_prof"), st.residents[i].prof);
        }
        if (!st.residents[i].patrol.empty()) {
            putStr(d, keyOf("resident_", i, "_patrol"), st.residents[i].patrol);
        }
        if (!st.residents[i].home.empty()) {
            putStr(d, keyOf("resident_", i, "_home"), st.residents[i].home);
        }
        if (st.residents[i].guardClass != 0) {
            putInt(d, keyOf("resident_", i, "_class"),
                   st.residents[i].guardClass);
        }
        if (st.residents[i].noEquip) {
            putInt(d, keyOf("resident_", i, "_noequip"), 1);
        }
    }
    // Standard equipment (1.2.0): only the places with a piece listed.
    putInt(d, "craft_demand", st.craftDemand ? 1 : 0);
    for (int c = 0; c < GUARD_CLASSES; ++c) {
        for (int p = 0; p < LOADOUT_SLOTS; ++p) {
            if (st.loadSid[c][p].empty()) {
                continue;
            }
            std::ostringstream k;
            k << "loadout_" << c << "_" << p;
            putStr(d, k.str(), st.loadSid[c][p]);
            putStr(d, k.str() + "_n", st.loadName[c][p]);
        }
    }
    const int nh = static_cast<int>(st.houses.size());
    putInt(d, "house_count", nh);
    for (int i = 0; i < nh; ++i) {
        std::ostringstream pos;
        pos << st.houses[i].x << " " << st.houses[i].y << " " << st.houses[i].z;
        putStr(d, keyOf("house_", i, "_key"), st.houses[i].key);
        putStr(d, keyOf("house_", i, "_name"), st.houses[i].name);
        putInt(d, keyOf("house_", i, "_fn"), st.houses[i].fn);
        putStr(d, keyOf("house_", i, "_pos"), pos.str());
    }
    const int np = static_cast<int>(st.posts.size());
    putInt(d, "post_count", np);
    for (int i = 0; i < np; ++i) {
        std::ostringstream pos;
        pos << st.posts[i].x << " " << st.posts[i].y << " " << st.posts[i].z;
        putStr(d, keyOf("post_", i, "_key"), st.posts[i].key);
        putStr(d, keyOf("post_", i, "_name"), st.posts[i].name);
        putStr(d, keyOf("post_", i, "_pos"), pos.str());
    }
    const int nj = static_cast<int>(st.jobs.size());
    putInt(d, "job_count", nj);
    for (int i = 0; i < nj; ++i) {
        const JobRecord& j = st.jobs[i];
        putStr(d, keyOf("job_", i, "_w"), j.worker);
        putStr(d, keyOf("job_", i, "_s"), j.subject);
        putStr(d, keyOf("job_", i, "_wn"), j.workerName);
        putStr(d, keyOf("job_", i, "_sn"), j.subjectName);
        putInt(d, keyOf("job_", i, "_e"), j.emitTask);
        putInt(d, keyOf("job_", i, "_k"), j.storedTask);
        putInt(d, keyOf("job_", i, "_a"), j.area);
    }
    const int nv = static_cast<int>(st.vetoes.size());
    putInt(d, "veto_count", nv);
    for (int i = 0; i < nv; ++i) {
        const VetoRecord& v = st.vetoes[i];
        putStr(d, keyOf("veto_", i, "_w"), v.worker);
        putStr(d, keyOf("veto_", i, "_s"), v.subject);
        putStr(d, keyOf("veto_", i, "_wn"), v.workerName);
        putStr(d, keyOf("veto_", i, "_sn"), v.subjectName);
        putInt(d, keyOf("veto_", i, "_t"), v.task);
        putInt(d, keyOf("veto_", i, "_k"), v.kind);
    }
    const int ne = static_cast<int>(st.veins.size());
    putInt(d, "vein_count", ne);
    for (int i = 0; i < ne; ++i) {
        std::ostringstream pos;
        pos << st.veins[i].x << " " << st.veins[i].y << " " << st.veins[i].z;
        putStr(d, keyOf("vein_", i, "_key"), st.veins[i].key);
        putStr(d, keyOf("vein_", i, "_name"), st.veins[i].name);
        putStr(d, keyOf("vein_", i, "_pos"), pos.str());
    }
}

// ---- reading one record (load hook) ----
int getInt(GameData* d, const std::string& k, int fallback) {
    auto it = d->idata.find(k);
    return it != d->idata.end() ? it->second : fallback;
}

std::string getStr(GameData* d, const std::string& k) {
    auto it = d->sdata.find(k);
    return it != d->sdata.end() ? it->second : std::string();
}

int capped(int n, int cap) {
    if (n < 0) {
        return 0;
    }
    return n > cap ? cap : n;
}

// Fills `st` (already reset) from the record. Records of schema 1 and 2 have
// fewer keys; what is missing keeps its initial value.
void readRecord(GameData* d, ModState& st, int& schema, int& declared,
                int& language) {
    schema = getInt(d, "schema", 0);
    st.saveCount = getInt(d, "save_count", 0);
    st.confirmed = (getInt(d, "base_confirmed", 0) != 0);
    st.buildingPanel = (getInt(d, "building_panel", 0) != 0);
    language = getInt(d, "language", -1);
    for (int i = 0; i < AREA_COUNT; ++i) {
        st.area[i] = clampAreaState(getInt(d, keyOf("area_", i, ""),
                                           AREA_OBSERVING));
    }
    for (int i = 0; i < COUNTER_COUNT; ++i) {
        st.counters[i] = getInt(d, keyOf("counter_", i, ""), 0);
    }
    declared = getInt(d, "resident_count", 0);
    const int nr = capped(declared, MAX_RESIDENTS);
    for (int i = 0; i < nr; ++i) {
        ResidentRec r;
        r.hand = getStr(d, keyOf("resident_", i, ""));
        if (r.hand.empty()) {
            continue;
        }
        r.role = clampRole(getInt(d, keyOf("resident_", i, "_role"), ROLE_FREE));
        r.post = getStr(d, keyOf("resident_", i, "_post"));
        r.home = getStr(d, keyOf("resident_", i, "_home"));
        r.prof = ls::domain::clampProfession(
            getInt(d, keyOf("resident_", i, "_prof"), 0));
        r.patrol = getStr(d, keyOf("resident_", i, "_patrol"));
        r.guardClass = ls::domain::clampGuardClass(
            getInt(d, keyOf("resident_", i, "_class"), 0));
        r.noEquip = getInt(d, keyOf("resident_", i, "_noequip"), 0) != 0;
        if (r.role != ROLE_WORKER || !r.home.empty()) {
            r.prof = 0;         // a profession is of a worker with no house
        }
        if (r.role != ROLE_GUARD) {
            r.patrol.clear();   // only a guard patrols
        }
        st.residents.push_back(r);
    }
    // Standard equipment: a save written before 1.2.0 has none listed, and
    // the workshops are asked.
    st.craftDemand = getInt(d, "craft_demand", 1) != 0;
    for (int c = 0; c < GUARD_CLASSES; ++c) {
        for (int p = 0; p < LOADOUT_SLOTS; ++p) {
            std::ostringstream k;
            k << "loadout_" << c << "_" << p;
            st.loadSid[c][p] = getStr(d, k.str());
            st.loadName[c][p] = st.loadSid[c][p].empty()
                ? std::string() : getStr(d, k.str() + "_n");
        }
    }
    // Houses: a save written before "Funcao do predio" has none.
    const int nh = capped(getInt(d, "house_count", 0), MAX_HOUSES);
    for (int i = 0; i < nh; ++i) {
        HouseRecord h;
        h.key = getStr(d, keyOf("house_", i, "_key"));
        h.fn = ls::domain::clampHouseFunction(
            getInt(d, keyOf("house_", i, "_fn"), 0));
        if (h.key.empty() || h.fn == ls::domain::HOUSE_NONE) {
            continue;
        }
        h.name = getStr(d, keyOf("house_", i, "_name"));
        std::istringstream pos(getStr(d, keyOf("house_", i, "_pos")));
        pos >> h.x >> h.y >> h.z;
        st.houses.push_back(h);
    }
    // A home that is not in the list of houses is no home.
    for (size_t i = 0; i < st.residents.size(); ++i) {
        if (st.residents[i].home.empty()) {
            continue;
        }
        bool known = false;
        for (size_t k = 0; k < st.houses.size() && !known; ++k) {
            known = (st.houses[k].key == st.residents[i].home);
        }
        if (!known) {
            st.residents[i].home.clear();
        }
    }
    const int np = capped(getInt(d, "post_count", 0), MAX_POSTS);
    for (int i = 0; i < np; ++i) {
        PostRecord p;
        p.key = getStr(d, keyOf("post_", i, "_key"));
        if (p.key.empty()) {
            continue;
        }
        p.name = getStr(d, keyOf("post_", i, "_name"));
        std::istringstream pos(getStr(d, keyOf("post_", i, "_pos")));
        pos >> p.x >> p.y >> p.z;
        st.posts.push_back(p);
    }
    const int nj = capped(getInt(d, "job_count", 0), MAX_JOBS);
    for (int i = 0; i < nj; ++i) {
        JobRecord j;
        j.worker = getStr(d, keyOf("job_", i, "_w"));
        if (j.worker.empty()) {
            continue;
        }
        j.subject = getStr(d, keyOf("job_", i, "_s"));
        j.workerName = getStr(d, keyOf("job_", i, "_wn"));
        j.subjectName = getStr(d, keyOf("job_", i, "_sn"));
        j.emitTask = getInt(d, keyOf("job_", i, "_e"), 0);
        j.storedTask = getInt(d, keyOf("job_", i, "_k"), 0);
        j.area = getInt(d, keyOf("job_", i, "_a"), 0);
        st.jobs.push_back(j);
    }
    const int nv = capped(getInt(d, "veto_count", 0), MAX_VETOES);
    for (int i = 0; i < nv; ++i) {
        VetoRecord v;
        v.worker = getStr(d, keyOf("veto_", i, "_w"));
        if (v.worker.empty()) {
            continue;
        }
        v.subject = getStr(d, keyOf("veto_", i, "_s"));
        v.workerName = getStr(d, keyOf("veto_", i, "_wn"));
        v.subjectName = getStr(d, keyOf("veto_", i, "_sn"));
        v.task = getInt(d, keyOf("veto_", i, "_t"), 0);
        v.kind = getInt(d, keyOf("veto_", i, "_k"), 0);
        st.vetoes.push_back(v);
    }
    const int ne = capped(getInt(d, "vein_count", 0), MAX_VEINS);
    for (int i = 0; i < ne; ++i) {
        VeinRecord e;
        e.key = getStr(d, keyOf("vein_", i, "_key"));
        if (e.key.empty()) {
            continue;
        }
        e.name = getStr(d, keyOf("vein_", i, "_name"));
        std::istringstream pos(getStr(d, keyOf("vein_", i, "_pos")));
        pos >> e.x >> e.y >> e.z;
        st.veins.push_back(e);
    }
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
                writeRecord(d, copy, language);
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
    ModState loaded;
    resetState(loaded);
    bool found = false;
    int schema = 0, declared = 0, language = -1;
    try {
        GameData* d = thisptr->savedata.getData(std::string(SAVE_SID));
        if (d != 0 && static_cast<int>(d->type) == SAVE_ITEM_TYPE) {
            found = true;
            readRecord(d, loaded, schema, declared, language);
        }
    } catch (...) {
        found = false;
        resetState(loaded);
        language = -1;
    }
    {
        Lock l;
        // The loaded world replaces whatever was in memory, record or not.
        g_state = loaded;
        ++g_revision;
        if (found && (language == LANG_FOLLOW_GAME || language == LANG_PT_BR
                      || language == LANG_EN)) {
            g_language = language;
        }
        g_evLoaded = true;
        g_evLoadFound = found;
        g_evLoadResidents = static_cast<int>(g_state.residents.size());
        g_evLoadDeclared = declared;
        g_evLoadNumber = g_state.saveCount;
        g_evLoadSchema = schema;
        g_evLoadPosts = static_cast<int>(g_state.posts.size());
        g_evLoadHouses = static_cast<int>(g_state.houses.size());
        g_evLoadJobs = static_cast<int>(g_state.jobs.size());
        g_evLoadVetoes = static_cast<int>(g_state.vetoes.size());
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

const char* roleLogName(Role r) {
    switch (r) {
        case ROLE_FREE:    return "Livre";
        case ROLE_WORKER:  return "Trabalhador";
        case ROLE_CARRIER: return "Carregador";
        case ROLE_GUARD:   return "Guarda";
        case ROLE_MEDIC:   return "Medico";
        case ROLE_OUTSIDE: return "Fora do mod";
        default:           return "?";
    }
}

bool roleAllowsArea(Role r, Area a) {
    switch (r) {
        case ROLE_FREE:
            return a == AREA_WORK || a == AREA_DEFENSE || a == AREA_HEALTH;
        case ROLE_WORKER:  return a == AREA_WORK;
        case ROLE_CARRIER: return a == AREA_LOGISTICS;
        case ROLE_GUARD:   return a == AREA_DEFENSE;
        case ROLE_MEDIC:   return a == AREA_HEALTH;
        default:           return false;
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
        diag::milestone("ESTADO: hooks de gravacao e leitura do save instalados "
                        "(toda area comeca em Observando num mundo sem registro)");
    }
    return ok;
}

bool g_zoneLoadLogged = false;

bool saveStateFrame(GameWorld* world) {
    if (!g_csReady || world == 0) {
        return false;
    }
    int saves = 0, saveResidents = 0, saveNumber = 0;
    bool saveNoRecord = false;
    bool loaded = false, loadFound = false;
    int loadResidents = 0, loadDeclared = 0, loadNumber = 0, loadSchema = 0;
    int loadPosts = 0, loadJobs = 0, loadVetoes = 0, loadHouses = 0;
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
        loadPosts = g_evLoadPosts;
        loadHouses = g_evLoadHouses;
        loadJobs = g_evLoadJobs;
        loadVetoes = g_evLoadVetoes;
        // The game's "loading" flag went down and the load hook never ran.
        // Only logged, and only once: in the play session of 2026-12-06 the
        // flag went up and down 11 times in 30 minutes while the squad
        // travelled (the game streams zones in and out), so it does NOT mean
        // "another world". Another world is the load hook (below) or the
        // title screen (resetStateForTitle).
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
              << " morador(es), " << loadPosts << " posto(s), " << loadHouses
              << " casa(s) com funcao, " << loadJobs
              << " cargo(s) do mod, " << loadVetoes << " veto(s), base "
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
    if (endedWithoutLoad && !g_zoneLoadLogged) {
        g_zoneLoadLogged = true;
        diag::log("ESTADO: o jogo ligou e desligou o sinal de carregamento "
                  "sem ler um save (carga de zona ou jogo novo) -- o mundo e "
                  "o mesmo, nada e esquecido (avisado uma vez)");
    }
    // Only a real load is another world.
    return loaded;
}

void saveStateRound(GameWorld* world) {
    if (!g_csReady || world == 0) {
        return;
    }
    std::vector<ResidentRec> residents;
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
        h.fromString(residents[i].hand);
        Character* c = h.getCharacter();
        std::ostringstream s;
        s << "ESTADO: morador [" << residents[i].hand << "] ("
          << roleLogName(static_cast<Role>(residents[i].role)) << ") -> ";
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

namespace {

static const uint32_t RES_MAX_CHARS = 512;

struct ResidentChange {
    std::string oldKey;
    std::string newKey;     // "" = the person died: the record goes
    std::string name;
    int         role;
};

} // namespace

void residentsRound(GameWorld* world) {
    if (!g_csReady || world == 0 || world->player == 0) {
        return;
    }
    std::vector<ResidentRec> residents;
    {
        Lock l;
        if (g_resolvePending) {
            return;     // just loaded: saveStateRound reads the hands first
        }
        residents = g_state.residents;
    }
    if (residents.empty()) {
        return;
    }
    lektor<Character*>& chars = world->player->playerCharacters;
    uint32_t n = chars.size();
    if (n > RES_MAX_CHARS) {
        n = RES_MAX_CHARS;
    }
    std::vector<ResidentChange> changes;
    for (size_t i = 0; i < residents.size(); ++i) {
        hand h;
        h.fromString(residents[i].hand);
        Character* c = h.getCharacter();
        if (c == 0) {
            // The text of a hand has the platoon in it (container and its
            // serial); index and serial are the person's own. Play session
            // of 0.7.4: "Nam Tran" went from [15-1011108416-1-521606432-1]
            // to [15-1011108416-36-2257934592-1] and fell out of the mod.
            for (uint32_t k = 0; k < n; ++k) {
                Character* o = chars[k];
                if (o == 0) {
                    continue;
                }
                const hand& oh = o->getHandle();
                if (oh.index == h.index && oh.serial == h.serial
                    && oh.type == h.type) {
                    c = o;
                    break;
                }
            }
            if (c == 0) {
                continue;   // not in this world now: nothing is decided
            }
        }
        ResidentChange ch;
        ch.oldKey = residents[i].hand;
        ch.name = c->getName();
        ch.role = residents[i].role;
        if (c->isDead()) {
            changes.push_back(ch);
            continue;
        }
        const std::string now = c->getHandle().toString();
        if (now != ch.oldKey) {
            ch.newKey = now;
            changes.push_back(ch);
        }
    }
    if (changes.empty()) {
        return;
    }
    for (size_t i = 0; i < changes.size(); ++i) {
        const ResidentChange& ch = changes[i];
        bool merged = false;
        int jobs = 0;
        {
            Lock l;
            const int at = findResidentLocked(ch.oldKey);
            if (at < 0) {
                continue;
            }
            if (ch.newKey.empty()) {
                g_state.residents.erase(g_state.residents.begin() + at);
                // The vetoes of the dead go too (they would fill the
                // list for ever). The jobs go by the ledger's own rule.
                for (size_t v = 0; v < g_state.vetoes.size();) {
                    if (g_state.vetoes[v].worker == ch.oldKey) {
                        g_state.vetoes.erase(g_state.vetoes.begin() + v);
                    } else {
                        ++v;
                    }
                }
            } else if (findResidentLocked(ch.newKey) >= 0) {
                // The owner already put the person back by hand under the
                // new text: that choice is the newer one and stays.
                g_state.residents.erase(g_state.residents.begin() + at);
                merged = true;
            } else {
                g_state.residents[at].hand = ch.newKey;
            }
            if (!ch.newKey.empty()) {
                for (size_t j = 0; j < g_state.jobs.size(); ++j) {
                    if (g_state.jobs[j].worker == ch.oldKey) {
                        g_state.jobs[j].worker = ch.newKey;
                        ++jobs;
                    }
                }
                for (size_t v = 0; v < g_state.vetoes.size(); ++v) {
                    if (g_state.vetoes[v].worker == ch.oldKey) {
                        g_state.vetoes[v].worker = ch.newKey;
                    }
                }
            }
            ++g_revision;
        }
        std::ostringstream s;
        if (ch.newKey.empty()) {
            s << "MORTE: \"" << ch.name << "\" ("
              << roleLogName(static_cast<Role>(ch.role))
              << ") morreu -- saiu da lista de moradores; os cargos e as "
                 "tarefas que tinha ficam livres para outra pessoa";
        } else {
            s << "ESTADO: \"" << ch.name << "\" mudou de pelotao no jogo ["
              << ch.oldKey << "] -> [" << ch.newKey << "] -- "
              << (merged ? "ja estava na lista com o texto novo: fica um "
                           "registro so"
                         : "continua morador, com o mesmo papel")
              << " (" << jobs << " cargo(s) do mod acompanham)";
        }
        diag::milestone(s.str());
    }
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

// ---------------- residents and roles ----------------

bool toggleResidentHand(const hand& h, const char* nameForLog) {
    if (!g_csReady || !h.isValid()) {
        return false;
    }
    const std::string key = h.toString();
    bool nowResident = false;
    int total = 0;
    {
        Lock l;
        const int i = findResidentLocked(key);
        if (i >= 0) {
            g_state.residents.erase(g_state.residents.begin() + i);
        } else if (static_cast<int>(g_state.residents.size()) < MAX_RESIDENTS) {
            ResidentRec r;
            r.hand = key;
            g_state.residents.push_back(r);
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
    return findResidentLocked(key) >= 0;
}

bool isResident(Character* c) {
    if (c == 0) {
        return false;
    }
    if (!g_csReady) {
        // State module off (LS_ENABLE_SAVE_STATE = false): there is no way
        // to mark anyone, so the features use everyone.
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

Role roleOfHand(const hand& h) {
    if (!g_csReady || !h.isValid()) {
        return ROLE_OUTSIDE;
    }
    const std::string key = h.toString();
    Lock l;
    const int i = findResidentLocked(key);
    return i >= 0 ? static_cast<Role>(g_state.residents[i].role) : ROLE_OUTSIDE;
}

void setRoleHand(const hand& h, Role r, const char* nameForLog) {
    if (!g_csReady || !h.isValid() || r < 0 || r >= ROLE_COUNT) {
        return;
    }
    const std::string key = h.toString();
    bool changed = false;
    bool leftHouse = false;
    {
        Lock l;
        int i = findResidentLocked(key);
        if (i < 0 && static_cast<int>(g_state.residents.size()) < MAX_RESIDENTS) {
            ResidentRec rec;
            rec.hand = key;
            rec.role = -1;      // so the role below counts as a change
            g_state.residents.push_back(rec);
            i = static_cast<int>(g_state.residents.size()) - 1;
        }
        if (i >= 0 && g_state.residents[i].role != r) {
            g_state.residents[i].role = r;
            if (r != ROLE_CARRIER) {
                g_state.residents[i].post.clear(); // only haulers have a post
            }
            if (r != ROLE_WORKER) {
                g_state.residents[i].prof = 0;     // only workers have one
            }
            if (r != ROLE_GUARD) {
                g_state.residents[i].patrol.clear(); // only guards patrol
            }
            // The house gives the role: another role means leaving it.
            if (!g_state.residents[i].home.empty()
                && ls::domain::roleOfHouse(
                       homeFunctionLocked(g_state.residents[i]))
                   != static_cast<int>(r)) {
                g_state.residents[i].home.clear();
                leftHouse = true;
            }
            changed = true;
            ++g_revision;
        }
    }
    if (leftHouse) {
        diag::log(std::string("CASA: \"") + (nameForLog != 0 ? nameForLog : "?")
                  + "\" saiu da casa onde morava (o papel novo nao e o da "
                    "funcao dela)");
    }
    if (changed) {
        std::ostringstream s;
        s << "ESTADO: \"" << (nameForLog != 0 ? nameForLog : "?") << "\" [" << key
          << "] agora tem o papel " << roleLogName(r) << " (vale depois de salvar)";
        diag::milestone(s.str());
    }
}

int roleCount(Role r) {
    if (!g_csReady) {
        return 0;
    }
    Lock l;
    int n = 0;
    for (size_t i = 0; i < g_state.residents.size(); ++i) {
        if (g_state.residents[i].role == r) {
            ++n;
        }
    }
    return n;
}

bool mayWorkIn(Character* c, Area a) {
    if (c == 0) {
        return false;
    }
    if (!g_csReady) {
        return true;    // state module off: see isResident
    }
    const hand h = c->getHandle();
    if (!h.isValid()) {
        return false;
    }
    const std::string key = h.toString();
    Lock l;
    const int i = findResidentLocked(key);
    return i >= 0
        && roleAllowsArea(static_cast<Role>(g_state.residents[i].role), a);
}

// ---------------- hauler posts ----------------

std::vector<PostRecord> postRecords() {
    if (!g_csReady) {
        return std::vector<PostRecord>();
    }
    Lock l;
    return g_state.posts;
}

void declarePostRecord(const PostRecord& p) {
    if (!g_csReady || p.key.empty()) {
        return;
    }
    Lock l;
    for (size_t i = 0; i < g_state.posts.size(); ++i) {
        if (g_state.posts[i].key == p.key) {
            g_state.posts[i] = p;   // idempotent: refresh name and position
            ++g_revision;
            return;
        }
    }
    if (static_cast<int>(g_state.posts.size()) < MAX_POSTS) {
        g_state.posts.push_back(p);
        ++g_revision;
    }
}

void undeclarePostRecord(const std::string& key) {
    if (!g_csReady) {
        return;
    }
    Lock l;
    for (size_t i = 0; i < g_state.posts.size(); ++i) {
        if (g_state.posts[i].key == key) {
            g_state.posts.erase(g_state.posts.begin() + i);
            break;
        }
    }
    // Haulers that waited at this post go back to "no post".
    for (size_t i = 0; i < g_state.residents.size(); ++i) {
        if (g_state.residents[i].post == key) {
            g_state.residents[i].post.clear();
        }
    }
    ++g_revision;
}

std::string postOfHand(const hand& h) {
    if (!g_csReady || !h.isValid()) {
        return std::string();
    }
    const std::string key = h.toString();
    Lock l;
    const int i = findResidentLocked(key);
    return i >= 0 ? g_state.residents[i].post : std::string();
}

void setPostOfHand(const hand& h, const std::string& postKey) {
    if (!g_csReady || !h.isValid()) {
        return;
    }
    const std::string key = h.toString();
    Lock l;
    const int i = findResidentLocked(key);
    if (i >= 0 && g_state.residents[i].post != postKey) {
        g_state.residents[i].post = postKey;
        ++g_revision;
    }
}

// ---------------- houses and their functions ----------------

std::vector<HouseRecord> houseRecords() {
    if (!g_csReady) {
        return std::vector<HouseRecord>();
    }
    Lock l;
    return g_state.houses;
}

int houseFunction(const std::string& key) {
    if (!g_csReady || key.empty()) {
        return ls::domain::HOUSE_NONE;
    }
    Lock l;
    const int i = findHouseLocked(key);
    return i >= 0 ? g_state.houses[i].fn : ls::domain::HOUSE_NONE;
}

void setHouseFunction(const HouseRecord& in) {
    if (!g_csReady || in.key.empty()) {
        return;
    }
    const int fn = ls::domain::clampHouseFunction(in.fn);
    int before = ls::domain::HOUSE_NONE;
    int people = 0;
    bool full = false;
    {
        Lock l;
        int i = findHouseLocked(in.key);
        before = i >= 0 ? g_state.houses[i].fn : ls::domain::HOUSE_NONE;
        if (fn == before) {
            return;
        }
        if (fn == ls::domain::HOUSE_NONE) {
            g_state.houses.erase(g_state.houses.begin() + i);
        } else if (i >= 0) {
            g_state.houses[i] = in;
            g_state.houses[i].fn = fn;
        } else if (static_cast<int>(g_state.houses.size()) < MAX_HOUSES) {
            g_state.houses.push_back(in);
            g_state.houses.back().fn = fn;
        } else {
            full = true;
        }
        if (!full) {
            // An Armazem is the post of its carriers.
            if (before == ls::domain::HOUSE_WAREHOUSE) {
                for (size_t p = 0; p < g_state.posts.size(); ++p) {
                    if (g_state.posts[p].key == in.key) {
                        g_state.posts.erase(g_state.posts.begin() + p);
                        break;
                    }
                }
                for (size_t r = 0; r < g_state.residents.size(); ++r) {
                    if (g_state.residents[r].post == in.key) {
                        g_state.residents[r].post.clear();
                    }
                }
            }
            if (fn == ls::domain::HOUSE_WAREHOUSE) {
                bool there = false;
                for (size_t p = 0; p < g_state.posts.size() && !there; ++p) {
                    there = (g_state.posts[p].key == in.key);
                }
                if (!there
                    && static_cast<int>(g_state.posts.size()) < MAX_POSTS) {
                    PostRecord post;
                    post.key = in.key;
                    post.name = in.name;
                    post.x = in.x;
                    post.y = in.y;
                    post.z = in.z;
                    g_state.posts.push_back(post);
                }
            }
            // A house with no function is nobody's patrol any more.
            if (fn == ls::domain::HOUSE_NONE) {
                const std::string target = patrolTargetOfHouse(in.key);
                for (size_t r = 0; r < g_state.residents.size(); ++r) {
                    if (g_state.residents[r].patrol == target) {
                        g_state.residents[r].patrol.clear();
                    }
                }
            }
            // The people of the house follow the function.
            const int role = ls::domain::roleOfHouse(fn);
            for (size_t r = 0; r < g_state.residents.size(); ++r) {
                ResidentRec& rec = g_state.residents[r];
                if (rec.home != in.key) {
                    continue;
                }
                ++people;
                if (fn == ls::domain::HOUSE_NONE) {
                    rec.home.clear();       // the role stays
                    continue;
                }
                rec.role = role;
                rec.prof = 0;
                if (role != ROLE_GUARD) {
                    rec.patrol.clear();
                }
                rec.post = (fn == ls::domain::HOUSE_WAREHOUSE
                            && postExistsLocked(in.key))
                               ? in.key : std::string();
            }
            ++g_revision;
        }
    }
    std::ostringstream s;
    if (full) {
        s << "CASA: \"" << in.name << "\" [" << in.key << "] NAO recebeu a "
          << "funcao -- o limite de " << MAX_HOUSES << " casas com funcao foi "
          << "atingido";
        diag::milestone(s.str());
        return;
    }
    s << "CASA: \"" << in.name << "\" [" << in.key << "] passou de '"
      << ls::domain::houseFunctionLogName(before) << "' para '"
      << ls::domain::houseFunctionLogName(fn) << "'";
    if (people > 0) {
        s << " -- " << people << " morador(es) da casa "
          << (fn == ls::domain::HOUSE_NONE
                  ? "ficaram sem casa (o papel continua)"
                  : "seguem a funcao nova");
    }
    if (fn == ls::domain::HOUSE_WAREHOUSE) {
        s << " -- e posto de carregadores";
    } else if (before == ls::domain::HOUSE_WAREHOUSE) {
        s << " -- deixou de ser posto de carregadores";
    }
    s << " (vale depois de salvar)";
    diag::milestone(s.str());
}

std::string homeOfHand(const hand& h) {
    if (!g_csReady || !h.isValid()) {
        return std::string();
    }
    const std::string key = h.toString();
    Lock l;
    const int i = findResidentLocked(key);
    return i >= 0 ? g_state.residents[i].home : std::string();
}

bool moveToHouse(const hand& h, const std::string& houseKey,
                 const char* nameForLog) {
    if (!g_csReady || !h.isValid() || houseKey.empty()) {
        return false;
    }
    const std::string key = h.toString();
    std::string houseName;
    int fn = ls::domain::HOUSE_NONE;
    bool changed = false;
    {
        Lock l;
        const int hi = findHouseLocked(houseKey);
        if (hi < 0) {
            return false;
        }
        fn = g_state.houses[hi].fn;
        houseName = g_state.houses[hi].name;
        const int role = ls::domain::roleOfHouse(fn);
        if (role < 0 || role >= ROLE_COUNT) {
            return false;
        }
        int i = findResidentLocked(key);
        if (i < 0) {
            if (static_cast<int>(g_state.residents.size()) >= MAX_RESIDENTS) {
                return false;
            }
            ResidentRec rec;
            rec.hand = key;
            g_state.residents.push_back(rec);
            i = static_cast<int>(g_state.residents.size()) - 1;
            changed = true;
        }
        ResidentRec& rec = g_state.residents[i];
        const std::string post =
            (fn == ls::domain::HOUSE_WAREHOUSE && postExistsLocked(houseKey))
                ? houseKey : std::string();
        if (rec.home != houseKey || rec.role != role || rec.post != post
            || rec.prof != 0) {
            rec.home = houseKey;
            rec.role = role;
            rec.post = post;
            rec.prof = 0;       // the house says what the person does
            if (role != ROLE_GUARD) {
                rec.patrol.clear();
            }
            changed = true;
        }
        if (changed) {
            ++g_revision;
        }
    }
    if (changed) {
        std::ostringstream s;
        s << "CASA: \"" << (nameForLog != 0 ? nameForLog : "?") << "\" [" << key
          << "] agora mora em \"" << houseName << "\" ("
          << ls::domain::houseFunctionLogName(fn) << ") e tem o papel "
          << roleLogName(static_cast<Role>(ls::domain::roleOfHouse(fn)))
          << " (vale depois de salvar)";
        diag::milestone(s.str());
    }
    return true;
}

void leaveHouseHand(const hand& h, const char* nameForLog) {
    if (!g_csReady || !h.isValid()) {
        return;
    }
    const std::string key = h.toString();
    bool left = false;
    {
        Lock l;
        const int i = findResidentLocked(key);
        if (i >= 0 && !g_state.residents[i].home.empty()) {
            g_state.residents[i].home.clear();
            left = true;
            ++g_revision;
        }
    }
    if (left) {
        diag::milestone(std::string("CASA: \"")
                        + (nameForLog != 0 ? nameForLog : "?") + "\" [" + key
                        + "] saiu da casa onde morava (vale depois de salvar)");
    }
}

int professionOfHand(const hand& h) {
    if (!g_csReady || !h.isValid()) {
        return ls::domain::PROF_NONE;
    }
    const std::string key = h.toString();
    Lock l;
    const int i = findResidentLocked(key);
    return i >= 0 ? g_state.residents[i].prof
                  : static_cast<int>(ls::domain::PROF_NONE);
}

void setProfessionHand(const hand& h, int profession, const char* nameForLog) {
    if (!g_csReady || !h.isValid()) {
        return;
    }
    const int prof = ls::domain::clampProfession(profession);
    const std::string key = h.toString();
    bool changed = false;
    {
        Lock l;
        int i = findResidentLocked(key);
        if (i < 0) {
            if (prof == ls::domain::PROF_NONE
                || static_cast<int>(g_state.residents.size()) >= MAX_RESIDENTS) {
                return;
            }
            ResidentRec rec;
            rec.hand = key;
            g_state.residents.push_back(rec);
            i = static_cast<int>(g_state.residents.size()) - 1;
            changed = true;
        }
        ResidentRec& rec = g_state.residents[i];
        if (prof == ls::domain::PROF_NONE) {
            if (rec.prof != 0) {
                rec.prof = 0;
                changed = true;
            }
        } else if (rec.prof != prof || rec.role != ROLE_WORKER
                   || !rec.home.empty()) {
            rec.prof = prof;
            rec.role = ROLE_WORKER;
            rec.home.clear();       // a profession needs no house
            rec.post.clear();
            rec.patrol.clear();
            changed = true;
        }
        if (changed) {
            ++g_revision;
        }
    }
    if (changed) {
        std::ostringstream s;
        s << "PROFISSAO: " << "\"" << (nameForLog != 0 ? nameForLog : "?") << "\""
          << " [" << key << "] ";
        if (prof == ls::domain::PROF_NONE) {
            s << "ficou sem profissao";
        } else {
            s << "agora e " << ls::domain::professionLogName(prof)
              << " (papel Trabalhador, sem casa)";
        }
        s << " (vale depois de salvar)";
        diag::milestone(s.str());
    }
}

std::string patrolTargetOfProfession(int profession) {
    const int prof = ls::domain::clampProfession(profession);
    if (prof == ls::domain::PROF_NONE) {
        return std::string();
    }
    std::ostringstream s;
    s << "prof:" << prof;
    return s.str();
}

std::string patrolTargetOfHouse(const std::string& houseKey) {
    return houseKey.empty() ? std::string() : "house:" + houseKey;
}

bool patrolTargetIsProfession(const std::string& target, int& profession) {
    if (target.compare(0, 5, "prof:") != 0 || target.size() != 6) {
        return false;
    }
    const int prof = ls::domain::clampProfession(target[5] - '0');
    if (prof == ls::domain::PROF_NONE) {
        return false;
    }
    profession = prof;
    return true;
}

bool patrolTargetIsHouse(const std::string& target, std::string& houseKey) {
    if (target.compare(0, 6, "house:") != 0 || target.size() <= 6) {
        return false;
    }
    houseKey = target.substr(6);
    return true;
}

std::string patrolTargetOfGroup(int number) {
    if (number < 1 || number > PATROL_GROUPS) {
        return std::string();
    }
    std::ostringstream s;
    s << "group:" << number;
    return s.str();
}

bool patrolTargetIsGroup(const std::string& target, int& number) {
    if (target.compare(0, 6, "group:") != 0 || target.size() != 7) {
        return false;
    }
    const int n = target[6] - '0';
    if (n < 1 || n > PATROL_GROUPS) {
        return false;
    }
    number = n;
    return true;
}

std::string patrolOfHand(const hand& h) {
    if (!g_csReady || !h.isValid()) {
        return std::string();
    }
    const std::string key = h.toString();
    Lock l;
    const int i = findResidentLocked(key);
    return i >= 0 ? g_state.residents[i].patrol : std::string();
}

bool setPatrolHand(const hand& h, const std::string& target,
                   const char* nameForLog) {
    if (!g_csReady || !h.isValid()) {
        return false;
    }
    const std::string key = h.toString();
    bool changed = false;
    {
        Lock l;
        const int i = findResidentLocked(key);
        if (i < 0 || g_state.residents[i].role != ROLE_GUARD) {
            return false;
        }
        if (g_state.residents[i].patrol != target) {
            g_state.residents[i].patrol = target;
            changed = true;
            ++g_revision;
        }
    }
    if (changed) {
        std::ostringstream s;
        s << "PATRULHA: " << "\"" << (nameForLog != 0 ? nameForLog : "?") << "\""
          << " [" << key << "] ";
        if (target.empty()) {
            s << "voltou para a guarnicao da base";
        } else {
            s << "agora faz a ronda de '" << target << "'";
        }
        s << " (vale depois de salvar)";
        diag::milestone(s.str());
    }
    return true;
}

int houseResidentCount(const std::string& houseKey) {
    if (!g_csReady || houseKey.empty()) {
        return 0;
    }
    Lock l;
    int n = 0;
    for (size_t i = 0; i < g_state.residents.size(); ++i) {
        if (g_state.residents[i].home == houseKey) {
            ++n;
        }
    }
    return n;
}

// ---------------- areas ----------------

AreaState areaState(Area a) {
    if (a < 0 || a >= AREA_COUNT) {
        return AREA_OFF;
    }
    if (!g_csReady) {
        return AREA_OBSERVING;
    }
    Lock l;
    return static_cast<AreaState>(g_state.area[a]);
}

void setAreaState(Area a, AreaState s) {
    if (!g_csReady || a < 0 || a >= AREA_COUNT) {
        return;
    }
    if (s != AREA_OFF && s != AREA_OBSERVING && s != AREA_ACTING) {
        return;
    }
    int before = 0;
    {
        Lock l;
        before = g_state.area[a];
        g_state.area[a] = s;
        if (before != s) {
            ++g_revision;
        }
    }
    if (before != s) {
        std::ostringstream m;
        m << "AREA: " << areaLogName(a) << " -> " << areaStateLogName(s)
          << " (era " << areaStateLogName(static_cast<AreaState>(before))
          << "; vale depois de salvar)";
        diag::milestone(m.str());
    }
}

// ---------------- base ----------------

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

// ---------------- guard classes and standard equipment ----------------
int guardClassOfHand(const hand& h) {
    if (!g_csReady || !h.isValid()) {
        return ls::domain::CLASS_RECRUIT;
    }
    const std::string key = h.toString();
    Lock l;
    const int i = findResidentLocked(key);
    if (i < 0 || g_state.residents[i].role != ROLE_GUARD) {
        return ls::domain::CLASS_RECRUIT;
    }
    return g_state.residents[i].guardClass;
}

bool setGuardClassHand(const hand& h, int guardClass, const char* nameForLog) {
    if (!g_csReady || !h.isValid()) {
        return false;
    }
    guardClass = ls::domain::clampGuardClass(guardClass);
    const std::string key = h.toString();
    bool changed = false;
    {
        Lock l;
        const int i = findResidentLocked(key);
        if (i < 0 || g_state.residents[i].role != ROLE_GUARD) {
            return false;
        }
        if (g_state.residents[i].guardClass != guardClass) {
            g_state.residents[i].guardClass = guardClass;
            changed = true;
            ++g_revision;
        }
    }
    if (changed) {
        std::ostringstream s;
        s << "CLASSE: \"" << (nameForLog != 0 ? nameForLog : "?") << "\" ["
          << key << "] agora e " << ls::domain::guardClassLogName(guardClass);
        diag::milestone(s.str());
    }
    return true;
}

bool equipLockedHand(const hand& h) {
    if (!g_csReady || !h.isValid()) {
        return false;
    }
    const std::string key = h.toString();
    Lock l;
    const int i = findResidentLocked(key);
    return i >= 0 && g_state.residents[i].noEquip;
}

bool setEquipLockedHand(const hand& h, bool locked, const char* nameForLog) {
    if (!g_csReady || !h.isValid()) {
        return false;
    }
    const std::string key = h.toString();
    bool changed = false;
    {
        Lock l;
        const int i = findResidentLocked(key);
        if (i < 0) {
            return false;
        }
        if (g_state.residents[i].noEquip != locked) {
            g_state.residents[i].noEquip = locked;
            changed = true;
            ++g_revision;
        }
    }
    if (changed) {
        std::ostringstream s;
        s << "ARSENAL: \"" << (nameForLog != 0 ? nameForLog : "?") << "\" ["
          << key << "] -- "
          << (locked ? "o mod NAO veste mais este guarda (trava do dono)"
                     : "o mod volta a vestir este guarda");
        diag::milestone(s.str());
    }
    return true;
}

std::string loadoutSid(int guardClass, int slot) {
    if (!g_csReady || guardClass < 0 || guardClass >= GUARD_CLASSES
        || slot < 0 || slot >= LOADOUT_SLOTS) {
        return std::string();
    }
    Lock l;
    return g_state.loadSid[guardClass][slot];
}

std::string loadoutName(int guardClass, int slot) {
    if (!g_csReady || guardClass < 0 || guardClass >= GUARD_CLASSES
        || slot < 0 || slot >= LOADOUT_SLOTS) {
        return std::string();
    }
    Lock l;
    return g_state.loadName[guardClass][slot];
}

void setLoadout(int guardClass, int slot, const std::string& sid,
                const std::string& name) {
    if (!g_csReady || guardClass < 0 || guardClass >= GUARD_CLASSES
        || slot < 0 || slot >= LOADOUT_SLOTS) {
        return;
    }
    bool changed = false;
    {
        Lock l;
        if (g_state.loadSid[guardClass][slot] != sid) {
            g_state.loadSid[guardClass][slot] = sid;
            g_state.loadName[guardClass][slot] =
                sid.empty() ? std::string() : name;
            changed = true;
            ++g_revision;
        }
    }
    if (changed) {
        std::ostringstream s;
        s << "EQUIPAMENTO PADRAO: " << ls::domain::guardClassLogName(guardClass)
          << ", " << ls::domain::loadSlotLogName(slot) << " = ";
        if (sid.empty()) {
            s << "(nada: o mod nao mexe nesse lugar)";
        } else {
            s << "\"" << name << "\" [" << sid << "]";
        }
        diag::milestone(s.str());
    }
}

bool craftDemandOn() {
    if (!g_csReady) {
        return false;
    }
    Lock l;
    return g_state.craftDemand;
}

void setCraftDemand(bool on) {
    if (!g_csReady) {
        return;
    }
    bool changed = false;
    {
        Lock l;
        changed = (g_state.craftDemand != on);
        g_state.craftDemand = on;
        if (changed) {
            ++g_revision;
        }
    }
    if (changed) {
        diag::milestone(on
            ? "ARSENAL: pedir as oficinas o que falta -- LIGADO"
            : "ARSENAL: pedir as oficinas o que falta -- DESLIGADO");
    }
}

bool buildingPanelOnClick() {
    if (!g_csReady) {
        return false;
    }
    Lock l;
    return g_state.buildingPanel;
}

void setBuildingPanelOnClick(bool on) {
    if (!g_csReady) {
        return;
    }
    bool changed = false;
    {
        Lock l;
        changed = (g_state.buildingPanel != on);
        g_state.buildingPanel = on;
        if (changed) {
            ++g_revision;
        }
    }
    if (changed) {
        diag::milestone(on
            ? "ESTADO: janela do predio ao clicar LIGADA (vale depois de salvar)"
            : "ESTADO: janela do predio ao clicar DESLIGADA (vale depois de "
              "salvar)");
    }
}

// ---------------- the list of veins ----------------

std::vector<VeinRecord> veinRecords() {
    if (!g_csReady) {
        return std::vector<VeinRecord>();
    }
    Lock l;
    return g_state.veins;
}

void replaceVeinRecords(const std::vector<VeinRecord>& veins) {
    if (!g_csReady) {
        return;
    }
    Lock l;
    g_state.veins = veins;
    if (static_cast<int>(g_state.veins.size()) > MAX_VEINS) {
        g_state.veins.resize(MAX_VEINS);
    }
    ++g_revision;
}

// ---------------- jobs the mod gave, vetoes ----------------

std::vector<JobRecord> jobRecords() {
    if (!g_csReady) {
        return std::vector<JobRecord>();
    }
    Lock l;
    return g_state.jobs;
}

void replaceJobRecords(const std::vector<JobRecord>& jobs) {
    if (!g_csReady) {
        return;
    }
    Lock l;
    g_state.jobs = jobs;
    if (static_cast<int>(g_state.jobs.size()) > MAX_JOBS) {
        g_state.jobs.resize(MAX_JOBS);
    }
    ++g_revision;
}

void addJobRecord(const JobRecord& j) {
    if (!g_csReady || j.worker.empty()) {
        return;
    }
    Lock l;
    if (static_cast<int>(g_state.jobs.size()) >= MAX_JOBS) {
        // Full: forget the oldest. It stays a job in the game; the mod just
        // no longer remembers having given it.
        g_state.jobs.erase(g_state.jobs.begin());
    }
    g_state.jobs.push_back(j);
    ++g_revision;
}

std::vector<VetoRecord> vetoRecords() {
    if (!g_csReady) {
        return std::vector<VetoRecord>();
    }
    Lock l;
    return g_state.vetoes;
}

int vetoCount() {
    if (!g_csReady) {
        return 0;
    }
    Lock l;
    return static_cast<int>(g_state.vetoes.size());
}

bool hasVetoRecord(const std::string& worker, const std::string& subject,
                   int task) {
    if (!g_csReady) {
        return false;
    }
    Lock l;
    for (size_t i = 0; i < g_state.vetoes.size(); ++i) {
        const VetoRecord& v = g_state.vetoes[i];
        if (v.task == task && v.worker == worker && v.subject == subject) {
            return true;
        }
    }
    return false;
}

bool addVetoRecord(const VetoRecord& nv) {
    if (!g_csReady || nv.worker.empty()) {
        return false;
    }
    Lock l;
    for (size_t i = 0; i < g_state.vetoes.size(); ++i) {
        const VetoRecord& v = g_state.vetoes[i];
        if (v.task == nv.task && v.worker == nv.worker
            && v.subject == nv.subject) {
            return false;
        }
    }
    if (static_cast<int>(g_state.vetoes.size()) >= MAX_VETOES) {
        return false;
    }
    g_state.vetoes.push_back(nv);
    ++g_revision;
    return true;
}

void removeVetoRecord(const std::string& worker, const std::string& subject,
                      int task) {
    if (!g_csReady) {
        return;
    }
    Lock l;
    for (size_t i = 0; i < g_state.vetoes.size(); ++i) {
        const VetoRecord& v = g_state.vetoes[i];
        if (v.task == task && v.worker == worker && v.subject == subject) {
            g_state.vetoes.erase(g_state.vetoes.begin() + i);
            ++g_revision;
            return;
        }
    }
}

// ---------------- counters ----------------

int counter(Counter c) {
    if (!g_csReady || c < 0 || c >= COUNTER_COUNT) {
        return 0;
    }
    Lock l;
    return g_state.counters[c];
}

void addCounter(Counter c, int n) {
    if (!g_csReady || c < 0 || c >= COUNTER_COUNT || n == 0) {
        return;
    }
    Lock l;
    g_state.counters[c] += n;
    ++g_revision;
}

// ---------------- language ----------------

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
