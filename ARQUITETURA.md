# Living Settlements 1.0 — o que existe e como as partes se encaixam

Este documento descreve o pacote 1.0: as bibliotecas de fora que o mod usa, as partes de dentro
(as "bibliotecas" do próprio mod), os auxiliares, e o que cada parte já provou no jogo. Os termos
(Morador, Papel, Coletor, Patrulha, Rota, Escoamento…) são os do glossário, seção 24 do documento
de visão.

## 0. O princípio

Dono, 07/12/2026: "O mod está aqui para substituir essas ações. […] o nosso orquestrador, o mod em
si, entende e opera os personagens dentro dos tickets de operação."

O que isso quer dizer para o código:

- **O mod decide e o mod manda.** A cada rodada o mod lê a base, decide o que cada Morador faz e dá
  a ordem. Ele não liga uma opção do jogo para o jogo fazer sozinho (o cargo fixo do Shift + botão
  direito, o "curar" automático, o "levar ao depósito" do cargo de minerar).
- **O jogo executa.** Andar, animar, lutar, operar a máquina continuam sendo do jogo: o mod dá a
  ordem de uma ação, não reescreve a ação.
- **A prioridade é do mod.** Quem faz o quê primeiro sai das regras do mod (`domain/`) e das
  escolhas do jogador no menu, não da lista de cargos do jogo.

O 1.0 ainda não cumpre isso em tudo. A seção 7 diz onde cumpre e onde não.

## 1. O pacote

O mod é **um plugin**: uma DLL carregada pelo RE_Kenshi. Não há mod de conteúdo (ADR-020).

| Arquivo em `Kenshi\mods\LivingSettlements\` | O que é |
|---|---|
| `LivingSettlements.dll` | o mod inteiro |
| `LivingSettlements.mod` | mod FCS vazio, só para o launcher listar e ativar |
| `RE_Kenshi.json` | manifesto que o RE_Kenshi lê: `{ "Plugins": ["LivingSettlements.dll"] }` |
| `README.txt` | instalação e onde fica o log |

O mod não lê nem escreve nenhum arquivo de configuração: tudo o que o jogador decide fica dentro
do save (ADR-029 e ADR-032). O único arquivo que ele escreve é o log, `Kenshi\living_settlements.log`.

## 2. Bibliotecas de fora

| Biblioteca | Versão | Para que o mod usa | Como entra |
|---|---|---|---|
| Kenshi | 1.0.65 e 1.0.68 | o jogo | — |
| RE_Kenshi | 0.3.5 | carrega a DLL; o mod exporta `startPlugin` | instalado no jogo pelo dono |
| KenshiLib | 0.5.1 | tudo o que o mod lê e escreve no jogo (classes do jogo com os endereços das funções); `KenshiLib::AddHook` para os três ganchos do mod; `GetKenshiVersion` | `KenshiLib.lib`; cabeçalhos em `..\KenshiLib_Examples_deps\KenshiLib\Include` |
| MyGUI | a do jogo | o menu, o quadro de moradores e as janelas; só peles (skins) do próprio jogo | `MyGUIEngine_x64.lib` |
| Ogre | a do jogo | `Ogre::Vector3` e tipos de matemática | `OgreMain_x64.lib` |
| Visual C++ 2010 (toolset v100) | — | o compilador: o Kenshi usa a ABI do VS2010 | VS 2019/2022 com o toolset v100 |
| Python 3 | — | só ferramentas (`plugin/tools/gen_texts.py`, `tools/diagnostics/`) | — |

Regras de uso, as mesmas desde a refatoração:

1. **Nada de API inventada.** Toda função do jogo usada pelo mod existe nos cabeçalhos do KenshiLib,
   e o código cita arquivo e linha no comentário de quem a usa.
2. **C++03.** O toolset v100 não tem `auto`, lambda, `nullptr` nem `for` por intervalo.
3. **Conferência de imports a cada versão.** `dumpbin /imports` da DLL comparado com os exports das
   DLLs do jogo. No 1.0: 95 funções do KenshiLib, 36 do MyGUI, 2 do Ogre, nenhuma faltando.
4. **Um gancho de rodada.** Todo acesso ao jogo acontece na thread principal, dentro de
   `GameWorld::mainLoop_GPUSensitiveStuff` (ADR-014). Os outros dois ganchos são o de gravar e o de
   ler o save.

## 3. As partes de dentro

```
ui  ──lê──>  features (as "vistas" que cada função publica)
                 │
                 ├──> adapters   (única fronteira de escrita no jogo)
                 ├──> core       (rodada, portões, save, cargos, propostas)
                 └──> domain     (regras puras; não conhece o jogo)
```

Regras de dependência: `domain` não inclui nada do jogo nem das outras pastas; `ui` nunca lê o
mundo, só as vistas das funções; **toda ordem ao jogo passa por `adapters/OrderEmitter`**.

### 3.1 `domain/` — regras puras, testadas fora do jogo

| Módulo | Regra | Teste |
|---|---|---|
| `ReservationManager` | reservas (uma vaga, uma pessoa; unidades de um item) | `test_reservation` |
| `Requests` | cada falta da base vira um Pedido e passa pela mesma cadeia de solução (ADR-040) | `test_requests` |
| `HaulPolicy` | viagem do Coletor: quando chegou, quando escoar, qual depósito | `test_haulpolicy` |
| `CarrierRoute` | a Rota: quais trabalhos cabem numa caminhada e em que ordem | `test_carrierroute` |
| `HousePolicy` | Função do prédio, Papel do Morador da casa, Profissão, alcance do minerador | `test_housepolicy` |
| `PatrolRoute` | a ronda da Patrulha: lugares, formação, inimigo, socorro | `test_patrolroute` |
| `BarracksPolicy` | o Quartel: a vez de treinar, o turno de treino, a prova da ordem de treino | `test_barrackspolicy` |
| `EquipPolicy` | Classes de guarda, lugares do Equipamento padrão, categorias e subcategorias do Catálogo, padrão sugerido, quanto pedir às oficinas, virotes, o que cada classe treina | `test_equippolicy` |
| `VeinList` | a Lista de veios e a conferência periódica | `test_veinlist` |
| `Debouncer` | uma leitura só vale depois de N rodadas iguais | `test_debouncer` |

A décima primeira suíte, `test_writefence`, testa a parte pura de `core/LifecycleGate` (a cerca de escrita).

### 3.2 `adapters/` — fronteira com o jogo

| Módulo | Papel |
|---|---|
| `OrderEmitter` | o único escritor: andar, operar, pegar item, atacar, postura. Fecha sozinho fora do modo de agir, com a cerca de escrita fechada ou com a área em Observando |
| `BuildingKey` | a identidade de um prédio (o `uid` do jogo vem vazio em prédio novo) e "já está construído?" |
| `MineKind` | separa mina de minério, poço e pedreira (o jogo dá a mesma função às três) |

### 3.3 `core/` — o que toda função usa

| Módulo | Papel |
|---|---|
| `TickHost` | o gancho da rodada (a cada 10 s) e a ordem em que as funções rodam |
| `VersionGate` | versão desconhecida do jogo: o mod não instala ganchos |
| `LifecycleGate` | modo da rodada e cerca de escrita (save, load, filas de thread) |
| `Territory` | o portão do território: o mod só opera dentro de uma base do jogador |
| `SaveState` | o estado do mod dentro do save: Moradores, Papéis, Casas, Postos, Patrulhas, Cargos do mod, Vetos, Lista de veios, estado das áreas |
| `JobLedger` | os Cargos que o mod deu; "devolver ao jogo"; cargo tirado à mão vira Veto |
| `Proposals` | o que uma área em Observando faria, para o jogador aprovar |
| `Roster` | os personagens do jogador (vivos) e os Postos, para o menu |
| `RunSwitches` | quais áreas rodam nesta rodada |
| `Diagnostics` | o log |
| `LsConfig` | constantes de compilação e a versão |

### 3.4 `features/` — uma função da base por módulo

| Módulo | Área | O que faz |
|---|---|---|
| `BaseSurvey` | leitura | o que a base tem; alimenta as páginas do menu |
| `Houses` | leitura | as Casas e o que há dentro de cada uma |
| `Staffing` | Trabalho | põe gente nas estações, mineradores nos veios; Lista de veios |
| `Construction` | Trabalho | Construtores para as obras |
| `Logistics` | Logística | Pedidos, Rotas dos Coletores, Escoamento, Coleta do chão |
| `CombatStance` | Defesa | quem luta e quem fica em "passivo" |
| `Patrols` | Defesa | Patrulhas; chama a Reserva quando há inimigo na base ou alguém em apuros |
| `Garrison` | Defesa | Torres: cada torre é um Posto mantido por ordem do mod, rodada a rodada; o cargo fixo do jogo é a reserva se a ordem não funcionar |
| `Armory` | Defesa | Catálogo de equipamento, Arsenal, vestir os guardas conforme a classe, pedido às oficinas |
| `Barracks` | Defesa | Quartel: treino em rodízio e descanso da Reserva |
| `Medics` | Saúde | médicos de plantão |
| `ClearJobs` | — | botão "limpar cargos" |
| `DevKit` | auxiliar | kit de teste (seção 5) |

Ordem de uma rodada: moradores (mortos, pelotão) → cargos do mod → leitura da base e das casas →
Saúde → Trabalho (obras, depois estações) → Defesa (postura, patrulhas, guarnição, Arsenal, Quartel) → Logística.

### 3.5 `ui/`

`MainMenu` (o menu, uma página por área), `ResidentBoard` (quadro de Moradores e as visões
Patrulhas e Classes, com arrastar e soltar), `LoadoutPanel` (janela do Equipamento padrão),
`BuildingPanel` (janela por prédio), `ControlPanel` (painel de desenvolvimento), `HouseLabels`, `Portraits`, `Texts` (todos os textos vêm de `ui/texts.tsv`, em
pt-BR e inglês; `plugin/tools/gen_texts.py` gera `TextTable.gen.h`).

### 3.6 `probes/`

Só `LifecycleProbe`: registra no log os sinais de save, load e filas do jogo (as linhas `M2`). É a
evidência de que a cerca de escrita está certa. As outras sondas e o "Marco 0" (retrato do mundo,
quadro de tarefas, política de estoque em sombra) foram retirados no 1.0: estavam desligados e
nenhuma função os usava. Continuam no histórico do git (até o commit do 0.8.0).

## 4. Auxiliares e complementos

| Auxiliar | Onde | Estado |
|---|---|---|
| Kit de teste (`DevKit`) | dentro da DLL, no painel de desenvolvimento | em uso; dá itens (construção, tecnologia, sementes, insumos), dá dinheiro (cats) e clona personagens. Dinheiro e clonagem marcados como não provados no log |
| Painel de desenvolvimento (`ControlPanel`) | dentro da DLL | em uso |
| Testes de unidade | `tests/unit/`, `tests/unit/run_tests.cmd` | 9 suítes, 873 verificações; rodam sem o jogo |
| Tabela de textos | `plugin/src/ui/texts.tsv` + `plugin/tools/gen_texts.py` | em uso |
| Leitores do FCS | `tools/diagnostics/fcs_dump.py`, `fcs_items.py` | usados para conferir dados do jogo base |
| Pacote do mod | `plugin/package/LivingSettlements/` | o que vai para a pasta do jogo, menos a DLL |

Planejados, **ainda não existem** (ficam para depois do 1.0, cada um com decisão do dono):

- **Sonda**: um segundo plugin, só de leitura, para responder perguntas sobre o jogo sem mexer no
  mod (primeiro uso: por que os itens do chão não aparecem na busca).
- Bibliotecas internas novas: caminhos dentro da base, leitura única da base por rodada, ordem de
  visita, inventário.
- Mod de conteúdo próprio: só com necessidade provada e ADR novo (ADR-020).

## 5. O que já foi provado no jogo

| Parte | Estado no 1.0 |
|---|---|
| Carga, versão, rodada, log, save | provado em várias partidas |
| Portão do território, moradores, papéis, casas, quadro | provado |
| Estações e mineradores (Trabalho), Construtores | provado |
| Postura de combate, médicos, guarnição por cargo fixo | provado |
| Lista de veios | provado (partida de 07/12) |
| Rota do Coletor (coleta e ida ao depósito) | uma rota de um trabalho rodou; a entrega foi concluída pelo jogo |
| Escoamento com operador na estação | **não provado** (regra nova do 0.8.0) |
| Coleta do chão | **não provado**: o mod nunca viu um item solto; a linha `CHAO (leitura)` vai dizer por quê |
| Patrulha que dá a volta pela base | **não provado** (0.8.0) |
| Ordem de atacar (`Character::attackTarget`) | **não provado** (0.8.0); se não pegar, o guarda anda até o inimigo |
| Morte e troca de pelotão | **não provado** (0.8.0) |
| Treino da Reserva: a ordem de usar o equipamento de treino | **não provado** (1.1.0); o log diz `TREINO: PROVADO -- o jeito N` |
| Torre por ordem do mod | **não provado** (1.2.0); o log diz `TORRE: PROVADO -- o jeito N`; se os três jeitos falharem, volta o cargo fixo (esse, provado) |
| Vestir o guarda com a peça do Arsenal | **não provado** (1.2.0); o log diz `VESTIR: PROVADO -- o jeito N` |
| Pedido de fabricação na bancada | **não provado** (1.2.0); o log diz `OFICINA: pedido ... PROVADO` |

A bateria de testes do dono está no relatório da sessão (`docs/refatoracao-2026-12/`).

## 6. Onde o mod opera e onde ainda entrega a decisão ao jogo

| Função | Como age no 1.0 | Quem decide a cada momento |
|---|---|---|
| Rotas dos Coletores (`Logistics`) | manda andar até a parada e faz a transferência na chegada | **o mod** |
| Patrulhas e Reserva (`Patrols`) | manda andar até o lugar; manda atacar o inimigo | **o mod** |
| Treino e descanso da Reserva (`Barracks`) | uma ordem por turno para usar o equipamento de treino; manda andar de volta ao Quartel | **o mod** (a ordem de treino ainda não foi provada em jogo) |
| Torres (`Garrison`) | confere o posto a cada rodada e manda de novo quem saiu da torre | **o mod** (a ordem ainda não foi provada em jogo; se os três jeitos falharem, volta ao cargo fixo e quem decide é o jogo) |
| Equipamento dos guardas (`Armory`) | manda o guarda andar até o Arsenal ou a bancada, troca a peça na chegada, põe pedido de fabricação na fila da bancada | **o mod** (vestir e pedir à bancada ainda não foram provados em jogo) |
| Postura de combate (`CombatStance`) | liga ou desliga a ordem "passivo" do personagem | o mod escolhe quem; **o jogo** decide a luta |
| Estações e veios (`Staffing`) | dá ao Morador um cargo fixo do jogo (o mesmo do Shift + botão direito) e o confere a cada rodada | **o jogo** (o Morador repete o cargo sozinho; é por isso que o minerador levava o minério) |
| Obras (`Construction`) | cargo fixo de construtor | **o jogo** |
| Médicos (`Medics`) | cargo fixo de médico | **o jogo** (escolhe quem curar e quando) |

As três últimas linhas são o que falta para o princípio da seção 0. O caminho, uma função por
vez, cada uma com decisão do dono e ADR (é mudança de base do mod):

1. **Médicos**: o mod escolhe o ferido mais grave e manda o médico tratar aquele ferido; ferido sem
   médico vai para uma cama. Resolve também os "parados na base" da partida de 07/12.
2. **Estações e veios**: o mod manda operar a estação (ordem de uma ação; `emitOperate` já existe e
   foi provado em jogo) e confere a cada rodada, em vez do cargo fixo.
3. **Obras**: o mesmo. (As torres passaram a ser por ordem do mod na 1.2.0.)

Enquanto isso não muda, os Coletores já tiram o produto antes de o cargo do jogo mandar o operador
carregar (Escoamento, 0.8.0).

## 7. Compilar, testar, empacotar

1. Compilar: `plugin\LivingSettlements.sln`, **Release | x64**. Esperado: 0 erros.
2. Testar: `tests\unit\run_tests.cmd <pasta nova>`; cada suíte imprime `N verificacoes, 0 falhas`.
3. Textos: depois de editar `texts.tsv`, `python plugin\tools\gen_texts.py`.
4. Empacotar: copiar `plugin\x64\Release\LivingSettlements.dll` para junto dos três arquivos de
   `plugin\package\LivingSettlements\`; essa pasta é o mod.
5. Instalar: jogo fechado; a DLL anterior é renomeada com sufixo de data e versão, nunca apagada.
