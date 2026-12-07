// Living Settlements -- features/Construction.h
// Builders for the construction sites of the base (glossary, section 24 of
// the vision document: Obra, Construtor). Part of the area Trabalho.
//
// Owner, 2026-12-06: "tem coisa pra construir? Pega as pessoas com maior
// nivel de construcao pra fazer."
//
//   - the people of a house with the function Obras keep the builder job;
//   - while there is a site, the base wants a few builders more: the idle
//     person with the best construction skill, the nearest first; with
//     nobody idle and no builder at all, the best one at a station gets
//     the builder job and, once the game kept it, leaves the station;
//   - with no site left, the builder job the mod gave to people who do not
//     live in a house of Obras goes away, and they are free again.
// The mod does not carry materials to a site: the game's builder job fetches
// them from the storages by itself (not verified by the mod).
#ifndef LS_FEATURES_CONSTRUCTION_H
#define LS_FEATURES_CONSTRUCTION_H

#include <string>

class GameWorld;
class Character;

namespace ls {
namespace features {

struct ConstructionView {
    bool known;
    int  sites;             // construction sites of the base now
    int  builders;          // people with the builder job now
    int  wanted;            // builders the base wants for these sites
    std::string builderNames;   // "A, B" (the first ones)
    unsigned int revision;
    ConstructionView() : known(false), sites(0), builders(0), wanted(0),
                         revision(0) {}
};

// Once per round, inside the scope of the area Trabalho, before Staffing.
void constructionTick(GameWorld* world);
void constructionForgetWorld();
const ConstructionView& constructionView();
// True when this round proposed the builder job to this person (area
// observing): Staffing does not propose a station to the same person.
bool constructionPlansFor(Character* c);

} // namespace features
} // namespace ls

#endif // LS_FEATURES_CONSTRUCTION_H
