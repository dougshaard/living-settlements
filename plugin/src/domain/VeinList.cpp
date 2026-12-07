// Living Settlements -- domain/VeinList.cpp
// See VeinList.h. Pure. ASCII only.
#include "domain/VeinList.h"

namespace ls {
namespace domain {

VeinList::VeinList() : lastCheck_(0), everChecked_(false), changed_(false) {}

int VeinList::indexOf(const std::string& key) const {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].key == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool VeinList::noteListed(const std::string& key, const std::string& name,
                          double x, double y, double z, unsigned long round) {
    if (key.empty()) {
        return false;
    }
    const int at = indexOf(key);
    if (at >= 0) {
        VeinEntry& e = entries_[static_cast<std::size_t>(at)];
        e.lastListed = round;
        e.misses = 0;
        if (e.name != name) {
            e.name = name;
            changed_ = true;
        }
        e.x = x; e.y = y; e.z = z;
        return false;
    }
    if (full()) {
        return false;
    }
    VeinEntry e;
    e.key = key;
    e.name = name;
    e.x = x; e.y = y; e.z = z;
    e.lastListed = round;
    entries_.push_back(e);
    changed_ = true;
    return true;
}

bool VeinList::checkDue(unsigned long round) const {
    if (!everChecked_) {
        return true;
    }
    return round >= lastCheck_ + VEIN_CHECK_EVERY;
}

void VeinList::noteChecked(const std::string& key, bool found) {
    const int at = indexOf(key);
    if (at < 0) {
        return;
    }
    VeinEntry& e = entries_[static_cast<std::size_t>(at)];
    if (found) {
        e.misses = 0;
    } else {
        ++e.misses;
    }
}

void VeinList::endCheck(unsigned long round, std::vector<VeinEntry>& lost) {
    lastCheck_ = round;
    everChecked_ = true;
    for (std::size_t i = 0; i < entries_.size();) {
        if (entries_[i].misses >= VEIN_MAX_MISSES) {
            lost.push_back(entries_[i]);
            entries_.erase(entries_.begin()
                           + static_cast<std::ptrdiff_t>(i));
            changed_ = true;
        } else {
            ++i;
        }
    }
}

bool VeinList::has(const std::string& key) const {
    return indexOf(key) >= 0;
}

int VeinList::notListedAt(unsigned long round) const {
    int n = 0;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].lastListed != round) {
            ++n;
        }
    }
    return n;
}

void VeinList::load(const std::vector<VeinEntry>& saved) {
    entries_.clear();
    for (std::size_t i = 0; i < saved.size() && !full(); ++i) {
        if (saved[i].key.empty() || has(saved[i].key)) {
            continue;
        }
        VeinEntry e = saved[i];
        e.lastListed = 0;
        e.misses = 0;
        entries_.push_back(e);
    }
    lastCheck_ = 0;
    everChecked_ = false;
    changed_ = false;
}

void VeinList::clear() {
    entries_.clear();
    lastCheck_ = 0;
    everChecked_ = false;
    changed_ = false;
}

bool VeinList::takeChanged() {
    const bool c = changed_;
    changed_ = false;
    return c;
}

} // namespace domain
} // namespace ls
