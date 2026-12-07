// Living Settlements -- adapters/OrderEmitter.h
// -----------------------------------------------------------------
// UNICO escritor (design secao 4 / 7.3): choke unico, kill-switch e
// auditoria de toda escrita no jogo. GATED OFF ate o Marco 3 (H1/H2
// provados in-game). Fail-closed: so escreve em MODE_OBSERVE_AND_ACT.
//
// Marco 0/1: implementado e compilavel (prova as assinaturas verificadas
// de setDestination/addOrder/reThinkCurrentAIAction), mas NAO e chamado
// pelo POC de sombra -- nenhuma escrita ocorre. O gate composto completo
// (versao, prone, selecao, TP_OBEDIENCE, pre-flight) entra no Marco 3.
//
// Ponteiros DEVEM ser do mesmo tick (nunca cacheados). Verbo por
// constante nomeada (invariante 12).
// -----------------------------------------------------------------
#ifndef LS_ADAPTERS_ORDEREMITTER_H
#define LS_ADAPTERS_ORDEREMITTER_H

#include "core/LifecycleGate.h"
#include "core/Proposals.h"   // Why

#include <kenshi/Enums.h>   // TaskType (enum -- nao forward-declaravel em C++03)

class Character;
class Building;
class RootObject;
class PlayerInterface;
namespace Ogre { class Vector3; }

namespace ls {
namespace adapters {

enum EmitResult {
    EMIT_OK = 0,
    EMIT_BLOCKED_MODE,       // fail-closed: modo != OBSERVE_AND_ACT
    EMIT_BLOCKED_FENCE,      // fail-closed: cerca de escrita fechada (save/load/filas)
    EMIT_BLOCKED_NULL,       // ponteiro do tick invalido
    EMIT_BLOCKED_AUTHORITY,  // gate de autoridade composto reprovou
    // Step 0.5 (ADR-035), only while an area is observing (beginObserving):
    EMIT_PROPOSED,           // nothing written; the job became a proposal
    EMIT_OBSERVING           // nothing written; this cannot be proposed
};

// The tick host opens an area around each feature call (beginArea) and
// closes it after (endArea). `area` is a core::Area.
//
// While the area is "Observando" (ADR-035) this file writes ONE thing only:
// a job the player approved in the menu, at the moment the feature asks for
// that same job again (then emitAddPermajob returns EMIT_OK). Any other
// emitAddPermajob records a proposal in core/Proposals and returns
// EMIT_PROPOSED (or EMIT_OBSERVING when a veto forbids it or the board is
// full); every other verb returns EMIT_OBSERVING.
//
// Every permanent job added or removed here is told to core/JobLedger, with
// the area that asked for it (glossary: Cargo do mod).
void beginArea(int area, bool observing);
void endArea();
bool isObserving();

// A write the player said yes to (an approved trip), or the end of something
// that was already started: while this object lives, the writer behaves as
// in "Agindo" even if the area is observing. Every other gate still applies.
class ApprovedWrite {
public:
    ApprovedWrite();
    ~ApprovedWrite();
private:
    bool was_;
    ApprovedWrite(const ApprovedWrite&);
    ApprovedWrite& operator=(const ApprovedWrite&);
};

// Toda escrita passa por AQUI e so ocorre com writeGateOpen(mode, fence):
// modo OBSERVE_AND_ACT E cerca de save/load ABERTA (P5-2, provada in-game).
// A WriteFence vem de core::evaluateWriteFence, avaliada no MESMO tick.

// Pre-posicionamento (verbo provado por POC-011). CONFIRM = chegada.
EmitResult emitPreposition(core::CoordMode mode, const core::WriteFence& fence,
                           Character* worker, const Ogre::Vector3& pos);

// Operar maquina (addOrder OPERATE_MACHINERY + reThink). CONFIRM =
// worker in currentOperators. [H5] runtime a validar no Marco 3.
EmitResult emitOperate(core::CoordMode mode, const core::WriteFence& fence,
                       Character* worker, Building* station,
                       const Ogre::Vector3& stationPos);

// Coleta do chao (glossary): the game's own order to pick an item up, the
// one a click of the player on a loose item gives.
//   Character::addOrder(Building* dest, TaskType t, RootObject* subject,
//                       bool shift, bool clear, const Ogre::Vector3& location)
//                                                   Character.h:422
//   TaskType PICKUP                                  Enums.h:282
// Not proven in the game yet (0.7.4): that PICKUP with a loose item as the
// subject is what the click gives. The feature measures the result (the
// item in the inventory) and gives up on a timeout.
EmitResult emitPickup(core::CoordMode mode, const core::WriteFence& fence,
                      Character* who, RootObject* item,
                      const Ogre::Vector3& pos);

// Patrulha (glossary): the guard attacks an enemy standing inside the
// base, without waiting to be attacked.
//   Character::attackTarget(Character* who)          Character.h:496
// Not proven in the game yet (0.8.0). The feature measures the result
// (the guard in combat mode) and, after a few tries, walks up to the
// enemy instead.
EmitResult emitAttack(core::CoordMode mode, const core::WriteFence& fence,
                      Character* who, Character* enemy);

// Quartel (glossary: Equipamento de treino): one order to use a building,
// the kind a click of the player on it gives -- not a fixed job.
//   Character::addOrder(Building* dest, TaskType t, RootObject* subject,
//                       bool shift, bool clear, const Ogre::Vector3& location)
//                                                   Character.h:422
// Not proven in the game yet (1.1.0) for training equipment: neither the
// task nor whether the building goes in `subject` too. The feature tries
// the ways one after the other and measures the result (the guard as the
// occupant of the equipment).
EmitResult emitUse(core::CoordMode mode, const core::WriteFence& fence,
                   Character* who, Building* what, TaskType task,
                   bool asSubject, const Ogre::Vector3& pos);

// Postura de combate (glossary): turns the game's order "passivo" of one
// character on or off.
//   Character::setStandingOrder(MessageForB::StandingOrder, bool)
//                                                   Character.h:400
//   MessageForB::M_SET_ORDER_PASSIVE                 Enums.h:632
// Refused while the area observes (EMIT_OBSERVING): it cannot be proposed.
EmitResult emitPassive(core::CoordMode mode, const core::WriteFence& fence,
                       Character* who, bool on);

// STAFFAR = addJob permajob DURAVEL (nao addOrder cru). subject generalizado
// p/ RootObject* (Fase A): estacao/torre (Building*), ou NULL -- NULL e VALIDO
// (vira hand nula; e o que o botao Medic nativo passa) e so faz sentido p/
// verbos needsTarget=0 (JOB_MEDIC); o CHAMADOR e responsavel por exigir
// subject!=NULL quando o verbo precisa de alvo (torre). addDontClear=TRUE
// (ADITIVO -- nunca limpa os cargos do jogador, inv.19). CONFIRM = por efeito:
// getPermajobCount sobe e getPermajob(i) == verbo esperado [H3/H11].
// `why` goes into the proposal when the area is observing. core::WHY_RESTORE
// marks a job the person already had and that is being put back: it is never
// proposed and never counted as a job of the mod.
EmitResult emitAddPermajob(core::CoordMode mode, const core::WriteFence& fence,
                           Character* worker, RootObject* subject, TaskType task,
                           const Ogre::Vector3& taskPos,
                           const core::Why& why = core::Why());

// DESSTAFFAR CIRURGICO por slot (removePermajob). O chamador garante MAOS VAZIAS
// (inv.17): nunca arrancar um worker no meio do ciclo de haul.
EmitResult emitRemovePermajob(core::CoordMode mode, const core::WriteFence& fence,
                              Character* worker, int slot);

// H11-v2 METODO 0: staffar via a MESMA funcao da UI de jobs. Age nos personagens
// SELECIONADOS (nao recebe worker). Descoberta (disasm): Character::addJob roteia
// pelo TaskData BASE do task (permaJob=NOT_A_PERMAJOB p/ 87 -> cai em `jobs`
// transiente); addJobSelectedCharacters usa um caminho proprio que monta o
// Tasker-perma. CONFIRM = getPermajobCount do selecionado sobe.
EmitResult emitAddJobSelected(core::CoordMode mode, const core::WriteFence& fence,
                              PlayerInterface* pl, TaskType task, Building* station,
                              const Ogre::Vector3& pos);

// H11-v2 METODO 1 (fallback): "nova tarefa do jogador" -- caminho que a UI usa ao
// CLICAR num alvo. Age nos SELECIONADOS. targetH=hand(station), destinationIndoors
// =station, addDontClear=true.
EmitResult emitNewPlayerTaskSelected(core::CoordMode mode, const core::WriteFence& fence,
                                     PlayerInterface* pl, TaskType task, Building* station,
                                     const Ogre::Vector3& pos);

const char* emitResultName(EmitResult r);

} // namespace adapters
} // namespace ls

#endif // LS_ADAPTERS_ORDEREMITTER_H
