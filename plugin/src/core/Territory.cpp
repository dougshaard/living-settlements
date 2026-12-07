// Living Settlements -- core/Territory.cpp
// (formerly pocs/Poc032_TerritoryProbe.cpp; moved in step 0.3, logic unchanged)
#include "core/Territory.h"
#include "core/Diagnostics.h"

#include <kenshi/Globals.h>         // shou (Globals.h:36)
#include <kenshi/SharedKing.h>      // SharedKing::townList (SharedKing.h:18)
#include <kenshi/GameWorld.h>       // GameWorld::player (GameWorld.h:137)
#include <kenshi/PlayerInterface.h> // getFaction (:111), playerCharacters (:249)
#include <kenshi/Faction.h>         // isThePlayer (:112), getName (:115)
#include <kenshi/Character.h>
#include <kenshi/Town.h>            // TownList::getAllTownsOf (Town.h:537)
#include <kenshi/util/lektor.h>

#include <cstdint>
#include <cstdlib> // free() -- same lektor cleanup as probes/SettlementProbe.cpp
#include <sstream>
#include <string>

namespace ls {
namespace core {

namespace {

// Hard caps (RISK-004: bounded work and bounded log per round).
static const uint32_t TER_MAX_CHARS = 512;
static const uint32_t TER_MAX_BASES_LOGGED = 16;

// The faction line is logged only when it changes (new game, load).
bool g_factionLogged = false;
std::string g_lastFactionName;

// enum TownType (Town.h:25-38). Keep in sync; diagnostics only.
const char* townTypeName(int t) {
    static const char* const NAMES[] = {
        "NEST", "OUTPOST", "TOWN", "VILLAGE", "RUINS", "SLAVE_CAMP",
        "MILITARY", "PRISON", "NEST_MARKER", "POI", "NULL"
    };
    static const int COUNT = static_cast<int>(sizeof(NAMES) / sizeof(NAMES[0]));
    if (t >= 0 && t < COUNT)
        return NAMES[t];
    return "?";
}

// Same rule the orchestrator, garrison and hauler already use for their
// anchor (eligible() in features/Staffing.cpp, Garrison.cpp and
// Logistics.cpp), so the gate looks at the same character.
bool eligible(Character* c) {
    return c != 0 && c->isAnimal() == 0 && !c->isDead() && !c->isUnconcious()
        && c->canTakePlayerOrdersAtThisTime();
}

// The base of the last reading (see activeBase() in the header).
TownBase* g_activeBase = 0;

bool isOneOf(TownBase* town, const lektor<TownBase*>& bases, uint32_t count) {
    if (town == 0) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (bases[i] == town) {
            return true;
        }
    }
    return false;
}

// The reference character: the first player character able to take orders
// who stands in one of the player's bases. Until 0.7.0 it was the first of
// the list wherever it stood, and the whole mod slept when that one walked
// out of the base (seen in the owner's play session of 2026-12-06, when the
// first character was a miner). With nobody in a base: the first able one,
// for the log (`first` gets it in both cases).
Character* referenceCharacter(PlayerInterface* pl,
                              const lektor<TownBase*>& bases, uint32_t count,
                              Character*& first) {
    first = 0;
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > TER_MAX_CHARS) {
        n = TER_MAX_CHARS;
    }
    for (uint32_t i = 0; i < n; ++i) {
        Character* c = chars[i];
        if (!eligible(c)) {
            continue;
        }
        if (first == 0) {
            first = c;
        }
        if (isOneOf(c->getCurrentTownLocation(), bases, count)) {
            return c;
        }
    }
    return first;
}

} // namespace

TownBase* activeBase() {
    return g_activeBase;
}

void forgetActiveBase() {
    g_activeBase = 0;
}

TerritoryStatus readTerritory(GameWorld* world) {
    TerritoryStatus st;
    g_activeBase = 0;

    if (world == 0 || world->player == 0) {
        diag::log("TERRITORIO: mundo sem jogador -- nao lido");
        return st;
    }
    PlayerInterface* pl = world->player;
    Faction* playerFaction = pl->getFaction();
    if (playerFaction == 0) {
        diag::log("TERRITORIO: jogador sem faccao -- nao lido");
        return st;
    }
    if (shou == 0 || shou->townList == 0) {
        diag::log("TERRITORIO: lista de cidades indisponivel -- nao lido");
        return st;
    }

    {
        const std::string& fname = playerFaction->getName();
        if (!g_factionLogged || fname != g_lastFactionName) {
            std::ostringstream f;
            f << "TERRITORIO: faccao do jogador = \"" << fname << "\""
              << " (isThePlayer=" << (playerFaction->isThePlayer() ? 1 : 0) << ")";
            diag::log(f.str());
            g_factionLogged = true;
            g_lastFactionName = fname;
        }
    }

    // Contract under test (this is what step 0.1 proves in game): an empty
    // lektor is filled by the game with the towns of the given faction.
    // A fresh one every round, so it does not matter whether the game
    // clears or appends.
    lektor<TownBase*> bases;
    shou->townList->getAllTownsOf(bases, playerFaction);

    const uint32_t count = bases.size();
    st.known = true;
    st.playerBaseCount = static_cast<int>(count);

    {
        std::ostringstream line;
        line << "TERRITORIO: " << count << (count == 1 ? " base" : " bases");
        uint32_t shown = 0;
        for (uint32_t i = 0; i < count && shown < TER_MAX_BASES_LOGGED; ++i) {
            TownBase* t = bases[i];
            if (t == 0) {
                continue;
            }
            line << (shown == 0 ? ": " : ", ")
                 << "\"" << t->getKnownName() << "\""
                 << " [" << townTypeName(static_cast<int>(t->townType)) << "]";
            ++shown;
            st.baseNames.push_back(t->getKnownName());
        }
        if (count > shown) {
            line << " (+" << (count - shown) << " nao listadas)";
        }
        diag::log(line.str());
    }

    Character* firstAble = 0;
    Character* ref = referenceCharacter(pl, bases, count, firstAble);
    if (ref == 0) {
        diag::log("TERRITORIO: sem personagem de referencia -- base do jogador: nao");
    } else {
        TownBase* refTown = ref->getCurrentTownLocation();
        const bool inList = isOneOf(refTown, bases, count);
        if (inList) {
            g_activeBase = refTown;
        }
        st.referenceInPlayerBase = inList;
        st.referenceName = ref->getName();
        if (refTown != 0) {
            st.referenceTown = refTown->getKnownName();
        }

        std::ostringstream line;
        line << "TERRITORIO: referencia \"" << ref->getName() << "\"";
        if (refTown == 0) {
            line << " fora de cidade";
        } else {
            // Cross-check for the test: the owner of the town the game says
            // the character is in. Not used for the decision.
            Faction* owner = refTown->getFaction();
            line << " em \"" << refTown->getKnownName() << "\""
                 << " [" << townTypeName(static_cast<int>(refTown->townType)) << "]";
            if (owner != 0) {
                line << " (dono: \"" << owner->getName() << "\", do jogador="
                     << (owner->isThePlayer() ? 1 : 0) << ")";
            } else {
                line << " (sem dono)";
            }
        }
        line << " -- base do jogador: " << (inList ? "sim" : "nao");
        if (inList && firstAble != 0 && firstAble != ref) {
            line << " (o primeiro personagem da lista, \""
                 << firstAble->getName() << "\", esta fora da base)";
        }
        diag::log(line.str());
    }

    // lektor has no destructor (lektor.h): release the buffer the game
    // allocated, as probes/SettlementProbe.cpp does after getObjectsWithinSphere.
    if (bases.stuff != 0) {
        free(bases.stuff);
        bases.stuff = 0;
        bases.count = 0;
        bases.maxSize = 0;
    }
    return st;
}

} // namespace core
} // namespace ls
