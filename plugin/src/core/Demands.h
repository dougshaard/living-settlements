// Living Settlements -- core/Demands.h
// -----------------------------------------------------------------
// QUADRO DE DEMANDAS (diretriz 13, saindo do log p/ a GUI): o transporte
// (Poc029) publica aqui, a cada rodada, o retrato acionavel da logistica --
// o que esta EM TRANSPORTE, o que falta PRODUZIR, onde falta ARMAZEM ou
// CARREGADOR, e quem esta TRAVADO. A GUI le apenas este espelho (mesmo
// padrao do roster em core/Porters): nenhuma leitura de mundo no clique.
//
// v2 (dono, 28/07: "linhas mortas... mais visual e mais reativo"): cada
// demanda deixa de ser texto puro e passa a carregar ESTADO (cor) e um ALVO
// (posicao no mundo) -- a GUI colore por estado e, no clique, foca a camera
// no alvo. Posicao guardada como 3 floats de proposito (sem arrastar Ogre
// p/ dentro do core; a UI reconstroi o Vector3).
//
// Main thread only (produtor e consumidor rodam nela; ADR-014).
// -----------------------------------------------------------------
#ifndef LS_CORE_DEMANDS_H
#define LS_CORE_DEMANDS_H

#include <string>
#include <vector>

namespace ls {
namespace core {

// Estado/semantica de cada linha -- define a COR na GUI e a leitura rapida.
enum DemandKind {
    DEMAND_INFO = 0,    // neutro (cabecalho, "logistica em dia", desligado)
    DEMAND_TRANSIT,     // carga em movimento (um carregador levando)
    DEMAND_PRODUCE,     // falta PRODUZIR/minerar o insumo
    DEMAND_STORED,      // ja esta em deposito (o operador nativo alcanca)
    DEMAND_NO_STORAGE,  // ha o item mas nenhum deposito com espaco
    DEMAND_NO_PORTER,   // falta carregador declarado/livre
    DEMAND_BLOCKED,     // produtor TRAVADO por saida cheia (caso Kairn)
    DEMAND_WARN         // aviso de declaracao/risco (posto orfao, carga em corpo)
};

// Uma linha do quadro: texto pronto p/ exibir + estado + alvo opcional.
struct Demand {
    std::string text;
    int         kind;      // DemandKind
    bool        hasFocus;  // tem alvo p/ focar a camera no clique?
    float       fx, fy, fz; // posicao do alvo no mundo (quando hasFocus)
    Demand() : kind(DEMAND_INFO), hasFocus(false), fx(0), fy(0), fz(0) {}
};

// Substitui o quadro inteiro (chamado pelo transporte ao fim da rodada).
void demandsSet(const std::vector<Demand>& lines);

// Quadro corrente (linhas prontas p/ exibir; cap aplicado no produtor).
const std::vector<Demand>& demandsGet();

} // namespace core
} // namespace ls

#endif // LS_CORE_DEMANDS_H
