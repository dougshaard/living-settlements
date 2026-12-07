# Living Settlements

Um mod de automação de base para **Kenshi**. Você diz quem mora na base e qual é o papel de cada
um; o mod observa a base a cada dez segundos e opera os moradores: quem trabalha em qual estação,
quem carrega o quê, quem patrulha, quem fica na torre, quem cuida dos feridos.

É um plugin nativo (uma DLL), carregado pelo [RE_Kenshi](https://github.com/BFrizzleFoShizzle/RE_Kenshi)
com os bindings do [KenshiLib](https://github.com/KenshiReclaimer/KenshiLib). Não tem mod de
conteúdo: funciona com o jogo base.

**Versão 1.2.0.** O 1.0.0 é o primeiro pacote fechado: o que existe está organizado e documentado, mas nem
tudo foi provado em jogo. A tabela abaixo diz o que foi.

## O que o mod faz

| Área | O que faz | Provado em jogo |
| --- | --- | --- |
| Moradores | quadro de arrastar e soltar: papel, casa, profissão; morador morto sai da lista | sim (morte: não) |
| Trabalho | põe gente nas estações e nos veios, por casa, habilidade e distância; construtores para as obras | sim |
| Logística | cada falta vira um pedido; os coletores andam uma rota com vários trabalhos, tiram o produto das estações e dos veios e guardam nos depósitos | em parte (uma rota de um trabalho) |
| Logística | pegar item solto no chão | não |
| Defesa | só os guardas lutam; patrulhas que andam a base em grupo e atacam inimigo dentro dela | postura: sim; patrulha nova e ataque: não |
| Defesa | torres: cada torre é um posto que o mod mantém por ordem, rodada a rodada (Atirador primeiro, depois a habilidade); se a ordem não funcionar, volta ao cargo fixo do jogo | cargo fixo: sim; ordem por rodada: não |
| Defesa | Quartel: os guardas sem patrulha e sem torre (a Reserva) treinam em rodízio no equipamento de treino e descansam junto do Quartel; só saem, em grupo, com inimigo na base ou alguém em apuros | não |
| Defesa | classes de guarda (Tanque, Atirador, Assalto, Socorrista) e equipamento padrão de cada uma, escolhido num catálogo de todo o equipamento do jogo; em paz o guarda busca a peça no Arsenal (recipientes do Quartel) e veste; o que falta é pedido às oficinas | não |
| Saúde | mantém médicos de plantão conforme o número de feridos | sim |
| Menu | uma janela dentro do jogo, em português e inglês; cada área pode ficar Desligada, Observando (só propõe) ou Agindo | sim |

Tudo o que o jogador decide fica dentro do save. O mod não lê nem escreve arquivo de configuração.

## Requisitos

- **Kenshi 1.0.65 ou 1.0.68** (Steam ou GOG).
- **RE_Kenshi 0.3.5** e **KenshiLib 0.5.1**.
- Para compilar: Visual Studio 2019 ou mais novo com o toolset **Visual C++ 2010 (v100)** (o
  Kenshi usa a ABI do VS2010) e o repositório
  [KenshiLib_Examples_deps](https://github.com/BFrizzleFoShizzle/KenshiLib_Examples_deps) clonado
  **ao lado** desta pasta, em `../KenshiLib_Examples_deps` (rode o `Setup.bat` dele uma vez).

## Instalar

1. Copie a pasta do pacote (`LivingSettlements.dll`, `LivingSettlements.mod`, `RE_Kenshi.json`,
   `README.txt`) para `<Kenshi>/mods/LivingSettlements/`.
2. Ative **LivingSettlements** no launcher do Kenshi.
3. No jogo, abra o menu do mod, confirme a base e ponha as áreas em Observando ou Agindo.

O mod escreve `living_settlements.log` na pasta do Kenshi: é onde se vê o que ele leu e decidiu.

## Compilar e testar

```
plugin\LivingSettlements.sln      Release | x64   ->  plugin\x64\Release\LivingSettlements.dll
tests\unit\run_tests.cmd <pasta nova>             ->  11 suítes, "N verificacoes, 0 falhas"
```

Os testes cobrem as regras puras (`plugin/src/domain`) e não precisam do jogo.

## Como o código está organizado

[ARQUITETURA.md](ARQUITETURA.md) descreve as bibliotecas de fora, as partes de dentro, os
auxiliares, o que já foi provado e onde o mod ainda entrega a decisão ao jogo. Em resumo:

```
plugin/src/domain/    regras puras, testadas fora do jogo (não conhecem o jogo)
plugin/src/adapters/  a fronteira com o jogo; OrderEmitter é o único que escreve nele
plugin/src/core/      rodada, portões de segurança, estado no save, cargos, propostas
plugin/src/features/  uma função da base por módulo (trabalho, logística, patrulhas...)
plugin/src/ui/        o menu, o quadro de moradores, os textos (texts.tsv)
plugin/src/probes/    a sonda do ciclo de vida (save, load), a única que ficou
tests/unit/           testes das regras
plugin/package/       os arquivos do mod que acompanham a DLL
```

Regras da casa:

- Todo acesso ao jogo acontece na thread principal, num único gancho.
- Toda escrita no jogo passa por um único emissor, atrás de uma cerca que respeita save e load.
- O mod não toca em quem o jogador selecionou.
- Versão do jogo desconhecida: o plugin não instala nada e registra o motivo no log.
- O código não inventa API do jogo: tudo o que ele chama está nos cabeçalhos do KenshiLib.

O histórico das versões está em [CHANGELOG.md](CHANGELOG.md).

## Licença

GPLv3 — veja [LICENSE](LICENSE). O KenshiLib é GPLv3, então o mod também é.
