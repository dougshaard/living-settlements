// Living Settlements -- features/Garrison.h
// (formerly pocs/Poc028_Guarnicao.h; moved in step 0.3, logic unchanged)
// GUARNICAO: primeira fatia do reconciliador de papeis (Fase B) construida
// SO com primitivos provados in-game (POC-TUR-1/H11/Poc025). O que o jogo
// nao faz sozinho: ESCOLHER, DISTRIBUIR e REBALANCEAR guardas de torre.
//
//   - enumera as torres completas da base (classe TURRET, com uid);
//   - candidatos = personagens elegiveis SEM cargos de producao/medico
//     (guardas podem ter treino/torre -- e o pacote do papel composto,
//     diretriz 10 do dono);
//   - ranqueia pelo skill que a PROPRIA torre declara (getStatUsed);
//   - preenche 1 guarda por torre (v1 previsivel), idempotente: re-varre
//     a cada rodada e cobre torre desguarnecida (morte/remocao) sozinho.
//
// Toggle: LS_GARRISON=1 no poc.txt (default OFF). Escrita SO via
// OrderEmitter atras de writeGateOpen; cap de emissoes por rodada.
#ifndef LS_FEATURES_GARRISON_H
#define LS_FEATURES_GARRISON_H

class GameWorld;

namespace ls {
namespace features {

void garrisonTick(GameWorld* world);

} // namespace features
} // namespace ls

#endif // LS_FEATURES_GARRISON_H
