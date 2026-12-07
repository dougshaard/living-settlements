// Living Settlements -- domain/VeinList.h
// -----------------------------------------------------------------
// The list of natural veins the mod keeps (glossary, section 24 of the
// vision document: Lista de veios). Owner, 2026-12-07, about the veins the
// game stopped listing in the play session of 0.7.1 (9 seen, then 4, with
// nothing changed in the world): "faca uma lista de veios periodicas e
// confira de tempos em tempos, pra manter isso organizado."
//
//   - every vein the game lists around the base goes into the list;
//   - every VEIN_CHECK_EVERY rounds each vein of the list is looked for by
//     its identity; one that is not found VEIN_MAX_MISSES checks in a row
//     leaves the list;
//   - the list is what the miners' mines are read from, so a vein the
//     game drops from its own list for a while is still worked. (The
//     carriers find a vein through the job a miner has at it.)
//   - one list for the world, not one per base.
//
// Pure (no KenshiLib). C++03. ASCII only. The key of a vein is the text of
// its hand (hand::toString()); the feature resolves it, this file never.
#ifndef LS_DOMAIN_VEINLIST_H
#define LS_DOMAIN_VEINLIST_H

#include <cstddef>
#include <string>
#include <vector>

namespace ls {
namespace domain {

static const std::size_t   VEIN_LIST_MAX = 96;
// A round is about 10 s: a check every 5 minutes.
static const unsigned long VEIN_CHECK_EVERY = 30;
static const int           VEIN_MAX_MISSES = 3;

struct VeinEntry {
    std::string   key;        // the text of the vein's hand
    std::string   name;
    double        x, y, z;
    unsigned long lastListed; // round the game last listed it (0 = never
                              // in this session: it came from the save)
    int           misses;     // checks in a row that did not find it
    VeinEntry() : x(0.0), y(0.0), z(0.0), lastListed(0), misses(0) {}
};

class VeinList {
public:
    VeinList();

    // The game listed this vein now. True when it is new in the list.
    // A full list takes no new vein (the caller logs it).
    bool noteListed(const std::string& key, const std::string& name,
                    double x, double y, double z, unsigned long round);

    // Is it time to check every vein of the list?
    bool checkDue(unsigned long round) const;
    // One vein of the list was looked for by its identity.
    void noteChecked(const std::string& key, bool found);
    // The check of this round is over: the veins that were not found
    // VEIN_MAX_MISSES times in a row leave the list and come back in `lost`.
    void endCheck(unsigned long round, std::vector<VeinEntry>& lost);

    bool has(const std::string& key) const;
    std::size_t size() const { return entries_.size(); }
    bool full() const { return entries_.size() >= VEIN_LIST_MAX; }
    const std::vector<VeinEntry>& entries() const { return entries_; }
    // Veins of the list the game did not list at round `round`.
    int notListedAt(unsigned long round) const;

    // From the save: replaces the list; nothing counts as listed or checked.
    void load(const std::vector<VeinEntry>& saved);
    void clear();
    // Changed since the last call (the feature writes it to the save).
    bool takeChanged();

private:
    int indexOf(const std::string& key) const;

    std::vector<VeinEntry> entries_;
    unsigned long lastCheck_;
    bool everChecked_;
    bool changed_;
};

} // namespace domain
} // namespace ls

#endif // LS_DOMAIN_VEINLIST_H
