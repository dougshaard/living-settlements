// Living Settlements -- probes/ThreatProbe.h
// (formerly pocs/Poc003_DetectarAmeaca.h; moved in step 0.3, logic unchanged)
// POC-003: deteccao de ameaca / identificacao do atacante (LEITURA).
// Fecha o gap do 1o run: as POCs so olhavam os personagens do jogador,
// entao dava p/ ver combate ("Atacando") mas nunca QUEM atacou.
#ifndef LS_PROBES_THREATPROBE_H
#define LS_PROBES_THREATPROBE_H

class GameWorld;

namespace ls {
namespace probes {

// Uma passada por rodada de POCs (TickHost, main thread, ADR-014).
void threatProbe(GameWorld* world);

} // namespace probes
} // namespace ls

#endif // LS_PROBES_THREATPROBE_H
