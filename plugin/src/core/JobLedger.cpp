// Living Settlements -- core/JobLedger.cpp
#include "core/JobLedger.h"
#include "core/SaveState.h"
#include "core/Diagnostics.h"
#include "core/LifecycleGate.h"
#include "adapters/OrderEmitter.h"

#include <kenshi/Character.h>       // getPermajobCount (:419), getPermajob (:417),
                                    // getPermajobData (:418), isDead (:614)
#include <kenshi/Tasker.h>          // Tasker::subject (:133)
#include <kenshi/RootObject.h>
#include <kenshi/RootObjectBase.h>  // getHandle (:63), getName (:32)
#include <kenshi/util/hand.h>

#include <set>
#include <sstream>
#include <vector>

namespace ls {
namespace core {

namespace {

static const int LEDGER_MAX_SLOTS = 64;       // permanent jobs read per person
static const int GRACE_ROUNDS_AFTER_LOAD = 2; // rounds without veto detection
static const int MASS_MIN = 3;                // "many at once" starts here
static const int GIVE_BACK_BUDGET = 64;       // removals per round

struct Slot {
    int         task;
    std::string subject;    // "" = none
};

std::vector<Slot> g_before;           // between ledgerBeforeAdd and AfterAdd
std::set<std::string> g_seen;         // records seen in place in this world
// Records dropped by ledgerNoteRemoving in this round: a job taken out and
// put back (the medic rebuild) gets its record back.
std::vector<JobRecord> g_removedNow;
int  g_grace = GRACE_ROUNDS_AFTER_LOAD;
bool g_giveBackAll = false;
std::vector<std::string> g_giveBackWorkers;

void readSlots(Character* c, std::vector<Slot>& out) {
    out.clear();
    int n = c->getPermajobCount();
    if (n > LEDGER_MAX_SLOTS) {
        n = LEDGER_MAX_SLOTS;
    }
    for (int s = 0; s < n; ++s) {
        Slot sl;
        sl.task = static_cast<int>(c->getPermajob(s));
        const Tasker* tk = c->getPermajobData(s);
        if (tk != 0) {
            const hand subj = tk->subject;
            if (subj.isValid()) {
                sl.subject = subj.toString();
            }
        }
        out.push_back(sl);
    }
}

// Slot of the person that holds this job; -1 = not there.
int findSlot(const std::vector<Slot>& slots, int task, const std::string& subject) {
    for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i].task == task && slots[i].subject == subject) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::string recordKey(const JobRecord& j) {
    std::ostringstream k;
    k << j.worker << "|" << j.subject << "|" << j.storedTask;
    return k.str();
}

std::string describe(const JobRecord& j) {
    std::ostringstream s;
    s << "\"" << j.workerName << "\" task=" << j.emitTask;
    if (!j.subjectName.empty()) {
        s << " em \"" << j.subjectName << "\"";
    }
    s << " (" << areaLogName(static_cast<Area>(j.area)) << ")";
    return s.str();
}

// The text of the hand as the object itself gives it (the form the features
// and the proposals use), from the text kept in a job record.
std::string canonicalSubject(const std::string& stored, bool& stillExists) {
    stillExists = true;
    if (stored.empty()) {
        return stored;
    }
    hand h;
    h.fromString(stored);
    RootObject* ro = h.getRootObject();
    if (ro == 0) {
        stillExists = false;
        return stored;
    }
    return ro->getHandle().toString();
}

bool wanted(const JobRecord& j) {
    if (g_giveBackAll) {
        return true;
    }
    for (size_t i = 0; i < g_giveBackWorkers.size(); ++i) {
        if (g_giveBackWorkers[i] == j.worker) {
            return true;
        }
    }
    return false;
}

} // namespace

void ledgerBeforeAdd(Character* worker) {
    g_before.clear();
    if (worker != 0) {
        readSlots(worker, g_before);
    }
}

void ledgerAfterAdd(int area, Character* worker, RootObject* subject,
                    TaskType emitTask) {
    if (worker == 0) {
        return;
    }
    std::vector<Slot> after;
    readSlots(worker, after);
    // The job that appeared: the first one of `after` without a match in
    // `before` (each match of `before` is used once).
    std::vector<Slot> left = g_before;
    g_before.clear();
    int found = -1;
    for (size_t i = 0; i < after.size() && found < 0; ++i) {
        const int m = findSlot(left, after[i].task, after[i].subject);
        if (m >= 0) {
            left.erase(left.begin() + m);
        } else {
            found = static_cast<int>(i);
        }
    }
    if (found < 0) {
        // Nothing appeared (the game refused it or it was there already):
        // nothing to remember.
        return;
    }
    JobRecord j;
    j.worker = worker->getHandle().toString();
    j.subject = after[found].subject;
    j.emitTask = static_cast<int>(emitTask);
    j.storedTask = after[found].task;
    j.area = area;
    j.workerName = worker->getName();
    if (subject != 0) {
        j.subjectName = subject->getName();
    }
    addJobRecord(j);
    addCounter(COUNTER_JOBS_GIVEN, 1);
    g_seen.insert(recordKey(j));
}

void ledgerNoteRemoving(Character* worker, int slot) {
    if (worker == 0 || slot < 0) {
        return;
    }
    std::vector<Slot> slots;
    readSlots(worker, slots);
    if (slot >= static_cast<int>(slots.size())) {
        return;
    }
    const std::string wkey = worker->getHandle().toString();
    std::vector<JobRecord> jobs = jobRecords();
    for (size_t i = 0; i < jobs.size(); ++i) {
        if (jobs[i].worker == wkey && jobs[i].storedTask == slots[slot].task
            && jobs[i].subject == slots[slot].subject) {
            g_seen.erase(recordKey(jobs[i]));
            if (g_removedNow.size() < 256) {
                g_removedNow.push_back(jobs[i]);
            }
            jobs.erase(jobs.begin() + i);
            replaceJobRecords(jobs);
            return;
        }
    }
}

void ledgerAfterRestore(Character* worker) {
    if (worker == 0) {
        g_before.clear();
        return;
    }
    std::vector<Slot> after;
    readSlots(worker, after);
    std::vector<Slot> left = g_before;
    g_before.clear();
    int found = -1;
    for (size_t i = 0; i < after.size() && found < 0; ++i) {
        const int m = findSlot(left, after[i].task, after[i].subject);
        if (m >= 0) {
            left.erase(left.begin() + m);
        } else {
            found = static_cast<int>(i);
        }
    }
    if (found < 0) {
        return;
    }
    const std::string wkey = worker->getHandle().toString();
    for (size_t i = 0; i < g_removedNow.size(); ++i) {
        const JobRecord& j = g_removedNow[i];
        if (j.worker == wkey && j.storedTask == after[found].task
            && j.subject == after[found].subject) {
            addJobRecord(j);
            g_seen.insert(recordKey(j));
            g_removedNow.erase(g_removedNow.begin() + i);
            return;
        }
    }
}

void ledgerForgetWorld() {
    g_before.clear();
    g_seen.clear();
    g_removedNow.clear();
    g_grace = GRACE_ROUNDS_AFTER_LOAD;
    g_giveBackAll = false;
    g_giveBackWorkers.clear();
}

void ledgerRound(GameWorld* world) {
    g_removedNow.clear();   // what was taken out last round stays out
    if (world == 0) {
        return;
    }
    if (g_grace > 0) {
        --g_grace;
        return;
    }
    const std::vector<JobRecord> jobs = jobRecords();
    if (jobs.empty()) {
        return;
    }
    std::vector<JobRecord> kept;
    std::vector<JobRecord> missing;     // seen before, gone now
    int gone = 0, neverSeen = 0;
    std::vector<Slot> slots;
    for (size_t i = 0; i < jobs.size(); ++i) {
        const JobRecord& j = jobs[i];
        hand h;
        h.fromString(j.worker);
        Character* c = h.getCharacter();
        if (c == 0 || c->isDead()) {
            ++gone;                     // the person is gone: so is the job
            g_seen.erase(recordKey(j));
            continue;
        }
        readSlots(c, slots);
        if (findSlot(slots, j.storedTask, j.subject) >= 0) {
            g_seen.insert(recordKey(j));
            kept.push_back(j);
            continue;
        }
        if (g_seen.count(recordKey(j)) == 0) {
            ++neverSeen;                // guard 1: never seen in this world
            continue;
        }
        g_seen.erase(recordKey(j));
        missing.push_back(j);
    }
    if (gone > 0 || neverSeen > 0) {
        std::ostringstream s;
        s << "CARGOS DO MOD: " << gone << " de pessoa(s) que nao existe(m) mais"
          << " e " << neverSeen << " que nao foi(ram) reencontrado(s) neste "
          << "mundo sairam da lista (sem veto)";
        diag::milestone(s.str());
    }
    const bool mass = static_cast<int>(missing.size()) >= MASS_MIN
        && missing.size() * 2 >= jobs.size();
    if (mass) {
        std::ostringstream s;                       // guard 2
        s << "CARGOS DO MOD: " << missing.size() << " de " << jobs.size()
          << " sumiram na mesma rodada -- tratado como limpeza em massa, "
          << "sem veto";
        diag::milestone(s.str());
    } else {
        for (size_t i = 0; i < missing.size(); ++i) {
            const JobRecord& j = missing[i];
            bool exists = true;
            const std::string subj = canonicalSubject(j.subject, exists);
            if (!exists) {                          // guard 3
                diag::log(std::string("CARGOS DO MOD: cargo sumiu junto com o "
                                      "lugar -- ") + describe(j) + " (sem veto)");
                continue;
            }
            VetoRecord v;
            v.worker = j.worker;
            v.subject = subj;
            v.task = j.emitTask;
            v.kind = VETO_REMOVED_BY_HAND;
            v.workerName = j.workerName;
            v.subjectName = j.subjectName;
            if (addVetoRecord(v)) {
                diag::milestone(std::string("VETO: o jogador tirou o cargo -- ")
                                + describe(j) + " -> o mod nao repete (pode ser "
                                "desfeito em Moradores)");
            }
        }
    }
    if (kept.size() != jobs.size()) {
        replaceJobRecords(kept);
    }
}

bool takeBackJob(GameWorld* world, const JobRecord& job) {
    if (world == 0) {
        return false;
    }
    const CoordMode mode = evaluateLifecycle(world, true);
    if (mode != MODE_OBSERVE_AND_ACT) {
        return false;
    }
    const WriteFence fence = evaluateWriteFence(world);
    if (!writeGateOpen(mode, fence)) {
        return false;
    }
    hand h;
    h.fromString(job.worker);
    Character* c = h.getCharacter();
    if (c == 0) {
        return false;
    }
    std::vector<Slot> slots;
    readSlots(c, slots);
    const int slot = findSlot(slots, job.storedTask, job.subject);
    if (slot < 0) {
        return false;
    }
    // The single writer tells ledgerNoteRemoving, which drops the entry.
    return adapters::emitRemovePermajob(mode, fence, c, slot)
           == adapters::EMIT_OK;
}

bool isVetoed(Character* worker, RootObject* subject, TaskType task) {
    if (worker == 0 || vetoCount() == 0) {
        return false;
    }
    return hasVetoRecord(worker->getHandle().toString(),
                         subject != 0 ? subject->getHandle().toString()
                                      : std::string(),
                         static_cast<int>(task));
}

void requestGiveBackAll() {
    g_giveBackAll = true;
    diag::milestone("DEVOLVER: pedido para devolver TODOS os cargos do mod "
                    "(feito na proxima rodada, com o jogo despausado)");
}

void requestGiveBackOf(const hand& worker, const char* nameForLog) {
    if (!worker.isValid()) {
        return;
    }
    g_giveBackWorkers.push_back(worker.toString());
    diag::milestone(std::string("DEVOLVER: pedido para devolver os cargos do "
                                "mod de \"")
                    + (nameForLog != 0 ? nameForLog : "?")
                    + "\" (feito na proxima rodada)");
}

bool giveBackPending() {
    return g_giveBackAll || !g_giveBackWorkers.empty();
}

int modJobCountOf(const hand& worker) {
    if (!worker.isValid()) {
        return 0;
    }
    const std::string key = worker.toString();
    const std::vector<JobRecord> jobs = jobRecords();
    int n = 0;
    for (size_t i = 0; i < jobs.size(); ++i) {
        if (jobs[i].worker == key) {
            ++n;
        }
    }
    return n;
}

void giveBackTick(GameWorld* world) {
    if (!giveBackPending() || world == 0) {
        return;
    }
    const CoordMode mode = evaluateLifecycle(world, true);
    if (mode != MODE_OBSERVE_AND_ACT) {
        // The world is changing: the click was made in the previous one.
        g_giveBackAll = false;
        g_giveBackWorkers.clear();
        diag::milestone("DEVOLVER: cancelado (o mundo mudou antes de executar)");
        return;
    }
    const WriteFence fence = evaluateWriteFence(world);
    if (!writeGateOpen(mode, fence)) {
        return;     // save in course or busy queues: next round
    }
    const std::vector<JobRecord> jobs = jobRecords();
    int removed = 0, notFound = 0, left = 0;
    bool blocked = false;
    std::vector<Slot> slots;
    for (size_t i = 0; i < jobs.size(); ++i) {
        const JobRecord& j = jobs[i];
        if (!wanted(j)) {
            continue;
        }
        if (removed >= GIVE_BACK_BUDGET || blocked) {
            ++left;
            continue;
        }
        hand h;
        h.fromString(j.worker);
        Character* c = h.getCharacter();
        if (c == 0) {
            ++notFound;
            continue;
        }
        readSlots(c, slots);
        const int slot = findSlot(slots, j.storedTask, j.subject);
        if (slot < 0) {
            ++notFound;
            continue;
        }
        // The single writer tells ledgerNoteRemoving, which drops the entry.
        if (adapters::emitRemovePermajob(mode, fence, c, slot)
                != adapters::EMIT_OK) {
            blocked = true;
            ++left;
            continue;
        }
        ++removed;
    }
    std::ostringstream s;
    s << "DEVOLVER: " << removed << " cargo(s) do mod removido(s)";
    if (notFound > 0) {
        s << "; " << notFound << " ja nao estava(m) la";
    }
    if (left > 0) {
        s << "; " << left << " fica(m) para a proxima rodada";
        diag::milestone(s.str());
        return;
    }
    if (g_giveBackAll) {
        // Without this the areas in Agindo would give the same jobs again
        // in this very round.
        for (int a = 0; a < AREA_COUNT; ++a) {
            if (areaState(static_cast<Area>(a)) == AREA_ACTING) {
                setAreaState(static_cast<Area>(a), AREA_OBSERVING);
            }
        }
        // What could not be found is forgotten: "everything was given back".
        replaceJobRecords(std::vector<JobRecord>());
        g_seen.clear();
        s << "; areas em Agindo passaram a Observando";
    }
    diag::milestone(s.str());
    g_giveBackAll = false;
    g_giveBackWorkers.clear();
}

} // namespace core
} // namespace ls
