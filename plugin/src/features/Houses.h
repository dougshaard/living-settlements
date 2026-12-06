// Living Settlements -- features/Houses.h
// Reads the houses of the base and what is inside each one (glossary,
// section 24 of the vision document: Casa, Funcao do predio, Estacao da
// casa). Read only: this module never writes to the game.
//
// What the other parts use:
//   - the menu shows the houses and lets the player give each one a function
//     (the function itself is kept in the save: core/SaveState);
//   - Work asks "which house does this station belong to";
//   - Logistics asks "which house is this storage in".
#ifndef LS_FEATURES_HOUSES_H
#define LS_FEATURES_HOUSES_H

#include <string>
#include <vector>

class GameWorld;

namespace ls {
namespace features {

// One house of the base, as read in the last round.
struct HouseLine {
    std::string key;            // adapters::buildingKey of the house
    std::string name;           // the game's name of the building
    int         fn;             // domain::HouseFunction when it was read
    float       x, y, z;
    int         stationsInside;   // work stations inside the house
    int         stationsOutside;  // outdoor stations that belong to it
    int         storages;         // storage containers inside
    int         beds;             // beds inside
    std::string stationNames;     // "Forja, Bancada" (the first ones)
    bool        found;            // false: only in the save, not seen now
    HouseLine() : fn(0), x(0), y(0), z(0), stationsInside(0),
                  stationsOutside(0), storages(0), beds(0), found(false) {}
};

struct HousesView {
    bool known;                 // false = the base was not read yet
    std::vector<HouseLine> houses;  // with a function first (the order the
                                    // player gave them), then by name
    int  stations;              // work stations of the base
    int  stationsWithHouse;     // of those, the ones that belong to a house
    unsigned int revision;
    HousesView() : known(false), stations(0), stationsWithHouse(0),
                   revision(0) {}
};

// Once per round, before the areas run.
void housesTick(GameWorld* world);
// Every frame (cheap): notices the house the player clicked in the world.
void housesFrame(GameWorld* world);
// Title screen or another world.
void housesForgetWorld();

const HousesView& housesView();
// House a station or a storage belongs to, by adapters::buildingKey.
// "" = none. Valid for the last reading.
std::string houseOfBuilding(const std::string& buildingKey);
// The house of the base the player clicked last ("" = none yet), and a
// number that changes at every new click.
const std::string& clickedHouseKey();
unsigned int clickedHouseSerial();

} // namespace features
} // namespace ls

#endif // LS_FEATURES_HOUSES_H
