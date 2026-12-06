// Living Settlements -- ui/ControlPanel.cpp
// GUI v1 (painel de controle). ASCII-only. Padrao COPIADO do exemplo oficial
// KillButton (KenshiLib_Examples): hook em TitleScreen::_CONSTRUCTOR
// (TitleScreen.h:22), MyGUI::Gui::getInstancePtr, createWidgetReal com os
// skins nativos "Kenshi_WindowCX"/"Kenshi_Button1", eventMouseButtonClick.
// O callback de clique SO flipa toggles do mod (nenhuma escrita de jogo);
// as POCs/feicoes agem no proximo tick, atras da cerca de sempre.
#include "ui/ControlPanel.h"
#include "core/PocEnv.h"
#include "core/Porters.h"
#include "core/Demands.h"
#include "core/Diagnostics.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "core/TickHost.h"

#include <kenshi/gui/TitleScreen.h>
#include <kenshi/Globals.h>          // global ou (GameWorld*)
#include <kenshi/GameWorld.h>        // ou->player
#include <kenshi/PlayerInterface.h>  // focusCamera(pos) -- clique foca a camera
#include <kenshi/Character.h>        // selected character (resident test button)
#include <ogre/OgreVector3.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Window.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_Colour.h>      // cor por estado da linha de demanda
#include <mygui/MyGUI_Delegate.h>

#include <core/Functions.h>   // KenshiLib::AddHook / GetRealAddress

#include <string>
#include <sstream>

namespace ls {
namespace ui {

namespace {

MyGUI::Button* g_btnOrch = 0;
MyGUI::Button* g_btnGarrison = 0;
MyGUI::Button* g_btnHaul = 0;
MyGUI::Button* g_btnHaulOnce = 0;
MyGUI::Button* g_btnMed = 0;
MyGUI::Button* g_btnTur = 0;
MyGUI::Button* g_btnWipe = 0;
MyGUI::Button* g_btnPorters = 0;
MyGUI::Button* g_btnDemands = 0;

// --- "Base" window (steps 0.2 and 0.4): shows the territory gate state and
// carries the test button that marks the selected character as resident.
MyGUI::Window* g_stateWin = 0;
MyGUI::Button* g_btnGateState = 0;
MyGUI::Button* g_btnResident = 0;

// --- Janela "Demandas": espelho do quadro que o transporte publica por
// rodada (core/Demands). v2 (dono, 28/07): cada linha ganha COR por estado
// e, no clique, FOCA a camera no alvo daquela demanda (o char/predio) --
// deixa de ser texto morto. O alvo (posicao) e capturado por linha no
// refresh (igual g_porterRowHand: a lista muda entre rodadas, entao o clique
// age sobre o que estava na tela, nao sobre um indice que ja mudou).
static const int DEMAND_ROWS = 10;
MyGUI::Window* g_demandWin = 0;
MyGUI::Button* g_demandRow[DEMAND_ROWS] = { 0 };
MyGUI::Button* g_demandRefresh = 0;
bool  g_demandRowFocus[DEMAND_ROWS] = { false };
float g_demandRowX[DEMAND_ROWS] = { 0 };
float g_demandRowY[DEMAND_ROWS] = { 0 };
float g_demandRowZ[DEMAND_ROWS] = { 0 };

// Cor da linha por estado (leitura instantanea do quadro).
MyGUI::Colour demandColour(int kind) {
    switch (kind) {
        case core::DEMAND_TRANSIT:    return MyGUI::Colour(0.55f, 0.85f, 1.00f); // azul: em movimento
        case core::DEMAND_PRODUCE:    return MyGUI::Colour(1.00f, 0.85f, 0.35f); // amarelo: produzir
        case core::DEMAND_STORED:     return MyGUI::Colour(0.60f, 0.85f, 0.60f); // verde: ja guardado
        case core::DEMAND_NO_STORAGE: return MyGUI::Colour(1.00f, 0.60f, 0.25f); // laranja: falta armazem
        case core::DEMAND_NO_PORTER:  return MyGUI::Colour(1.00f, 0.60f, 0.25f); // laranja: sem carregador
        case core::DEMAND_BLOCKED:    return MyGUI::Colour(1.00f, 0.40f, 0.40f); // vermelho: travado
        case core::DEMAND_WARN:       return MyGUI::Colour(1.00f, 0.78f, 0.45f); // ambar: aviso
        default:                      return MyGUI::Colour(0.82f, 0.82f, 0.82f); // neutro
    }
}

void refreshDemandWindow() {
    if (g_demandWin == 0) {
        return;
    }
    const std::vector<core::Demand>& d = core::demandsGet();
    for (int i = 0; i < DEMAND_ROWS; ++i) {
        if (g_demandRow[i] == 0) {
            continue;
        }
        if (i < static_cast<int>(d.size())) {
            g_demandRow[i]->setCaption(d[i].text);
            g_demandRow[i]->setTextColour(demandColour(d[i].kind));
            g_demandRowFocus[i] = d[i].hasFocus;
            g_demandRowX[i] = d[i].fx;
            g_demandRowY[i] = d[i].fy;
            g_demandRowZ[i] = d[i].fz;
        } else {
            g_demandRow[i]->setCaption(i == 0 ? "(sem dados ainda -- aguarde "
                                                "uma rodada)" : "");
            g_demandRow[i]->setTextColour(demandColour(core::DEMAND_INFO));
            g_demandRowFocus[i] = false;
        }
    }
}

// Clique numa linha: se ela tem alvo, pula a camera pra la (foco no
// char/predio). Leitura do mundo VIVO (global ou), main thread -- so move
// a camera, nao escreve estado de jogo (nao precisa da cerca).
void onDemandRow(MyGUI::WidgetPtr sender) {
    for (int i = 0; i < DEMAND_ROWS; ++i) {
        if (sender == g_demandRow[i]) {
            if (g_demandRowFocus[i] && ou != 0 && ou->player != 0) {
                ou->player->focusCamera(
                    Ogre::Vector3(g_demandRowX[i], g_demandRowY[i], g_demandRowZ[i]));
            }
            return;
        }
    }
}

void onDemandRefresh(MyGUI::WidgetPtr /*sender*/) {
    refreshDemandWindow();
}

// --- Janela "Carregadores": roster paginado, clique alterna a declaracao.
// So skins ja provadas (Kenshi_WindowCX/Kenshi_Button1). A GUI le apenas o
// ESPELHO do roster (core/Porters, refrescado pelo tick) e so muta estado do
// mod -- nenhuma leitura/escrita de jogo no clique (padrao do painel v1).
static const int PORTER_PAGE = 10;
MyGUI::Window* g_porterWin = 0;
MyGUI::Button* g_porterBtn[PORTER_PAGE] = { 0 };  // nome + [C] (alterna declarar)
MyGUI::Button* g_porterPostBtn[PORTER_PAGE] = { 0 }; // posto (cicla atribuicao)
MyGUI::Button* g_porterPrev = 0;
MyGUI::Button* g_porterNext = 0;
int g_porterPage = 0;
int g_porterIdx[PORTER_PAGE]; // indice no espelho; -1 = linha vazia
// IDENTIDADE da linha no momento do refresh (hand): o roster e reconstruido a
// cada rodada, entao um INDICE pode apontar p/ outra pessoa quando o clique
// chega (morte/recruta/saida) -- o clique age no hand, nunca no indice
// (achado de revisao 27/07: clicava em "Bob", declarava "Alice").
hand g_porterRowHand[PORTER_PAGE];

void refreshPorterWindow() {
    if (g_porterWin == 0) {
        return;
    }
    const std::vector<core::RosterEntry>& r = core::roster();
    int n = static_cast<int>(r.size());
    int pages = (n + PORTER_PAGE - 1) / PORTER_PAGE;
    if (pages < 1) {
        pages = 1;
    }
    if (g_porterPage >= pages) {
        g_porterPage = pages - 1;
    }
    if (g_porterPage < 0) {
        g_porterPage = 0;
    }
    {
        std::ostringstream cap;
        cap << "Carregadores " << core::porterCount() << " / postos "
            << core::postCount() << " (pag " << (g_porterPage + 1) << "/"
            << pages << ")";
        g_porterWin->setCaption(cap.str());
    }
    for (int i = 0; i < PORTER_PAGE; ++i) {
        if (g_porterBtn[i] == 0) {
            continue;
        }
        int idx = g_porterPage * PORTER_PAGE + i;
        if (idx < n) {
            g_porterIdx[i] = idx;
            g_porterRowHand[i] = r[idx].h;
            g_porterBtn[i]->setCaption(
                std::string(r[idx].porter ? "[C] " : "     ") + r[idx].name);
            if (g_porterPostBtn[i] != 0) {
                // Botao de posto: so faz sentido p/ quem e carregador.
                std::string pcap;
                if (!r[idx].porter) {
                    pcap = "-";
                } else if (r[idx].postName.empty()) {
                    pcap = "sem posto";
                } else {
                    pcap = r[idx].postName;
                }
                g_porterPostBtn[i]->setCaption(pcap);
            }
        } else {
            g_porterIdx[i] = -1;
            g_porterRowHand[i] = hand();
            g_porterBtn[i]->setCaption(n == 0 ? "(carregue um mundo)" : "-");
            if (g_porterPostBtn[i] != 0) {
                g_porterPostBtn[i]->setCaption("");
            }
        }
    }
}

void onPorterRow(MyGUI::WidgetPtr sender) {
    for (int i = 0; i < PORTER_PAGE; ++i) {
        if (sender == g_porterBtn[i]) {
            // Age no HAND capturado no refresh (identidade), nunca no indice.
            if (g_porterIdx[i] >= 0 && g_porterRowHand[i].isValid()) {
                core::togglePorter(g_porterRowHand[i]);
                refreshPorterWindow();
            }
            return;
        }
    }
}

void onPorterPost(MyGUI::WidgetPtr sender) {
    for (int i = 0; i < PORTER_PAGE; ++i) {
        if (sender == g_porterPostBtn[i]) {
            if (g_porterIdx[i] >= 0 && g_porterRowHand[i].isValid()) {
                Character* c = g_porterRowHand[i].getCharacter();
                if (c != 0 && core::isPorter(c)) { // verdade fresca, nao a do refresh
                    core::cyclePorterPost(g_porterRowHand[i]);
                    refreshPorterWindow();
                }
            }
            return;
        }
    }
}

void onPorterNav(MyGUI::WidgetPtr sender) {
    if (sender == g_porterPrev) {
        --g_porterPage;
    } else if (sender == g_porterNext) {
        ++g_porterPage;
    }
    refreshPorterWindow();
}

std::string label(const char* name, bool on) {
    return std::string(name) + ": " + (on ? "LIGADO" : "desligado");
}

void refreshCaptions() {
    const core::PocEnvState& e = core::pocEnv();
    if (g_btnOrch != 0) {
        g_btnOrch->setCaption(label("Orquestrador", e.orchestrator));
    }
    if (g_btnGarrison != 0) {
        g_btnGarrison->setCaption(label("Guarnicao", e.garrison));
    }
    if (g_btnHaul != 0) {
        // Laco CONTINUO de transporte (roda sempre que ligado; nao e 1 ciclo).
        g_btnHaul->setCaption(label("Transporte auto", e.haul));
    }
    if (g_btnHaulOnce != 0) {
        // Gatilho manual: forca UMA viagem agora, mesmo com o auto desligado.
        g_btnHaulOnce->setCaption(e.haulOnce ? "Forcar transporte: pedido..."
                                             : "Forcar 1 transporte agora");
    }
    if (g_btnMed != 0) {
        g_btnMed->setCaption(label("Medicos", e.medicRole));
    }
    if (g_btnTur != 0) {
        g_btnTur->setCaption(label("Torre (obs)", e.turEnabled));
    }
    if (g_btnWipe != 0) {
        g_btnWipe->setCaption(e.clearJobs ? "Limpar cargos: LIMPANDO..."
                                          : "Limpar todos os cargos");
    }
    if (g_btnPorters != 0) {
        std::ostringstream cap;
        cap << "Carregadores: " << core::porterCount();
        g_btnPorters->setCaption(cap.str());
    }
    if (g_btnDemands != 0) {
        g_btnDemands->setCaption("Demandas da colonia");
    }
    if (g_btnGateState != 0) {
        const core::GateView g = core::gateView();
        std::ostringstream cap;
        if (!g.roundSeen) {
            cap << "Aguardando o mundo";
        } else if (g.open) {
            cap << "Acordado: na base (" << g.playerBaseCount << ")";
        } else if (g.playerBaseCount > 0) {
            cap << "Dormindo: fora da base";
        } else {
            cap << "Dormindo: sem base";
        }
        g_btnGateState->setCaption(cap.str());
    }
    if (g_btnResident != 0) {
        std::ostringstream cap;
        cap << "Morador: marcar selecionado (" << core::residentCount() << ")";
        g_btnResident->setCaption(cap.str());
    }
}

// Test button of step 0.4. Reads the selected character (same pattern as the
// official KillButton example) and flips its resident mark in the mod state.
// Nothing in the game is changed.
void onResident(MyGUI::WidgetPtr /*sender*/) {
    Character* c = 0;
    if (ou != 0 && ou->player != 0) {
        c = ou->player->selectedCharacter.getCharacter();
    }
    if (c == 0) {
        diag::milestone("PAINEL: Morador -- nenhum personagem selecionado");
    } else {
        core::toggleResident(c);
    }
    refreshCaptions();
    diag::flush();
}

void onGateState(MyGUI::WidgetPtr /*sender*/) {
    refreshCaptions();
}

void onToggle(MyGUI::WidgetPtr sender) {
    core::PocEnvState& e = core::pocEnvMutable();
    const char* what = "?";
    bool now = false;
    if (sender == g_btnOrch) {
        e.orchestrator = !e.orchestrator;
        what = "Orquestrador";
        now = e.orchestrator;
    } else if (sender == g_btnGarrison) {
        e.garrison = !e.garrison;
        what = "Guarnicao";
        now = e.garrison;
    } else if (sender == g_btnHaul) {
        e.haul = !e.haul;
        what = "Transporte auto (laco continuo)";
        now = e.haul;
    } else if (sender == g_btnHaulOnce) {
        e.haulOnce = true; // a POC consome no proximo tick (dir.14)
        what = "Forcar 1 transporte agora";
        now = true;
    } else if (sender == g_btnMed) {
        e.medicRole = !e.medicRole;
        what = "Medicos (papel)";
        now = e.medicRole;
    } else if (sender == g_btnTur) {
        e.turEnabled = !e.turEnabled;
        what = "Torre (obs)";
        now = e.turEnabled;
    } else if (sender == g_btnWipe) {
        e.clearJobs = true; // a limpeza roda no proximo tick, atras da cerca,
                            // e desarma sozinha ao concluir
        what = "Limpar todos os cargos";
        now = true;
    } else if (sender == g_btnPorters) {
        if (g_porterWin != 0) {
            bool show = !g_porterWin->getVisible();
            g_porterWin->setVisible(show);
            if (show) {
                refreshPorterWindow();
            }
        }
        what = "Carregadores (aba)";
        now = (g_porterWin != 0 && g_porterWin->getVisible());
    } else if (sender == g_btnDemands) {
        if (g_demandWin != 0) {
            bool show = !g_demandWin->getVisible();
            g_demandWin->setVisible(show);
            if (show) {
                refreshDemandWindow();
            }
        }
        what = "Demandas (aba)";
        now = (g_demandWin != 0 && g_demandWin->getVisible());
    }
    refreshCaptions();
    diag::milestone(std::string("PAINEL: ") + what + " -> "
                    + (now ? "LIGADO" : "desligado") + " (ao vivo)");
    diag::flush();
}

MyGUI::Button* makeToggle(MyGUI::Widget* parent, float y, const char* name) {
    MyGUI::Button* b = parent->createWidgetReal<MyGUI::Button>(
        "Kenshi_Button1", 0.05f, y, 0.90f, 0.095f, MyGUI::Align::Default, name);
    b->eventMouseButtonClick += MyGUI::newDelegate(onToggle);
    return b;
}

// Hook do construtor do TitleScreen (mesmo ponto do exemplo oficial: a UI
// do jogo ja esta de pe). Recria a janela a cada title screen, como o
// exemplo (sem guard: o teardown da UI entre sessoes destroi os widgets).
TitleScreen* (*g_titleOrig)(TitleScreen*) = 0;

TitleScreen* titleHook(TitleScreen* thisptr) {
    TitleScreen* ts = g_titleOrig(thisptr);
    MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
    if (gui == 0) {
        return ts;
    }
    MyGUI::Window* w = gui->createWidgetReal<MyGUI::Window>(
        "Kenshi_WindowCX", 0.78f, 0.22f, 0.20f, 0.50f,
        MyGUI::Align::Default, "Window", "LSControlPanel");
    w->setCaption("Living Settlements");
    MyGUI::Widget* c = w->getClientWidget();
    g_btnOrch     = makeToggle(c, 0.008f, "LSBtnOrch");
    g_btnGarrison = makeToggle(c, 0.116f, "LSBtnGarrison");
    g_btnHaul     = makeToggle(c, 0.224f, "LSBtnHaul");
    g_btnHaulOnce = makeToggle(c, 0.332f, "LSBtnHaulOnce");
    g_btnMed      = makeToggle(c, 0.440f, "LSBtnMed");
    g_btnTur      = makeToggle(c, 0.548f, "LSBtnTur");
    g_btnWipe     = makeToggle(c, 0.656f, "LSBtnWipe");
    g_btnPorters  = makeToggle(c, 0.764f, "LSBtnPorters");
    g_btnDemands  = makeToggle(c, 0.872f, "LSBtnDemands");

    // Janela "Carregadores" (aba de declaracao; comeca oculta). Duas colunas
    // por linha: nome (alterna declarar) + posto (cicla atribuicao).
    g_porterWin = gui->createWidgetReal<MyGUI::Window>(
        "Kenshi_WindowCX", 0.54f, 0.22f, 0.23f, 0.50f,
        MyGUI::Align::Default, "Window", "LSPorterWindow");
    g_porterWin->setCaption("Carregadores");
    {
        MyGUI::Widget* pc = g_porterWin->getClientWidget();
        for (int i = 0; i < PORTER_PAGE; ++i) {
            g_porterIdx[i] = -1;
            g_porterBtn[i] = pc->createWidgetReal<MyGUI::Button>(
                "Kenshi_Button1", 0.03f, 0.010f + 0.082f * i, 0.60f, 0.075f,
                MyGUI::Align::Default, "");
            g_porterBtn[i]->eventMouseButtonClick += MyGUI::newDelegate(onPorterRow);
            g_porterPostBtn[i] = pc->createWidgetReal<MyGUI::Button>(
                "Kenshi_Button1", 0.64f, 0.010f + 0.082f * i, 0.33f, 0.075f,
                MyGUI::Align::Default, "");
            g_porterPostBtn[i]->eventMouseButtonClick += MyGUI::newDelegate(onPorterPost);
        }
        g_porterPrev = pc->createWidgetReal<MyGUI::Button>(
            "Kenshi_Button1", 0.03f, 0.845f, 0.45f, 0.10f,
            MyGUI::Align::Default, "");
        g_porterPrev->setCaption("< Anterior");
        g_porterPrev->eventMouseButtonClick += MyGUI::newDelegate(onPorterNav);
        g_porterNext = pc->createWidgetReal<MyGUI::Button>(
            "Kenshi_Button1", 0.52f, 0.845f, 0.45f, 0.10f,
            MyGUI::Align::Default, "");
        g_porterNext->setCaption("Proxima >");
        g_porterNext->eventMouseButtonClick += MyGUI::newDelegate(onPorterNav);
    }
    g_porterWin->setVisible(false);

    // Janela "Demandas" (quadro da logistica; comeca oculta).
    g_demandWin = gui->createWidgetReal<MyGUI::Window>(
        "Kenshi_WindowCX", 0.30f, 0.22f, 0.23f, 0.50f,
        MyGUI::Align::Default, "Window", "LSDemandWindow");
    g_demandWin->setCaption("Demandas da colonia");
    {
        MyGUI::Widget* dc = g_demandWin->getClientWidget();
        for (int i = 0; i < DEMAND_ROWS; ++i) {
            g_demandRow[i] = dc->createWidgetReal<MyGUI::Button>(
                "Kenshi_Button1", 0.03f, 0.010f + 0.082f * i, 0.94f, 0.075f,
                MyGUI::Align::Default, "");
            g_demandRow[i]->setCaption("");
            g_demandRow[i]->eventMouseButtonClick += MyGUI::newDelegate(onDemandRow);
        }
        g_demandRefresh = dc->createWidgetReal<MyGUI::Button>(
            "Kenshi_Button1", 0.03f, 0.845f, 0.94f, 0.10f,
            MyGUI::Align::Default, "");
        g_demandRefresh->setCaption("Atualizar");
        g_demandRefresh->eventMouseButtonClick += MyGUI::newDelegate(onDemandRefresh);
    }
    g_demandWin->setVisible(false);

    // "Base" window, right under the main panel.
    g_stateWin = gui->createWidgetReal<MyGUI::Window>(
        "Kenshi_WindowCX", 0.78f, 0.73f, 0.20f, 0.16f,
        MyGUI::Align::Default, "Window", "LSStateWindow");
    g_stateWin->setCaption("Living Settlements - Base");
    {
        MyGUI::Widget* sc = g_stateWin->getClientWidget();
        g_btnGateState = sc->createWidgetReal<MyGUI::Button>(
            "Kenshi_Button1", 0.05f, 0.04f, 0.90f, 0.40f,
            MyGUI::Align::Default, "LSBtnGateState");
        g_btnGateState->eventMouseButtonClick += MyGUI::newDelegate(onGateState);
        if (LS_ENABLE_SAVE_STATE) {
            g_btnResident = sc->createWidgetReal<MyGUI::Button>(
                "Kenshi_Button1", 0.05f, 0.52f, 0.90f, 0.40f,
                MyGUI::Align::Default, "LSBtnResident");
            g_btnResident->eventMouseButtonClick += MyGUI::newDelegate(onResident);
        } else {
            g_btnResident = 0;
        }
    }
    refreshCaptions();
    diag::milestone("PAINEL de controle criado (janela 'Living Settlements'; "
                    "toggles ao vivo -- poc.txt e so o default de boot)");
    return ts;
}

} // namespace

void refreshControlPanelCaptions() {
    if (g_btnOrch == 0) {
        return; // painel ainda nao criado (antes da title screen)
    }
    refreshCaptions();
    // Janelas abertas tambem se mantem frescas sem clique (dir.20).
    if (g_porterWin != 0 && g_porterWin->getVisible()) {
        refreshPorterWindow();
    }
    if (g_demandWin != 0 && g_demandWin->getVisible()) {
        refreshDemandWindow();
    }
}

bool installControlPanel() {
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&TitleScreen::_CONSTRUCTOR),
            titleHook, &g_titleOrig)) {
        diag::error("PAINEL: falha ao instalar o hook do TitleScreen -- "
                    "seguindo sem GUI (poc.txt continua valendo)");
        return false;
    }
    diag::milestone("PAINEL: hook do TitleScreen instalado");
    return true;
}

} // namespace ui
} // namespace ls
