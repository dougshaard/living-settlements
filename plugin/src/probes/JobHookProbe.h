// Living Settlements -- probes/JobHookProbe.h
// (formerly pocs/Poc024_JobHook.h; moved in step 0.3, logic unchanged)
// Hook READ-ONLY (loga e chama o original) das funcoes da UI de jobs, p/
// capturar a CHAMADA EXATA que o jogador faz ao atribuir uma mina (task,
// subject, flags, pos). Depois replicamos byte-a-byte -- fim do palpite.
#ifndef LS_PROBES_JOBHOOKPROBE_H
#define LS_PROBES_JOBHOOKPROBE_H

namespace ls {
namespace probes {

// Instala os detours (addJobSelectedCharacters + newPlayerTaskSelectedCharacters).
// Chamado uma vez em startPlugin, atras de LS_ENABLE_JOBHOOK. Retorna true se
// todos os hooks foram instalados.
bool installJobHooks();

} // namespace probes
} // namespace ls

#endif // LS_PROBES_JOBHOOKPROBE_H
