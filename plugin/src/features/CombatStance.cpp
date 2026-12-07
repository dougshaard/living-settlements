// Living Settlements -- features/CombatStance.cpp
// See CombatStance.h. ASCII only.
#include "features/CombatStance.h"
#include "core/RunSwitches.h"
#include "core/Diagnostics.h"
#include "core/LifecycleGate.h"
#include "core/SaveState.h"
#include "core/JobLedger.h"
#include "adapters/OrderEmitter.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>

#include <cstdint>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace ls {
namespace features {

namespace {

static const uint32_t STANCE_MAX_CHARS  = 512;
static const int      STANCE_MAX_WRITES = 32;   // orders changed per round
static const int      STANCE_MAX_NAMES  = 6;    // names in one log line

StanceView  g_view;
std::string g_logged;       // the last summary line

void addName(std::string& names, int& count, const std::string& name) {
    ++count;
    if (count > STANCE_MAX_NAMES) {
        return;
    }
    if (!names.empty()) {
        names += ", ";
    }
    names += name;
}

std::string more(int count) {
    if (count <= STANCE_MAX_NAMES) {
        return std::string();
    }
    std::ostringstream s;
    s << " e mais " << (count - STANCE_MAX_NAMES);
    return s.str();
}

} // namespace

void combatStanceForgetWorld() {
    g_view = StanceView();
    g_logged.clear();
}

const StanceView& combatStanceView() {
    return g_view;
}

void combatStanceTick(GameWorld* world) {
    if (!core::runSwitches().garrison || world == 0) {
        return;
    }
    core::CoordMode mode = core::evaluateLifecycle(world, true);
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return;
    }
    PlayerInterface* pl = world->player;
    if (pl == 0) {
        return;
    }
    core::WriteFence fence = core::evaluateWriteFence(world);
    if (!core::writeGateOpen(mode, fence) || !fence.threadsClear) {
        return;   // the next round tries again
    }

    // Who holds a defense job of the mod (a turret): fighting for the base.
    std::set<std::string> onDefense;
    {
        const std::vector<core::JobRecord> records = core::jobRecords();
        for (size_t r = 0; r < records.size(); ++r) {
            if (records[r].area == core::AREA_DEFENSE) {
                onDefense.insert(records[r].worker);
            }
        }
    }

    hand sel = pl->selectedCharacter;
    Character* selected = sel.isValid() ? sel.getCharacter() : 0;
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > STANCE_MAX_CHARS) {
        n = STANCE_MAX_CHARS;
    }

    StanceView view;
    view.known = true;
    view.observing = adapters::isObserving();
    int writes = 0;
    int madePassive = 0, madeFighter = 0;
    std::string passiveNames, fighterNames;
    for (uint32_t i = 0; i < n; ++i) {
        Character* c = chars[i];
        if (c == 0 || c->isAnimal() != 0 || c->isDead()) {
            continue;
        }
        const hand h = c->getHandle();
        if (!core::isResidentHand(h)) {
            continue;   // a visitor: the player's own business
        }
        const int role = core::roleOfHand(h);
        if (role == core::ROLE_OUTSIDE) {
            continue;   // "Fora do mod": never touched
        }
        const bool fighter = role == core::ROLE_GUARD
            || onDefense.count(h.toString()) != 0;
        const bool wantPassive = !fighter;
        const bool isPassive =
            c->getStandingOrder(MessageForB::M_SET_ORDER_PASSIVE);
        if (isPassive == wantPassive) {
            if (wantPassive) {
                ++view.passive;
            } else {
                ++view.fighters;
            }
            continue;
        }
        // The order differs from the rule.
        if (view.observing || c == selected || pl->isObjectSelected(c)
            || writes >= STANCE_MAX_WRITES) {
            ++view.pending;
            continue;
        }
        if (adapters::emitPassive(mode, fence, c, wantPassive)
                != adapters::EMIT_OK) {
            ++view.pending;     // down, or cannot take orders now
            continue;
        }
        ++writes;
        if (wantPassive) {
            ++view.passive;
            addName(passiveNames, madePassive, c->getName());
        } else {
            ++view.fighters;
            addName(fighterNames, madeFighter, c->getName());
        }
    }

    if (madePassive > 0) {
        std::ostringstream s;
        s << "POSTURA: " << madePassive << " morador(es) agora em 'passivo' "
             "(so os guardas lutam): " << passiveNames << more(madePassive);
        diag::milestone(s.str());
    }
    if (madeFighter > 0) {
        std::ostringstream s;
        s << "POSTURA: " << madeFighter << " guarda(s) com o 'passivo' "
             "desligado (guarda luta): " << fighterNames << more(madeFighter);
        diag::milestone(s.str());
    }
    {
        std::ostringstream s;
        s << "POSTURA: " << view.passive << " morador(es) em passivo, "
          << view.fighters << " livre(s) para lutar (guardas e quem esta em "
             "torre), " << view.pending << " ainda diferente(s) da regra";
        if (view.observing) {
            s << " (Defesa em Observando: nada e mudado)";
        } else if (view.pending > 0) {
            s << " (selecionado por voce, caido ou sem poder receber ordem)";
        }
        if (s.str() != g_logged) {
            g_logged = s.str();
            diag::milestone(g_logged);
        }
    }
    g_view = view;
}

} // namespace features
} // namespace ls
