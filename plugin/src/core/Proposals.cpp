// Living Settlements -- core/Proposals.cpp
#include "core/Proposals.h"
#include "core/Diagnostics.h"

#include <kenshi/Character.h>
#include <kenshi/RootObject.h>
#include <kenshi/RootObjectBase.h>  // getName (:32), getHandle (:63)
#include <kenshi/util/hand.h>       // toString
#include <ogre/OgreVector3.h>

#include <sstream>

namespace ls {
namespace core {

namespace {

static const int MAX_PER_AREA = 8;        // proposals kept per area
static const int MAX_REFUSED_HAULS = 128; // per session
static const int MISSED_ROUNDS_TO_DROP = 3;
// Rounds of its area an approved proposal waits for the feature to ask for
// it again (~1 min) before the approval expires.
static const int APPROVED_ROUNDS_TO_DROP = 6;

struct Proposal {
    int         id;
    Area        area;
    int         kind;
    std::string key;            // job: worker|subject|task; haul: given key
    std::string workerKey;      // job: hand of the person
    std::string subjectKey;     // job: hand of the place; "" = none
    int         task;
    std::string workerName;
    std::string subjectName;
    std::string itemName;
    int         quantity;
    std::string fromName;
    Why         why;
    bool        approved;
    bool        seen;           // seen in the current round of its area
    int         missed;         // rounds in a row without being seen
    int         waited;         // rounds of its area since approved
};

std::vector<Proposal> g_items;
std::vector<std::string> g_refusedHauls;
std::vector<ProposalView> g_views;
bool g_viewsDirty = true;
int  g_nextId = 1;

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
    s << areaLogName(p.area) << ": \"" << p.workerName << "\"";
    if (p.kind == PROPOSAL_HAUL) {
        s << " leva " << p.quantity << "x \"" << p.itemName << "\" de \""
          << p.fromName << "\" para \"" << p.subjectName << "\"";
    } else {
        s << " task=" << p.task;
        if (!p.subjectName.empty()) {
            s << " em \"" << p.subjectName << "\"";
        }
    }
    return s.str();
}

int findByKey(const std::string& key) {
    for (size_t i = 0; i < g_items.size(); ++i) {
        if (g_items[i].key == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// What a feature asked for again: approved -> do it now; else seen.
ProposeResult seenAgain(size_t i) {
    if (g_items[i].approved) {
        diag::milestone(std::string("PROPOSTA aprovada -- ")
                        + describe(g_items[i]) + " -> FEITA");
        g_items.erase(g_items.begin() + i);
        g_viewsDirty = true;
        return PROPOSE_APPROVED;
    }
    g_items[i].seen = true;
    return PROPOSE_RECORDED;
}

Proposal blank(Area a, int kind, const std::string& key) {
    Proposal p;
    p.id = g_nextId++;
    p.area = a;
    p.kind = kind;
    p.key = key;
    p.task = 0;
    p.quantity = 0;
    p.approved = false;
    p.seen = true;
    p.missed = 0;
    p.waited = 0;
    return p;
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
            // would have been done and removed): wait, but not for ever.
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
    if (!g_items.empty()) {
        g_viewsDirty = true;
    }
    g_items.clear();
    g_refusedHauls.clear();
}

ProposeResult proposeAddPermajob(Area a, Character* worker, RootObject* subject,
                                 TaskType task, const Ogre::Vector3& /*pos*/,
                                 const Why& why) {
    if (worker == 0 || why.code == WHY_RESTORE) {
        return PROPOSE_REJECTED;
    }
    const std::string wkey = worker->getHandle().toString();
    const std::string skey = subject != 0 ? subject->getHandle().toString()
                                          : std::string();
    if (hasVetoRecord(wkey, skey, static_cast<int>(task))) {
        return PROPOSE_REJECTED;
    }
    std::ostringstream k;
    k << "job|" << wkey << "|" << skey << "|" << static_cast<int>(task);
    const std::string key = k.str();
    const int at = findByKey(key);
    if (at >= 0) {
        g_items[at].why = why;
        return seenAgain(static_cast<size_t>(at));
    }
    if (countArea(a) >= MAX_PER_AREA) {
        return PROPOSE_REJECTED;
    }
    Proposal p = blank(a, PROPOSAL_JOB, key);
    p.workerKey = wkey;
    p.subjectKey = skey;
    p.task = static_cast<int>(task);
    p.workerName = worker->getName();
    if (subject != 0) {
        p.subjectName = subject->getName();
    }
    p.why = why;
    g_items.push_back(p);
    g_viewsDirty = true;
    diag::log(std::string("PROPOSTA nova -- ") + describe(p));
    return PROPOSE_RECORDED;
}

ProposeResult proposeHaul(const std::string& haulKey,
                          const std::string& carrierName,
                          const std::string& itemName, int quantity,
                          const std::string& fromName, const std::string& toName,
                          const Why& why) {
    const std::string key = "haul|" + haulKey;
    for (size_t i = 0; i < g_refusedHauls.size(); ++i) {
        if (g_refusedHauls[i] == key) {
            return PROPOSE_REJECTED;
        }
    }
    const int at = findByKey(key);
    if (at >= 0) {
        Proposal& p = g_items[at];
        if (p.approved && p.fromName != fromName) {
            // Approved for another source: what the player said yes to is
            // not what would happen now. Ask again.
            diag::milestone(std::string("PROPOSTA aprovada volta a esperar "
                            "resposta (a fonte mudou para '") + fromName
                            + "') -- " + describe(p));
            p.approved = false;
            p.waited = 0;
        }
        if (!p.approved && (p.workerName != carrierName || p.quantity != quantity
                            || p.fromName != fromName)) {
            p.workerName = carrierName;     // same need, better plan now
            p.quantity = quantity;
            p.fromName = fromName;
            g_viewsDirty = true;
        }
        p.why = why;
        return seenAgain(static_cast<size_t>(at));
    }
    if (countArea(AREA_LOGISTICS) >= MAX_PER_AREA) {
        return PROPOSE_REJECTED;
    }
    Proposal p = blank(AREA_LOGISTICS, PROPOSAL_HAUL, key);
    p.workerName = carrierName;
    p.subjectName = toName;
    p.itemName = itemName;
    p.quantity = quantity;
    p.fromName = fromName;
    p.why = why;
    g_items.push_back(p);
    g_viewsDirty = true;
    diag::log(std::string("PROPOSTA nova -- ") + describe(p));
    return PROPOSE_RECORDED;
}

bool haulRefused(const std::string& haulKey) {
    const std::string key = "haul|" + haulKey;
    for (size_t i = 0; i < g_refusedHauls.size(); ++i) {
        if (g_refusedHauls[i] == key) {
            return true;
        }
    }
    return false;
}

void keepHaul(const std::string& haulKey) {
    const int at = findByKey("haul|" + haulKey);
    if (at >= 0) {
        g_items[at].seen = true;
        g_items[at].waited = 0;
    }
}

bool approvedHaulCarrier(const std::string& haulKey, std::string& carrierName) {
    const int at = findByKey("haul|" + haulKey);
    if (at < 0 || !g_items[at].approved) {
        return false;
    }
    carrierName = g_items[at].workerName;
    return true;
}

void unapproveHaul(const std::string& haulKey) {
    const int at = findByKey("haul|" + haulKey);
    if (at < 0 || !g_items[at].approved) {
        return;
    }
    diag::milestone(std::string("PROPOSTA aprovada volta a esperar resposta "
                    "(o carregador mostrado nao esta mais disponivel) -- ")
                    + describe(g_items[at]));
    g_items[at].approved = false;
    g_items[at].waited = 0;
    g_viewsDirty = true;
}

const std::vector<ProposalView>& proposalViews() {
    if (g_viewsDirty) {
        g_views.clear();
        for (size_t i = 0; i < g_items.size(); ++i) {
            const Proposal& p = g_items[i];
            ProposalView v;
            v.id = p.id;
            v.area = p.area;
            v.kind = p.kind;
            v.workerName = p.workerName;
            v.subjectName = p.subjectName;
            v.task = p.task;
            v.itemName = p.itemName;
            v.quantity = p.quantity;
            v.fromName = p.fromName;
            v.why = p.why;
            v.approved = p.approved;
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
        if (g_items[i].id != id) {
            continue;
        }
        const Proposal& p = g_items[i];
        if (p.kind == PROPOSAL_JOB) {
            VetoRecord v;
            v.worker = p.workerKey;
            v.subject = p.subjectKey;
            v.task = p.task;
            v.kind = VETO_REFUSED;
            v.workerName = p.workerName;
            v.subjectName = p.subjectName;
            addVetoRecord(v);
            diag::milestone(std::string("PROPOSTA recusada pelo jogador -- ")
                            + describe(p) + " -> veto (pode ser desfeito em "
                            "Moradores)");
        } else {
            if (static_cast<int>(g_refusedHauls.size()) < MAX_REFUSED_HAULS) {
                g_refusedHauls.push_back(p.key);
            }
            diag::milestone(std::string("PROPOSTA recusada pelo jogador -- ")
                            + describe(p) + " (nao volta nesta sessao)");
        }
        g_items.erase(g_items.begin() + i);
        g_viewsDirty = true;
        return;
    }
}

} // namespace core
} // namespace ls
