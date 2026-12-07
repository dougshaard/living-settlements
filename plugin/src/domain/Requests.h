// Living Settlements -- domain/Requests.h
// -----------------------------------------------------------------
// ADR-040: every need of the base becomes a REQUEST (owner, item, quantity,
// priority) and every request goes through the same RESOLVER chain:
//
//   in a storage (set aside for this request)
//     -> at a source a carrier can fetch from (trip to a storage)
//       -> someone makes it here (child requests for what the maker lacks)
//         -> someone gathers it here (a maker with no inputs)
//           -> "needs you" (with the reason)
//
// Rules of the ADR kept here:
//   1. Range, not number: a request carries what the owner has and its
//      ceiling; `critical` is the game's own floor (input empty).
//   2. One request, one owner: units set aside for a request are not
//      offered to another one in the same round.
//   3. A request has an end: delivered, cancelled or impossible, with the
//      reason, and it stays in a short history.
//
// Glossary (vision document, section 24): Pedido, Resolvedor, Pedido-filho,
// Precisa de voce.
//
// Pure: no KenshiLib / Ogre / Boost. C++03. ASCII only. Single thread.
// The feature (features/Logistics) builds BaseFacts from the world, calls
// sync(), and reports what happened to the trips it runs.
// -----------------------------------------------------------------
#ifndef LS_DOMAIN_REQUESTS_H
#define LS_DOMAIN_REQUESTS_H

#include <string>
#include <vector>
#include <map>
#include <set>
#include <cstddef>

namespace ls {
namespace domain {

enum RequestState {
    RQ_OPEN = 0,          // the chain has no answer yet (or is waiting to retry)
    RQ_WAITING_STORAGE,   // units are in a storage; the owner's operator fetches
    RQ_READY,             // source chosen; waits for a carrier or for a "yes"
    RQ_IN_TRANSIT,        // a carrier is on a trip for it
    RQ_WAITING_CRAFT,     // a station of the base makes it
    RQ_WAITING_GATHER,    // a station with no inputs (mine, farm) makes it
    RQ_NEEDS_YOU,         // nothing in the chain can do it
    RQ_DELIVERED,         // end
    RQ_CANCELLED,         // end
    RQ_IMPOSSIBLE         // end
};

enum RequestResolver {
    RV_NONE = 0,
    RV_STORAGE,
    RV_HAUL,
    RV_CRAFT,
    RV_GATHER,
    RV_PLAYER
};

enum RequestReason {
    RR_NONE = 0,
    RR_NEED_MET,            // end: the owner no longer asks for it
    RR_IN_STORAGE,          // a = units set aside
    RR_SOURCE_FOUND,        // a = units for the trip
    RR_CARRIERS_BUSY,       // a = units for the trip
    RR_NO_CARRIER,          // nobody has the carrier role
    RR_NO_STORAGE_ROOM,     // a source has it, no storage has room
    RR_WAITING_APPROVAL,    // the area is observing: waits for the player
    RR_ON_THE_WAY,          // a = units on the trip
    RR_PRODUCER_WORKING,
    RR_PRODUCER_STARVED,    // a = child requests
    RR_PRODUCER_UNSTAFFED,
    RR_NOBODY_MAKES_IT,
    RR_RETRY_LATER,         // a = rounds left
    RR_CYCLE,               // the maker waits for this very owner
    RR_OWNER_GONE,          // end
    RR_TRIP_FAILED,         // end: a = failed trips
    RR_TURNED_OFF,          // end: the area was turned off / the world changed
    RR_REFUSED,             // the player refused the trip (area observing)
    RR_STUCK_IN_STORAGE,    // a = units in storage; the station stays empty
    RR_GAVE_WAY             // end: the list was full and a critical need came
};

enum RequestPriority {
    RQ_PRIORITY_TOPUP = 1,
    RQ_PRIORITY_CRITICAL = 2
};

struct Request {
    int           id;
    int           parentId;      // 0 = nobody waits for this one
    std::string   ownerKey, ownerName;
    std::string   itemKey, itemName;
    int           have;          // units at the owner now
    int           ceiling;       // what the owner can hold
    int           quantity;      // ceiling - have, at least 1
    bool          critical;      // below the game's floor (input empty)
    int           priority;      // own, or the one of the request waiting for it
    int           state;         // RequestState
    int           resolver;      // RequestResolver
    int           reason;        // RequestReason
    int           reasonA;
    std::string   sourceKey, sourceName;   // where the units are / who makes it
    std::string   destKey, destName;       // storage of the trip
    std::string   carrierKey, carrierName;
    int           plannedQty;    // units of the trip being offered
    int           inTransitQty;
    int           deliveredQty;  // units this request already got delivered
    int           failures;      // failed trips in a row
    unsigned long createdRound, stateRound, retryAtRound, endedRound;
    double        x, y, z;       // the owner (camera, distance)
    bool          refused;       // the player said no to its trip (observing)
    unsigned long haveRound;     // round `have` last changed
    Request();
    bool ended() const {
        return state == RQ_DELIVERED || state == RQ_CANCELLED
            || state == RQ_IMPOSSIBLE;
    }
};

// ---- What the feature saw in the base this round ----
struct NeedFact {
    std::string ownerKey, ownerName;
    std::string itemKey, itemName;
    int         have, ceiling;
    bool        critical;
    double      x, y, z;
    NeedFact() : have(0), ceiling(0), critical(false), x(0), y(0), z(0) {}
};

struct SourceFact {            // a place that is not a storage and holds units
    std::string key, name;
    std::string itemKey;
    int         units;         // free units (trips already running excluded)
    bool        surplus;       // the place wants to get rid of them
    double      x, y, z;
    SourceFact() : units(0), surplus(false), x(0), y(0), z(0) {}
};

struct ProducerFact {          // a station that makes itemKey
    std::string key, name;
    std::string itemKey;
    int         operators;     // people working it now
    bool        starved;       // stopped for lack of an input
    bool        hasInputs;     // false = mine/farm (gather)
    ProducerFact() : operators(0), starved(false), hasInputs(false) {}
};

struct BaseFacts {
    std::vector<NeedFact>      needs;
    std::vector<SourceFact>    sources;
    std::vector<ProducerFact>  producers;
    std::map<std::string, int> inStorage;    // item -> units in storages
    std::set<std::string>      storageRoom;  // items some storage has room for
    // requestKey(owner, item) of the needs whose own station takes the item
    // straight from a carrier (glossary: Entrega direta).
    std::set<std::string>      directRoom;
    std::set<std::string>      owners;       // every station seen
    int  carriersTotal;
    int  carriersFree;
    bool complete;   // false = the reading was cut short: nothing is closed
    BaseFacts() : carriersTotal(0), carriersFree(0), complete(true) {}
};

struct RequestConfig {
    int           maxOpen;
    int           historyMax;
    int           batchMax;          // units per trip
    int           maxTripFailures;   // failed trips in a row before giving up
    unsigned long failRetryRounds;   // wait after a failed trip
    unsigned long settleRounds;      // wait after a delivery
    unsigned long impossibleRounds;  // an impossible request is not reborn before
    unsigned long stuckRounds;       // units in storage, critical owner unchanged
    RequestConfig() : maxOpen(48), historyMax(12), batchMax(5),
        maxTripFailures(3), failRetryRounds(30), settleRounds(6),
        impossibleRounds(60), stuckRounds(30) {}
};

class RequestBook {
public:
    RequestBook();
    void setConfig(const RequestConfig& cfg) { cfg_ = cfg; }
    const RequestConfig& config() const { return cfg_; }

    // Creates, updates and ends requests from what the base needs now, then
    // runs the resolver chain over every open one.
    void sync(const BaseFacts& facts, unsigned long round);

    // Open requests: higher priority first, then older first.
    const std::vector<Request>& open() const { return open_; }
    // Ended requests, newest first (short history).
    const std::vector<Request>& ended() const { return ended_; }
    unsigned long endedTotal() const { return endedTotal_; }

    const Request* find(int id) const;
    const Request* findByOwnerItem(const std::string& ownerKey,
                                   const std::string& itemKey) const;

    // Rows for a tree view: a request, then the ones it waits for.
    struct Row {
        std::size_t index;   // into open()
        int         depth;
        Row() : index(0), depth(0) {}
    };
    void tree(std::vector<Row>& out) const;

    // ---- Trip life cycle (the feature tells what happened) ----
    // The player refused the trip of this request while the area observes.
    // A refused request offers no trip and sets nothing aside for itself.
    void setRefused(int id, bool refused);
    void noteWaitingApproval(int id);
    void noteCarriersBusy(int id);
    bool tripStarted(int id, const std::string& carrierKey,
                     const std::string& carrierName,
                     const std::string& destKey, const std::string& destName,
                     int qty, unsigned long round);
    bool tripDelivered(int id, int qty, unsigned long round);
    // true when this failure ended the request (impossible).
    bool tripFailed(int id, unsigned long round);
    // The trip stopped for a reason that is nobody's fault (the player took
    // the carrier): no penalty.
    bool tripReleased(int id, unsigned long round);

    void cancelAll(int reason, unsigned long round);
    void clear();

    int countState(int state) const;
    int needsYouCount(bool criticalOnly) const;

private:
    RequestConfig        cfg_;
    std::vector<Request> open_;
    std::vector<Request> ended_;
    std::map<std::string, unsigned long> blockedUntil_;
    int           nextId_;
    unsigned long endedTotal_;

    Request* findMut(int id);
    int  indexOfKey(const std::string& key) const;
    void endAt(std::size_t index, int state, int reason, int reasonA,
               unsigned long round);
    void resolveOne(std::size_t index, const BaseFacts& facts,
                    unsigned long round,
                    std::map<std::string, int>& claimedStorage,
                    std::map<std::string, int>& claimedSource,
                    int& carriersLeft, bool& priorityChanged);
    bool isAncestor(int ancestorId, int ofId) const;
    void sortOpen();

    RequestBook(const RequestBook&);
    RequestBook& operator=(const RequestBook&);
};

std::string requestKey(const std::string& ownerKey, const std::string& itemKey);
const char* requestStateName(int state);
const char* requestResolverName(int resolver);
const char* requestReasonName(int reason);

} // namespace domain
} // namespace ls

#endif // LS_DOMAIN_REQUESTS_H
