// Living Settlements -- features/Logistics.h
// Logistics as requests (ADR-040). The tick reads the base, keeps the request
// book (domain/Requests) and runs the trips. The menu reads only the view
// published here: the GUI never reads the world.
#ifndef LS_FEATURES_LOGISTICS_H
#define LS_FEATURES_LOGISTICS_H

#include <kenshi/util/hand.h>

#include <string>
#include <vector>

class GameWorld;

namespace ls {
namespace features {

// One request, as the menu shows it. state / resolver / reason are the enums
// of domain/Requests.h.
struct RequestLine {
    int         id;
    int         depth;        // 0 = nobody waits for it; 1+ = child request
    std::string owner;
    std::string item;
    int         quantity, have, ceiling;
    bool        critical;     // own priority, or inherited from who waits
    int         state, resolver, reason, reasonA;
    std::string source, dest, carrier;
    int         deliveredQty;
    RequestLine() : id(0), depth(0), quantity(0), have(0), ceiling(0),
        critical(false), state(0), resolver(0), reason(0), reasonA(0),
        deliveredQty(0) {}
};

enum CarrierStatus {
    CARRIER_FREE = 0,
    CARRIER_ON_TRIP,
    CARRIER_HAS_JOBS,     // still has jobs: only "Agindo" clears them
    CARRIER_SELECTED,     // selected by the player
    CARRIER_ORDERED,      // under a direct order of the player
    CARRIER_HUNGRY,
    CARRIER_DOWN          // dead, unconscious or cannot take orders
};

struct CarrierLine {
    hand        h;
    std::string name;
    int         status;       // CarrierStatus
    std::string postName;     // "" = no post
    std::string tripItem, tripDest;
    int         tripQty;
    bool        backpack;     // wears a backpack (preferred for trips)
    CarrierLine() : status(CARRIER_FREE), tripQty(0), backpack(false) {}
};

enum NoticeKind {
    NOTICE_POST_MISSING = 0,  // a = post name
    NOTICE_OUTPUT_FULL,       // a = station name
    NOTICE_CARGO_WITH,        // a = carrier, b = item, n = units
    NOTICE_CARGO_ON_BODY,     // a = carrier, b = item, n = units
    NOTICE_HAULING_DISABLED   // the count did not match: trips are off
};

struct LogisticsNotice {
    int         kind;
    std::string a, b;
    int         n;
    LogisticsNotice() : kind(0), n(0) {}
};

struct LogisticsView {
    bool running;      // the area read the base in its last round
    bool disabled;     // conservation was violated in this session
    std::vector<RequestLine>     open;     // tree order
    std::vector<RequestLine>     ended;    // newest first
    std::vector<CarrierLine>     carriers;
    std::vector<LogisticsNotice> notices;
    int needsYou;      // critical requests nobody can fulfil
    int inTransit;
    int waitingApproval;
    unsigned int revision;
    LogisticsView() : running(false), disabled(false), needsYou(0),
        inTransit(0), waitingApproval(0), revision(0) {}
};

void logisticsTick(GameWorld* world);
// Title screen or another save: trips, reservations and requests are dropped.
void logisticsForgetWorld();
const LogisticsView& logisticsView();

} // namespace features
} // namespace ls

#endif // LS_FEATURES_LOGISTICS_H
