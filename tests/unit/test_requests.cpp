// Living Settlements -- tests/unit/test_requests.cpp
// Tests of the request book (ADR-040): the resolver chain in its fixed
// order, the three rules (range, one owner, an end with a reason), child
// requests with inherited priority, and the trip life cycle.
//
//   cl /nologo /EHsc /W4 /I..\..\plugin\src ..\..\plugin\src\domain\Requests.cpp
//      test_requests.cpp
#include "domain/Requests.h"

#include <iostream>
#include <string>
#include <vector>
#include <cstddef>

using namespace ls::domain;

static int g_checks = 0;
static int g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #cond << "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; if (!((a) == (b))) { ++g_fails; \
    std::cout << "FALHA linha " << __LINE__ << ": " #a " == " #b \
              << " (obtido " << (a) << " vs " << (b) << ")\n"; } } while (0)

static NeedFact need(const std::string& owner, const std::string& item,
                     bool critical, int have = 0, int ceiling = 4) {
    NeedFact n;
    n.ownerKey = owner; n.ownerName = owner;
    n.itemKey = item; n.itemName = item;
    n.have = have; n.ceiling = ceiling; n.critical = critical;
    return n;
}

static SourceFact source(const std::string& key, const std::string& item,
                         int units, bool surplus = false, double x = 0.0) {
    SourceFact s;
    s.key = key; s.name = key; s.itemKey = item; s.units = units;
    s.surplus = surplus; s.x = x;
    return s;
}

static ProducerFact producer(const std::string& key, const std::string& item,
                             int operators, bool starved, bool hasInputs) {
    ProducerFact p;
    p.key = key; p.name = key; p.itemKey = item; p.operators = operators;
    p.starved = starved; p.hasInputs = hasInputs;
    return p;
}

static BaseFacts base() {
    BaseFacts f;
    f.carriersTotal = 1;
    f.carriersFree = 1;
    return f;
}

static void addOwners(BaseFacts& f) {
    for (std::size_t i = 0; i < f.needs.size(); ++i) {
        f.owners.insert(f.needs[i].ownerKey);
    }
}

static const Request* get(const RequestBook& b, const std::string& owner,
                          const std::string& item) {
    return b.findByOwnerItem(owner, item);
}

// ---- Entrega direta (glossary): with no storage for the item, a source is
// still a trip when the station that asked takes the item itself -- and
// only for that station. ----
static void testDirectRoom() {
    RequestBook b;
    BaseFacts f = base();
    f.needs.push_back(need("millA", "wheat", true));
    f.needs.push_back(need("millB", "wheat", true));
    addOwners(f);
    f.sources.push_back(source("chest", "wheat", 40, true));
    f.directRoom.insert(requestKey("millA", "wheat"));
    b.sync(f, 1);
    const Request* ra = get(b, "millA", "wheat");
    const Request* rb = get(b, "millB", "wheat");
    CHECK(ra != 0);
    CHECK(rb != 0);
    if (ra != 0 && rb != 0) {
        CHECK_EQ(ra->state, static_cast<int>(RQ_READY));
        CHECK_EQ(ra->reason, static_cast<int>(RR_SOURCE_FOUND));
        CHECK_EQ(rb->state, static_cast<int>(RQ_NEEDS_YOU));
        CHECK_EQ(rb->reason, static_cast<int>(RR_NO_STORAGE_ROOM));
    }
    // The station stops taking it: its request needs the player too.
    f.directRoom.clear();
    b.sync(f, 2);
    ra = get(b, "millA", "wheat");
    CHECK(ra != 0);
    if (ra != 0) {
        CHECK_EQ(ra->state, static_cast<int>(RQ_NEEDS_YOU));
        CHECK_EQ(ra->reason, static_cast<int>(RR_NO_STORAGE_ROOM));
    }
}

// ---- 1. A need becomes a request; nothing in the base -> needs you. ----
static void testNobodyMakesIt() {
    RequestBook b;
    BaseFacts f = base();
    f.needs.push_back(need("still", "water", true, 0, 4));
    addOwners(f);
    b.sync(f, 1);
    CHECK_EQ(b.open().size(), static_cast<std::size_t>(1));
    const Request* r = get(b, "still", "water");
    CHECK(r != 0);
    CHECK_EQ(r->state, static_cast<int>(RQ_NEEDS_YOU));
    CHECK_EQ(r->resolver, static_cast<int>(RV_PLAYER));
    CHECK_EQ(r->reason, static_cast<int>(RR_NOBODY_MAKES_IT));
    CHECK_EQ(r->quantity, 4);                 // range: ceiling - have
    CHECK_EQ(r->priority, static_cast<int>(RQ_PRIORITY_CRITICAL));
    CHECK_EQ(b.needsYouCount(true), 1);
    // The same need again does not create a second request.
    b.sync(f, 2);
    CHECK_EQ(b.open().size(), static_cast<std::size_t>(1));
    CHECK_EQ(get(b, "still", "water")->id, r->id);
}

// ---- 2. In a storage; units set aside are not offered twice (rule 2). ----
static void testStorageAndOneOwner() {
    RequestBook b;
    BaseFacts f = base();
    f.needs.push_back(need("farmA", "water", false, 3, 4));   // wants 1, top-up
    f.needs.push_back(need("farmB", "water", true, 0, 4));    // wants 4, critical
    f.needs.push_back(need("farmC", "water", true, 0, 4));    // wants 4, critical
    addOwners(f);
    f.inStorage["water"] = 5;
    b.sync(f, 1);
    const Request* a = get(b, "farmA", "water");
    const Request* bb = get(b, "farmB", "water");
    const Request* c = get(b, "farmC", "water");
    // Critical ones are served first, in the order they were born.
    CHECK_EQ(bb->state, static_cast<int>(RQ_WAITING_STORAGE));
    CHECK_EQ(bb->reason, static_cast<int>(RR_IN_STORAGE));
    CHECK_EQ(bb->reasonA, 4);
    CHECK_EQ(c->state, static_cast<int>(RQ_WAITING_STORAGE));
    CHECK_EQ(c->reasonA, 1);                  // only 1 unit was left
    // Nothing left for the top-up: it goes down the chain.
    CHECK_EQ(a->state, static_cast<int>(RQ_NEEDS_YOU));
    CHECK_EQ(a->reason, static_cast<int>(RR_NOBODY_MAKES_IT));
    CHECK_EQ(b.needsYouCount(true), 0);       // a top-up is not an alarm
    CHECK_EQ(b.needsYouCount(false), 1);
    // Critical first in the list.
    CHECK_EQ(b.open()[0].priority, static_cast<int>(RQ_PRIORITY_CRITICAL));
    CHECK_EQ(b.open()[2].ownerKey, std::string("farmA"));
}

// ---- 3. A source a carrier can fetch from. ----
static void testHaul() {
    RequestBook b;
    BaseFacts f = base();
    f.needs.push_back(need("oven", "flour", true));
    addOwners(f);
    f.sources.push_back(source("mill", "flour", 12));
    f.storageRoom.insert("flour");
    b.sync(f, 1);
    const Request* r = get(b, "oven", "flour");
    CHECK_EQ(r->state, static_cast<int>(RQ_READY));
    CHECK_EQ(r->resolver, static_cast<int>(RV_HAUL));
    CHECK_EQ(r->reason, static_cast<int>(RR_SOURCE_FOUND));
    CHECK_EQ(r->plannedQty, 5);               // batch
    CHECK_EQ(r->sourceKey, std::string("mill"));

    // No storage with room -> needs you, and it says where the units are.
    BaseFacts g = f;
    g.storageRoom.clear();
    b.sync(g, 2);
    r = get(b, "oven", "flour");
    CHECK_EQ(r->state, static_cast<int>(RQ_NEEDS_YOU));
    CHECK_EQ(r->reason, static_cast<int>(RR_NO_STORAGE_ROOM));
    CHECK_EQ(r->sourceName, std::string("mill"));

    // Nobody has the carrier role -> needs you.
    BaseFacts h = f;
    h.carriersTotal = 0;
    h.carriersFree = 0;
    b.sync(h, 3);
    r = get(b, "oven", "flour");
    CHECK_EQ(r->state, static_cast<int>(RQ_NEEDS_YOU));
    CHECK_EQ(r->reason, static_cast<int>(RR_NO_CARRIER));

    // Carriers exist but all are busy -> stays ready, says so.
    BaseFacts k = f;
    k.carriersFree = 0;
    b.sync(k, 4);
    r = get(b, "oven", "flour");
    CHECK_EQ(r->state, static_cast<int>(RQ_READY));
    CHECK_EQ(r->reason, static_cast<int>(RR_CARRIERS_BUSY));
}

// ---- 4. The owner is never its own source; surplus wins; one owner. ----
static void testSourceChoice() {
    RequestBook b;
    BaseFacts f = base();
    f.carriersFree = 2;
    f.needs.push_back(need("oven", "flour", true));
    addOwners(f);
    f.storageRoom.insert("flour");
    f.sources.push_back(source("oven", "flour", 50));        // itself
    b.sync(f, 1);
    CHECK_EQ(get(b, "oven", "flour")->state, static_cast<int>(RQ_NEEDS_YOU));

    f.sources.push_back(source("bigPile", "flour", 40, false));
    f.sources.push_back(source("mill", "flour", 6, true));   // surplus
    b.sync(f, 2);
    CHECK_EQ(get(b, "oven", "flour")->sourceKey, std::string("mill"));

    // Two requests for the same item: the second one does not get the units
    // the first one took (6 at the mill, 5 for the first trip, 1 left).
    f.needs.push_back(need("oven2", "flour", true));
    addOwners(f);
    b.sync(f, 3);
    const Request* r1 = get(b, "oven", "flour");
    const Request* r2 = get(b, "oven2", "flour");
    CHECK_EQ(r1->sourceKey, std::string("mill"));
    CHECK_EQ(r1->plannedQty, 5);
    CHECK_EQ(r2->sourceKey, std::string("mill"));            // surplus still wins
    CHECK_EQ(r2->plannedQty, 1);
    // A third one finds the mill empty and goes to the pile -- never to the
    // first oven, which holds 50 but asks for flour itself.
    f.needs.push_back(need("oven3", "flour", true));
    addOwners(f);
    b.sync(f, 4);
    CHECK_EQ(get(b, "oven3", "flour")->sourceKey, std::string("bigPile"));
    // Only two carriers are free: the third trip waits.
    CHECK_EQ(get(b, "oven3", "flour")->reason, static_cast<int>(RR_CARRIERS_BUSY));
}

// ---- 5. Someone makes it / gathers it. ----
static void testProducers() {
    RequestBook b;
    BaseFacts f = base();
    f.needs.push_back(need("oven", "flour", true));
    addOwners(f);
    f.producers.push_back(producer("mill", "flour", 1, false, true));
    b.sync(f, 1);
    const Request* r = get(b, "oven", "flour");
    CHECK_EQ(r->state, static_cast<int>(RQ_WAITING_CRAFT));
    CHECK_EQ(r->resolver, static_cast<int>(RV_CRAFT));
    CHECK_EQ(r->reason, static_cast<int>(RR_PRODUCER_WORKING));
    CHECK_EQ(r->sourceName, std::string("mill"));

    // Nobody works the maker.
    f.producers[0].operators = 0;
    b.sync(f, 2);
    r = get(b, "oven", "flour");
    CHECK_EQ(r->state, static_cast<int>(RQ_WAITING_CRAFT));
    CHECK_EQ(r->reason, static_cast<int>(RR_PRODUCER_UNSTAFFED));

    // A maker with no inputs is gathering (mine, farm).
    f.producers[0] = producer("well", "flour", 1, false, false);
    b.sync(f, 3);
    r = get(b, "oven", "flour");
    CHECK_EQ(r->state, static_cast<int>(RQ_WAITING_GATHER));
    CHECK_EQ(r->resolver, static_cast<int>(RV_GATHER));

    // The owner itself making the item does not count.
    f.producers[0] = producer("oven", "flour", 1, false, true);
    b.sync(f, 4);
    CHECK_EQ(get(b, "oven", "flour")->reason,
             static_cast<int>(RR_NOBODY_MAKES_IT));
}

// ---- 6. Child requests: the maker lacks something. ----
static void testChildren() {
    RequestBook b;
    BaseFacts f = base();
    f.needs.push_back(need("mill", "wheat", false, 2, 4));   // top-up by itself
    f.needs.push_back(need("oven", "flour", true));
    addOwners(f);
    f.producers.push_back(producer("mill", "flour", 1, true, true));   // starved
    f.producers.push_back(producer("farm", "wheat", 1, false, false));
    b.sync(f, 1);
    const Request* parent = get(b, "oven", "flour");
    const Request* child = get(b, "mill", "wheat");
    CHECK_EQ(parent->state, static_cast<int>(RQ_WAITING_CRAFT));
    CHECK_EQ(parent->reason, static_cast<int>(RR_PRODUCER_STARVED));
    CHECK_EQ(parent->reasonA, 1);
    CHECK_EQ(child->parentId, parent->id);
    // The child inherits the priority of who waits for it.
    CHECK_EQ(child->critical, false);
    CHECK_EQ(child->priority, static_cast<int>(RQ_PRIORITY_CRITICAL));
    CHECK_EQ(child->state, static_cast<int>(RQ_WAITING_GATHER));

    // Tree rows: parent, then child one level in.
    std::vector<RequestBook::Row> rows;
    b.tree(rows);
    CHECK_EQ(rows.size(), static_cast<std::size_t>(2));
    CHECK_EQ(b.open()[rows[0].index].id, parent->id);
    CHECK_EQ(rows[0].depth, 0);
    CHECK_EQ(b.open()[rows[1].index].id, child->id);
    CHECK_EQ(rows[1].depth, 1);

    // Once the parent is served from a storage, the child is on its own.
    f.inStorage["flour"] = 9;
    b.sync(f, 2);
    child = get(b, "mill", "wheat");
    CHECK_EQ(get(b, "oven", "flour")->state, static_cast<int>(RQ_WAITING_STORAGE));
    CHECK_EQ(child->parentId, 0);
    CHECK_EQ(child->priority, static_cast<int>(RQ_PRIORITY_TOPUP));
}

// ---- 7. A loop of makers is told to the player, it does not spin. ----
static void testCycle() {
    RequestBook b;
    BaseFacts f = base();
    f.needs.push_back(need("A", "x", true));
    f.needs.push_back(need("B", "y", true));
    addOwners(f);
    f.producers.push_back(producer("B", "x", 1, true, true));
    f.producers.push_back(producer("A", "y", 1, true, true));
    b.sync(f, 1);
    const Request* r1 = get(b, "A", "x");
    const Request* r2 = get(b, "B", "y");
    CHECK_EQ(r1->state, static_cast<int>(RQ_WAITING_CRAFT));
    CHECK_EQ(r2->parentId, r1->id);
    CHECK_EQ(r2->state, static_cast<int>(RQ_NEEDS_YOU));
    CHECK_EQ(r2->reason, static_cast<int>(RR_CYCLE));
    std::vector<RequestBook::Row> rows;
    b.tree(rows);
    CHECK_EQ(rows.size(), static_cast<std::size_t>(2));
}

// ---- 8. Trip life cycle and the ends (rule 3). ----
static void testTripAndEnds() {
    RequestBook b;
    BaseFacts f = base();
    f.needs.push_back(need("oven", "flour", true));
    addOwners(f);
    f.sources.push_back(source("mill", "flour", 12));
    f.storageRoom.insert("flour");
    b.sync(f, 1);
    const int id = get(b, "oven", "flour")->id;
    CHECK(!b.tripDelivered(id, 5, 1));        // not on a trip yet
    b.noteWaitingApproval(id);
    CHECK_EQ(b.find(id)->reason, static_cast<int>(RR_WAITING_APPROVAL));
    CHECK(b.tripStarted(id, "h1", "Ana", "chest", "Chest", 5, 1));
    CHECK(!b.tripStarted(id, "h1", "Ana", "chest", "Chest", 5, 1));  // once
    CHECK_EQ(b.find(id)->state, static_cast<int>(RQ_IN_TRANSIT));
    CHECK_EQ(b.find(id)->inTransitQty, 5);
    CHECK_EQ(b.find(id)->carrierName, std::string("Ana"));
    CHECK_EQ(b.countState(RQ_IN_TRANSIT), 1);

    // The need vanishing in the middle of a trip does not end the request.
    BaseFacts empty = base();
    empty.owners.insert("oven");
    b.sync(empty, 2);
    CHECK(b.find(id) != 0);
    CHECK_EQ(b.find(id)->state, static_cast<int>(RQ_IN_TRANSIT));

    CHECK(b.tripDelivered(id, 5, 3));
    CHECK_EQ(b.find(id)->deliveredQty, 5);
    // Delivered to a storage: now the units are there for the owner.
    BaseFacts g = f;
    g.inStorage["flour"] = 5;
    b.sync(g, 4);
    CHECK_EQ(b.find(id)->state, static_cast<int>(RQ_WAITING_STORAGE));
    // The owner fetched them: the request ends as delivered.
    b.sync(empty, 5);
    CHECK(b.find(id) == 0);
    CHECK_EQ(b.ended().size(), static_cast<std::size_t>(1));
    CHECK_EQ(b.ended()[0].state, static_cast<int>(RQ_DELIVERED));
    CHECK_EQ(b.ended()[0].reason, static_cast<int>(RR_NEED_MET));
    CHECK_EQ(b.ended()[0].reasonA, 5);
    CHECK_EQ(b.endedTotal(), 1ul);

    // After a delivery it waits a little before a second trip.
    b.sync(f, 6);
    const int id2 = get(b, "oven", "flour")->id;
    CHECK(id2 != id);
    CHECK(b.tripStarted(id2, "h1", "Ana", "chest", "Chest", 5, 6));
    CHECK(b.tripDelivered(id2, 5, 7));
    b.sync(f, 8);
    CHECK_EQ(b.find(id2)->state, static_cast<int>(RQ_OPEN));
    CHECK_EQ(b.find(id2)->reason, static_cast<int>(RR_RETRY_LATER));
    b.sync(f, 7 + b.config().settleRounds);
    CHECK_EQ(b.find(id2)->state, static_cast<int>(RQ_READY));

    // A trip released (the player took the carrier) costs nothing.
    CHECK(b.tripStarted(id2, "h1", "Ana", "chest", "Chest", 5, 20));
    CHECK(b.tripReleased(id2, 21));
    CHECK_EQ(b.find(id2)->failures, 0);
    b.sync(f, 22);
    CHECK_EQ(b.find(id2)->state, static_cast<int>(RQ_READY));

    // Three failed trips in a row: impossible, with the reason, and it is
    // not reborn at once.
    unsigned long round = 30;
    for (int i = 0; i < 3; ++i) {
        b.sync(f, round);
        CHECK_EQ(b.find(id2)->state, static_cast<int>(RQ_READY));
        CHECK(b.tripStarted(id2, "h1", "Ana", "chest", "Chest", 5, round));
        const bool ended = b.tripFailed(id2, round);
        CHECK_EQ(ended, i == 2);
        round += b.config().failRetryRounds;
    }
    CHECK(b.find(id2) == 0);
    CHECK_EQ(b.ended()[0].state, static_cast<int>(RQ_IMPOSSIBLE));
    CHECK_EQ(b.ended()[0].reason, static_cast<int>(RR_TRIP_FAILED));
    CHECK_EQ(b.ended()[0].reasonA, 3);
    b.sync(f, round);
    CHECK(get(b, "oven", "flour") == 0);      // still blocked
    b.sync(f, round + b.config().impossibleRounds);
    CHECK(get(b, "oven", "flour") != 0);      // reborn as a new request
}

// ---- 9. Owner gone, cut readings, turning off, caps. ----
static void testEndsAndCaps() {
    RequestBook b;
    BaseFacts f = base();
    f.needs.push_back(need("oven", "flour", true));
    addOwners(f);
    b.sync(f, 1);
    // A reading that was cut short closes nothing.
    BaseFacts cut = base();
    cut.complete = false;
    b.sync(cut, 2);
    CHECK_EQ(b.open().size(), static_cast<std::size_t>(1));
    // The owner is not in the base any more: cancelled.
    BaseFacts gone = base();
    b.sync(gone, 3);
    CHECK_EQ(b.open().size(), static_cast<std::size_t>(0));
    CHECK_EQ(b.ended()[0].state, static_cast<int>(RQ_CANCELLED));
    CHECK_EQ(b.ended()[0].reason, static_cast<int>(RR_OWNER_GONE));

    // Turning the area off cancels everything, with the reason.
    b.sync(f, 4);
    b.cancelAll(RR_TURNED_OFF, 5);
    CHECK_EQ(b.open().size(), static_cast<std::size_t>(0));
    CHECK_EQ(b.ended()[0].reason, static_cast<int>(RR_TURNED_OFF));

    // Caps: open list and history.
    RequestBook c;
    RequestConfig cfg;
    cfg.maxOpen = 3;
    cfg.historyMax = 2;
    c.setConfig(cfg);
    BaseFacts many = base();
    for (int i = 0; i < 6; ++i) {
        std::string owner = "st";
        owner += static_cast<char>('0' + i);
        many.needs.push_back(need(owner, "ore", true));
    }
    addOwners(many);
    c.sync(many, 1);
    CHECK_EQ(c.open().size(), static_cast<std::size_t>(3));
    c.cancelAll(RR_TURNED_OFF, 2);
    CHECK_EQ(c.ended().size(), static_cast<std::size_t>(2));
    CHECK_EQ(c.endedTotal(), 3ul);
    c.clear();
    CHECK_EQ(c.ended().size(), static_cast<std::size_t>(0));

    // A critical reading of the same need wins over the top-up one.
    RequestBook d;
    BaseFacts two = base();
    two.needs.push_back(need("oven", "flour", false, 1, 4));
    two.needs.push_back(need("oven", "flour", true, 0, 4));
    addOwners(two);
    d.sync(two, 1);
    CHECK_EQ(d.open().size(), static_cast<std::size_t>(1));
    CHECK_EQ(d.open()[0].critical, true);
    CHECK_EQ(d.open()[0].quantity, 4);

    CHECK_EQ(std::string(requestStateName(RQ_NEEDS_YOU)), std::string("needs-you"));
    CHECK_EQ(std::string(requestResolverName(RV_GATHER)), std::string("gather"));
    CHECK_EQ(std::string(requestReasonName(RR_CYCLE)), std::string("cycle"));
}

// ---- 10. Review fixes: refused trips, units stuck in storage, the cap. ----
static void testRefusedStuckAndCap() {
    // A refused request offers no trip and sets nothing aside.
    {
        RequestBook b;
        BaseFacts f = base();
        f.carriersTotal = 2;
        f.carriersFree = 2;
        f.needs.push_back(need("ovenA", "flour", true, 0, 4));
        f.needs.push_back(need("ovenB", "flour", true, 0, 4));
        addOwners(f);
        f.sources.push_back(source("mill", "flour", 5));
        f.storageRoom.insert("flour");
        b.sync(f, 1);
        const Request* a = get(b, "ovenA", "flour");
        const Request* bb = get(b, "ovenB", "flour");
        CHECK_EQ(a->state, static_cast<int>(RQ_READY));
        CHECK_EQ(a->plannedQty, 5);
        // The mill's 5 units went to the first one: nothing for the second.
        CHECK(bb->state != static_cast<int>(RQ_READY));
        b.setRefused(a->id, true);
        b.sync(f, 2);
        a = get(b, "ovenA", "flour");
        bb = get(b, "ovenB", "flour");
        CHECK_EQ(a->state, static_cast<int>(RQ_OPEN));
        CHECK_EQ(a->reason, static_cast<int>(RR_REFUSED));
        CHECK_EQ(a->plannedQty, 0);
        CHECK_EQ(bb->state, static_cast<int>(RQ_READY));
        CHECK_EQ(bb->plannedQty, 5);
        CHECK_EQ(b.needsYouCount(true), 0);     // a refusal does not nag
        // The area starts acting: the refusal no longer counts.
        b.setRefused(a->id, false);
        b.sync(f, 3);
        CHECK_EQ(get(b, "ovenA", "flour")->state, static_cast<int>(RQ_READY));
        CHECK_EQ(std::string(requestReasonName(RR_REFUSED)), std::string("refused"));
    }
    // Units in storage and a critical owner that stays empty: needs you.
    {
        RequestBook b;
        RequestConfig cfg;
        cfg.stuckRounds = 10;
        b.setConfig(cfg);
        BaseFacts f = base();
        f.needs.push_back(need("oven", "flour", true, 0, 4));
        addOwners(f);
        f.inStorage["flour"] = 3;
        b.sync(f, 1);
        CHECK_EQ(get(b, "oven", "flour")->state, static_cast<int>(RQ_WAITING_STORAGE));
        b.sync(f, 10);
        CHECK_EQ(get(b, "oven", "flour")->state, static_cast<int>(RQ_WAITING_STORAGE));
        b.sync(f, 11);
        const Request* r = get(b, "oven", "flour");
        CHECK_EQ(r->state, static_cast<int>(RQ_NEEDS_YOU));
        CHECK_EQ(r->reason, static_cast<int>(RR_STUCK_IN_STORAGE));
        CHECK_EQ(r->reasonA, 3);
        CHECK_EQ(b.needsYouCount(true), 1);
        // The owner got something: the clock starts again.
        f.needs[0].have = 1;
        b.sync(f, 12);
        CHECK_EQ(get(b, "oven", "flour")->state, static_cast<int>(RQ_WAITING_STORAGE));
        // A top-up never becomes "needs you" for this.
        RequestBook t;
        t.setConfig(cfg);
        BaseFacts g = base();
        g.needs.push_back(need("farm", "water", false, 3, 4));
        addOwners(g);
        g.inStorage["water"] = 3;
        t.sync(g, 1);
        t.sync(g, 50);
        CHECK_EQ(get(t, "farm", "water")->state, static_cast<int>(RQ_WAITING_STORAGE));
    }
    // The list is full: a critical need takes the place of the newest top-up.
    {
        RequestBook b;
        RequestConfig cfg;
        cfg.maxOpen = 2;
        b.setConfig(cfg);
        BaseFacts f = base();
        f.needs.push_back(need("farmA", "water", false, 3, 4));
        f.needs.push_back(need("farmB", "water", false, 3, 4));
        addOwners(f);
        b.sync(f, 1);
        CHECK_EQ(b.open().size(), static_cast<std::size_t>(2));
        const int idA = get(b, "farmA", "water")->id;
        // A third top-up waits outside.
        f.needs.push_back(need("farmC", "water", false, 3, 4));
        addOwners(f);
        b.sync(f, 2);
        CHECK_EQ(b.open().size(), static_cast<std::size_t>(2));
        CHECK(get(b, "farmC", "water") == 0);
        // A critical one does not.
        f.needs.push_back(need("still", "water", true, 0, 4));
        addOwners(f);
        b.sync(f, 3);
        CHECK_EQ(b.open().size(), static_cast<std::size_t>(2));
        CHECK(get(b, "still", "water") != 0);
        CHECK(get(b, "farmA", "water") != 0);
        CHECK_EQ(get(b, "farmA", "water")->id, idA);
        CHECK(get(b, "farmB", "water") == 0);
        CHECK(!b.ended().empty());
        CHECK_EQ(b.ended()[0].state, static_cast<int>(RQ_CANCELLED));
        CHECK_EQ(b.ended()[0].reason, static_cast<int>(RR_GAVE_WAY));
        // A second critical one takes the last top-up; after that the list
        // holds only critical requests and nobody gives way.
        f.needs.push_back(need("oven", "flour", true, 0, 4));
        addOwners(f);
        b.sync(f, 4);
        CHECK(get(b, "oven", "flour") != 0);
        CHECK(get(b, "farmA", "water") == 0);
        f.needs.push_back(need("forge", "iron", true, 0, 4));
        addOwners(f);
        b.sync(f, 5);
        CHECK_EQ(b.open().size(), static_cast<std::size_t>(2));
        CHECK(get(b, "forge", "iron") == 0);
        CHECK(get(b, "still", "water") != 0);
    }
}

int main() {
    testNobodyMakesIt();
    testStorageAndOneOwner();
    testHaul();
    testSourceChoice();
    testProducers();
    testChildren();
    testCycle();
    testTripAndEnds();
    testEndsAndCaps();
    testRefusedStuckAndCap();
    testDirectRoom();
    std::cout << "test_requests: " << g_checks << " verificacoes, "
              << g_fails << " falha(s)\n";
    return g_fails == 0 ? 0 : 1;
}
