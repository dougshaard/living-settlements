// Living Settlements -- core/SaveState.h
// The state of the mod, kept INSIDE the save (ADR-032). Since ADR-029 this is
// the only place where the configuration of a colony lives: nothing is read
// from poc.txt or declaracoes.txt any more.
//
// What one world remembers (schema 3):
//   - residents: who the player marked (ADR-034), the role of each one,
//     the hauler post of each one and the house each one lives in;
//   - the hauler posts (buildings the player declared);
//   - the houses the player gave a function to (glossary: Funcao do predio);
//   - the state of each area: Desligado / Observando / Agindo (ADR-035);
//   - whether the player confirmed the base;
//   - the jobs the mod gave (so they can be given back, and so a job removed
//     by hand is noticed: ADR-036);
//   - the vetoes (ADR-036) and the refused proposals;
//   - counters shown in the menu (deliveries, jobs given).
// The menu language is kept too, but it is not per world: the last one set
// or loaded stays for the session.
//
// How it is stored, following the official example
// KenshiLib_Examples/WorldStates/WorldStates.cpp:214-251:
//   save : hook on FactionManager::saveGameState (kenshi/Faction.h:176) adds
//          one GameData record of our own type to the save container;
//   load : hook on GameWorld::loadAllPlatoons (kenshi/GameWorld.h:231) reads
//          the record back from GameWorld::savedata (kenshi/GameWorld.h:99).
// Characters and buildings are identified by hand::toString() (ADR-024).
//
// Threading: the two hooks may run outside the main thread. They touch only
// the state below, under a lock, and never write to the log. They leave a
// report for the main thread, which logs it in saveStateFrame(). Every other
// function here is main thread only.
#ifndef LS_CORE_SAVESTATE_H
#define LS_CORE_SAVESTATE_H

#include <string>
#include <vector>

class GameWorld;
class Character;
class hand;

namespace ls {
namespace core {

// The areas of the mod (glossary, section 24 of the vision document: Area).
enum Area {
    AREA_WORK = 0,
    AREA_LOGISTICS = 1,
    AREA_DEFENSE = 2,
    AREA_HEALTH = 3,
    AREA_COUNT = 4
};

// ADR-035. Values are stored in the save: do not renumber.
enum AreaState {
    AREA_OFF = 0,        // Desligado: the area does nothing
    AREA_OBSERVING = 1,  // Observando: proposes and waits for the player
    AREA_ACTING = 2      // Agindo: acts by itself
};

// Role of a resident (glossary: Papel). Stored in the save: do not renumber.
enum Role {
    ROLE_FREE = 0,       // Livre: Work, Defense and Health may use the person
    ROLE_WORKER = 1,     // Trabalhador: only Work
    ROLE_CARRIER = 2,    // Carregador: only Logistics (dedicated hauler)
    ROLE_GUARD = 3,      // Guarda: only Defense
    ROLE_MEDIC = 4,      // Medico: only Health
    ROLE_OUTSIDE = 5,    // Fora do mod: lives here, the mod never touches
    ROLE_COUNT = 6
};

// ADR-037. Stored in the save: do not renumber.
enum LanguageSetting {
    LANG_FOLLOW_GAME = 0,
    LANG_PT_BR = 1,
    LANG_EN = 2
};

// A building the player declared as a hauler post. key = uid of the building,
// or "pos:x,y,z" when the building has no uid.
struct PostRecord {
    std::string key;
    std::string name;
    float       x, y, z;
    PostRecord() : x(0), y(0), z(0) {}
};

// One natural vein of the list the mod keeps (glossary: Lista de veios).
// key = hand::toString() of the vein.
struct VeinRecord {
    std::string key;
    std::string name;
    float       x, y, z;
    VeinRecord() : x(0), y(0), z(0) {}
};

// One permanent job the mod gave (glossary: Cargo do mod).
struct JobRecord {
    std::string worker;      // hand::toString() of the person
    std::string subject;     // hand::toString() of the place; "" = none
    int         emitTask;    // TaskType the feature asked for
    int         storedTask;  // TaskType the game keeps in the permajob list
    int         area;        // Area that gave it
    std::string workerName;
    std::string subjectName;
    JobRecord() : emitTask(0), storedTask(0), area(0) {}
};

// Why a veto exists. Stored in the save: do not renumber.
enum VetoKind {
    VETO_REMOVED_BY_HAND = 0,  // the player removed a job the mod gave (ADR-036)
    VETO_REFUSED = 1           // the player refused the proposal in the menu
};

// "Never put this person on this job at this place" (glossary: Veto).
struct VetoRecord {
    std::string worker;
    std::string subject;     // "" = none
    int         task;        // TaskType the feature asks for
    int         kind;        // VetoKind
    std::string workerName;
    std::string subjectName;
    VetoRecord() : task(0), kind(0) {}
};

// Counters shown in the menu. Stored in the save: do not renumber.
enum Counter {
    COUNTER_DELIVERIES = 0,       // hauls that ended with the items delivered
    COUNTER_ITEMS_DELIVERED = 1,  // units delivered by those hauls
    COUNTER_JOBS_GIVEN = 2,       // permanent jobs the mod gave
    COUNTER_COUNT = 3
};

// ---------------- lifecycle ----------------
bool installSaveStateHooks();

// Every frame (cheap): logs what the hooks did since the last frame.
// Returns true when another world just became the current one (a save was
// loaded, or a loading ended without a save: new game), so the caller can
// drop what it remembers of the previous world.
bool saveStateFrame(GameWorld* world);

// Every round: after a load, resolves each saved hand back to a character
// and logs the result (the ADR-024 evidence).
void saveStateRound(GameWorld* world);

// Every round, before the ledger of jobs: a resident who died leaves
// the list (line MORTE), and a resident whose hand text changed because
// the game moved the person to another platoon keeps the record, the
// role and the jobs of the mod (Character::isDead Character.h:614;
// hand::index / serial util/hand.h:36-37).
void residentsRound(GameWorld* world);

// Title screen: no world is loaded, so the state of the previous world is
// dropped (each save carries its own). The language setting is kept.
void resetStateForTitle();

// ---------------- residents and roles (ADR-034) ----------------
// Flips "resident" for a character. Returns the new value. A new resident
// starts with the role Livre.
bool toggleResident(Character* c);
bool toggleResidentHand(const hand& h, const char* nameForLog);
bool isResident(Character* c);
bool isResidentHand(const hand& h);
int  residentCount();

Role roleOfHand(const hand& h);          // ROLE_OUTSIDE when not a resident
// A role given by hand takes the person out of a house whose function asks
// for another role.
void setRoleHand(const hand& h, Role r, const char* nameForLog);
int  roleCount(Role r);
// True when the area may give work to this character: a resident whose role
// allows it. This is the one filter every feature applies.
bool mayWorkIn(Character* c, Area a);
bool roleAllowsArea(Role r, Area a);
const char* roleLogName(Role r);

// ---------------- hauler posts ----------------
std::vector<PostRecord> postRecords();
void declarePostRecord(const PostRecord& p);    // idempotent by key
void undeclarePostRecord(const std::string& key);
// The post of a hauler ("" = none).
std::string postOfHand(const hand& h);
void setPostOfHand(const hand& h, const std::string& postKey);

// ---------------- houses and their functions ----------------
// Glossary, section 24 of the vision document: Casa, Funcao do predio,
// Morador da casa. The rules are in domain/HousePolicy; this is the storage.
// A house the player gave a function to. key = uid of the building, or
// "pos:x,y,z" when it has none (adapters/BuildingKey.h).
struct HouseRecord {
    std::string key;
    std::string name;
    int         fn;         // domain::HouseFunction
    float       x, y, z;
    HouseRecord() : fn(0), x(0), y(0), z(0) {}
};
// In the order the player gave the functions: "Fazenda 1" is the first one.
std::vector<HouseRecord> houseRecords();
// domain::HOUSE_NONE when the house has no function.
int  houseFunction(const std::string& key);
// Gives a function to a house; HOUSE_NONE takes it away. The people of the
// house follow: their role becomes the one of the new function, and they
// lose the house when the function is taken away. An Armazem is a hauler
// post too, declared and removed here.
void setHouseFunction(const HouseRecord& h);
// The house a resident lives in ("" = none).
std::string homeOfHand(const hand& h);
// Puts a person in a house that has a function: the person becomes a
// resident with the role of that function. False when the house has none.
bool moveToHouse(const hand& h, const std::string& houseKey,
                 const char* nameForLog);
// Takes a person out of the house the person lives in; the role stays.
void leaveHouseHand(const hand& h, const char* nameForLog);
int  houseResidentCount(const std::string& houseKey);

// ---------------- professions and patrols (glossary: Profissao, Patrulha) --
// domain::Profession of a resident (PROF_NONE when none, or not a resident).
int  professionOfHand(const hand& h);
// Gives a profession: the person becomes a resident with the role
// Trabalhador and no house (a profession needs none). PROF_NONE only takes
// the profession away. Any other role, or moving into a house, clears it.
void setProfessionHand(const hand& h, int profession, const char* nameForLog);
// The group a Guarda patrols: "" = none (garrison of the base),
// patrolTargetOfProfession(p) or patrolTargetOfHouse(key).
std::string patrolTargetOfProfession(int profession);
std::string patrolTargetOfHouse(const std::string& houseKey);
// Reads a target back: true and the profession, or true and the house key;
// false for "" or anything else.
bool patrolTargetIsProfession(const std::string& target, int& profession);
bool patrolTargetIsHouse(const std::string& target, std::string& houseKey);
// A patrol group the player makes (glossary: Patrulha): "group:1" to
// "group:<PATROL_GROUPS>". It walks the whole base.
static const int PATROL_GROUPS = 3;
std::string patrolTargetOfGroup(int number);
bool patrolTargetIsGroup(const std::string& target, int& number);
std::string patrolOfHand(const hand& h);
// Only a resident with the role Guarda has a patrol; false otherwise.
bool setPatrolHand(const hand& h, const std::string& target,
                   const char* nameForLog);

// ---------------- guard classes and standard equipment ----------------
// Glossary: Classe de guarda, Equipamento padrao. The rules and the numbers
// are in domain/EquipPolicy (GuardClass, LoadSlot); this is the storage.
static const int GUARD_CLASSES = 5;     // domain::CLASS_COUNT
static const int LOADOUT_SLOTS = 8;     // domain::LOAD_SLOT_COUNT
// The class the owner gave a Guarda. domain::CLASS_RECRUIT for a guard with
// none and for whoever is not a Guarda (the class is kept and comes back
// with the role).
int  guardClassOfHand(const hand& h);
// Only a resident with the role Guarda has a class; false otherwise.
bool setGuardClassHand(const hand& h, int guardClass, const char* nameForLog);
// "The mod does not dress this guard": the owner dresses him by hand.
bool equipLockedHand(const hand& h);
bool setEquipLockedHand(const hand& h, bool locked, const char* nameForLog);
// The piece listed for a place of the standard equipment of a class: the
// stringID of the game's record ("" = nothing listed: the mod leaves that
// place alone) and its name, for the menu and the log.
std::string loadoutSid(int guardClass, int slot);
std::string loadoutName(int guardClass, int slot);
void setLoadout(int guardClass, int slot, const std::string& sid,
                const std::string& name);
// A listed piece nobody has is asked of the workshops (owner, 2026-12-07).
// On in a new world.
bool craftDemandOn();
void setCraftDemand(bool on);

// ---------------- areas (ADR-035) ----------------
AreaState   areaState(Area a);
void        setAreaState(Area a, AreaState s);
const char* areaLogName(Area a);
const char* areaStateLogName(AreaState s);

// ---------------- base ----------------
bool baseConfirmed();
void setBaseConfirmed(bool confirmed);

// The window of the old building panel opens when a building is clicked?
// Off unless the player turns it on in Ajustes (owner, 2026-12-06: a window
// at every click gets in the way). Kept in the save.
bool buildingPanelOnClick();
void setBuildingPanelOnClick(bool on);

// ---------------- the list of veins ----------------
// Plain storage; the rules live in domain/VeinList.
std::vector<VeinRecord> veinRecords();
void replaceVeinRecords(const std::vector<VeinRecord>& veins);

// ---------------- jobs the mod gave, vetoes ----------------
// Plain storage; the rules live in core/JobLedger.
std::vector<JobRecord> jobRecords();
void replaceJobRecords(const std::vector<JobRecord>& jobs);
void addJobRecord(const JobRecord& j);
std::vector<VetoRecord> vetoRecords();
int  vetoCount();
bool addVetoRecord(const VetoRecord& v);        // false when already there or full
void removeVetoRecord(const std::string& worker, const std::string& subject,
                      int task);
bool hasVetoRecord(const std::string& worker, const std::string& subject,
                   int task);

// ---------------- counters ----------------
int  counter(Counter c);
void addCounter(Counter c, int n);

// ---------------- language (ADR-037) ----------------
LanguageSetting languageSetting();
void            setLanguageSetting(LanguageSetting l);

// Changes every time something above changes (the menu repaints on it).
unsigned int stateRevision();

} // namespace core
} // namespace ls

#endif // LS_CORE_SAVESTATE_H
