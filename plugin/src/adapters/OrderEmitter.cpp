// Living Settlements -- adapters/OrderEmitter.cpp
// UNICO escritor, GATED OFF. ASCII-only. So assinaturas verificadas.
#include "adapters/OrderEmitter.h"
#include "core/Proposals.h"
#include "core/JobLedger.h"

#include <kenshi/Character.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <ogre/OgreVector3.h>

namespace ls {
namespace adapters {

namespace {

// "Observando" capture (ADR-035). Main thread only, like every caller.
bool g_observing = false;
int  g_area = -1;          // core::Area of the feature running now; -1 = none

// Gate de autoridade PARCIAL (o completo entra no Marco 3): nenhum sinal
// sozinho basta (invariante 7.1.3). canTakePlayerOrdersAtThisTime retorna
// TRUE ate para KO [R] -> compor com flags mestras.
bool authorityOk(Character* w) {
    if (w == 0) {
        return false;
    }
    if (w->isDead() || w->isUnconcious()) {
        return false;
    }
    if (!w->canTakePlayerOrdersAtThisTime()) {
        return false;
    }
    return true;
}

} // namespace

void beginArea(int area, bool observing) {
    g_area = area;
    g_observing = observing;
}

void endArea() {
    g_area = -1;
    g_observing = false;
}

bool isObserving() {
    return g_observing;
}

ApprovedWrite::ApprovedWrite() : was_(g_observing) {
    g_observing = false;
}

ApprovedWrite::~ApprovedWrite() {
    g_observing = was_;
}

EmitResult emitPreposition(core::CoordMode mode, const core::WriteFence& fence,
                           Character* worker, const Ogre::Vector3& pos) {
    if (g_observing) {
        return EMIT_OBSERVING;         // ADR-035: observing areas do not write
    }
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;      // fail-closed
    }
    if (!core::writeGateOpen(mode, fence)) {
        return EMIT_BLOCKED_FENCE;     // fail-closed: save/load/filas em curso
    }
    if (worker == 0) {
        return EMIT_BLOCKED_NULL;
    }
    if (!authorityOk(worker)) {
        return EMIT_BLOCKED_AUTHORITY;
    }
    worker->setDestination(pos, false); // shift=false (nao enfileira)
    return EMIT_OK;
}

EmitResult emitPickup(core::CoordMode mode, const core::WriteFence& fence,
                      Character* who, RootObject* item,
                      const Ogre::Vector3& pos) {
    if (g_observing) {
        return EMIT_OBSERVING;
    }
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;
    }
    if (!core::writeGateOpen(mode, fence)) {
        return EMIT_BLOCKED_FENCE;
    }
    if (who == 0 || item == 0) {
        return EMIT_BLOCKED_NULL;
    }
    if (!authorityOk(who)) {
        return EMIT_BLOCKED_AUTHORITY;
    }
    // dest = 0 (no building to enter); shift = false, clear = false: the
    // same flags as the order proved in the game (emitOperate below).
    who->addOrder(0, PICKUP, item, false, false, pos);
    return EMIT_OK;
}

EmitResult emitAttack(core::CoordMode mode, const core::WriteFence& fence,
                      Character* who, Character* enemy) {
    if (g_observing) {
        return EMIT_OBSERVING;
    }
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;
    }
    if (!core::writeGateOpen(mode, fence)) {
        return EMIT_BLOCKED_FENCE;
    }
    if (who == 0 || enemy == 0 || who == enemy || enemy->isDead()) {
        return EMIT_BLOCKED_NULL;
    }
    if (!authorityOk(who)) {
        return EMIT_BLOCKED_AUTHORITY;
    }
    who->attackTarget(enemy);
    return EMIT_OK;
}

EmitResult emitPassive(core::CoordMode mode, const core::WriteFence& fence,
                       Character* who, bool on) {
    if (g_observing) {
        return EMIT_OBSERVING;
    }
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;
    }
    if (!core::writeGateOpen(mode, fence)) {
        return EMIT_BLOCKED_FENCE;
    }
    if (who == 0) {
        return EMIT_BLOCKED_NULL;
    }
    if (!authorityOk(who)) {
        return EMIT_BLOCKED_AUTHORITY;
    }
    who->setStandingOrder(MessageForB::M_SET_ORDER_PASSIVE, on);
    return EMIT_OK;
}

EmitResult emitOperate(core::CoordMode mode, const core::WriteFence& fence,
                       Character* worker, Building* station,
                       const Ogre::Vector3& stationPos) {
    if (g_observing) {
        return EMIT_OBSERVING;
    }
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;
    }
    if (!core::writeGateOpen(mode, fence)) {
        return EMIT_BLOCKED_FENCE;     // fail-closed: save/load/filas em curso
    }
    if (worker == 0 || station == 0) {
        return EMIT_BLOCKED_NULL;
    }
    if (!authorityOk(worker)) {
        return EMIT_BLOCKED_AUTHORITY;
    }
    // Verbo por CONSTANTE NOMEADA (nunca ordinal). subject=0 (sem alvo
    // extra); shift=false, clear=false (nao apaga a fila do jogador).
    worker->addOrder(station, OPERATE_MACHINERY, 0, false, false, stationPos);
    worker->reThinkCurrentAIAction();
    return EMIT_OK;
}

EmitResult emitUse(core::CoordMode mode, const core::WriteFence& fence,
                   Character* who, Building* what, TaskType task,
                   bool asSubject, const Ogre::Vector3& pos) {
    if (g_observing) {
        return EMIT_OBSERVING;
    }
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;
    }
    if (!core::writeGateOpen(mode, fence)) {
        return EMIT_BLOCKED_FENCE;
    }
    if (who == 0 || what == 0 || task == NULL_TASK) {
        return EMIT_BLOCKED_NULL;
    }
    if (!authorityOk(who)) {
        return EMIT_BLOCKED_AUTHORITY;
    }
    // shift = false, clear = false: as emitOperate.
    who->addOrder(what, task, asSubject ? what : 0, false, false, pos);
    who->reThinkCurrentAIAction();
    return EMIT_OK;
}

EmitResult emitAddPermajob(core::CoordMode mode, const core::WriteFence& fence,
                           Character* worker, RootObject* subject, TaskType task,
                           const Ogre::Vector3& taskPos, const core::Why& why) {
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;
    }
    if (!fence.open) {
        return EMIT_BLOCKED_FENCE;      // save/load/filas em curso
    }
    if (worker == 0) {
        return EMIT_BLOCKED_NULL;
    }
    if (!authorityOk(worker)) {
        return EMIT_BLOCKED_AUTHORITY;
    }
    if (g_observing) {
        // ADR-035: every check above passed, so this is what the area WOULD
        // do now. It becomes a proposal instead of a write.
        const core::ProposeResult pr = core::proposeAddPermajob(
            static_cast<core::Area>(g_area), worker, subject, task, taskPos,
            why);
        if (pr != core::PROPOSE_APPROVED) {
            return pr == core::PROPOSE_RECORDED ? EMIT_PROPOSED : EMIT_OBSERVING;
        }
        // The player approved exactly this job: it is written below, like
        // in "Agindo", and the feature gets EMIT_OK and keeps its books.
    }
    // addJob = permajob DURAVEL, chamada PER-CHAR (mapa-jobs.md verificado no 1.0.65):
    // o router OrdersReceiver::addJob (0x507C40) so cria permajob@0x88 se
    // **shift=TRUE** (Porta 1) E TaskData.permaJob!=0 (Porta 2; 87 e capaz). O run #1
    // falhou por usar shift=FALSE -> caiu em jobs@0x70 (transiente). addDontClear=TRUE
    // = NAO limpa (preserva outros jobs; semantica VERIFICADA, era o inverso do que eu
    // dizia). subject = RootObject* (Character.h:416); NULL e VALIDO (Fase A, MED-13:
    // 0x5C839A test rbx,rbx -> hand nula, identico ao botao Medic nativo) -- por isso
    // NAO ha null-check de subject aqui; o chamador decide se o verbo exige alvo.
    // E metodo de instancia (this=worker), NAO le PlayerInterface -> independe de selecao.
    const bool record = (why.code != core::WHY_RESTORE);
    core::ledgerBeforeAdd(worker);
    worker->addJob(task, subject, true, true, taskPos);
    if (record) {
        // Glossary: Cargo do mod. The ledger finds the job that appeared.
        core::ledgerAfterAdd(g_area, worker, subject, task);
    } else {
        // A job put back after a reorder: if it was a job of the mod before
        // being taken out, it still is.
        core::ledgerAfterRestore(worker);
    }
    return EMIT_OK;
}

EmitResult emitRemovePermajob(core::CoordMode mode, const core::WriteFence& fence,
                              Character* worker, int slot) {
    if (g_observing) {
        return EMIT_OBSERVING;
    }
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;
    }
    if (!fence.open) {
        return EMIT_BLOCKED_FENCE;
    }
    if (worker == 0 || slot < 0) {
        return EMIT_BLOCKED_NULL;
    }
    // removePermajob por slot (Character.h:418) -- desstaffar cirurgico. O
    // chamador garante maos vazias (inv.17); aqui so o gate de escrita.
    core::ledgerNoteRemoving(worker, slot);  // removed by the mod: not a veto
    worker->removePermajob(slot);
    return EMIT_OK;
}

EmitResult emitAddJobSelected(core::CoordMode mode, const core::WriteFence& fence,
                              PlayerInterface* pl, TaskType task, Building* station,
                              const Ogre::Vector3& pos) {
    if (g_observing) {
        return EMIT_OBSERVING;
    }
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;
    }
    if (!fence.open) {
        return EMIT_BLOCKED_FENCE;
    }
    if (pl == 0 || station == 0) {
        return EMIT_BLOCKED_NULL;
    }
    // Flags EXATOS capturados do JOBHOOK (o que a UI passa de verdade):
    // shift=TRUE, add=FALSE, pos=(0,0,0). O chamador passa o vetor zero em `pos`.
    pl->addJobSelectedCharacters(task, station, true, false, pos);
    return EMIT_OK;
}

EmitResult emitNewPlayerTaskSelected(core::CoordMode mode, const core::WriteFence& fence,
                                     PlayerInterface* pl, TaskType task, Building* station,
                                     const Ogre::Vector3& pos) {
    if (g_observing) {
        return EMIT_OBSERVING;
    }
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return EMIT_BLOCKED_MODE;
    }
    if (!fence.open) {
        return EMIT_BLOCKED_FENCE;
    }
    if (pl == 0 || station == 0) {
        return EMIT_BLOCKED_NULL;
    }
    // Valores EXATOS capturados do JOBHOOK: targetH=hand(station),
    // destinationIndoors=NULL, clickpos=pos (posicao real da estacao),
    // addDontClear=FALSE. hand(RootObjectBase*) -- Building deriva.
    hand targetH(station);
    pl->newPlayerTaskSelectedCharacters(task, targetH, 0, pos, false);
    return EMIT_OK;
}

const char* emitResultName(EmitResult r) {
    switch (r) {
        case EMIT_OK:                 return "OK";
        case EMIT_BLOCKED_MODE:       return "BLOQUEADO_MODO";
        case EMIT_BLOCKED_FENCE:      return "BLOQUEADO_CERCA";
        case EMIT_BLOCKED_NULL:       return "BLOQUEADO_NULO";
        case EMIT_BLOCKED_AUTHORITY:  return "BLOQUEADO_AUTORIDADE";
        case EMIT_PROPOSED:           return "PROPOSTA";
        case EMIT_OBSERVING:          return "OBSERVANDO";
        default:                      return "?";
    }
}

} // namespace adapters
} // namespace ls
