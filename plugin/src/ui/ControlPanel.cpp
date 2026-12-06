// Living Settlements -- ui/ControlPanel.cpp
// Development tools: a small hidden window (opened from the menu, in
// Ajustes) with what a developer needs and a player does not. ASCII only.
// It also owns the TitleScreen hook where every window of the mod is
// created (same point as the official KenshiLib example: the game UI is up).
//
// Everything the player configures lives in the menu (ui/MainMenu) and in
// the save (ADR-029). The old windows "Carregadores" and "Demandas" are gone:
// carriers are a role in Moradores, posts and requests are in Logistica.
//
// Verified symbols: TitleScreen::_CONSTRUCTOR (TitleScreen.h:22),
// MyGUI::Gui::getInstancePtr, createWidgetReal, eventMouseButtonClick.
#include "ui/ControlPanel.h"
#include "ui/MainMenu.h"
#include "core/RunSwitches.h"
#include "core/Diagnostics.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "core/TickHost.h"

#include <kenshi/gui/TitleScreen.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Window.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_Delegate.h>

#include <core/Functions.h>   // KenshiLib::AddHook / GetRealAddress

#include <string>

namespace ls {
namespace ui {

namespace {

MyGUI::Window* g_mainWin = 0;
MyGUI::Button* g_btnArea[core::AREA_COUNT] = { 0 };
MyGUI::Button* g_btnHaulOnce = 0;
MyGUI::Button* g_btnWipe = 0;

std::string areaLabel(core::Area a) {
    return std::string(core::areaLogName(a)) + ": "
         + core::areaStateLogName(core::areaState(a));
}

void refreshCaptions() {
    const core::RunSwitches& e = core::runSwitches();
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        if (g_btnArea[a] != 0) {
            g_btnArea[a]->setCaption(areaLabel(static_cast<core::Area>(a)));
        }
    }
    if (g_btnHaulOnce != 0) {
        g_btnHaulOnce->setCaption(e.haulOnce ? "Forcar transporte: pedido..."
                                             : "Forcar 1 transporte agora");
    }
    if (g_btnWipe != 0) {
        g_btnWipe->setCaption(e.clearJobs ? "Limpar cargos: LIMPANDO..."
                                          : "Limpar TODOS os cargos");
    }
}

void onButton(MyGUI::WidgetPtr sender) {
    core::RunSwitches& e = core::runSwitchesMutable();
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        if (sender != g_btnArea[a]) {
            continue;
        }
        // Desligado -> Observando -> Agindo -> Desligado.
        const core::Area area = static_cast<core::Area>(a);
        core::AreaState next = core::AREA_OFF;
        switch (core::areaState(area)) {
            case core::AREA_OFF:       next = core::AREA_OBSERVING; break;
            case core::AREA_OBSERVING: next = core::AREA_ACTING; break;
            default:                   next = core::AREA_OFF; break;
        }
        core::setAreaState(area, next);   // logs the change
        core::applyAreaStates();
        refreshCaptions();
        refreshMainMenu();
        diag::flush();
        return;
    }
    const char* what = "?";
    if (sender == g_btnHaulOnce) {
        // One trip now, as if the area were acting, for the first request
        // that is ready. Logistics consumes it on its next round.
        e.haulOnce = true;
        what = "Forcar 1 transporte agora";
    } else if (sender == g_btnWipe) {
        // Removes EVERY job of every character (not only the mod's): the
        // clean runs on the next rounds, behind the fence, and disarms
        // itself. The player's tool for the same thing, limited to the jobs
        // the mod gave, is "Devolver tudo ao jogo" in Ajustes.
        e.clearJobs = true;
        what = "Limpar TODOS os cargos";
    }
    refreshCaptions();
    diag::milestone(std::string("FERRAMENTAS DE DEV: ") + what + " (pedido)");
    diag::flush();
}

// The X of the window. A Kenshi_WindowCX window does nothing by itself when
// its X is pressed: without this handler it cannot be closed.
void onWindowButton(MyGUI::Window* sender, const std::string& button) {
    if (sender != 0 && button == "close") {
        sender->setVisible(false);
        refreshMainMenu();   // the Ajustes button shows open / closed
    }
}

MyGUI::Button* makeButton(MyGUI::Widget* parent, float y, const char* name) {
    MyGUI::Button* b = parent->createWidgetReal<MyGUI::Button>(
        "Kenshi_Button1", 0.05f, y, 0.90f, 0.13f, MyGUI::Align::Default, name);
    b->eventMouseButtonClick += MyGUI::newDelegate(onButton);
    return b;
}

// Hook of the TitleScreen constructor. The windows are created again at
// every title screen (the game destroys its UI between sessions).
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
        "Kenshi_WindowCX", 0.78f, 0.22f, 0.20f, 0.40f,
        MyGUI::Align::Default, "Window", "LSControlPanel");
    w->setCaption("LS - ferramentas de dev");
    w->eventWindowButtonPressed += MyGUI::newDelegate(onWindowButton);
    g_mainWin = w;
    MyGUI::Widget* c = w->getClientWidget();
    g_btnArea[core::AREA_WORK]      = makeButton(c, 0.01f, "LSBtnWork");
    g_btnArea[core::AREA_LOGISTICS] = makeButton(c, 0.16f, "LSBtnLogistics");
    g_btnArea[core::AREA_DEFENSE]   = makeButton(c, 0.31f, "LSBtnDefense");
    g_btnArea[core::AREA_HEALTH]    = makeButton(c, 0.46f, "LSBtnHealth");
    g_btnHaulOnce                   = makeButton(c, 0.66f, "LSBtnHaulOnce");
    g_btnWipe                       = makeButton(c, 0.82f, "LSBtnWipe");
    refreshCaptions();
    g_mainWin->setVisible(false);   // opened from the menu (Ajustes)
    diag::milestone("FERRAMENTAS DE DEV: janela criada, oculta (abre em "
                    "Ajustes > ferramentas de desenvolvimento)");
    createMainMenu(gui);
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

void refreshControlPanelCaptions() {
    if (g_mainWin == 0) {
        return;   // before the first title screen
    }
    // Between the game tearing its UI down and the next title screen the
    // window is a dead pointer: ask MyGUI (MyGUI_Gui.h:104) before using it.
    MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
    if (gui == 0 || gui->findWidgetT("LSControlPanel", false) == 0) {
        g_mainWin = 0;
        return;
    }
    refreshMainMenu();
    refreshCaptions();
}

bool installControlPanel() {
    if (KenshiLib::SUCCESS != KenshiLib::AddHook(
            KenshiLib::GetRealAddress(&TitleScreen::_CONSTRUCTOR),
            titleHook, &g_titleOrig)) {
        diag::error("MENU: falha ao instalar o hook do TitleScreen -- o mod "
                    "segue sem janelas (nada pode ser configurado)");
        return false;
    }
    diag::milestone("MENU: hook do TitleScreen instalado");
    return true;
}

} // namespace ui
} // namespace ls
