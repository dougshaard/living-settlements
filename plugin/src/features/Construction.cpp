// Living Settlements -- features/Construction.cpp
// ASCII only. Writes ONLY through adapters/OrderEmitter, behind the fence.
//
// API (KenshiLib 0.5.1, Include/kenshi):
//   JOB_BUILDER                         Enums.h:404 (TaskType 125; the game's
//                                       executable names it "Engineer")
//   STAT_ENGINEERING                    Enums.h:653
//   Character::addJob (through the emitter, as Medics does for JOB_MEDIC:
//     no subject, the position of the person)
//   Character::getPermajobCount :419 / getPermajob :417 / getPermajobName :416
//   CharStats::getStat                  (Staffing)
//   Building::getBuildState / ConstructionState::isComplete (BuildingKey.h)
//
// NOT proven in the game before this step: that a permanent JOB_BUILDER with
// no subject makes the person build the sites of the base. The log says
// what the game kept in the job list after every add (name and number), and
// the feature gives up on a person the game refused twice.
#include "features/Construction.h"
#include "core/Diagnostics.h"
#include "core/Territory.h"
#include "core/JobLedger.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"
#include "core/Proposals.h"
#include "core/RunSwitches.h"
#include "core/SaveState.h"
#include "adapters/BuildingKey.h"
#include "adapters/OrderEmitter.h"
#include "domain/HousePolicy.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/CharStats.h>
#include <kenshi/MedicalSystem.h>
#include <kenshi/Town.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <ogre/OgreVector3.h>

#include <cstdint>
#include <cstdlib>   // free()
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace ls {
namespace features {

namespace {

static const uint32_t BUILD_MAX_CHARS = 512;
static const int      BUILD_MAX_SLOTS = 64;      // job slots read per person
static const size_t   BUILD_MAX_SITES = 64;
static const int      BUILD_MAX_WRITES = 12;     // adds + removals per round
                                               // (4 until 0.7.3)
static const int      BUILD_NO_SITE_ROUNDS = 3;  // rounds without a site before
                                                 // the extra builders go
static const int      BUILD_MAX_TRIES = 2;       // adds the game may refuse
static const float    BUILD_REST_WOUND = 0.15f;  // same threshold as Staffing

ConstructionView g_view;
int  g_noSiteRounds = 0;
std::map<std::string, int> g_refused;   // person -> adds the game refused
std::set<std::string> g_plannedNow;     // people proposed as builders this round
std::string g_logged;

struct Person {
    Character*  c;
    std::string handKey;
    bool        builder;      // has the builder job now
    bool        mayWork;      // resident whose role allows Trabalho
    bool        ofBuildersHouse;
    bool        floating;     // lives in no work house
    int         jobs;         // permanent jobs now
    int         modJobs;      // of those, given by the mod
    bool        selected;
    bool        resting;
    int         skill;
    double      dist2;        // to the nearest site
    Person() : c(0), builder(false), mayWork(false), ofBuildersHouse(false),
               floating(false), jobs(0), modJobs(0), selected(false),
               resting(false), skill(-1), dist2(0.0) {}
};

bool eligible(Character* c) {
    return c != 0 && c->isAnimal() == 0 && !c->isDead() && !c->isUnconcious()
        && c->canTakePlayerOrdersAtThisTime();
}

bool hasBuilderSlot(Character* c) {
    int n = c->getPermajobCount();
    if (n > BUILD_MAX_SLOTS) {
        n = BUILD_MAX_SLOTS;
    }
    for (int s = 0; s < n; ++s) {
        if (c->getPermajob(s) == JOB_BUILDER) {
            return true;
        }
    }
    return false;
}

int engineeringOf(Character* c) {
    CharStats* st = c->getStats();
    if (st == 0) {
        return -1;
    }
    return static_cast<int>(st->getStat(STAT_ENGINEERING, false));
}

// The job list of the person, as the game names it: evidence for the log.
std::string jobListOf(Character* c) {
    std::ostringstream s;
    int n = c->getPermajobCount();
    if (n > 8) {
        n = 8;
    }
    for (int i = 0; i < n; ++i) {
        s << (i > 0 ? ", " : "") << "'" << c->getPermajobName(i) << "'("
          << static_cast<int>(c->getPermajob(i)) << ")";
    }
    return n > 0 ? s.str() : std::string("nenhum");
}

// Gives the builder job. Returns the emitter's answer; after a write, the
// log says what the game kept.
adapters::EmitResult giveBuilderJob(core::CoordMode mode,
                                    const core::WriteFence& fence, Person& p,
                                    const core::Why& why, const char* reason) {
    const int before = p.c->getPermajobCount();
    const adapters::EmitResult r = adapters::emitAddPermajob(
        mode, fence, p.c, 0, JOB_BUILDER, p.c->getPosition(), why);
    if (r != adapters::EMIT_OK) {
        return r;
    }
    const int after = p.c->getPermajobCount();
    std::ostringstream s;
    s << "OBRAS: \"" << p.c->getName() << "\" (construcao=" << p.skill << ") ";
    if (after > before) {
        s << "recebeu o cargo de construtor -- " << reason
          << "; cargos agora: " << jobListOf(p.c);
        p.builder = true;
        p.jobs = after;
        ++p.modJobs;
        g_refused.erase(p.handKey);
    } else {
        const int tries = ++g_refused[p.handKey];
        s << "NAO ficou com o cargo de construtor (o jogo nao criou o cargo; "
          << "tentativa " << tries << " de " << BUILD_MAX_TRIES
          << "); cargos agora: " << jobListOf(p.c);
    }
    diag::milestone(s.str());
    return r;
}

} // namespace

const ConstructionView& constructionView() {
    return g_view;
}

bool constructionPlansFor(Character* c) {
    return c != 0 && !g_plannedNow.empty()
        && g_plannedNow.count(c->getHandle().toString()) != 0;
}

void constructionForgetWorld() {
    const unsigned int rev = g_view.revision + 1;
    g_view = ConstructionView();
    g_view.revision = rev;
    g_noSiteRounds = 0;
    g_refused.clear();
    g_plannedNow.clear();
    g_logged.clear();
}

void constructionTick(GameWorld* world) {
    g_plannedNow.clear();
    if (!core::runSwitches().orchestrator || world == 0) {
        return;
    }
    const core::CoordMode mode = core::evaluateLifecycle(world, true);
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return;
    }
    PlayerInterface* pl = world->player;
    if (pl == 0) {
        return;
    }
    const core::WriteFence fence = core::evaluateWriteFence(world);
    if (!core::writeGateOpen(mode, fence) || !fence.threadsClear) {
        return;     // the round is idempotent: it waits for a clear one
    }
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t nc = chars.size();
    if (nc > BUILD_MAX_CHARS) {
        nc = BUILD_MAX_CHARS;
    }
    Character* anchor = 0;
    for (uint32_t i = 0; i < nc; ++i) {
        if (eligible(chars[i])) {
            anchor = chars[i];
            break;
        }
    }
    if (anchor == 0) {
        return;
    }
    // The base the territory gate found this round (the reference
    // character's): the same one for every feature.
    TownBase* town = core::activeBase();
    if (town == 0) {
        return;
    }

    // ---- The sites of the base. ----
    std::vector<Ogre::Vector3> sites;
    {
        Ogre::Vector3 center = town->getPosition();
        float radius = LS_M0_RADIUS;
        const float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
        lektor<RootObject*> results;
        world->getObjectsWithinSphere(results, center, radius, BUILDING,
                                      LS_M0_MAX_RESULTS, 0);
        for (uint32_t i = 0; i < results.size()
                          && sites.size() < BUILD_MAX_SITES; ++i) {
            RootObject* o = results[i];
            if (o == 0) {
                continue;
            }
            Building* b = static_cast<Building*>(o);
            if (b->getTown() == town && !adapters::buildingComplete(b)) {
                sites.push_back(b->getPosition());
            }
        }
        if (results.stuff != 0) {
            free(results.stuff);
            results.stuff = 0;
            results.count = 0;
            results.maxSize = 0;
        }
    }
    const int nsites = static_cast<int>(sites.size());
    g_noSiteRounds = nsites > 0 ? 0 : g_noSiteRounds + 1;

    // ---- The people. ----
    // Who holds a builder job the mod gave, whatever number the game keeps
    // for it in the job list.
    std::set<std::string> modBuilders;
    // Who holds a job the mod gave for another area (medic, guard, trip).
    std::set<std::string> otherAreaJobs;
    {
        const std::vector<core::JobRecord> jobs = core::jobRecords();
        for (size_t j = 0; j < jobs.size(); ++j) {
            if (jobs[j].area != core::AREA_WORK) {
                otherAreaJobs.insert(jobs[j].worker);
            } else if (jobs[j].emitTask == static_cast<int>(JOB_BUILDER)) {
                modBuilders.insert(jobs[j].worker);
            }
        }
    }
    const hand selected = pl->selectedCharacter;
    Character* selectedChar = selected.isValid() ? selected.getCharacter() : 0;
    std::vector<Person> people;
    // Builders who cannot take orders right now (knocked out, carried): they
    // still hold the job, so the base does not recruit one more in their
    // place and end up with more builders than it wants.
    int awayBuilders = 0;
    for (uint32_t i = 0; i < nc; ++i) {
        Character* c = chars[i];
        if (!eligible(c)) {
            if (c != 0 && c->isAnimal() == 0 && !c->isDead()
                && (hasBuilderSlot(c)
                    || modBuilders.count(c->getHandle().toString()) != 0)) {
                ++awayBuilders;
            }
            continue;
        }
        Person p;
        p.c = c;
        const hand h = c->getHandle();
        p.handKey = h.toString();
        p.builder = hasBuilderSlot(c) || modBuilders.count(p.handKey) != 0;
        p.mayWork = core::mayWorkIn(c, core::AREA_WORK);
        const std::string home = core::homeOfHand(h);
        const int homeFn = core::houseFunction(home);
        p.ofBuildersHouse = p.mayWork && homeFn == domain::HOUSE_BUILDERS;
        // A person with a profession is not "anybody": the miners and the
        // refiners are not taken for construction.
        p.floating = domain::classifyWorker(home, homeFn, std::string())
                         == domain::WORKER_FLOATING
                     && core::professionOfHand(h) == domain::PROF_NONE;
        p.jobs = c->getPermajobCount();
        p.modJobs = core::modJobCountOf(h);
        p.selected = (c == selectedChar);
        MedicalSystem* med = c->getMedical();
        p.resting = med != 0
            && (med->needsFirstAidScoreTotal_fleshy
                + med->needsFirstAidScoreTotal_robot) > BUILD_REST_WOUND;
        p.skill = engineeringOf(c);
        const Ogre::Vector3 pos = c->getPosition();
        for (size_t s = 0; s < sites.size(); ++s) {
            const double dx = pos.x - sites[s].x;
            const double dy = pos.y - sites[s].y;
            const double dz = pos.z - sites[s].z;
            const double d2 = dx * dx + dy * dy + dz * dz;
            if (s == 0 || d2 < p.dist2) {
                p.dist2 = d2;
            }
        }
        people.push_back(p);
    }

    int writes = 0;

    // ---- 1) Builder jobs of the mod that no longer fit the person. ----
    {
        const std::vector<core::JobRecord> jobs = core::jobRecords();
        for (size_t j = 0; j < jobs.size() && writes < BUILD_MAX_WRITES; ++j) {
            const core::JobRecord& rec = jobs[j];
            if (rec.area != core::AREA_WORK
                || rec.emitTask != static_cast<int>(JOB_BUILDER)) {
                continue;
            }
            Person* p = 0;
            for (size_t k = 0; k < people.size(); ++k) {
                if (people[k].handKey == rec.worker) {
                    p = &people[k];
                    break;
                }
            }
            if (p == 0 || p->selected) {
                continue;
            }
            hand h;
            h.fromString(rec.worker);
            if (!core::isResidentHand(h)) {
                continue;   // out of the mod: the mod does not touch
            }
            const char* why = 0;
            if (!p->mayWork) {
                why = "o papel da pessoa nao e mais de trabalho";
            } else if (!p->floating && !p->ofBuildersHouse) {
                why = "a pessoa agora mora noutra casa de trabalho";
            } else if (!p->ofBuildersHouse && nsites == 0
                       && g_noSiteRounds >= BUILD_NO_SITE_ROUNDS) {
                why = "nao ha mais obra na base";
            }
            if (why == 0) {
                continue;
            }
            // The player's own change (role, house) or the end of the job
            // the proposal described: written also while observing.
            adapters::ApprovedWrite approved;
            if (core::takeBackJob(world, rec)) {
                ++writes;
                p->builder = hasBuilderSlot(p->c);
                p->jobs = p->c->getPermajobCount();
                if (p->modJobs > 0) {
                    --p->modJobs;
                }
                diag::milestone(std::string("OBRAS: \"") + rec.workerName
                                + "\" deixou o cargo de construtor -- " + why);
            }
        }
    }

    // ---- 2) The people of a house of Obras keep the builder job. ----
    for (size_t k = 0; k < people.size() && writes < BUILD_MAX_WRITES; ++k) {
        Person& p = people[k];
        if (!p.ofBuildersHouse || p.builder || p.selected) {
            continue;
        }
        if (p.jobs - p.modJobs > 0) {
            continue;   // has jobs the player gave: the player manages them
        }
        if (g_refused[p.handKey] >= BUILD_MAX_TRIES
            || core::isVetoed(p.c, 0, JOB_BUILDER)) {
            continue;
        }
        const adapters::EmitResult r = giveBuilderJob(
            mode, fence, p, core::Why(core::WHY_BUILDER_HOME, p.skill, nsites),
            "mora numa casa de Obras");
        if (r == adapters::EMIT_OK) {
            ++writes;
        }
    }

    // ---- 3) Sites waiting: the best idle people, the nearest first. ----
    int builders = awayBuilders;
    for (size_t k = 0; k < people.size(); ++k) {
        if (people[k].builder) {
            ++builders;
        }
    }
    const int wanted = domain::buildersWanted(nsites);
    int planned = builders;     // builders plus proposals of this round
    std::vector<bool> used(people.size(), false);
    // (planned == awayBuilders: every builder the base has is out of
    // action, so an idle person is taken even if the count is complete.)
    while (nsites > 0 && (planned < wanted || planned == awayBuilders)
           && writes < BUILD_MAX_WRITES) {
        int best = -1;
        for (size_t k = 0; k < people.size(); ++k) {
            const Person& p = people[k];
            if (used[k] || p.builder || !p.mayWork || !p.floating
                || p.jobs != 0 || p.selected || p.resting) {
                continue;
            }
            std::map<std::string, int>::const_iterator rf =
                g_refused.find(p.handKey);
            if ((rf != g_refused.end() && rf->second >= BUILD_MAX_TRIES)
                || core::isVetoed(p.c, 0, JOB_BUILDER)) {
                continue;
            }
            if (best < 0
                || domain::betterFloatingPick(
                       domain::PickCandidate(p.skill, 0, p.dist2),
                       domain::PickCandidate(people[best].skill, 0,
                                             people[best].dist2))) {
                best = static_cast<int>(k);
            }
        }
        if (best < 0) {
            break;
        }
        used[best] = true;
        Person& p = people[best];
        const adapters::EmitResult r = giveBuilderJob(
            mode, fence, p, core::Why(core::WHY_SITE_WAITING, p.skill, nsites),
            "ha obra esperando e era a pessoa livre de maior habilidade");
        if (r == adapters::EMIT_OK) {
            ++writes;
            if (p.builder) {
                ++builders;
                ++planned;
            }
        } else if (r == adapters::EMIT_PROPOSED) {
            ++planned;
            g_plannedNow.insert(p.handKey);
        }
    }

    // ---- 4) A site and nobody able to build: the best one of those at a
    //         station becomes a builder. Only when the area acts by itself.
    //         The builder job comes FIRST and the station jobs are taken
    //         back only after the game kept it: if the game refuses the job
    //         (not proven in the game yet), nobody loses a station for it.
    if (nsites > 0 && planned - awayBuilders == 0 && !adapters::isObserving()
        && writes < BUILD_MAX_WRITES) {
        int best = -1;
        for (size_t k = 0; k < people.size(); ++k) {
            const Person& p = people[k];
            if (used[k] || p.builder || !p.mayWork || !p.floating
                || p.selected || p.resting || p.modJobs <= 0
                || p.jobs != p.modJobs
                || otherAreaJobs.count(p.handKey) != 0) {
                continue;   // only people whose every job is a station job
                            // the mod gave
            }
            std::map<std::string, int>::const_iterator rf =
                g_refused.find(p.handKey);
            if ((rf != g_refused.end() && rf->second >= BUILD_MAX_TRIES)
                || core::isVetoed(p.c, 0, JOB_BUILDER)) {
                continue;
            }
            if (best < 0
                || domain::betterFloatingPick(
                       domain::PickCandidate(p.skill, 0, p.dist2),
                       domain::PickCandidate(people[best].skill, 0,
                                             people[best].dist2))) {
                best = static_cast<int>(k);
            }
        }
        if (best >= 0) {
            Person& p = people[best];
            const adapters::EmitResult r = giveBuilderJob(
                mode, fence, p,
                core::Why(core::WHY_SITE_WAITING, p.skill, nsites),
                "ha obra esperando e nao havia ninguem livre");
            if (r == adapters::EMIT_OK) {
                ++writes;
            }
            if (r == adapters::EMIT_OK && p.builder) {
                ++builders;
                const std::vector<core::JobRecord> jobs = core::jobRecords();
                int taken = 0;
                for (size_t j = 0; j < jobs.size(); ++j) {
                    if (jobs[j].worker != p.handKey
                        || jobs[j].area != core::AREA_WORK
                        || jobs[j].emitTask == static_cast<int>(JOB_BUILDER)) {
                        continue;
                    }
                    if (core::takeBackJob(world, jobs[j])) {
                        ++taken;
                        ++writes;
                    }
                }
                p.jobs = p.c->getPermajobCount();
                std::ostringstream s;
                s << "OBRAS: ninguem livre para construir -- \""
                  << p.c->getName() << "\" (construcao=" << p.skill
                  << ") virou construtor e saiu de " << taken
                  << " cargo(s) de estacao";
                diag::milestone(s.str());
            }
        }
    }

    // ---- Publish. ----
    ConstructionView v;
    v.known = true;
    v.revision = g_view.revision + 1;
    v.sites = nsites;
    v.wanted = wanted;
    v.builders = awayBuilders;
    int named = 0;
    for (size_t k = 0; k < people.size(); ++k) {
        if (!people[k].builder) {
            continue;
        }
        ++v.builders;
        if (named < 6) {
            if (named > 0) {
                v.builderNames += ", ";
            }
            v.builderNames += people[k].c->getName();
            ++named;
        }
    }
    g_view = v;

    std::ostringstream key;
    key << v.sites << "/" << v.builders << "/" << v.wanted << "/"
        << v.builderNames;
    if (key.str() != g_logged) {
        g_logged = key.str();
        std::ostringstream s;
        s << "OBRAS: " << v.sites << " obra(s) na base, " << v.builders
          << " construtor(es) com o cargo (" << (v.builderNames.empty()
                                                     ? std::string("ninguem")
                                                     : v.builderNames)
          << "), a base quer " << v.wanted;
        diag::log(s.str());
    }
}

} // namespace features
} // namespace ls
