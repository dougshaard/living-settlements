// Living Settlements -- tests/unit/test_veinlist.cpp
// Tests of the list of natural veins the mod keeps (domain/VeinList).
//
//   cl /nologo /EHsc /W4 /I..\..\plugin\src ..\..\plugin\src\domain\VeinList.cpp
//      test_veinlist.cpp
#include "domain/VeinList.h"

#include <iostream>
#include <sstream>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

// The play session of 0.7.1: the game listed nine veins, then four. The
// five it dropped stay in the list and are still worked.
static void testKeepsWhatTheGameDrops() {
    VeinList v;
    for (int i = 0; i < 9; ++i) {
        std::string key(1, static_cast<char>('a' + i));
        CHECK(v.noteListed(key, "Iron", i, 0, 0, 1));
    }
    CHECK_EQ(v.size(), static_cast<std::size_t>(9));
    CHECK_EQ(v.notListedAt(1), 0);
    // Round 2: only four are listed.
    for (int i = 0; i < 4; ++i) {
        std::string key(1, static_cast<char>('a' + i));
        CHECK(!v.noteListed(key, "Iron", i, 0, 0, 2));   // not new
    }
    CHECK_EQ(v.size(), static_cast<std::size_t>(9));
    CHECK_EQ(v.notListedAt(2), 5);
    CHECK(v.has("i"));
    CHECK(!v.has("z"));
    CHECK(!v.noteListed("", "Iron", 0, 0, 0, 2));        // no identity
}

// The periodic check: a vein that is not found three checks in a row leaves
// the list; one that is found again starts from zero.
static void testCheck() {
    VeinList v;
    v.noteListed("a", "Iron", 0, 0, 0, 1);
    v.noteListed("b", "Copper", 0, 0, 0, 1);
    CHECK(v.checkDue(1));                    // never checked: now
    std::vector<VeinEntry> lost;
    v.noteChecked("a", true);
    v.noteChecked("b", false);
    v.endCheck(1, lost);
    CHECK(lost.empty());
    CHECK(!v.checkDue(2));
    CHECK(!v.checkDue(1 + VEIN_CHECK_EVERY - 1));
    CHECK(v.checkDue(1 + VEIN_CHECK_EVERY));
    // Second miss.
    v.noteChecked("a", true);
    v.noteChecked("b", false);
    v.endCheck(31, lost);
    CHECK(lost.empty());
    CHECK(v.has("b"));
    // Found again: the count starts over.
    v.noteChecked("b", true);
    v.endCheck(61, lost);
    v.noteChecked("b", false);
    v.endCheck(91, lost);
    v.noteChecked("b", false);
    v.endCheck(121, lost);
    CHECK(lost.empty());
    v.noteChecked("b", false);
    v.endCheck(151, lost);
    CHECK_EQ(lost.size(), static_cast<std::size_t>(1));
    if (!lost.empty()) {
        CHECK_EQ(lost[0].key, std::string("b"));
        CHECK_EQ(lost[0].name, std::string("Copper"));
    }
    CHECK(!v.has("b"));
    CHECK(v.has("a"));
    // The game listing a vein also clears its misses.
    v.noteChecked("a", false);
    v.noteChecked("a", false);
    v.noteListed("a", "Iron", 0, 0, 0, 160);
    v.noteChecked("a", false);
    lost.clear();
    v.endCheck(181, lost);
    CHECK(lost.empty());
    // A vein that is not in the list: nothing happens.
    v.noteChecked("zz", false);
    CHECK_EQ(v.size(), static_cast<std::size_t>(1));
}

static void testCapSaveAndChanged() {
    VeinList v;
    CHECK(!v.takeChanged());
    for (std::size_t i = 0; i < VEIN_LIST_MAX + 5; ++i) {
        std::string key = "k";
        key += static_cast<char>('A' + (i / 26));
        key += static_cast<char>('a' + (i % 26));
        v.noteListed(key, "Iron", 0, 0, 0, 1);
    }
    CHECK_EQ(v.size(), VEIN_LIST_MAX);
    CHECK(v.full());
    CHECK(v.takeChanged());
    CHECK(!v.takeChanged());                 // once
    // Listing a known vein again changes nothing worth saving.
    v.noteListed("kAa", "Iron", 1, 2, 3, 2);
    CHECK(!v.takeChanged());
    // A new name is worth saving.
    v.noteListed("kAa", "Iron Resource", 1, 2, 3, 3);
    CHECK(v.takeChanged());

    // From the save: nothing counts as listed; the first check is due; a
    // repeated or empty key is dropped.
    std::vector<VeinEntry> saved;
    VeinEntry e;
    e.key = "a"; e.name = "Iron"; e.x = 5; e.lastListed = 77; e.misses = 2;
    saved.push_back(e);
    saved.push_back(e);
    e.key = "";
    saved.push_back(e);
    e.key = "b";
    saved.push_back(e);
    VeinList w;
    w.load(saved);
    CHECK_EQ(w.size(), static_cast<std::size_t>(2));
    CHECK(!w.takeChanged());
    CHECK(w.checkDue(1));
    CHECK_EQ(w.entries()[0].misses, 0);
    CHECK_EQ(w.entries()[0].lastListed, 0ul);
    CHECK_EQ(w.notListedAt(1), 2);
    // A lost vein is a change to save.
    std::vector<VeinEntry> lost;
    for (int k = 0; k < VEIN_MAX_MISSES; ++k) {
        w.noteChecked("a", false);
        w.noteChecked("b", true);
        w.endCheck(static_cast<unsigned long>(1 + k * 30), lost);
    }
    CHECK_EQ(lost.size(), static_cast<std::size_t>(1));
    CHECK(w.takeChanged());
    w.clear();
    CHECK_EQ(w.size(), static_cast<std::size_t>(0));
    CHECK(w.checkDue(1));
}

// The cap holds on every way in, and a vein that left comes back as new.
static void testEdges() {
    // load() over the cap keeps the first VEIN_LIST_MAX.
    std::vector<VeinEntry> saved;
    for (std::size_t i = 0; i < VEIN_LIST_MAX + 10; ++i) {
        VeinEntry e;
        std::ostringstream k;
        k << "v" << i;
        e.key = k.str();
        e.name = "Veio";
        saved.push_back(e);
    }
    VeinList v;
    v.load(saved);
    CHECK_EQ(v.size(), VEIN_LIST_MAX);
    CHECK(v.full());
    CHECK(v.has("v0"));
    CHECK(!v.has("v100"));
    // noteListed on a full list: a new vein does not enter, and it is no
    // change to save; one already in it is still refreshed.
    CHECK(!v.noteListed("novo", "Veio novo", 1.0, 2.0, 3.0, 5));
    CHECK(!v.has("novo"));
    CHECK_EQ(v.size(), VEIN_LIST_MAX);
    CHECK(!v.takeChanged());
    CHECK(!v.noteListed("v0", "Veio", 1.0, 2.0, 3.0, 5));
    CHECK_EQ(v.entries()[0].lastListed, 5ul);

    // A vein that left the list and is listed again is a new one.
    VeinList w;
    CHECK(w.noteListed("a", "Veio A", 0.0, 0.0, 0.0, 1));
    CHECK(w.takeChanged());
    std::vector<VeinEntry> lost;
    for (int k = 0; k < VEIN_MAX_MISSES; ++k) {
        w.noteChecked("a", false);
        w.endCheck(static_cast<unsigned long>(10 + k), lost);
    }
    CHECK_EQ(lost.size(), static_cast<std::size_t>(1));
    CHECK(!w.has("a"));
    CHECK(w.takeChanged());
    CHECK(w.noteListed("a", "Veio A", 0.0, 0.0, 0.0, 50));
    CHECK(w.has("a"));
    CHECK_EQ(w.entries()[0].misses, 0);
    CHECK(w.takeChanged());
    // A check that is not counted (the feature calls endCheck only) loses
    // nothing and keeps the misses as they were.
    w.noteChecked("a", false);
    lost.clear();
    w.endCheck(60, lost);
    w.endCheck(90, lost);
    w.endCheck(120, lost);
    CHECK(lost.empty());
    CHECK_EQ(w.entries()[0].misses, 1);
}

int main() {
    testEdges();
    testKeepsWhatTheGameDrops();
    testCheck();
    testCapSaveAndChanged();
    std::cout << "test_veinlist: " << g_checks << " verificacoes, "
              << g_fails << " falhas\n";
    std::cout << (g_fails == 0 ? "OK" : "FALHOU") << "\n";
    return g_fails == 0 ? 0 : 1;
}
