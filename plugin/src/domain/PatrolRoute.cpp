// Living Settlements -- domain/PatrolRoute.cpp
#include "domain/PatrolRoute.h"

#include <algorithm>
#include <cmath>

namespace ls {
namespace domain {

namespace {

static const double PI = 3.14159265358979323846;

double angleOf(const RoutePoint& p, double cx, double cz) {
    return std::atan2(p.z - cz, p.x - cx);
}

struct ByAngle {
    double cx, cz;
    ByAngle(double x, double z) : cx(x), cz(z) {}
    bool operator()(const RoutePoint& a, const RoutePoint& b) const {
        const double aa = angleOf(a, cx, cz);
        const double ab = angleOf(b, cx, cz);
        if (aa != ab) {
            return aa < ab;
        }
        // Same direction: the nearer one first; then a stable last word.
        const RoutePoint c(cx, 0.0, cz);
        const double da = groundDist2(a, c);
        const double db = groundDist2(b, c);
        if (da != db) {
            return da < db;
        }
        if (a.x != b.x) {
            return a.x < b.x;
        }
        return a.z < b.z;
    }
};

} // namespace

double groundDist2(const RoutePoint& a, const RoutePoint& b) {
    const double dx = a.x - b.x;
    const double dz = a.z - b.z;
    return dx * dx + dz * dz;
}

bool addPlace(std::vector<RoutePoint>& places, const RoutePoint& spot) {
    const double merge2 = PATROL_MERGE_M * PATROL_MERGE_M;
    for (size_t i = 0; i < places.size(); ++i) {
        if (groundDist2(places[i], spot) <= merge2) {
            return false;
        }
    }
    if (static_cast<int>(places.size()) >= PATROL_MAX_PLACES) {
        return false;
    }
    places.push_back(spot);
    return true;
}

void orderAsLoop(std::vector<RoutePoint>& places, double cx, double cz) {
    std::sort(places.begin(), places.end(), ByAngle(cx, cz));
}

int nearestPlace(const std::vector<RoutePoint>& places, const RoutePoint& p) {
    int best = -1;
    double bestD2 = 0.0;
    for (size_t i = 0; i < places.size(); ++i) {
        const double d2 = groundDist2(places[i], p);
        if (best < 0 || d2 < bestD2) {
            best = static_cast<int>(i);
            bestD2 = d2;
        }
    }
    return best;
}

int nextPlace(const std::vector<RoutePoint>& places, double cx, double cz,
              const RoutePoint& from) {
    if (places.empty()) {
        return -1;
    }
    if (places.size() == 1) {
        return 0;
    }
    // The place `from` stands for is the nearest one; the next is the one
    // after it in the loop.
    const int at = nearestPlace(places, from);
    const double merge2 = PATROL_MERGE_M * PATROL_MERGE_M;
    if (groundDist2(places[at], from) <= merge2) {
        return (at + 1) % static_cast<int>(places.size());
    }
    // `from` is not one of the places (it left the route): the first place
    // whose direction comes after the direction of `from`.
    const double a = angleOf(from, cx, cz);
    for (size_t i = 0; i < places.size(); ++i) {
        if (angleOf(places[i], cx, cz) > a) {
            return static_cast<int>(i);
        }
    }
    return 0;
}

RoutePoint standPoint(const RoutePoint& place, double cx, double cz,
                      int visit) {
    double toCentre = std::atan2(cz - place.z, cx - place.x);
    if (place.x == cx && place.z == cz) {
        toCentre = 0.0;
    }
    int side = visit % 3;
    if (side < 0) {
        side += 3;
    }
    const double a = toCentre + side * (2.0 * PI / 3.0);
    return RoutePoint(place.x + PATROL_STANDOFF_M * std::cos(a), place.y,
                      place.z + PATROL_STANDOFF_M * std::sin(a));
}

int startPlace(int ordinal, int guards, int places) {
    if (places <= 0) {
        return -1;
    }
    if (guards <= 0 || ordinal < 0) {
        return 0;
    }
    return static_cast<int>(
        (static_cast<long>(ordinal) * places) / guards) % places;
}

} // namespace domain
} // namespace ls
