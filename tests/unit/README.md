# tests/unit

Testes das regras puras do mod (`plugin/src/domain`, e a parte pura de `core/LifecycleGate`). Não
dependem do KenshiLib nem do jogo.

## Rodar

```
tests\unit\run_tests.cmd <pasta de saída que ainda não existe>
```

O script usa o compilador do Visual C++ 2010 x64 (o mesmo toolset do plugin), compila cada suíte
com as fontes de que ela precisa e roda. Os binários vão para a pasta de saída. Cada suíte imprime
`N verificacoes, 0 falhas` e `OK`.

## As suítes

| Suíte | O que testa |
| --- | --- |
| `test_reservation` | reservas: lote tudo-ou-nada, dois donos no mesmo recurso, expiração |
| `test_debouncer` | uma leitura só vale depois de N rodadas iguais |
| `test_writefence` | a cerca de escrita (save, load, filas de thread) |
| `test_requests` | o livro de pedidos e a cadeia de solução |
| `test_housepolicy` | função do prédio, papel do morador da casa, profissão |
| `test_patrolroute` | a ronda da patrulha: lugares, formação, inimigo, socorro |
| `test_barrackspolicy` | o Quartel: de quem é a vez de treinar, o turno de treino, qual jeito de dar a ordem funciona |
| `test_equippolicy` | classes de guarda, lugares e subcategorias do equipamento, padrão sugerido, quanto pedir às oficinas, virotes, o que cada classe treina |
| `test_haulpolicy` | viagem do coletor: chegada, escoamento, escolha do depósito |
| `test_veinlist` | a lista de veios e a conferência periódica |
| `test_carrierroute` | a rota: quais trabalhos cabem numa caminhada e em que ordem |
