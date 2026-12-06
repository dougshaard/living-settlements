// Living Settlements -- ui/ControlPanel.cpp
// GUI v1 (painel de controle). ASCII-only. Padrao COPIADO do exemplo oficial
// KillButton (KenshiLib_Examples): hook em TitleScreen::_CONSTRUCTOR
// (TitleScreen.h:22), MyGUI::Gui::getInstancePtr, createWidgetReal com os
// skins nativos "Kenshi_WindowCX"/"Kenshi_Button1", eventMouseButtonClick.
// O callback de clique SO flipa toggles do mod (nenhuma escrita de jogo);
// as POCs/feicoes agem no proximo tick, atras da cerca de sempre.
#include "ui/ControlPanel.h"
#include "ui/MainMenu.h"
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

// Since step 0.5 this panel is the DEVELOPMENT TOOLS window: hidden until
// the player asks for it in the menu (Ajustes). The product is ui/MainMenu.
MyGUI::Window* g_mainWin = 0;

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

// Without the state module (LS_ENABLE_SAVE_STATE off) there are no area
// states: the four buttons go back to flipping the poc.txt toggles.
bool& legacyToggle(core::Area a) {
    core::PocEnvState& e = core::pocEnvMutable();
    switch (a) {
        case core::AREA_WORK:      return e.orchestrator;
        case core::AREA_LOGISTICS: return e.haul;
        case core::AREA_DEFENSE:   return e.garrison;
        default:                   return e.medicRole;
    }
}

std::string areaLabel(core::Area a) {
    if (!LS_ENABLE_SAVE_STATE) {
        return label(core::areaLogName(a), legacyToggle(a));
    }
    return std::string(core::areaLogName(a)) + ": "
         + core::areaStateLogName(core::areaState(a));
}

void cycleArea(core::Area a) {
    if (!LS_ENABLE_SAVE_STATE) {
        bool& t = legacyToggle(a);
        t = !t;
        return;
    }
    core::AreaState next = core::AREA_OFF;
    switch (core::areaState(a)) {
        case core::AREA_OFF:       next = core::AREA_OBSERVING; break;
        case core::AREA_OBSERVING: next = core::AREA_ACTING; break;
        default:                   next = core::AREA_OFF; break;
    }
    core::setAreaState(a, next); // logs the change
    core::applyAreaStates();
}

void refreshCaptions();

void refreshCaptions() {
    const core::PocEnvState& e = core::pocEnv();
    // The four product toggles now mirror the area states (ADR-035); a
    // click cycles Desligado -> Observando -> Agindo.
    if (g_btnOrch != 0) {
        g_btnOrch->setCaption(areaLabel(core::AREA_WORK));
    }
    if (g_btnGarrison != 0) {
        g_btnGarrison->setCaption(areaLabel(core::AREA_DEFENSE));
    }
    if (g_btnHaul != 0) {
        g_btnHaul->setCaption(areaLabel(core::AREA_LOGISTICS));
    }
    if (g_btnHaulOnce != 0) {
        // Gatilho manual: forca UMA viagem agora, mesmo com o auto desligado.
        g_btnHaulOnce->setCaption(e.haulOnce ? "Forcar transporte: pedido..."
                                             : "Forcar 1 transporte agora");
    }
    if (g_btnMed != 0) {
        g_btnMed->setCaption(areaLabel(core::AREA_HEALTH));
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
}

void onToggle(MyGUI::WidgetPtr sender) {
    core::PocEnvState& e = core::pocEnvMutable();
    const char* what = "?";
    bool now = false;
    if (sender == g_btnOrch || sender == g_btnGarrison || sender == g_btnHaul
        || sender == g_btnMed) {
        cycleArea(sender == g_btnOrch ? core::AREA_WORK
                  : sender == g_btnGarrison ? core::AREA_DEFENSE
                  : sender == g_btnHaul ? core::AREA_LOGISTICS
                  : core::AREA_HEALTH);
        refreshCaptions();
        refreshMainMenu();
        diag::flush();
        return;
    }
    if (sender == g_btnHaulOnce) {
        e.haulOnce = true; // a POC consome no proximo tick (dir.14)
        what = "Forcar 1 transporte agora";
        now = true;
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
    // No world is loaded at the title screen: forget the previous one.
    core::onTitleScreen();
    MyGUI::Window* w = gui->createWidgetReal<MyGUI::Window>(
        "Kenshi_WindowCX", 0.78f, 0.22f, 0.20f, 0.50f,
        MyGUI::Align::Default, "Window", "LSControlPanel");
    w->setCaption("LS - ferramentas de dev");
    g_mainWin = w;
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
    // The legacy turret POC does not run with the state module on (it gives
    // jobs outside the area states and the residents list): no button then.
    if (LS_ENABLE_SAVE_STATE && g_btnTur != 0) {
        g_btnTur->setVisible(false);
    }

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

    refreshCaptions();
    g_mainWin->setVisible(false); // dev tools: shown from the menu (Ajustes)
    diag::milestone("PAINEL de dev criado, oculto (abre em Ajustes > "
                    "ferramentas de desenvolvimento)");
    if (LS_ENABLE_SAVE_STATE) {
        createMainMenu(gui);
    } else {
        g_mainWin->setVisible(true); // no menu without the state module
    }
    return ts;
}

} // namespace

void setDevToolsVisible(bool visible) {
    if (g_mainWin != 0) {
        g_mainWin->setVisible(visible);
        if (visible) {
            refreshCaptions();
        }
    }
}

bool devToolsVisible() {
    return g_mainWin != 0 && g_mainWin->getVisible();
}

void togglePorterWindow() {
    if (g_porterWin != 0) {
        const bool showIt = !g_porterWin->getVisible();
        g_porterWin->setVisible(showIt);
        if (showIt) {
            refreshPorterWindow();
        }
    }
}

void toggleDemandWindow() {
    if (g_demandWin != 0) {
        const bool showIt = !g_demandWin->getVisible();
        g_demandWin->setVisible(showIt);
        if (showIt) {
            refreshDemandWindow();
        }
    }
}

void refreshControlPanelCaptions() {
    if (g_btnOrch == 0) {
        return; // painel ainda nao criado (antes da title screen)
    }
    refreshMainMenu();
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
