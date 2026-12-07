Living Settlements 1.0.1 - pacote do mod
=======================================

Conteudo desta pasta (ela vai inteira para <Kenshi>/mods/LivingSettlements/):

  LivingSettlements.dll   - o mod (gerada pelo build; nao fica no git)
  LivingSettlements.mod   - mod FCS vazio, para o launcher listar e ativar
  RE_Kenshi.json          - manifesto lido pelo RE_Kenshi; carrega a DLL
  README.txt              - este arquivo

Requisitos:
  Kenshi 1.0.65 ou 1.0.68, RE_Kenshi 0.3.5, KenshiLib 0.5.1.
  Nenhum mod de conteudo e necessario.

Instalar:
  1. Jogo fechado.
  2. Copiar esta pasta para <Kenshi>/mods/LivingSettlements/.
     Se ja houver uma LivingSettlements.dll la, renomeie a antiga antes
     (por exemplo LivingSettlements.dll_old-AAAA-MM-DD-versao).
  3. Ativar "LivingSettlements" no launcher do Kenshi.
  4. No jogo: abrir o menu do mod, confirmar a base e por as areas em
     Observando (o mod so propoe) ou Agindo.

O mod nao le nem escreve arquivo de configuracao: o que voce decide fica
dentro do save.

Diagnostico:
  <Kenshi>/living_settlements.log  - o que o mod leu e decidiu, rodada a rodada
  Debug log do RE_Kenshi           - marcos e erros espelhados

Avisos:
  - Windows 11 com Smart App Control ativo pode bloquear a carga da DLL.
  - Versao do jogo desconhecida: o plugin nao instala nada e registra o
    motivo no log.
