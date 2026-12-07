# Histórico de versões

## 1.0.2 — 2026-12-07

Só o kit de teste.

- Grupo novo **Treino**: tudo com que se fazem os prédios de treino do jogo (bonecos de treino,
  torres de treino, bonecos de assassinato, caixas de arrombamento e de furto). É o material do
  futuro Quartel. Lido dos arquivos do jogo: Placas de Ferro, Componentes Elétricos, Barras de Aço,
  Couro, Carne Crua, Ferramentas, Copo, Dobradiça, Aço de Mola, Copo de Pérola, Vaso de Pérola.
  O couro, que tinha saído da Construção no 1.0.1, volta aqui.

## 1.0.1 — 2026-12-07

Só o kit de teste (ferramentas de desenvolvimento). Nada muda no que o mod faz com a base.

- **Grupos do kit refeitos pelo que o jogo realmente usa** (lido dos arquivos do jogo):
  - *Construção*: Placas de Ferro (110 prédios), Componentes Elétricos (29), Barras de Aço (9),
    Material de Construção (9), Cobre (6), Placas de Liga de Cobre (6), Tecidos (4). Saíram o couro
    (só os bonecos de treino de assassinato) e os itens de um ou dois prédios.
  - *Tecnologia*: Livro (77 pesquisas), Livro Científico Antigo (35), Núcleo de IA (16), Pesquisa em
    Engenharia (11).
  - *Sementes* (grupo novo): Palhatrigo, Ervarroz, Frutaverde, Algodão, Cacto, Cânhamo. São as
    plantas de que só as fazendas delas precisam para ser montadas (e a pesquisa de cada cultivo).
    Antes apareciam misturadas na Construção.
  - Dentro desses três grupos a ordem é do mais usado para o menos usado, e a linha do item diz em
    quantos prédios ele entra ou quantas pesquisas ele paga.
- **Dinheiro**: botão "Dar cats ao jogador", com o valor por clique (1.000, 10.000 ou 100.000). O
  botão mostra quanto o jogo diz que o jogador tem. **Não provado em jogo**: o log grava a leitura
  antes e depois de cada clique.
- O aviso `[EXPERIMENTAL]` saiu do item que ninguém tem na base: criar o item do nada já funcionou
  em jogo (06/12, 22:09:54).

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
