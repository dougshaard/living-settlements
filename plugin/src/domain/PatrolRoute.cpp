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

void setGoal(SquadState& st, int goal, const RoutePoint& place) {
    st.goal = goal;
    st.place = place;
    st.dwell = 0;
    st.walked = 0;
    ++st.serial;
}

} // namespace

double groundDist2(const RoutePoint& a, const RoutePoint& b) {
    const double dx = a.x - b.x;
    const double dz = a.z - b.z;
    return dx * dx + dz * dz;
}

int addPlace(std::vector<RoutePoint>& places, const RoutePoint& spot) {
    const double merge2 = PATROL_MERGE * PATROL_MERGE;
    for (size_t i = 0; i < places.size(); ++i) {
        if (groundDist2(places[i], spot) <= merge2) {
            return static_cast<int>(i);
        }
    }
    if (static_cast<int>(places.size()) >= PATROL_MAX_PLACES) {
        return -1;
    }
    places.push_back(spot);
    return static_cast<int>(places.size()) - 1;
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

RoutePoint standPoint(const RoutePoint& place, double cx, double cz,
                      int visit, int ordinal, int guards, double standoff) {
    if (guards < 1) {
        guards = 1;
    }
    if (ordinal < 0) {
        ordinal = 0;
    }
    if (ordinal >= guards) {
        ordinal = guards - 1;
    }
    // The side: first the one facing the centre of the base, then 120
    // degrees on at each visit. A place at the very centre has no "facing".
    const double dx = cx - place.x;
    const double dz = cz - place.z;
    double angle = 0.0;
    if (dx * dx + dz * dz > 1e-9) {
        angle = std::atan2(dz, dx);
    }
    int side = visit % 3;
    if (side < 0) {
        side += 3;
    }
    angle += side * (2.0 * PI / 3.0);
    // The spot in the formation: rows of PATROL_ROW, centred on the side.
    const int row = ordinal / PATROL_ROW;
    const int col = ordinal % PATROL_ROW;
    int inRow = guards - row * PATROL_ROW;
    if (inRow > PATROL_ROW) {
        inRow = PATROL_ROW;
    }
    if (inRow < 1) {
        inRow = 1;
    }
    const double lateral = (col - (inRow - 1) / 2.0) * PATROL_SPACING;
    const double away = standoff + row * PATROL_SPACING;
    const double ca = std::cos(angle);
    const double sa = std::sin(angle);
    return RoutePoint(place.x + ca * away - sa * lateral, place.y,
                      place.z + sa * away + ca * lateral);
}

bool squadArrived(int present, int arrived) {
    return present > 0 && arrived * 2 >= present;
}

double standoffOf(int goal) {
    return (goal == GOAL_ALARM || goal == GOAL_ENEMY)
               ? PATROL_ALARM_STANDOFF : PATROL_STANDOFF;
}

bool downIsAlarm(unsigned long roundsDown) {
    return roundsDown <= static_cast<unsigned long>(PATROL_DOWN_ROUNDS);
}

int advanceSquad(SquadState& st, const std::vector<RoutePoint>& places,
                 const std::vector<RoutePoint>& alarms,
                 const RoutePoint& centre, const RoutePoint& squadAt,
                 int present, int arrived) {
    if (present <= 0) {
        return SQUAD_KEEP;      // nobody to move
    }
    const double merge2 = PATROL_MERGE * PATROL_MERGE;

    // Somebody of the group in trouble comes before everything.
    if (!alarms.empty()) {
        if (st.goal == GOAL_ALARM) {
            // The same trouble (the person moves while fighting): follow it.
            const int k = nearestPlace(alarms, st.place);
            if (groundDist2(alarms[k], st.place) <= merge2) {
                st.place = alarms[k];
                return SQUAD_KEEP;
            }
        }
        setGoal(st, GOAL_ALARM, alarms[nearestPlace(alarms, squadAt)]);
        return SQUAD_ALARM;
    }

    // Nobody of the group working anywhere: the centre of the base.
    if (places.empty()) {
        if (st.goal == GOAL_HOME) {
            st.place = centre;
            return SQUAD_KEEP;
        }
        setGoal(st, GOAL_HOME, centre);
        return SQUAD_HOME;
    }

    const int n = static_cast<int>(places.size());
    if (st.goal != GOAL_PLACE) {
        const int change = st.goal == GOAL_NONE ? SQUAD_START
                                                : SQUAD_BACK_TO_ROUND;
        setGoal(st, GOAL_PLACE, places[nearestPlace(places, squadAt)]);
        return change;
    }

    // Watching a place, or on the way to it.
    const int at = nearestPlace(places, st.place);
    if (groundDist2(places[at], st.place) > merge2) {
        setGoal(st, GOAL_PLACE, places[at]);    // the nearest one left
        return SQUAD_PLACE_GONE;
    }
    st.place = places[at];
    int change = SQUAD_KEEP;
    if (squadArrived(present, arrived)) {
        st.walked = 0;
        if (++st.dwell <= PATROL_DWELL_ROUNDS) {
            return SQUAD_KEEP;
        }
        change = n == 1 ? SQUAD_OTHER_SIDE : SQUAD_NEXT_PLACE;
    } else {
        if (++st.walked < PATROL_WALK_ROUNDS) {
            return SQUAD_KEEP;
        }
        change = SQUAD_NOT_ARRIVED;
    }
    const int next = (at + 1) % n;
    ++st.visit;
    if (next == 0 && n % 3 == 0) {
        // The sides are three: with three or six places every place would
        // be seen from the same side for ever. One more at each lap.
        ++st.visit;
    }
    setGoal(st, GOAL_PLACE, places[next]);
    return change;
}

namespace {

struct ByXZ {
    bool operator()(const RoutePoint& a, const RoutePoint& b) const {
        if (a.x != b.x) {
            return a.x < b.x;
        }
        if (a.z != b.z) {
            return a.z < b.z;
        }
        return a.y < b.y;
    }
};

} // namespace

std::vector<RoutePoint> spreadPlaces(const std::vector<RoutePoint>& spots,
                                     int maxPlaces) {
    std::vector<RoutePoint> out;
    if (maxPlaces <= 0 || spots.empty()) {
        return out;
    }
    std::vector<RoutePoint> sorted(spots);
    std::sort(sorted.begin(), sorted.end(), ByXZ());
    double merge = PATROL_MERGE;
    for (int tries = 0; tries < 24; ++tries) {
        out.clear();
        bool fits = true;
        const double merge2 = merge * merge;
        for (size_t i = 0; i < sorted.size() && fits; ++i) {
            bool had = false;
            for (size_t k = 0; k < out.size() && !had; ++k) {
                had = groundDist2(out[k], sorted[i]) <= merge2;
            }
            if (had) {
                continue;
            }
            if (static_cast<int>(out.size()) >= maxPlaces) {
                fits = false;
            } else {
                out.push_back(sorted[i]);
            }
        }
        if (fits) {
            return out;
        }
        merge *= 1.3;
    }
    return out;     // the first maxPlaces of the last try
}

int advanceSquad(SquadState& st, const std::vector<RoutePoint>& places,
                 const std::vector<RoutePoint>& alarms,
                 const std::vector<RoutePoint>& enemies,
                 const RoutePoint& centre, const RoutePoint& squadAt,
                 int present, int arrived) {
    if (present <= 0) {
        return SQUAD_KEEP;      // nobody to move
    }
    if (!enemies.empty()) {
        if (st.goal == GOAL_ENEMY) {
            // The same enemy (it moves): follow it.
            const int k = nearestPlace(enemies, st.place);
            if (groundDist2(enemies[k], st.place)
                    <= PATROL_MERGE * PATROL_MERGE) {
                st.place = enemies[k];
                return SQUAD_KEEP;
            }
        }
        setGoal(st, GOAL_ENEMY, enemies[nearestPlace(enemies, squadAt)]);
        return SQUAD_ENEMY;
    }
    return advanceSquad(st, places, alarms, centre, squadAt, present, arrived);
}

} // namespace domain
} // namespace ls
