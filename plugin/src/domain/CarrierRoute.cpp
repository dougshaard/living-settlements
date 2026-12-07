// Living Settlements -- domain/CarrierRoute.cpp
// See CarrierRoute.h. Pure. ASCII only.
#include "domain/CarrierRoute.h"

#include <cmath>

namespace ls {
namespace domain {

namespace {

double dist(double ax, double ay, double az,
            double bx, double by, double bz) {
    const double dx = ax - bx, dy = ay - by, dz = az - bz;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

int findStop(const std::vector<RouteStop>& stops, bool pickup,
             const std::string& key) {
    for (std::size_t i = 0; i < stops.size(); ++i) {
        if (stops[i].pickup == pickup && stops[i].key == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// How many stops the route would have with this job added.
int stopsWith(const std::vector<RouteStop>& stops, const RouteJob& j) {
    int n = static_cast<int>(stops.size());
    if (!j.onBoard && findStop(stops, true, j.pickKey) < 0) {
        ++n;
    }
    if (findStop(stops, false, j.dropKey) < 0) {
        ++n;
    }
    return n;
}

void addJob(std::vector<RouteStop>& stops, const RouteJob& j, int index) {
    if (!j.onBoard) {
        int at = findStop(stops, true, j.pickKey);
        if (at < 0) {
            RouteStop s;
            s.pickup = true;
            s.key = j.pickKey;
            s.x = j.px; s.y = j.py; s.z = j.pz;
            stops.push_back(s);
            at = static_cast<int>(stops.size()) - 1;
        }
        stops[static_cast<std::size_t>(at)].jobs.push_back(index);
    }
    int at = findStop(stops, false, j.dropKey);
    if (at < 0) {
        RouteStop s;
        s.pickup = false;
        s.key = j.dropKey;
        s.x = j.dx; s.y = j.dy; s.z = j.dz;
        stops.push_back(s);
        at = static_cast<int>(stops.size()) - 1;
    }
    stops[static_cast<std::size_t>(at)].jobs.push_back(index);
}

// Where a job starts: where it is picked up, or where it is dropped when
// the carrier already has it.
void startOf(const RouteJob& j, double& x, double& y, double& z) {
    if (j.onBoard) {
        x = j.dx; y = j.dy; z = j.dz;
    } else {
        x = j.px; y = j.py; z = j.pz;
    }
}

// The distance from where the job starts to the nearest place the route
// already goes to (0 when it shares a place with it).
double attachDistance(const std::vector<RouteStop>& stops, const RouteJob& j,
                      double cx, double cy, double cz, bool seed) {
    double sx, sy, sz;
    startOf(j, sx, sy, sz);
    if (seed) {
        return dist(sx, sy, sz, cx, cy, cz);
    }
    if ((!j.onBoard && findStop(stops, true, j.pickKey) >= 0)
        || findStop(stops, false, j.dropKey) >= 0) {
        return 0.0;
    }
    double best = -1.0;
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const double d = dist(sx, sy, sz, stops[i].x, stops[i].y, stops[i].z);
        if (best < 0.0 || d < best) {
            best = d;
        }
    }
    return best < 0.0 ? dist(sx, sy, sz, cx, cy, cz) : best;
}

} // namespace

bool routeOrderValid(const std::vector<RouteStop>& stops,
                     const std::vector<RouteJob>& pool) {
    for (std::size_t i = 0; i < stops.size(); ++i) {
        if (stops[i].pickup) {
            continue;
        }
        for (std::size_t k = 0; k < stops[i].jobs.size(); ++k) {
            const int j = stops[i].jobs[k];
            if (j < 0 || static_cast<std::size_t>(j) >= pool.size()) {
                return false;
            }
            if (pool[static_cast<std::size_t>(j)].onBoard) {
                continue;
            }
            bool picked = false;
            for (std::size_t p = 0; p < i && !picked; ++p) {
                if (!stops[p].pickup) {
                    continue;
                }
                for (std::size_t q = 0; q < stops[p].jobs.size(); ++q) {
                    if (stops[p].jobs[q] == j) {
                        picked = true;
                        break;
                    }
                }
            }
            if (!picked) {
                return false;
            }
        }
    }
    return true;
}

double routeLength(double cx, double cy, double cz,
                   const std::vector<RouteStop>& stops) {
    double len = 0.0;
    double x = cx, y = cy, z = cz;
    for (std::size_t i = 0; i < stops.size(); ++i) {
        len += dist(x, y, z, stops[i].x, stops[i].y, stops[i].z);
        x = stops[i].x; y = stops[i].y; z = stops[i].z;
    }
    return len;
}

RoutePlan buildRoute(double cx, double cy, double cz,
                     const std::vector<RouteJob>& pool,
                     const RouteLimits& limits) {
    RoutePlan plan;
    plan.units.assign(pool.size(), 0);
    std::vector<RouteStop> stops;
    std::vector<bool> out(pool.size(), false);   // taken, or cannot be
    double freeWeight = limits.freeWeight;
    int taken = 0;

    // ---- 1. Which jobs. What is on board first (it is already carried);
    // then the most urgent, the nearest of those; then the ones that start
    // near where the route already goes. ----
    for (;;) {
        if (taken >= limits.maxJobs) {
            break;
        }
        int best = -1;
        double bestD = 0.0;
        for (std::size_t i = 0; i < pool.size(); ++i) {
            if (out[i] || pool[i].units <= 0) {
                continue;
            }
            const RouteJob& j = pool[i];
            const double d = attachDistance(stops, j, cx, cy, cz,
                                            stops.empty());
            bool better;
            if (best < 0) {
                better = true;
            } else {
                const RouteJob& b = pool[static_cast<std::size_t>(best)];
                if (j.onBoard != b.onBoard) {
                    better = j.onBoard;
                } else if (j.priority != b.priority) {
                    better = j.priority > b.priority;
                } else {
                    better = d < bestD;
                }
            }
            if (better) {
                best = static_cast<int>(i);
                bestD = d;
            }
        }
        if (best < 0) {
            break;
        }
        const std::size_t bi = static_cast<std::size_t>(best);
        out[bi] = true;
        const RouteJob& j = pool[bi];
        // Far from everything the route does: another carrier's. (What is
        // on board always goes: it has to be put down somewhere.)
        if (!stops.empty() && !j.onBoard && bestD > ROUTE_JOIN_UNITS) {
            continue;
        }
        if (stopsWith(stops, j) > limits.maxStops) {
            continue;
        }
        int units = j.units;
        if (!j.onBoard && freeWeight >= 0.0 && j.unitWeight > 0.0) {
            // (Compared as doubles: a weight close to zero must not
            // overflow the int.)
            const double fitD = freeWeight / j.unitWeight;
            if (fitD < 1.0) {
                continue;
            }
            if (fitD < static_cast<double>(units)) {
                units = static_cast<int>(fitD);
            }
            freeWeight -= j.unitWeight * static_cast<double>(units);
        }
        plan.units[bi] = units;
        addJob(stops, j, best);
        ++taken;
    }
    if (stops.empty()) {
        return plan;
    }

    // ---- 2. The order: the nearest stop that may be visited now. A drop
    // may be visited when everything it receives was picked up. ----
    std::vector<RouteStop> order;
    {
        std::vector<bool> used(stops.size(), false);
        std::vector<bool> picked(pool.size(), false);
        for (std::size_t i = 0; i < pool.size(); ++i) {
            picked[i] = pool[i].onBoard;
        }
        double x = cx, y = cy, z = cz;
        for (std::size_t n = 0; n < stops.size(); ++n) {
            int best = -1;
            double bestD = 0.0;
            for (std::size_t i = 0; i < stops.size(); ++i) {
                if (used[i]) {
                    continue;
                }
                if (!stops[i].pickup) {
                    bool ready = true;
                    for (std::size_t k = 0; k < stops[i].jobs.size(); ++k) {
                        if (!picked[static_cast<std::size_t>(
                                stops[i].jobs[k])]) {
                            ready = false;
                            break;
                        }
                    }
                    if (!ready) {
                        continue;
                    }
                }
                const double d = dist(x, y, z, stops[i].x, stops[i].y,
                                      stops[i].z);
                // The same distance: the pickup first.
                if (best < 0 || d < bestD
                    || (d == bestD && stops[i].pickup
                        && !stops[static_cast<std::size_t>(best)].pickup)) {
                    best = static_cast<int>(i);
                    bestD = d;
                }
            }
            if (best < 0) {
                break;   // cannot happen: a pickup is always ready
            }
            const std::size_t bi = static_cast<std::size_t>(best);
            used[bi] = true;
            if (stops[bi].pickup) {
                for (std::size_t k = 0; k < stops[bi].jobs.size(); ++k) {
                    picked[static_cast<std::size_t>(stops[bi].jobs[k])] = true;
                }
            }
            order.push_back(stops[bi]);
            x = stops[bi].x; y = stops[bi].y; z = stops[bi].z;
        }
    }

    // ---- 3. Shorter: move one stop to another place of the order while
    // that shortens the walk and every job is still picked up before it is
    // dropped. ----
    double len = routeLength(cx, cy, cz, order);
    for (int pass = 0; pass < 20; ++pass) {
        bool improved = false;
        for (std::size_t from = 0; from < order.size(); ++from) {
            for (std::size_t to = 0; to < order.size(); ++to) {
                if (to == from) {
                    continue;
                }
                std::vector<RouteStop> trial = order;
                const RouteStop moved = trial[from];
                trial.erase(trial.begin() + static_cast<std::ptrdiff_t>(from));
                trial.insert(trial.begin() + static_cast<std::ptrdiff_t>(to),
                             moved);
                const double tl = routeLength(cx, cy, cz, trial);
                if (tl + 1.0e-6 < len && routeOrderValid(trial, pool)) {
                    order = trial;
                    len = tl;
                    improved = true;
                }
            }
        }
        if (!improved) {
            break;
        }
    }
    plan.stops = order;
    plan.length = len;
    return plan;
}

} // namespace domain
} // namespace ls
