// Living Settlements -- core/Proposals.cpp
#include "core/Proposals.h"
#include "core/Diagnostics.h"

#include <kenshi/Character.h>
#include <kenshi/RootObject.h>
#include <kenshi/RootObjectBase.h>  // getName (:32), getHandle (:63)
#include <kenshi/util/hand.h>       // toString, getCharacter, getRootObject
#include <ogre/OgreVector3.h>

#include <sstream>

namespace ls {
namespace core {

namespace {

static const int MAX_PER_AREA = 8;       // proposals kept per area
static const int MAX_REFUSALS = 256;     // refusals remembered per session
static const int MISSED_ROUNDS_TO_DROP = 3;
// Rounds of its area an approved proposal waits for the feature to ask for
// that job again (~1 min) before the approval expires.
static const int APPROVED_ROUNDS_TO_DROP = 6;

struct Proposal {
    int         id;
    Area        area;
    hand        worker;
    hand        subject;        // null hand = no target
    bool        hasSubject;
    TaskType    task;
    float       x, y, z;
    std::string workerName;
    std::string subjectName;
    std::string key;            // worker|subject|task
    bool        approved;
    bool        seen;           // seen in the current round of its area
    int         missed;         // rounds in a row without being seen
    int         waited;         // rounds of its area since approved
};

std::vector<Proposal> g_items;
std::vector<std::string> g_refused;
std::vector<ProposalView> g_views;
bool g_viewsDirty = true;
int  g_nextId = 1;

std::string makeKey(const hand& worker, bool hasSubject, const hand& subject,
                    TaskType task) {
    std::ostringstream k;
    k << worker.toString() << "|" << (hasSubject ? subject.toString() : "-")
      << "|" << static_cast<int>(task);
    return k.str();
}

bool isRefused(const std::string& key) {
    for (size_t i = 0; i < g_refused.size(); ++i) {
        if (g_refused[i] == key) {
            return true;
        }
    }
    return false;
}

int countArea(Area a) {
    int n = 0;
    for (size_t i = 0; i < g_items.size(); ++i) {
        if (g_items[i].area == a) {
            ++n;
        }
    }
    return n;
}

std::string describe(const Proposal& p) {
    std::ostringstream s;
    s << areaLogName(p.area) << ": \"" << p.workerName << "\" task="
      << static_cast<int>(p.task);
    if (p.hasSubject) {
        s << " em \"" << p.subjectName << "\"";
    }
    return s.str();
}

} // namespace

void proposalsBeginRound(Area a) {
    for (size_t i = 0; i < g_items.size(); ++i) {
        if (g_items[i].area == a) {
            g_items[i].seen = false;
        }
    }
}

void proposalsEndRound(Area a) {
    for (size_t i = 0; i < g_items.size(); ) {
        Proposal& p = g_items[i];
        if (p.area == a && !p.approved) {
            if (p.seen) {
                p.missed = 0;
            } else if (++p.missed >= MISSED_ROUNDS_TO_DROP) {
                // The feature no longer wants it: the situation changed.
                g_items.erase(g_items.begin() + i);
                g_viewsDirty = true;
                continue;
            }
        } else if (p.area == a && p.approved) {
            // Approved and the feature did not ask for it in this round (it
            // would have been written and removed): wait, but not for ever.
            if (++p.waited >= APPROVED_ROUNDS_TO_DROP) {
                diag::milestone(std::string("PROPOSTA aprovada DESCARTADA (a "
                                "area deixou de pedir: a situacao mudou) -- ")
                                + describe(p));
                g_items.erase(g_items.begin() + i);
                g_viewsDirty = true;
                continue;
            }
        }
        ++i;
    }
}

void proposalsClearArea(Area a) {
    for (size_t i = 0; i < g_items.size(); ) {
        if (g_items[i].area == a) {
            if (g_items[i].approved) {
                diag::milestone(std::string("PROPOSTA aprovada DESCARTADA (a "
                                "area saiu de Observando ou o mod parou) -- ")
                                + describe(g_items[i]));
            }
            g_items.erase(g_items.begin() + i);
            g_viewsDirty = true;
            continue;
        }
        ++i;
    }
}

void proposalsClearAll() {
    if (!g_items.empty() || !g_refused.empty()) {
        g_viewsDirty = true;
    }
    g_items.clear();
    g_refused.clear();
}

ProposeResult proposeAddPermajob(Area a, Character* worker, RootObject* subject,
                                 TaskType task, const Ogre::Vector3& pos) {
    if (worker == 0) {
        return PROPOSE_REJECTED;
    }
    const hand wh = worker->getHandle();
    hand sh;
    const bool hasSubject = (subject != 0);
    if (hasSubject) {
        sh = subject->getHandle();
    }
    const std::string key = makeKey(wh, hasSubject, sh, task);
    if (isRefused(key)) {
        return PROPOSE_REJECTED;
    }
    for (size_t i = 0; i < g_items.size(); ++i) {
        if (g_items[i].key == key) {
            if (g_items[i].approved) {
                // The feature asks for the approved job again, with all its
                // checks made now: the single writer writes it in this call.
                diag::milestone(std::string("PROPOSTA aprovada -- ")
                                + describe(g_items[i]) + " -> FEITA");
                g_items.erase(g_items.begin() + i);
                g_viewsDirty = true;
                return PROPOSE_APPROVED;
            }
            g_items[i].seen = true;
            g_items[i].x = pos.x;
            g_items[i].y = pos.y;
            g_items[i].z = pos.z;
            return PROPOSE_RECORDED;
        }
    }
    if (countArea(a) >= MAX_PER_AREA) {
        return PROPOSE_REJECTED;
    }
    Proposal p;
    p.id = g_nextId++;
    p.area = a;
    p.worker = wh;
    p.subject = sh;
    p.hasSubject = hasSubject;
    p.task = task;
    p.x = pos.x;
    p.y = pos.y;
    p.z = pos.z;
    p.workerName = worker->getName();
    if (hasSubject) {
        p.subjectName = subject->getName();
    }
    p.key = key;
    p.approved = false;
    p.seen = true;
    p.missed = 0;
    p.waited = 0;
    g_items.push_back(p);
    g_viewsDirty = true;
    diag::log(std::string("PROPOSTA nova -- ") + describe(p));
    return PROPOSE_RECORDED;
}

bool isProposalRefused(Character* worker, RootObject* subject, TaskType task) {
    if (g_refused.empty() || worker == 0) {
        return false;
    }
    hand sh;
    const bool hasSubject = (subject != 0);
    if (hasSubject) {
        sh = subject->getHandle();
    }
    return isRefused(makeKey(worker->getHandle(), hasSubject, sh, task));
}

const std::vector<ProposalView>& proposalViews() {
    if (g_viewsDirty) {
        g_views.clear();
        for (size_t i = 0; i < g_items.size(); ++i) {
            ProposalView v;
            v.id = g_items[i].id;
            v.area = g_items[i].area;
            v.workerName = g_items[i].workerName;
            v.subjectName = g_items[i].subjectName;
            v.task = static_cast<int>(g_items[i].task);
            v.approved = g_items[i].approved;
            g_views.push_back(v);
        }
        g_viewsDirty = false;
    }
    return g_views;
}

int proposalCount(Area a) {
    int n = 0;
    for (size_t i = 0; i < g_items.size(); ++i) {
        if (g_items[i].area == a && !g_items[i].approved) {
            ++n;
        }
    }
    return n;
}

void approveProposal(int id) {
    for (size_t i = 0; i < g_items.size(); ++i) {
        if (g_items[i].id == id && !g_items[i].approved) {
            g_items[i].approved = true;
            g_items[i].waited = 0;
            g_viewsDirty = true;
            diag::milestone(std::string("PROPOSTA aprovada pelo jogador -- ")
                            + describe(g_items[i])
                            + " (a area faz na proxima rodada dela)");
            return;
        }
    }
}

void refuseProposal(int id) {
    for (size_t i = 0; i < g_items.size(); ++i) {
        if (g_items[i].id == id) {
            diag::milestone(std::string("PROPOSTA recusada pelo jogador -- ")
                            + describe(g_items[i])
                            + " (nao volta nesta sessao)");
            if (static_cast<int>(g_refused.size()) < MAX_REFUSALS) {
                g_refused.push_back(g_items[i].key);
            }
            g_items.erase(g_items.begin() + i);
            g_viewsDirty = true;
            return;
        }
    }
}

} // namespace core
} // namespace ls
