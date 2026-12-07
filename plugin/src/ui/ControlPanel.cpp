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
#include "ui/LoadoutPanel.h"
#include "core/RunSwitches.h"
#include "core/Diagnostics.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "core/TickHost.h"
#include "features/DevKit.h"

#include <kenshi/gui/TitleScreen.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Window.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_Delegate.h>

#include <core/Functions.h>   // KenshiLib::AddHook / GetRealAddress

#include <algorithm>   // std::stable_sort
#include <sstream>
#include <vector>
#include <string>

namespace ls {
namespace ui {

namespace {

MyGUI::Window* g_mainWin = 0;
MyGUI::Button* g_btnArea[core::AREA_COUNT] = { 0 };
MyGUI::Button* g_btnHaulOnce = 0;
MyGUI::Button* g_btnWipe = 0;
// The window is open? Kept apart from the widget, so the main loop can ask
// every frame without touching a pointer the game may have destroyed.
bool g_devOpen = false;

// ---- Test kit (features/DevKit) ----
MyGUI::Button* g_kitGroup = 0;     // which items: construction, research...
MyGUI::Button* g_kitItem = 0;      // shows the item; click = next
MyGUI::Button* g_kitPrev = 0;
MyGUI::Button* g_kitNext = 0;
MyGUI::Button* g_kitQty = 0;
MyGUI::Button* g_kitGiveChar = 0;
MyGUI::Button* g_kitGiveBuilding = 0;
MyGUI::Button* g_kitMoneyAmt = 0;  // how many cats a click gives
MyGUI::Button* g_kitMoney = 0;     // gives them; shows what the player has
MyGUI::Button* g_kitResult = 0;    // what the last click did
MyGUI::Button* g_kitClone = 0;
std::string  g_kitSid;             // chosen item (survives the list changing)
int          g_kitQtyIndex = 1;
unsigned int g_kitSeen = 0;        // DevKitView::revision painted last
static const int KIT_QTY[] = { 1, 5, 20, 100 };
static const int KIT_QTY_COUNT = 4;
static const int KIT_MONEY[] = { 1000, 10000, 100000 };
static const int KIT_MONEY_COUNT = 3;
int          g_kitMoneyIndex = 1;
// One line of the window (16 of them).
static const float KIT_ROW_H = 0.058f;

// The groups of the list. 0 bits = everything.
static const int KIT_GROUP_BITS[] = {
    features::KIT_GROUP_BUILD, features::KIT_GROUP_RESEARCH,
    features::KIT_GROUP_TRAINING, features::KIT_GROUP_GEAR,
    features::KIT_GROUP_SEED,
    features::KIT_GROUP_SUPPLY, features::KIT_GROUP_BASE, 0
};
static const char* const KIT_GROUP_NAME[] = {
    "Construcao (materiais de obra)", "Tecnologia (o que paga pesquisa)",
    "Treino (bonecos, torres de treino, caixas)",
    "Equipamento (armas, armaduras, bestas, virotes)",
    "Sementes (montar e pesquisar fazendas)",
    "Insumos (agua, combustivel, minerio...)",
    "O que a base tem, usa ou faz", "Todos"
};
static const int KIT_GROUP_COUNT = 8;
int g_kitGroupIndex = 0;

// "1.000.000" (the game writes money with dots too).
std::string kitThousands(int n) {
    std::ostringstream raw;
    raw << (n < 0 ? -n : n);
    const std::string d = raw.str();
    std::string out;
    for (size_t i = 0; i < d.size(); ++i) {
        if (i > 0 && (d.size() - i) % 3 == 0) {
            out += '.';
        }
        out += d[i];
    }
    return n < 0 ? "-" + out : out;
}

// How much the game uses the item, for the order inside a group.
struct KitByUse {
    const features::DevKitView* v;
    bool research;
    bool operator()(int a, int b) const {
        const features::DevKitItem& ia = v->items[static_cast<size_t>(a)];
        const features::DevKitItem& ib = v->items[static_cast<size_t>(b)];
        return research ? ia.paysFor > ib.paysFor : ia.builtIn > ib.builtIn;
    }
};

// The items of the chosen group, as positions in v.items. Construction,
// technology and seeds come with the most used first (iron plates before
// fabrics, books before AI cores); the other groups by name, as v.items is.
void kitFiltered(const features::DevKitView& v, std::vector<int>& out) {
    out.clear();
    const int bits = KIT_GROUP_BITS[g_kitGroupIndex];
    for (size_t i = 0; i < v.items.size(); ++i) {
        if (bits == 0 || (v.items[i].groups & bits) != 0) {
            out.push_back(static_cast<int>(i));
        }
    }
    if (bits == features::KIT_GROUP_BUILD || bits == features::KIT_GROUP_SEED
        || bits == features::KIT_GROUP_TRAINING
        || bits == features::KIT_GROUP_RESEARCH) {
        KitByUse by;
        by.v = &v;
        by.research = bits == features::KIT_GROUP_RESEARCH;
        std::stable_sort(out.begin(), out.end(), by);
    }
}

// Position of the chosen item inside `list`, or -1.
int kitIndex(const features::DevKitView& v, const std::vector<int>& list) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (v.items[static_cast<size_t>(list[i])].sid == g_kitSid) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void kitStep(int by) {
    const features::DevKitView& v = features::devKitView();
    std::vector<int> list;
    kitFiltered(v, list);
    const int n = static_cast<int>(list.size());
    if (n == 0) {
        g_kitSid.clear();
        return;
    }
    int at = kitIndex(v, list);
    at = at < 0 ? 0 : (at + by + n) % n;
    g_kitSid = v.items[static_cast<size_t>(list[static_cast<size_t>(at)])].sid;
}

void refreshKit() {
    if (g_kitItem == 0) {
        return;
    }
    const features::DevKitView& v = features::devKitView();
    g_kitSeen = v.revision;
    std::vector<int> list;
    kitFiltered(v, list);
    const int n = static_cast<int>(list.size());
    int at = kitIndex(v, list);
    if (at < 0 && n > 0) {
        at = 0;
        g_kitSid = v.items[static_cast<size_t>(list[0])].sid;
    }
    if (g_kitGroup != 0) {
        std::ostringstream s;
        s << "Grupo: " << KIT_GROUP_NAME[g_kitGroupIndex] << " -- " << n
          << " item(ns)";
        g_kitGroup->setCaption(s.str());
    }
    {
        std::ostringstream s;
        if (n == 0) {
            s << (v.items.empty() ? "Item: (lista vazia: carregue um mundo)"
                                  : "Item: (nenhum neste grupo)");
        } else {
            const features::DevKitItem& it =
                v.items[static_cast<size_t>(list[static_cast<size_t>(at)])];
            const int bits = KIT_GROUP_BITS[g_kitGroupIndex];
            s << "Item " << (at + 1) << "/" << n << ": " << it.name << " ("
              << it.units << " na base";
            if (bits == features::KIT_GROUP_GEAR && !it.hasSample) {
                // Nobody holds one to copy: the game creates it, and that
                // was never tried in the game for a weapon.
                s << "; sem amostra: salve antes";
            }
            if (bits == features::KIT_GROUP_RESEARCH) {
                s << "; paga " << it.paysFor << " pesquisas";
            } else if (bits == features::KIT_GROUP_BUILD
                       || bits == features::KIT_GROUP_SEED
                       || bits == features::KIT_GROUP_TRAINING) {
                s << "; em " << it.builtIn << " predios";
            }
            s << ")";
        }
        g_kitItem->setCaption(s.str());
    }
    {
        std::ostringstream s;
        s << "Qtd: " << KIT_QTY[g_kitQtyIndex];
        g_kitQty->setCaption(s.str());
    }
    g_kitGiveChar->setCaption(v.characterName.empty()
        ? std::string("Dar ao personagem: (selecione um)")
        : "Dar ao personagem: " + v.characterName);
    if (v.buildingName.empty()) {
        g_kitGiveBuilding->setCaption("Dar ao predio: (clique num predio)");
    } else if (!v.buildingHasInventory) {
        g_kitGiveBuilding->setCaption("Dar ao predio: " + v.buildingName
                                      + " (sem inventario)");
    } else {
        g_kitGiveBuilding->setCaption("Dar ao predio: " + v.buildingName);
    }
    g_kitMoneyAmt->setCaption("Valor: " + kitThousands(KIT_MONEY[g_kitMoneyIndex]));
    g_kitMoney->setCaption(v.hasMoney
        ? "Dar cats ao jogador (tem " + kitThousands(v.money) + ")"
        : std::string("Dar cats ao jogador (carregue um mundo)"));
    g_kitResult->setCaption(v.waiting ? std::string("esperando o jogo liberar...")
                            : (v.lastResult.empty()
                                   ? std::string("(o resultado aparece aqui e no log)")
                                   : v.lastResult));
    g_kitClone->setCaption(v.characterName.empty()
        ? std::string("EXPERIMENTAL (salve antes): clonar personagem")
        : "EXPERIMENTAL (salve antes): clonar " + v.characterName);
}

void onKit(MyGUI::WidgetPtr sender) {
    const features::DevKitView& v = features::devKitView();
    if (sender == g_kitGroup) {
        g_kitGroupIndex = (g_kitGroupIndex + 1) % KIT_GROUP_COUNT;
        g_kitSid.clear();           // the first item of the new group
    } else if (sender == g_kitItem || sender == g_kitNext) {
        kitStep(+1);
    } else if (sender == g_kitPrev) {
        kitStep(-1);
    } else if (sender == g_kitQty) {
        g_kitQtyIndex = (g_kitQtyIndex + 1) % KIT_QTY_COUNT;
    } else if (sender == g_kitGiveChar || sender == g_kitGiveBuilding) {
        std::vector<int> list;
        kitFiltered(v, list);
        if (kitIndex(v, list) >= 0) {
            features::devKitRequestGive(g_kitSid, KIT_QTY[g_kitQtyIndex],
                                        sender == g_kitGiveBuilding);
        }
    } else if (sender == g_kitMoneyAmt) {
        g_kitMoneyIndex = (g_kitMoneyIndex + 1) % KIT_MONEY_COUNT;
    } else if (sender == g_kitMoney) {
        features::devKitRequestMoney(KIT_MONEY[g_kitMoneyIndex]);
    } else if (sender == g_kitClone) {
        features::devKitRequestClone();
    }
    refreshKit();
}

MyGUI::Button* makeKitButton(MyGUI::Widget* parent, float x, float y, float w) {
    MyGUI::Button* b = parent->createWidgetReal<MyGUI::Button>(
        "Kenshi_Button1", x, y, w, KIT_ROW_H, MyGUI::Align::Default, "");
    b->eventMouseButtonClick += MyGUI::newDelegate(onKit);
    return b;
}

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
        g_devOpen = false;
        refreshMainMenu();   // the Ajustes button shows open / closed
    }
}

MyGUI::Button* makeButton(MyGUI::Widget* parent, float y, const char* name) {
    MyGUI::Button* b = parent->createWidgetReal<MyGUI::Button>(
        "Kenshi_Button1", 0.03f, y, 0.94f, KIT_ROW_H, MyGUI::Align::Default, name);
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
        "Kenshi_WindowCX", 0.70f, 0.08f, 0.29f, 0.80f,
        MyGUI::Align::Default, "Window", "LSControlPanel");
    w->setCaption("LS - ferramentas de dev");
    w->eventWindowButtonPressed += MyGUI::newDelegate(onWindowButton);
    g_mainWin = w;
    MyGUI::Widget* c = w->getClientWidget();
    g_btnArea[core::AREA_WORK]      = makeButton(c, 0.010f, "LSBtnWork");
    g_btnArea[core::AREA_LOGISTICS] = makeButton(c, 0.072f, "LSBtnLogistics");
    g_btnArea[core::AREA_DEFENSE]   = makeButton(c, 0.134f, "LSBtnDefense");
    g_btnArea[core::AREA_HEALTH]    = makeButton(c, 0.196f, "LSBtnHealth");
    g_btnHaulOnce                   = makeButton(c, 0.268f, "LSBtnHaulOnce");
    g_btnWipe                       = makeButton(c, 0.330f, "LSBtnWipe");
    // ---- Test kit: materials and money for a test without mining, ----
    // ---- farming and trading first                                ----
    g_kitGroup        = makeKitButton(c, 0.03f, 0.402f, 0.94f);
    g_kitItem         = makeKitButton(c, 0.03f, 0.464f, 0.94f);
    g_kitPrev         = makeKitButton(c, 0.03f, 0.526f, 0.30f);
    g_kitNext         = makeKitButton(c, 0.35f, 0.526f, 0.30f);
    g_kitQty          = makeKitButton(c, 0.67f, 0.526f, 0.30f);
    g_kitGiveChar     = makeKitButton(c, 0.03f, 0.588f, 0.94f);
    g_kitGiveBuilding = makeKitButton(c, 0.03f, 0.650f, 0.94f);
    g_kitMoneyAmt     = makeKitButton(c, 0.03f, 0.722f, 0.30f);
    g_kitMoney        = makeKitButton(c, 0.35f, 0.722f, 0.62f);
    g_kitResult       = makeKitButton(c, 0.03f, 0.794f, 0.94f);
    g_kitClone        = makeKitButton(c, 0.03f, 0.876f, 0.94f);
    g_kitPrev->setCaption("< item");
    g_kitNext->setCaption("item >");
    g_kitSeen = 0;
    refreshCaptions();
    refreshKit();
    g_mainWin->setVisible(false);   // opened from the menu (Ajustes)
    g_devOpen = false;
    diag::milestone("FERRAMENTAS DE DEV: janela criada, oculta (abre em "
                    "Ajustes > ferramentas de desenvolvimento)");
    createMainMenu(gui);
    createLoadoutPanel(gui);
    return ts;
}

} // namespace

void setDevToolsVisible(bool visible) {
    if (g_mainWin != 0) {
        g_mainWin->setVisible(visible);
        g_devOpen = visible;
        if (visible) {
            refreshCaptions();
            refreshKit();
        }
    }
}

bool devToolsVisible() {
    return g_mainWin != 0 && g_mainWin->getVisible();
}

bool devToolsOpen() {
    return g_devOpen;
}

void refreshDevKit() {
    if (!g_devOpen || g_mainWin == 0
        || features::devKitView().revision == g_kitSeen) {
        return;
    }
    // Something changed (at most twice a second): same guard as the other
    // refresh before any widget is touched.
    MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
    if (gui == 0 || gui->findWidgetT("LSControlPanel", false) == 0) {
        g_mainWin = 0;
        g_devOpen = false;
        return;
    }
    refreshKit();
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
        g_devOpen = false;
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
