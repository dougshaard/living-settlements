// Living Settlements -- domain/CarrierRoute.h
// -----------------------------------------------------------------
// The route of a carrier (glossary, section 24 of the vision document:
// Rota). Owner, 2026-12-07: "vamos pensar no caxeiro viajante, vamos
// otimizar o que o carregador faz, ele nao deveria pegar apenas um item,
// pra cada situacao, ele pode pensar num caminho em que abastece todos os
// lugares e coleta. Alem de pegar itens no chao."
//
// A job is one thing to move: so many units of one item from the place it
// is picked up at to the place it is dropped at. A route is the jobs one
// carrier takes in one go and the order of the stops:
//   - a job is picked up before it is dropped;
//   - what the carrier takes never weighs more than he can still carry
//     (counted as if nothing were dropped on the way: on the safe side);
//   - the first job is the most urgent one, the nearest of those; another
//     job joins only when it starts near a place the route already goes to
//     (ROUTE_JOIN_UNITS) -- a job far away is another carrier's;
//   - the order of the stops is the shortest the search finds: nearest
//     stop first, then moving one stop at a time while that shortens the
//     walk. The exact problem (the travelling salesman with pickups and
//     deliveries) is not solved; with ten stops this is close enough.
//
// Pure (no KenshiLib). C++03. ASCII only. Distances are in units of the
// game (about 10 to the metre: see domain/PatrolRoute.h).
#ifndef LS_DOMAIN_CARRIERROUTE_H
#define LS_DOMAIN_CARRIERROUTE_H

#include <cstddef>
#include <string>
#include <vector>

namespace ls {
namespace domain {

static const int    ROUTE_MAX_JOBS   = 8;
static const int    ROUTE_MAX_STOPS  = 10;
static const double ROUTE_JOIN_UNITS = 1500.0;   // 150 m

// Bigger goes first.
enum RoutePriority {
    ROUTE_PRIO_GROUND   = 1,   // an item lying on the ground
    ROUTE_PRIO_DRAIN    = 2,   // product standing in a producer
    ROUTE_PRIO_REQUEST  = 3,   // a station asked for it; a producer stopped
                               // because it is full
    ROUTE_PRIO_CRITICAL = 4    // a station stopped for lack of it
};

struct RouteJob {
    int         priority;
    bool        onBoard;     // the carrier already has it: no pickup stop
    std::string pickKey;     // the place it is picked up at
    double      px, py, pz;
    std::string dropKey;     // the place it is dropped at
    double      dx, dy, dz;
    int         units;
    double      unitWeight;  // 0 = not known: weighs nothing here
    RouteJob() : priority(0), onBoard(false), px(0.0), py(0.0), pz(0.0),
                 dx(0.0), dy(0.0), dz(0.0), units(0), unitWeight(0.0) {}
};

struct RouteStop {
    bool             pickup;   // false = a drop
    std::string      key;
    double           x, y, z;
    std::vector<int> jobs;     // indexes into the pool
    RouteStop() : pickup(true), x(0.0), y(0.0), z(0.0) {}
};

struct RouteLimits {
    double freeWeight;   // what the carrier can still take; < 0 = no limit
    int    maxJobs;
    int    maxStops;
    RouteLimits() : freeWeight(-1.0), maxJobs(ROUTE_MAX_JOBS),
                    maxStops(ROUTE_MAX_STOPS) {}
};

struct RoutePlan {
    std::vector<int>       units;   // per job of the pool; 0 = not taken
    std::vector<RouteStop> stops;   // in the order to visit
    double                 length;  // from the carrier through every stop
    RoutePlan() : length(0.0) {}
    bool empty() const { return stops.empty(); }
};

// The route of one carrier standing at (cx, cy, cz), out of the pool.
RoutePlan buildRoute(double cx, double cy, double cz,
                     const std::vector<RouteJob>& pool,
                     const RouteLimits& limits);

// Every job of a drop stop was picked up at an earlier stop (or is on
// board).
bool routeOrderValid(const std::vector<RouteStop>& stops,
                     const std::vector<RouteJob>& pool);

double routeLength(double cx, double cy, double cz,
                   const std::vector<RouteStop>& stops);

} // namespace domain
} // namespace ls

#endif // LS_DOMAIN_CARRIERROUTE_H
