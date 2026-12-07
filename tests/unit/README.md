# tests/unit

Testes do núcleo puro (`plugin/src/domain`). Ele não depende do KenshiLib nem do jogo,
então compila e roda em qualquer toolchain.

## Rodar

```sh
# g++ / clang
g++ -std=c++03 -Wall -Wextra -I../../plugin/src \
    ../../plugin/src/domain/ReservationManager.cpp test_reservation.cpp \
    -o test_reservation && ./test_reservation

# MSVC (Developer Prompt)
cl /EHsc /W4 /I..\..\plugin\src ..\..\plugin\src\domain\ReservationManager.cpp test_reservation.cpp /Fe:test_reservation.exe && test_reservation.exe
```

Saída esperada: `N verificacoes, 0 falhas` + `OK` (exit code 0).

## O que os testes cobrem

`test_reservation.cpp` — o gerenciador de reservas:

- reserva disponível básica e com dois carregadores
- aquisição atômica do lote (tudo-ou-nada), incluindo item + capacidade juntos
- agregação e fusão de pedidos do mesmo dono no mesmo recurso
- dois donos disputando o mesmo recurso
- guarda de overflow (INT_MAX)
- expiração de lease, inclusive parcial e multi-recurso
- liberação por dono e reaquisição individual
- pedidos inválidos e consultas a recursos inexistentes
- reconciliação do físico pra cima e pra baixo
- versão monotônica da reserva
- descrição legível pro log

O contrato de unicidade (um lease por par recurso/dono), a guarda de overflow e o
rollback sob exceção no commit são os invariantes centrais do gerenciador, e estão
cobertos pelos casos acima. Os demais arquivos (`test_workcore`, `test_taskboard`,
`test_intent`, `test_assignment`, `test_stockpolicy`, `test_writefence`) cobrem o resto
do núcleo — modelo de dados, quadro de tarefas, pool de trabalhadores, debounce, ledger
de intenções, atribuição, política de estoque e a cerca de escrita.

`test_requests.cpp` cobre o livro de pedidos (ADR-040) e `test_housepolicy.cpp` cobre as
regras de "Função do prédio" (`domain/HousePolicy`): o papel que cada função dá, que estação
ao ar livre vai para que casa, quem pode trabalhar onde, a escolha por habilidade e distância,
a troca por habilidade, quantos construtores a base quer, a demanda de moradores de uma casa
e as profissões (Minerador, Refinador: que estação cada uma pega e o alcance do minerador).

`test_patrolroute.cpp` cobre as regras da ronda de uma patrulha (`domain/PatrolRoute`): juntar
pontos de trabalho próximos num só lugar, ordenar os lugares em volta do centro da base, qual
é o próximo lugar, onde o guarda para (perto, nunca em cima, um lado por visita) e como vários
guardas começam espalhados pela ronda.
