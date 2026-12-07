// Living Settlements -- domain/Requests.cpp
// ADR-040: the request book and its resolver chain. Pure, C++03, ASCII only.
#include "domain/Requests.h"

namespace ls {
namespace domain {

Request::Request()
    : id(0), parentId(0), have(0), ceiling(0), quantity(1), critical(false),
      priority(RQ_PRIORITY_TOPUP), state(RQ_OPEN), resolver(RV_NONE),
      reason(RR_NONE), reasonA(0), plannedQty(0), inTransitQty(0),
      deliveredQty(0), failures(0), createdRound(0), stateRound(0),
      retryAtRound(0), endedRound(0), x(0.0), y(0.0), z(0.0),
      refused(false), haveRound(0) {}

std::string requestKey(const std::string& ownerKey, const std::string& itemKey) {
    return ownerKey + "|" + itemKey;
}

RequestBook::RequestBook() : nextId_(1), endedTotal_(0) {}

const Request* RequestBook::find(int id) const {
    for (std::size_t i = 0; i < open_.size(); ++i) {
        if (open_[i].id == id) {
            return &open_[i];
        }
    }
    return 0;
}

Request* RequestBook::findMut(int id) {
    for (std::size_t i = 0; i < open_.size(); ++i) {
        if (open_[i].id == id) {
            return &open_[i];
        }
    }
    return 0;
}

const Request* RequestBook::findByOwnerItem(const std::string& ownerKey,
                                            const std::string& itemKey) const {
    const int at = indexOfKey(requestKey(ownerKey, itemKey));
    return at < 0 ? 0 : &open_[static_cast<std::size_t>(at)];
}

int RequestBook::indexOfKey(const std::string& key) const {
    for (std::size_t i = 0; i < open_.size(); ++i) {
        if (requestKey(open_[i].ownerKey, open_[i].itemKey) == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void RequestBook::endAt(std::size_t index, int state, int reason, int reasonA,
                        unsigned long round) {
    Request r = open_[index];
    // Whoever waited for this one no longer has it as a child.
    for (std::size_t i = 0; i < open_.size(); ++i) {
        if (open_[i].parentId == r.id) {
            open_[i].parentId = 0;
        }
    }
    r.state = state;
    r.reason = reason;
    r.reasonA = reasonA;
    r.stateRound = round;
    r.endedRound = round;
    r.plannedQty = 0;
    r.inTransitQty = 0;
    open_.erase(open_.begin() + static_cast<std::ptrdiff_t>(index));
    ended_.insert(ended_.begin(), r);
    if (cfg_.historyMax >= 0
        && ended_.size() > static_cast<std::size_t>(cfg_.historyMax)) {
        ended_.resize(static_cast<std::size_t>(cfg_.historyMax));
    }
    ++endedTotal_;
}

bool RequestBook::isAncestor(int ancestorId, int ofId) const {
    int cur = ofId;
    for (int guard = 0; guard < 64 && cur != 0; ++guard) {
        const Request* r = find(cur);
        if (r == 0) {
            return false;
        }
        if (r->parentId == ancestorId) {
            return true;
        }
        cur = r->parentId;
    }
    return false;
}

void RequestBook::sortOpen() {
    // Insertion sort (small list, stable): priority down, id up.
    for (std::size_t i = 1; i < open_.size(); ++i) {
        Request key = open_[i];
        std::size_t j = i;
        while (j > 0 && (open_[j - 1].priority < key.priority
                         || (open_[j - 1].priority == key.priority
                             && open_[j - 1].id > key.id))) {
            open_[j] = open_[j - 1];
            --j;
        }
        open_[j] = key;
    }
}

void RequestBook::resolveOne(std::size_t index, const BaseFacts& facts,
                             unsigned long round,
                             std::map<std::string, int>& claimedStorage,
                             std::map<std::string, int>& claimedSource,
                             int& carriersLeft, bool& priorityChanged) {
    Request& r = open_[index];
    if (r.state == RQ_IN_TRANSIT) {
        return;   // the feature owns it until the trip ends
    }
    const int oldState = r.state;
    r.resolver = RV_NONE;
    r.reason = RR_NONE;
    r.reasonA = 0;
    r.plannedQty = 0;
    r.sourceKey.clear();
    r.sourceName.clear();
    int newState = RQ_OPEN;

    // ---- 1. In a storage: set units aside for this request (rule 2). ----
    bool done = false;
    {
        std::map<std::string, int>::const_iterator it =
            facts.inStorage.find(r.itemKey);
        const int total = it == facts.inStorage.end() ? 0 : it->second;
        const int avail = total - claimedStorage[r.itemKey];
        if (avail > 0 && r.critical
            && round >= r.haveRound + cfg_.stuckRounds) {
            // The units are in a storage and the owner stays empty: the
            // operator that should fetch them is not doing it.
            newState = RQ_NEEDS_YOU;
            r.resolver = RV_PLAYER;
            r.reason = RR_STUCK_IN_STORAGE;
            r.reasonA = avail;
            done = true;
        } else if (avail > 0) {
            const int take = r.quantity < avail ? r.quantity : avail;
            claimedStorage[r.itemKey] += take;
            newState = RQ_WAITING_STORAGE;
            r.resolver = RV_STORAGE;
            r.reason = RR_IN_STORAGE;
            r.reasonA = take;
            done = true;
        }
    }

    // ---- 2. At a source a carrier can fetch from. ----
    if (!done) {
        int best = -1;
        int bestAvail = 0;
        double bestD2 = 0.0;
        for (std::size_t i = 0; i < facts.sources.size(); ++i) {
            const SourceFact& s = facts.sources[i];
            if (s.itemKey != r.itemKey || s.key == r.ownerKey) {
                continue;
            }
            if (indexOfKey(requestKey(s.key, s.itemKey)) >= 0) {
                continue;   // that place asks for the item itself: never drain it
            }
            const int avail = s.units - claimedSource[requestKey(s.key, s.itemKey)];
            if (avail <= 0) {
                continue;
            }
            const double dx = s.x - r.x, dy = s.y - r.y, dz = s.z - r.z;
            const double d2 = dx * dx + dy * dy + dz * dz;
            bool better;
            if (best < 0) {
                better = true;
            } else if (s.surplus != facts.sources[static_cast<std::size_t>(best)].surplus) {
                better = s.surplus;       // taking surplus helps its maker
            } else if (avail != bestAvail) {
                better = avail > bestAvail;
            } else {
                better = d2 < bestD2;
            }
            if (better) {
                best = static_cast<int>(i);
                bestAvail = avail;
                bestD2 = d2;
            }
        }
        if (best >= 0) {
            const SourceFact& s = facts.sources[static_cast<std::size_t>(best)];
            r.sourceKey = s.key;
            r.sourceName = s.name;
            done = true;
            if (facts.storageRoom.count(r.itemKey) == 0
                && facts.directRoom.count(requestKey(r.ownerKey, r.itemKey))
                       == 0) {
                newState = RQ_NEEDS_YOU;
                r.resolver = RV_PLAYER;
                r.reason = RR_NO_STORAGE_ROOM;
            } else if (facts.carriersTotal <= 0) {
                newState = RQ_NEEDS_YOU;
                r.resolver = RV_PLAYER;
                r.reason = RR_NO_CARRIER;
            } else if (r.refused) {
                // No trip is offered and no unit is set aside: another
                // request may use the source and the carrier.
                newState = RQ_OPEN;
                r.resolver = RV_HAUL;
                r.reason = RR_REFUSED;
            } else if (round < r.retryAtRound) {
                newState = RQ_OPEN;
                r.resolver = RV_HAUL;
                r.reason = RR_RETRY_LATER;
                r.reasonA = static_cast<int>(r.retryAtRound - round);
            } else {
                int qty = bestAvail < cfg_.batchMax ? bestAvail : cfg_.batchMax;
                if (qty < 1) {
                    qty = 1;
                }
                claimedSource[requestKey(s.key, s.itemKey)] += qty;
                newState = RQ_READY;
                r.resolver = RV_HAUL;
                r.plannedQty = qty;
                r.reasonA = qty;
                if (carriersLeft > 0) {
                    --carriersLeft;
                    r.reason = RR_SOURCE_FOUND;
                } else {
                    r.reason = RR_CARRIERS_BUSY;
                }
            }
        }
    }

    // ---- 3 and 4. Someone makes it (craft) or gathers it here. ----
    if (!done) {
        int working = -1, starved = -1, unstaffed = -1;
        for (std::size_t i = 0; i < facts.producers.size(); ++i) {
            const ProducerFact& p = facts.producers[i];
            if (p.itemKey != r.itemKey || p.key == r.ownerKey) {
                continue;
            }
            if (p.starved) {
                if (starved < 0) {
                    starved = static_cast<int>(i);
                }
            } else if (p.operators > 0) {
                if (working < 0) {
                    working = static_cast<int>(i);
                }
            } else if (unstaffed < 0) {
                unstaffed = static_cast<int>(i);
            }
        }
        const int pick = working >= 0 ? working
                       : (starved >= 0 ? starved : unstaffed);
        if (pick < 0) {
            newState = RQ_NEEDS_YOU;
            r.resolver = RV_PLAYER;
            r.reason = RR_NOBODY_MAKES_IT;
        } else {
            const ProducerFact& p = facts.producers[static_cast<std::size_t>(pick)];
            r.sourceKey = p.key;
            r.sourceName = p.name;
            r.resolver = p.hasInputs ? RV_CRAFT : RV_GATHER;
            newState = p.hasInputs ? RQ_WAITING_CRAFT : RQ_WAITING_GATHER;
            if (pick == working) {
                r.reason = RR_PRODUCER_WORKING;
            } else if (pick == unstaffed) {
                r.reason = RR_PRODUCER_UNSTAFFED;
            } else {
                // The maker lacks something: its own requests become children
                // of this one and inherit its priority.
                int children = 0;
                bool cycle = false;
                const int myId = r.id;
                const int myPriority = r.priority;
                for (std::size_t i = 0; i < open_.size(); ++i) {
                    Request& c = open_[i];
                    if (c.ownerKey != p.key || c.id == myId) {
                        continue;
                    }
                    if (c.id == open_[index].parentId
                        || isAncestor(c.id, myId)) {
                        cycle = true;   // it waits for us already
                        continue;
                    }
                    if (c.parentId == 0) {
                        c.parentId = myId;
                    }
                    if (c.parentId == myId) {
                        ++children;
                    }
                    if (c.priority < myPriority) {
                        c.priority = myPriority;
                        priorityChanged = true;
                    }
                }
                Request& me = open_[index];
                if (cycle && children == 0) {
                    newState = RQ_NEEDS_YOU;
                    me.resolver = RV_PLAYER;
                    me.reason = RR_CYCLE;
                } else {
                    me.reason = RR_PRODUCER_STARVED;
                    me.reasonA = children;
                }
            }
        }
    }

    Request& me = open_[index];
    me.state = newState;
    if (newState != oldState) {
        me.stateRound = round;
    }
}

void RequestBook::sync(const BaseFacts& facts, unsigned long round) {
    // ---- Needs of this round, by key. ----
    std::map<std::string, std::size_t> needAt;
    for (std::size_t i = 0; i < facts.needs.size(); ++i) {
        const NeedFact& n = facts.needs[i];
        if (n.ownerKey.empty() || n.itemKey.empty()) {
            continue;
        }
        const std::string key = requestKey(n.ownerKey, n.itemKey);
        std::map<std::string, std::size_t>::iterator it = needAt.find(key);
        if (it == needAt.end()) {
            needAt[key] = i;
        } else if (n.critical && !facts.needs[it->second].critical) {
            it->second = i;   // the critical reading of the same need wins
        }
    }

    // ---- End what is no longer asked for (rule 3). ----
    if (facts.complete) {
        for (std::size_t i = open_.size(); i > 0; --i) {
            const std::size_t at = i - 1;
            const Request& r = open_[at];
            if (r.state == RQ_IN_TRANSIT) {
                continue;   // the trip ends first
            }
            if (needAt.count(requestKey(r.ownerKey, r.itemKey)) != 0) {
                continue;
            }
            if (facts.owners.count(r.ownerKey) == 0) {
                endAt(at, RQ_CANCELLED, RR_OWNER_GONE, 0, round);
            } else {
                endAt(at, RQ_DELIVERED, RR_NEED_MET, r.deliveredQty, round);
            }
        }
    }

    // ---- Update the open ones, create the new ones. ----
    for (std::size_t i = 0; i < facts.needs.size(); ++i) {
        const NeedFact& n = facts.needs[i];
        if (n.ownerKey.empty() || n.itemKey.empty()) {
            continue;
        }
        const std::string key = requestKey(n.ownerKey, n.itemKey);
        if (needAt[key] != i) {
            continue;   // a duplicate of the same need
        }
        int at = indexOfKey(key);
        if (at < 0) {
            std::map<std::string, unsigned long>::iterator b =
                blockedUntil_.find(key);
            if (b != blockedUntil_.end()) {
                if (round < b->second) {
                    continue;   // gave up on it a moment ago
                }
                blockedUntil_.erase(b);
            }
            if (static_cast<int>(open_.size()) >= cfg_.maxOpen) {
                // The list is full. A critical need does not wait behind
                // top-ups: the newest request that is not critical (own or
                // inherited) and not on a trip gives way.
                int victim = -1;
                if (n.critical) {
                    for (std::size_t j = 0; j < open_.size(); ++j) {
                        const Request& o = open_[j];
                        if (o.critical || o.priority >= RQ_PRIORITY_CRITICAL
                            || o.state == RQ_IN_TRANSIT) {
                            continue;
                        }
                        if (victim < 0
                            || o.id > open_[static_cast<std::size_t>(victim)].id) {
                            victim = static_cast<int>(j);
                        }
                    }
                }
                if (victim < 0) {
                    continue;
                }
                endAt(static_cast<std::size_t>(victim), RQ_CANCELLED,
                      RR_GAVE_WAY, 0, round);
            }
            Request r;
            r.id = nextId_++;
            r.ownerKey = n.ownerKey;
            r.itemKey = n.itemKey;
            r.createdRound = round;
            r.stateRound = round;
            r.haveRound = round;
            open_.push_back(r);
            at = static_cast<int>(open_.size()) - 1;
        }
        Request& r = open_[static_cast<std::size_t>(at)];
        r.ownerName = n.ownerName;
        r.itemName = n.itemName;
        if (r.have != n.have) {
            r.haveRound = round;
        }
        r.have = n.have;
        r.ceiling = n.ceiling;
        r.quantity = n.ceiling - n.have;
        if (r.quantity < 1) {
            r.quantity = 1;
        }
        r.critical = n.critical;
        r.x = n.x; r.y = n.y; r.z = n.z;
    }

    // ---- The chain. Priorities only go up, so this settles fast. ----
    for (std::size_t i = 0; i < open_.size(); ++i) {
        open_[i].parentId = 0;
        open_[i].priority = open_[i].critical ? RQ_PRIORITY_CRITICAL
                                              : RQ_PRIORITY_TOPUP;
    }
    for (int pass = 0; pass < 4; ++pass) {
        sortOpen();
        std::map<std::string, int> claimedStorage;
        std::map<std::string, int> claimedSource;
        int carriersLeft = facts.carriersFree;
        bool priorityChanged = false;
        for (std::size_t i = 0; i < open_.size(); ++i) {
            resolveOne(i, facts, round, claimedStorage, claimedSource,
                       carriersLeft, priorityChanged);
        }
        if (!priorityChanged) {
            break;
        }
    }
    sortOpen();
}

void RequestBook::tree(std::vector<Row>& out) const {
    out.clear();
    std::vector<bool> used(open_.size(), false);
    // Roots in list order; under each one, what it waits for (depth first).
    for (std::size_t i = 0; i < open_.size(); ++i) {
        if (open_[i].parentId != 0 && find(open_[i].parentId) != 0) {
            continue;
        }
        std::vector<Row> stack;
        Row root;
        root.index = i;
        root.depth = 0;
        stack.push_back(root);
        while (!stack.empty()) {
            const Row cur = stack.back();
            stack.pop_back();
            if (used[cur.index]) {
                continue;
            }
            used[cur.index] = true;
            out.push_back(cur);
            if (cur.depth >= 6) {
                continue;
            }
            for (std::size_t k = open_.size(); k > 0; --k) {
                const std::size_t c = k - 1;
                if (!used[c] && open_[c].parentId == open_[cur.index].id) {
                    Row child;
                    child.index = c;
                    child.depth = cur.depth + 1;
                    stack.push_back(child);
                }
            }
        }
    }
    for (std::size_t i = 0; i < open_.size(); ++i) {
        if (!used[i]) {   // a loop of parents: still shown
            Row r;
            r.index = i;
            r.depth = 0;
            out.push_back(r);
        }
    }
}

void RequestBook::setRefused(int id, bool refused) {
    Request* r = findMut(id);
    if (r != 0) {
        r->refused = refused;
    }
}

void RequestBook::noteWaitingApproval(int id) {
    Request* r = findMut(id);
    if (r != 0 && r->state == RQ_READY) {
        r->reason = RR_WAITING_APPROVAL;
    }
}

void RequestBook::noteCarriersBusy(int id) {
    Request* r = findMut(id);
    if (r != 0 && r->state == RQ_READY) {
        r->reason = RR_CARRIERS_BUSY;
    }
}

bool RequestBook::tripStarted(int id, const std::string& carrierKey,
                              const std::string& carrierName,
                              const std::string& destKey,
                              const std::string& destName, int qty,
                              unsigned long round) {
    Request* r = findMut(id);
    if (r == 0 || r->state != RQ_READY || qty <= 0) {
        return false;
    }
    r->state = RQ_IN_TRANSIT;
    r->resolver = RV_HAUL;
    r->reason = RR_ON_THE_WAY;
    r->reasonA = qty;
    r->carrierKey = carrierKey;
    r->carrierName = carrierName;
    r->destKey = destKey;
    r->destName = destName;
    r->inTransitQty = qty;
    r->plannedQty = 0;
    r->stateRound = round;
    return true;
}

bool RequestBook::tripDelivered(int id, int qty, unsigned long round) {
    Request* r = findMut(id);
    if (r == 0 || r->state != RQ_IN_TRANSIT) {
        return false;
    }
    r->deliveredQty += qty > 0 ? qty : 0;
    r->inTransitQty = 0;
    r->failures = 0;
    r->state = RQ_OPEN;
    r->reason = RR_RETRY_LATER;
    r->reasonA = static_cast<int>(cfg_.settleRounds);
    r->retryAtRound = round + cfg_.settleRounds;
    r->carrierKey.clear();
    r->carrierName.clear();
    r->stateRound = round;
    return true;
}

bool RequestBook::tripFailed(int id, unsigned long round) {
    for (std::size_t i = 0; i < open_.size(); ++i) {
        Request& r = open_[i];
        if (r.id != id) {
            continue;
        }
        if (r.state != RQ_IN_TRANSIT) {
            return false;
        }
        ++r.failures;
        r.inTransitQty = 0;
        r.carrierKey.clear();
        r.carrierName.clear();
        if (r.failures >= cfg_.maxTripFailures) {
            blockedUntil_[requestKey(r.ownerKey, r.itemKey)] =
                round + cfg_.impossibleRounds;
            endAt(i, RQ_IMPOSSIBLE, RR_TRIP_FAILED, r.failures, round);
            return true;
        }
        r.state = RQ_OPEN;
        r.reason = RR_RETRY_LATER;
        r.reasonA = static_cast<int>(cfg_.failRetryRounds);
        r.retryAtRound = round + cfg_.failRetryRounds;
        r.stateRound = round;
        return false;
    }
    return false;
}

bool RequestBook::tripReleased(int id, unsigned long round) {
    Request* r = findMut(id);
    if (r == 0 || r->state != RQ_IN_TRANSIT) {
        return false;
    }
    r->inTransitQty = 0;
    r->carrierKey.clear();
    r->carrierName.clear();
    r->state = RQ_OPEN;
    r->reason = RR_NONE;
    r->reasonA = 0;
    r->stateRound = round;
    return true;
}

void RequestBook::cancelAll(int reason, unsigned long round) {
    while (!open_.empty()) {
        endAt(open_.size() - 1, RQ_CANCELLED, reason, 0, round);
    }
}

void RequestBook::clear() {
    open_.clear();
    ended_.clear();
    blockedUntil_.clear();
    endedTotal_ = 0;
}

int RequestBook::countState(int state) const {
    int n = 0;
    for (std::size_t i = 0; i < open_.size(); ++i) {
        if (open_[i].state == state) {
            ++n;
        }
    }
    return n;
}

int RequestBook::needsYouCount(bool criticalOnly) const {
    int n = 0;
    for (std::size_t i = 0; i < open_.size(); ++i) {
        if (open_[i].state == RQ_NEEDS_YOU
            && (!criticalOnly || open_[i].priority >= RQ_PRIORITY_CRITICAL)) {
            ++n;
        }
    }
    return n;
}

const char* requestStateName(int state) {
    switch (state) {
        case RQ_OPEN:            return "open";
        case RQ_WAITING_STORAGE: return "in-storage";
        case RQ_READY:           return "ready";
        case RQ_IN_TRANSIT:      return "in-transit";
        case RQ_WAITING_CRAFT:   return "waiting-craft";
        case RQ_WAITING_GATHER:  return "waiting-gather";
        case RQ_NEEDS_YOU:       return "needs-you";
        case RQ_DELIVERED:       return "delivered";
        case RQ_CANCELLED:       return "cancelled";
        case RQ_IMPOSSIBLE:      return "impossible";
        default:                 return "?";
    }
}

const char* requestResolverName(int resolver) {
    switch (resolver) {
        case RV_NONE:    return "none";
        case RV_STORAGE: return "storage";
        case RV_HAUL:    return "haul";
        case RV_CRAFT:   return "craft";
        case RV_GATHER:  return "gather";
        case RV_PLAYER:  return "player";
        default:         return "?";
    }
}

const char* requestReasonName(int reason) {
    switch (reason) {
        case RR_NONE:               return "none";
        case RR_NEED_MET:           return "need-met";
        case RR_IN_STORAGE:         return "in-storage";
        case RR_SOURCE_FOUND:       return "source-found";
        case RR_CARRIERS_BUSY:      return "carriers-busy";
        case RR_NO_CARRIER:         return "no-carrier";
        case RR_NO_STORAGE_ROOM:    return "no-storage-room";
        case RR_WAITING_APPROVAL:   return "waiting-approval";
        case RR_ON_THE_WAY:         return "on-the-way";
        case RR_PRODUCER_WORKING:   return "producer-working";
        case RR_PRODUCER_STARVED:   return "producer-starved";
        case RR_PRODUCER_UNSTAFFED: return "producer-unstaffed";
        case RR_NOBODY_MAKES_IT:    return "nobody-makes-it";
        case RR_RETRY_LATER:        return "retry-later";
        case RR_CYCLE:              return "cycle";
        case RR_OWNER_GONE:         return "owner-gone";
        case RR_TRIP_FAILED:        return "trip-failed";
        case RR_TURNED_OFF:         return "turned-off";
        case RR_REFUSED:            return "refused";
        case RR_STUCK_IN_STORAGE:   return "stuck-in-storage";
        case RR_GAVE_WAY:           return "gave-way";
        default:                    return "?";
    }
}

} // namespace domain
} // namespace ls
