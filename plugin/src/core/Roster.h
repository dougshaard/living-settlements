// Living Settlements -- core/Roster.h
// (formerly core/Porters.h. The declarations it kept in a sidecar file,
// declaracoes.txt, now live in the save: core/SaveState, ADR-029/032.)
//
// Two things the features and the menu ask about the player's people:
//   - haulers and their posts. A hauler is a resident with the role
//     Carregador (core::ROLE_CARRIER); a post is a building the player
//     declared, where idle haulers wait;
//   - the roster mirror: a cheap copy of the player's characters, refreshed
//     by the tick, so the menu NEVER reads the world.
// Characters are identified by hand::toString() (ADR-024); hand::operator==
// does not match in game (bug of 2026-07-17).
//
// Main thread only.
#ifndef LS_CORE_ROSTER_H
#define LS_CORE_ROSTER_H

#include "core/SaveState.h"   // Role, PostRecord

#include <kenshi/util/hand.h>

#include <string>
#include <vector>

class GameWorld;
class Character;

namespace ls {
namespace core {

typedef PostRecord PostEntry;

// One line of the roster for the menu.
struct RosterEntry {
    hand        h;
    std::string name;
    bool        resident;
    Role        role;       // ROLE_OUTSIDE when not a resident
    bool        porter;     // role == ROLE_CARRIER
    std::string postKey;    // post of a hauler ("" = none)
    std::string postName;
    RosterEntry() : resident(false), role(ROLE_OUTSIDE), porter(false) {}
};

// Is the character a hauler (resident with the role Carregador)?
bool isPorter(Character* c);
int  porterCount();

// ---- posts ----
void declarePost(const std::string& key, const std::string& name,
                 float x, float y, float z);
void undeclarePost(const std::string& key);
bool isPost(const std::string& key);
int  postCount();
std::vector<PostEntry> posts();

// ---- hauler -> post (manual) ----
// Cycles the hauler through the declared posts: none -> post 1 -> ... -> none.
void cyclePorterPost(const hand& h);
std::string porterPostKey(const hand& h);
std::string porterPostName(const hand& h);
// Position of the hauler's post; false when it has none or the post is gone.
bool porterPostPos(const hand& h, float& x, float& y, float& z);

// ---- roster mirror ----
// Refreshes the mirror (tick, main thread; hard cap; animals are skipped).
void refreshRoster(GameWorld* world);
const std::vector<RosterEntry>& roster();
// Empties the mirror (title screen, another save loaded): the hands in it
// belong to the previous world. The next round fills it again.
void clearRoster();

} // namespace core
} // namespace ls

#endif // LS_CORE_ROSTER_H
