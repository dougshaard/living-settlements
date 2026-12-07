// Living Settlements -- tests/unit/test_debouncer.cpp
// The Debouncer: a reading only counts after N rounds in a row saying the
// same (used by features/Logistics for "this producer is really full").
// These checks came from tests/unit/test_intent.cpp, which went away in
// 1.0.0 with the IntentLedger.
#include "domain/Debouncer.h"

#include <iostream>
#include <vector>
#include <string>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

static std::vector<std::string> keys1(const std::string& a) {
    std::vector<std::string> v; v.push_back(a); return v;
}

static void test_debouncer() {
    Debouncer d(3);

    d.observe(keys1("a"));  CHECK_EQ(d.count("a"), 1); CHECK(!d.isStable("a"));
    d.observe(keys1("a"));  CHECK_EQ(d.count("a"), 2); CHECK(!d.isStable("a"));
    d.observe(keys1("a"));  CHECK_EQ(d.count("a"), 3); CHECK(d.isStable("a"));
    d.observe(keys1("a"));  CHECK_EQ(d.count("a"), 3);   // stops at the threshold
    CHECK(d.isStable("a"));

    // A round without "a" starts the count again.
    std::vector<std::string> empty;
    d.observe(empty);       CHECK_EQ(d.count("a"), 0); CHECK(!d.isStable("a"));
    d.observe(keys1("a"));  CHECK_EQ(d.count("a"), 1); CHECK(!d.isStable("a"));

    // A key that is absent in a round is forgotten.
    std::vector<std::string> ab; ab.push_back("a"); ab.push_back("b");
    d.observe(ab);
    CHECK_EQ(d.trackedCount(), static_cast<std::size_t>(2));
    d.observe(keys1("b"));
    CHECK_EQ(d.count("a"), 0);
    CHECK_EQ(d.trackedCount(), static_cast<std::size_t>(1));

    // A threshold of 1 or less: stable at the first reading.
    Debouncer d1(1);
    d1.observe(keys1("x")); CHECK(d1.isStable("x"));
}

int main() {
    test_debouncer();
    std::cout << "test_debouncer: " << g_checks << " verificacoes, "
              << g_fails << " falhas\n";
    std::cout << (g_fails == 0 ? "OK" : "FALHOU") << "\n";
    return g_fails == 0 ? 0 : 1;
}
