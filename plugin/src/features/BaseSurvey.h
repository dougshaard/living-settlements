// Living Settlements -- features/BaseSurvey.h
// What the base has, read once per round and published for the menu pages
// Territorio, Trabalho, Defesa and Saude. Read only: it gives no order and
// changes nothing. The GUI never reads the world; it reads this view.
#ifndef LS_FEATURES_BASESURVEY_H
#define LS_FEATURES_BASESURVEY_H

#include <string>
#include <vector>

class GameWorld;

namespace ls {
namespace features {

enum SurveyType {
    ST_PRODUCTION = 0,   // mine, refinery, crafting, furnace, research
    ST_STORAGE,
    ST_POWER,            // generator, battery
    ST_TURRET,
    ST_BED,
    ST_TRAINING,
    ST_HOUSE,            // shell with interior
    ST_WALL,             // wall, gate, door
    ST_OTHER,
    ST_COUNT
};

enum StationState {
    STATION_UNKNOWN = 0,
    STATION_NORMAL,
    STATION_STARVED,     // stopped: an input is missing
    STATION_FULL,        // stopped: the output is full
    STATION_IMPOSSIBLE
};

struct StationLine {
    std::string name;
    std::string produces;       // "" = not known
    int         operators, operatorsMax;
    std::string operatorNames;  // "A, B"
    int         state;          // StationState
    bool        broken;
    StationLine() : operators(0), operatorsMax(0), state(STATION_UNKNOWN),
                    broken(false) {}
};

// A construction site: a building the player placed that is not ready.
struct SiteLine {
    std::string name;
    std::string missing;    // "3x Material, 1x Placa" ("" = nothing missing)
    int         missingUnits;
    float       progress;   // as the game keeps it (scale not verified)
    int         builders;   // the game's own count for the last frame
    SiteLine() : missingUnits(0), progress(0.0f), builders(0) {}
};

struct TurretLine {
    std::string name;
    std::string gunner;         // "" = nobody on it now
    bool        broken;
    TurretLine() : broken(false) {}
};

struct GuardLine {
    std::string name;
    int         turretJobs;     // turret jobs in the job list
    bool        byRole;         // has the role Guarda
    int         guardClass;     // domain::GuardClass (a guard by role)
    GuardLine() : turretJobs(0), byRole(false), guardClass(0) {}
};

struct MedicLine {
    std::string name;
    bool        hasJob;         // has the medic job now
    bool        byRole;         // has the role Medico
    bool        kit;            // carries a first aid kit
    int         skill;          // -1 = not known
    MedicLine() : hasJob(false), byRole(false), kit(false), skill(-1) {}
};

struct BaseSurveyView {
    bool known;                 // false = the base was not read yet
    int  buildings;
    int  unfinished;            // of those, still construction sites
    std::vector<SiteLine> sites;    // the first ones, with what is missing
    int  typeCount[ST_COUNT];
    std::vector<StationLine> stations;
    int  stationSlots, stationSlotsFilled;
    std::vector<TurretLine>  turrets;
    int  turretsManned;
    std::vector<GuardLine>   guards;
    std::vector<MedicLine>   medics;
    int  medicsOnDuty, medicsWithKit;
    int  wounded;
    int  people;                // player characters in the squad list
    unsigned int revision;
    BaseSurveyView();
};

void baseSurveyTick(GameWorld* world);
void baseSurveyForgetWorld();
const BaseSurveyView& baseSurvey();

} // namespace features
} // namespace ls

#endif // LS_FEATURES_BASESURVEY_H
