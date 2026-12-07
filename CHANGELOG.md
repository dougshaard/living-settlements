# Histórico de versões

## 1.0.0 — 2026-12-07

Primeiro pacote fechado. Nenhuma função nova em relação ao 0.8.0: é a limpeza e a organização.

- Saíram as sondas antigas (POC-001, 002, 003, 020, a sonda de tarefas da IA e o gancho da tela de
  cargos) e os módulos que só elas usavam: o retrato do mundo (`SnapshotBuilder`), o "Marco 0"
  (`WorkModel`, `WorkerPool`, `TaskBoard`, `Assignment`, `IntentLedger`, `OperatorReconciler`), a
  política de estoque em sombra (`StockPolicy`) e o quadro de demandas antigo (`Demands`). Estavam
  desligados e nenhuma função os usava. Continuam no histórico do git.
- `LsConfig.h` ficou só com as constantes que o código usa.
- O log diz "rodada" em vez de "rodada de POCs".
- `tests/unit/run_tests.cmd` roda as 9 suítes de teste; os testes do `Debouncer` ganharam arquivo
  próprio.
- `ARQUITETURA.md` descreve o pacote: bibliotecas de fora, partes de dentro, auxiliares, o que foi
  provado em jogo e onde o mod ainda entrega a decisão ao jogo.

## 0.8.0 — 2026-12-07

- Morador morto sai da lista e do quadro. Morador que o jogo muda de pelotão continua morador.
- Os carregadores passam a se chamar coletores no menu. Eles tiram o produto das estações e dos
  veios também quando há operador, para o minerador não parar de minerar.
- Entrega que o próprio jogo concluiu conta como entrega.
- O log diz o que a busca de itens no chão devolveu.
- Patrulhas: colunas Patrulha 1, 2 e 3; o grupo anda junto pela base inteira e não fica parado;
  inimigo de pé dentro da base é atacado.

## 0.7.4 — 2026-12-07

- Rota dos carregadores: vários trabalhos numa caminhada, incluindo item solto no chão.
- Lista de veios guardada no save e conferida a cada cinco minutos.
- Mais gente agindo na mesma rodada (médicos, construtores, guardas, patrulhas).

## 0.7.0 a 0.7.3 — 2026-12-06 e 07

- Função do prédio, moradores por casa, construtores, demanda de moradores.
- Profissões (minerador, refinador) e patrulhas que andam em grupo.
- Postura de combate: só os guardas lutam.
- Depósito geral, escoamento e entrega direta.

## 0.1 a 0.6 — 2026-12-06

- Refatoração do protótipo de julho: portão do território, estado do mod dentro do save, menu com
  áreas (Desligada, Observando, Agindo), propostas, cargos do mod e vetos, quadro de moradores.
