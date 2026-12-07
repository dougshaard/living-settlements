// Living Settlements -- core/Roster.cpp
#include "core/Roster.h"
#include "core/Diagnostics.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>   // playerCharacters (:249)
#include <kenshi/Character.h>
#include <kenshi/RootObjectBase.h>    // getHandle (:63), getName (:32)
#include <kenshi/util/lektor.h>

#include <cstdint>
#include <sstream>

namespace ls {
namespace core {

namespace {

static const uint32_t ROSTER_MAX_CHARS = 512;

std::vector<RosterEntry> g_roster;

// Index of the post with this key in `ps`; -1 = not there.
int findPost(const std::vector<PostEntry>& ps, const std::string& key) {
    for (size_t i = 0; i < ps.size(); ++i) {
        if (ps[i].key == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

} // namespace

bool isPorter(Character* c) {
    return c != 0 && roleOfHand(c->getHandle()) == ROLE_CARRIER;
}

int porterCount() {
    return roleCount(ROLE_CARRIER);
}

void declarePost(const std::string& key, const std::string& name,
                 float x, float y, float z) {
    if (key.empty()) {
        return;
    }
    PostEntry p;
    p.key = key;
    p.name = name;
    p.x = x;
    p.y = y;
    p.z = z;
    declarePostRecord(p);
    diag::milestone(std::string("POSTO declarado: \"") + name + "\" [" + key
                    + "] (vale depois de salvar)");
}

void undeclarePost(const std::string& key) {
    undeclarePostRecord(key);
    diag::milestone(std::string("POSTO removido: [") + key
                    + "] (os carregadores dele ficam sem posto)");
}

bool isPost(const std::string& key) {
    const std::vector<PostEntry> ps = postRecords();
    return findPost(ps, key) >= 0;
}

int postCount() {
    return static_cast<int>(postRecords().size());
}

std::vector<PostEntry> posts() {
    return postRecords();
}

void cyclePorterPost(const hand& h) {
    if (!h.isValid() || roleOfHand(h) != ROLE_CARRIER) {
        return;
    }
    const std::vector<PostEntry> ps = postRecords();
    const int cur = findPost(ps, postOfHand(h));
    const int next = cur + 1;       // -1 (none) -> 0; last -> none
    setPostOfHand(h, next < static_cast<int>(ps.size()) ? ps[next].key
                                                         : std::string());
}

std::string porterPostKey(const hand& h) {
    return postOfHand(h);
}

std::string porterPostName(const hand& h) {
    const std::string key = postOfHand(h);
    if (key.empty()) {
        return std::string();
    }
    const std::vector<PostEntry> ps = postRecords();
    const int i = findPost(ps, key);
    return i >= 0 ? ps[i].name : std::string();
}

bool porterPostPos(const hand& h, float& x, float& y, float& z) {
    const std::string key = postOfHand(h);
    if (key.empty()) {
        return false;
    }
    const std::vector<PostEntry> ps = postRecords();
    const int i = findPost(ps, key);
    if (i < 0) {
        return false;
    }
    x = ps[i].x;
    y = ps[i].y;
    z = ps[i].z;
    return true;
}

void refreshRoster(GameWorld* world) {
    if (world == 0 || world->player == 0) {
        return;
    }
    lektor<Character*>& chars = world->player->playerCharacters;
    uint32_t n = chars.size();
    if (n > ROSTER_MAX_CHARS) {
        n = ROSTER_MAX_CHARS;
    }
    const std::vector<PostEntry> ps = postRecords();
    g_roster.clear();
    for (uint32_t i = 0; i < n; ++i) {
        Character* c = chars[i];
        // The dead stay in the game's list for a while: not on the
        // board (owner, 2026-12-07: "algumas pessoas morreram e
        // continuou mostrando o retrato delas").
        if (c == 0 || c->isAnimal() != 0 || c->isDead()) {
            continue;
        }
        RosterEntry e;
        e.h = c->getHandle();
        e.name = c->getName();
        e.resident = isResidentHand(e.h);
        e.role = roleOfHand(e.h);
        e.porter = (e.role == ROLE_CARRIER);
        if (e.porter) {
            e.postKey = postOfHand(e.h);
            const int p = findPost(ps, e.postKey);
            if (p >= 0) {
                e.postName = ps[p].name;
            }
        }
        g_roster.push_back(e);
    }
}

const std::vector<RosterEntry>& roster() {
    return g_roster;
}

void clearRoster() {
    g_roster.clear();
}

} // namespace core
} // namespace ls
