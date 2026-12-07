# Histórico de versões

## 1.2.0 — 2026-12-07

Segundo lote da Defesa nova: **classes de guarda, equipamento padrão, Arsenal e Torre por ordem**.
Decisões do dono de 07/12 (seção 13.6 de `docs/design/defesa-e-quartel-proposta-2026-12-07.md`).

- **Classes de guarda**: Tanque, Atirador, Assalto e Socorrista, mais o Recruta (sem classe). Quem
  dá a classe é o dono, no quadro novo **Defesa > Classes** (arrastar o guarda para a coluna). A
  classe fica no save.
- **Catálogo de equipamento**: o mod lê do jogo todas as armas, armaduras, bestas e virotes e
  separa por categoria e subcategoria (katanas, sabres, contundentes, pesadas, cutelos, hastes;
  bestas, virotes; roupa, armadura leve, média, pesada).
- **Equipamento padrão**: janela nova **Defesa > Equipamento**. Para cada classe, uma peça exata
  por lugar (arma principal, arma secundária, munição, cabeça, corpo, camisa, pernas, pés),
  escolhida andando pelo catálogo. Há um botão de padrão sugerido por classe. Besta escolhida: a
  munição passa a ser o virote que a besta usa (lido do jogo). Fica no save.
- **Arsenal**: os recipientes dentro de um Quartel. Em paz, o guarda com classe vai buscar a peça
  que falta (Arsenal do Quartel dele, outro Arsenal, ou a bancada que a fez), veste, e guarda a
  peça antiga no Arsenal. O guarda pode ser travado ("o mod não mexe no equipamento dele"). Com
  inimigo na base ninguém sai para se vestir.
- **Pedido às oficinas**: a peça que falta e que nenhum Arsenal tem vira pedido de fabricação na
  bancada que sabe fazê-la (uma por rodada, a de fila mais curta). Liga e desliga na janela de
  Equipamento.
- **Torre por ordem do mod**: a torre deixou de ser cargo fixo do jogo. A cada rodada o mod confere
  quem está no posto e manda de novo quem saiu. A escolha é pela classe (Atirador primeiro) e
  depois pela habilidade que a torre usa. Um Atirador livre troca de lugar com quem não é. Os
  cargos fixos de torre que o mod deu em versões antigas são retirados quando a ordem estiver
  provada. Guarda no posto não é da Reserva.
- **Quartel**: o treino segue a classe (Atirador na torreta de treino, Assalto no boneco e no
  boneco de assassinato, Tanque e Socorrista no boneco; Recruta em qualquer um).
- **Kit de teste**: grupo novo **Equipamento** (armas, armaduras, bestas, virotes), e na janela de
  Equipamento, com as ferramentas de desenvolvimento abertas, o botão "(dev) Dar esta peça ao
  personagem selecionado".
- Menu, página Defesa: três botões (Patrulhas, Classes, Equipamento) e linhas novas: torres por
  ordem, classes e Arsenal, o que falta, avisos do que ainda está em teste.

**Não provado em jogo** (o log diz o resultado de cada um):

- a ordem que põe o guarda na torre: três jeitos, uma torre por vez
  (`TORRE: PROVADO -- o jeito N`). Se nenhum funcionar, a guarnição volta ao cargo fixo do jogo,
  como era até a 1.1.0, e o menu avisa;
- o jeito de pôr a peça no guarda: três jeitos, uma peça por vez
  (`VESTIR: PROVADO -- o jeito N`). Se nenhum funcionar, o vestir se desliga; classes e pedidos
  continuam;
- o pedido de fabricação na bancada (`OFICINA: pedido ... PROVADO`), e depois dele se a bancada
  recebe operador e material pelo Trabalho e pela Logística;
- se a ordem de andar tira o guarda da torre numa troca de posto;
- criar arma ou besta pelo kit de teste quando ninguém na base tem uma para copiar (o kit avisa
  "sem amostra: salve antes").

**Fica para depois:** o Socorrista já tem classe e equipamento, mas socorrer feridos em campo é do
lote "depois da luta". Com a Defesa em Observando ninguém é mandado à torre (uma ordem não vira
proposta).

## 1.1.0 — 2026-12-07

Primeiro lote da Defesa nova: o **Quartel vivo**. Decisões do dono de 07/12 (proposta
`docs/design/defesa-e-quartel-proposta-2026-12-07.md`).

- **Reserva** no lugar da "Ronda da base". O guarda sem patrulha e sem torre não anda mais a base
  inteira: em paz ele fica no Quartel (treino e descanso). Com inimigo de pé dentro da base ou
  morador em apuros a Reserva sai em grupo, como a Ronda da base saía. No quadro de Patrulhas a
  coluna "Guarnição" passou a se chamar "Torre / Reserva".
- **Treino**: a cada rodada o mod põe um guarda da Reserva em cada equipamento de treino livre do
  Quartel dele (boneco de treino, torreta de treino, boneco de assassinato). A vez é de quem
  esperou mais; no empate, de quem sabe menos. Um turno dura cerca de 3 minutos. Quem não aprendeu
  nada num equipamento não volta a ele por cerca de 30 minutos. Equipamento ao ar livre é do
  Quartel mais próximo.
- **Descanso**: guarda da Reserva sem nada para fazer e longe do Quartel é chamado de volta para
  junto dele.
- É o mod que manda, rodada a rodada: ninguém recebe cargo fixo do jogo para treinar.
- Menu, página Defesa: linha de cada Quartel (guardas, Reserva, treinando, equipamentos, camas),
  aviso de guarda sem Quartel e de Quartel sem equipamento, linha da Reserva.
- Leitura das casas: conta os equipamentos de treino de cada Quartel.

**Não provado em jogo:**

- a ordem que põe o guarda no equipamento de treino. O mod tenta três jeitos de dar a ordem, um
  guarda por vez, mede o resultado e grava no log qual funcionou (`TREINO: PROVADO -- o jeito N`).
  Se nenhum funcionar, o treino se desliga e o menu avisa;
- se a ordem de andar tira o guarda do equipamento no fim do turno (o log diz);
- dormir na cama não é mandado nesta versão: descansar é ficar junto do Quartel.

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
