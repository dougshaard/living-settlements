// Living Settlements -- ui/LoadoutPanel.cpp
// ASCII-only source: every text shown comes from ui/Texts (ADR-037).
//
// One window (Kenshi_WindowCX, as the dev tools) with one button per line:
//   the class                    click: the next class (Tanque, Atirador,
//                                Assalto, Socorrista; the Recruta has no
//                                standard equipment)
//   the eight places             click: this is the place being chosen
//   the subcategory              click: the next one that fits the place
//   the piece, "<" and ">"       walk the pieces of that subcategory
//   use this piece / leave empty what the class wears in the chosen place
//   fill with the suggested set  features::armoryApplySuggested
//   ask the workshops: yes / no  core::setCraftDemand
//   the result of the last click
//
// Verified symbols: MyGUI::Gui::createWidgetReal, Window::getClientWidget,
// eventWindowButtonPressed, eventMouseButtonClick, Gui::findWidgetT
// (MyGUI_Gui.h:104) -- the same ones ui/ControlPanel.cpp uses.
#include "ui/LoadoutPanel.h"
#include "ui/ControlPanel.h"   // devToolsOpen
#include "ui/MainMenu.h"
#include "ui/Texts.h"
#include "core/Diagnostics.h"
#include "core/SaveState.h"
#include "domain/EquipPolicy.h"
#include "features/Armory.h"
#include "features/DevKit.h"

#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Window.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_Delegate.h>

#include <string>
#include <vector>

namespace ls {
namespace ui {

namespace {

static const char* const WINDOW_NAME = "LSLoadoutPanel";
static const char* const SKIN_ROW = "Kenshi_Button1";
static const float ROW_H = 0.046f;
static const float ROW_STEP = 0.0525f;

MyGUI::Window* g_win = 0;
bool g_open = false;
MyGUI::Button* g_btnClass = 0;
MyGUI::Button* g_btnPlace[domain::LOAD_SLOT_COUNT] = { 0 };
MyGUI::Button* g_btnSub = 0;
MyGUI::Button* g_btnItem = 0;
MyGUI::Button* g_btnPrev = 0;
MyGUI::Button* g_btnNext = 0;
MyGUI::Button* g_btnUse = 0;
MyGUI::Button* g_btnClear = 0;
MyGUI::Button* g_btnSuggest = 0;
MyGUI::Button* g_btnCraft = 0;
MyGUI::Button* g_btnDev = 0;
MyGUI::Button* g_btnResult = 0;

int g_cls = domain::CLASS_TANK;       // never the Recruta
int g_place = domain::SLOT_WEAPON;
int g_subIndex = 0;                   // in domain::subOfSlot(g_place, ...)
std::string g_sid;                    // the piece on screen
std::string g_result;

TextId classText(int cls) {
    switch (cls) {
        case domain::CLASS_TANK:    return T_CLASS_TANK;
        case domain::CLASS_SHOOTER: return T_CLASS_SHOOTER;
        case domain::CLASS_ASSAULT: return T_CLASS_ASSAULT;
        case domain::CLASS_MEDIC:   return T_CLASS_MEDIC;
        default:                    return T_CLASS_RECRUIT;
    }
}

TextId slotText(int slot) {
    switch (slot) {
        case domain::SLOT_WEAPON:  return T_LOAD_SLOT_WEAPON;
        case domain::SLOT_SIDEARM: return T_LOAD_SLOT_SIDEARM;
        case domain::SLOT_AMMO:    return T_LOAD_SLOT_AMMO;
        case domain::SLOT_HEAD:    return T_LOAD_SLOT_HEAD;
        case domain::SLOT_BODY:    return T_LOAD_SLOT_BODY;
        case domain::SLOT_SHIRT:   return T_LOAD_SLOT_SHIRT;
        case domain::SLOT_LEGS:    return T_LOAD_SLOT_LEGS;
        default:                   return T_LOAD_SLOT_BOOTS;
    }
}

TextId subText(int sub) {
    switch (sub) {
        case domain::SUB_KATANA:       return T_LOAD_SUB_KATANA;
        case domain::SUB_SABRE:        return T_LOAD_SUB_SABRE;
        case domain::SUB_BLUNT:        return T_LOAD_SUB_BLUNT;
        case domain::SUB_HEAVY:        return T_LOAD_SUB_HEAVY;
        case domain::SUB_HACKER:       return T_LOAD_SUB_HACKER;
        case domain::SUB_POLEARM:      return T_LOAD_SUB_POLEARM;
        case domain::SUB_CROSSBOW:     return T_LOAD_SUB_CROSSBOW;
        case domain::SUB_AMMO:         return T_LOAD_SUB_AMMO;
        case domain::SUB_CLOTH:        return T_LOAD_SUB_CLOTH;
        case domain::SUB_LIGHT:        return T_LOAD_SUB_LIGHT;
        case domain::SUB_MEDIUM:       return T_LOAD_SUB_MEDIUM;
        default:                       return T_LOAD_SUB_HEAVY_ARMOUR;
    }
}

int currentSub() {
    const int n = domain::subCountOfSlot(g_place);
    if (n <= 0) {
        return domain::SUB_NONE;
    }
    if (g_subIndex < 0 || g_subIndex >= n) {
        g_subIndex = 0;
    }
    return domain::subOfSlot(g_place, g_subIndex);
}

// The pieces of the catalogue that are of the subcategory on screen and fit
// the chosen place, as positions in the catalogue (sorted by name already).
void filtered(std::vector<int>& out) {
    out.clear();
    const std::vector<features::CatalogueEntry>& cat =
        features::armoryCatalogue();
    const int sub = currentSub();
    for (size_t i = 0; i < cat.size(); ++i) {
        if (cat[i].sub != sub) {
            continue;
        }
        domain::EquipKind k;
        k.category = cat[i].category;
        k.sub = cat[i].sub;
        k.body = cat[i].body;
        if (domain::fitsSlot(k, g_place)) {
            out.push_back(static_cast<int>(i));
        }
    }
}

int indexOfSid(const std::vector<int>& list) {
    const std::vector<features::CatalogueEntry>& cat =
        features::armoryCatalogue();
    for (size_t i = 0; i < list.size(); ++i) {
        if (cat[static_cast<size_t>(list[i])].sid == g_sid) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// The chosen place shows what the class wears there now: its subcategory
// and the piece itself.
void syncToPlace() {
    g_subIndex = 0;
    g_sid.clear();
    const std::string sid = core::loadoutSid(g_cls, g_place);
    if (sid.empty()) {
        return;
    }
    const std::vector<features::CatalogueEntry>& cat =
        features::armoryCatalogue();
    for (size_t i = 0; i < cat.size(); ++i) {
        if (cat[i].sid != sid) {
            continue;
        }
        const int n = domain::subCountOfSlot(g_place);
        for (int k = 0; k < n; ++k) {
            if (domain::subOfSlot(g_place, k) == cat[i].sub) {
                g_subIndex = k;
                g_sid = sid;
                break;
            }
        }
        break;
    }
}

void step(int by) {
    std::vector<int> list;
    filtered(list);
    const int n = static_cast<int>(list.size());
    if (n == 0) {
        g_sid.clear();
        return;
    }
    int at = indexOfSid(list);
    at = at < 0 ? 0 : (at + by + n) % n;
    g_sid = features::armoryCatalogue()[
        static_cast<size_t>(list[static_cast<size_t>(at)])].sid;
}

bool alive() {
    if (g_win == 0) {
        return false;
    }
    // Between the game tearing its UI down and the next title screen the
    // window is a dead pointer: ask MyGUI before using it.
    MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
    if (gui == 0 || gui->findWidgetT(WINDOW_NAME, false) == 0) {
        g_win = 0;
        g_open = false;
        return false;
    }
    return true;
}

void paint() {
    if (!alive() || g_btnClass == 0) {
        return;
    }
    const std::vector<features::CatalogueEntry>& cat =
        features::armoryCatalogue();
    const features::ArmoryView& av = features::armoryView();
    g_win->setCaption(tr(T_LOAD_TITLE));
    const std::string className = tr(classText(g_cls));
    g_btnClass->setCaption(trf(T_LOAD_CLASS, className,
                               num(av.classes[g_cls].guards),
                               num(av.classes[g_cls].dressed)));
    for (int p = 0; p < domain::LOAD_SLOT_COUNT; ++p) {
        const std::string sid = core::loadoutSid(g_cls, p);
        std::string name = tr(T_LOAD_EMPTY);
        if (!sid.empty()) {
            name = plain(core::loadoutName(g_cls, p));
            bool known = cat.empty();   // no catalogue yet: nothing to say
            for (size_t i = 0; i < cat.size() && !known; ++i) {
                known = cat[i].sid == sid;
            }
            if (!known) {
                name = trf(T_LOAD_GONE, name);
            }
        }
        g_btnPlace[p]->setCaption(trf(p == g_place ? T_LOAD_PLACE_CHOSEN
                                                   : T_LOAD_PLACE,
                                      tr(slotText(p)), name));
        g_btnPlace[p]->setStateSelected(p == g_place);
    }
    std::vector<int> list;
    filtered(list);
    const int n = static_cast<int>(list.size());
    int at = indexOfSid(list);
    if (at < 0 && n > 0) {
        at = 0;
        g_sid = cat[static_cast<size_t>(list[0])].sid;
    }
    g_btnSub->setCaption(trf(T_LOAD_SUB, tr(subText(currentSub())), num(n)));
    if (n == 0) {
        g_btnItem->setCaption(tr(T_LOAD_ITEM_NONE));
    } else {
        const features::CatalogueEntry& e =
            cat[static_cast<size_t>(list[static_cast<size_t>(at)])];
        g_btnItem->setCaption(trf(T_LOAD_ITEM, num(at + 1), num(n),
                                  plain(e.name))
                              + trf(T_LOAD_ITEM_STOCK, num(e.stock),
                                    num(e.worn)));
    }
    g_btnPrev->setCaption(tr(T_LOAD_PREV));
    g_btnNext->setCaption(tr(T_LOAD_NEXT));
    const std::string placeName = tr(slotText(g_place));
    g_btnUse->setCaption(trf(T_LOAD_USE, placeName));
    g_btnClear->setCaption(trf(T_LOAD_CLEAR, placeName));
    g_btnSuggest->setCaption(trf(T_LOAD_SUGGEST, className));
    g_btnCraft->setCaption(tr(core::craftDemandOn() ? T_LOAD_CRAFT_ON
                                                    : T_LOAD_CRAFT_OFF));
    g_btnDev->setCaption(tr(T_LOAD_DEV_GIVE));
    const bool dev = devToolsOpen();
    if (g_btnDev->getVisible() != dev) {
        g_btnDev->setVisible(dev);
    }
    g_btnResult->setCaption(cat.empty() ? std::string(tr(T_LOAD_NO_WORLD))
                            : (g_result.empty()
                                   ? std::string(tr(T_LOAD_RESULT_NONE))
                                   : g_result));
}

void onClick(MyGUI::Widget* sender) {
    const std::vector<features::CatalogueEntry>& cat =
        features::armoryCatalogue();
    if (sender == g_btnClass) {
        g_cls = g_cls >= domain::CLASS_COUNT - 1 ? domain::CLASS_TANK
                                                 : g_cls + 1;
        syncToPlace();
    } else if (sender == g_btnSub) {
        const int n = domain::subCountOfSlot(g_place);
        g_subIndex = n > 0 ? (g_subIndex + 1) % n : 0;
        g_sid.clear();
    } else if (sender == g_btnItem || sender == g_btnNext) {
        step(+1);
    } else if (sender == g_btnPrev) {
        step(-1);
    } else if (sender == g_btnUse) {
        std::vector<int> list;
        filtered(list);
        const int at = indexOfSid(list);
        if (at >= 0) {
            const features::CatalogueEntry& e =
                cat[static_cast<size_t>(list[static_cast<size_t>(at)])];
            core::setLoadout(g_cls, g_place, e.sid, e.name);
            g_result = trf(T_LOAD_RESULT_SET, tr(classText(g_cls)),
                           tr(slotText(g_place)), plain(e.name));
            // A crossbow: the ammunition place follows it (the bolts its
            // record names), so the two never disagree.
            const std::string ammo = features::armoryAmmoOf(e.sid);
            for (size_t i = 0; !ammo.empty() && i < cat.size(); ++i) {
                if (cat[i].sid == ammo) {
                    core::setLoadout(g_cls, domain::SLOT_AMMO, cat[i].sid,
                                     cat[i].name);
                    g_result += "; " + trf(T_LOAD_PLACE,
                                           tr(slotText(domain::SLOT_AMMO)),
                                           plain(cat[i].name));
                    break;
                }
            }
        }
    } else if (sender == g_btnClear) {
        core::setLoadout(g_cls, g_place, std::string(), std::string());
        g_result = trf(T_LOAD_RESULT_SET, tr(classText(g_cls)),
                       tr(slotText(g_place)), tr(T_LOAD_EMPTY));
    } else if (sender == g_btnSuggest) {
        const int set = features::armoryApplySuggested(g_cls);
        g_result = trf(T_LOAD_RESULT_SUGGESTED, tr(classText(g_cls)),
                       num(set));
        syncToPlace();
    } else if (sender == g_btnCraft) {
        core::setCraftDemand(!core::craftDemandOn());
    } else if (sender == g_btnDev) {
        if (!g_sid.empty()) {
            // The test kit gives it on the next frame and says what it did
            // in the dev tools window and in the log.
            features::devKitRequestGive(g_sid, 1, false);
        }
    } else {
        for (int p = 0; p < domain::LOAD_SLOT_COUNT; ++p) {
            if (sender == g_btnPlace[p]) {
                g_place = p;
                syncToPlace();
                break;
            }
        }
    }
    paint();
    refreshMainMenu();   // the Defesa page counts what is listed
}

// The X of the window (a Kenshi_WindowCX window does nothing by itself).
void onWindowButton(MyGUI::Window* sender, const std::string& button) {
    if (sender != 0 && button == "close") {
        sender->setVisible(false);
        g_open = false;
    }
}

MyGUI::Button* makeRow(MyGUI::Widget* parent, int row, float x, float w) {
    MyGUI::Button* b = parent->createWidgetReal<MyGUI::Button>(
        SKIN_ROW, x, 0.008f + ROW_STEP * static_cast<float>(row), w, ROW_H,
        MyGUI::Align::Default);
    b->eventMouseButtonClick += MyGUI::newDelegate(onClick);
    return b;
}

} // namespace

std::string guardClassLabel(int guardClass) {
    return tr(classText(domain::clampGuardClass(guardClass)));
}

void createLoadoutPanel(MyGUI::Gui* gui) {
    g_win = 0;
    g_open = false;
    g_btnClass = 0;
    if (gui == 0) {
        return;
    }
    MyGUI::Window* w = gui->createWidgetReal<MyGUI::Window>(
        "Kenshi_WindowCX", 0.005f, 0.06f, 0.36f, 0.88f,
        MyGUI::Align::Default, "Window", WINDOW_NAME);
    if (w == 0) {
        return;
    }
    w->eventWindowButtonPressed += MyGUI::newDelegate(onWindowButton);
    g_win = w;
    MyGUI::Widget* c = w->getClientWidget();
    int row = 0;
    g_btnClass = makeRow(c, row++, 0.02f, 0.96f);
    for (int p = 0; p < domain::LOAD_SLOT_COUNT; ++p) {
        g_btnPlace[p] = makeRow(c, row++, 0.06f, 0.92f);
    }
    g_btnSub = makeRow(c, row++, 0.02f, 0.96f);
    g_btnItem = makeRow(c, row++, 0.02f, 0.96f);
    g_btnPrev = makeRow(c, row, 0.02f, 0.47f);
    g_btnNext = makeRow(c, row++, 0.51f, 0.47f);
    g_btnUse = makeRow(c, row++, 0.02f, 0.96f);
    g_btnClear = makeRow(c, row++, 0.02f, 0.96f);
    g_btnSuggest = makeRow(c, row++, 0.02f, 0.96f);
    g_btnCraft = makeRow(c, row++, 0.02f, 0.96f);
    g_btnDev = makeRow(c, row++, 0.02f, 0.96f);
    g_btnResult = makeRow(c, row++, 0.02f, 0.96f);
    g_cls = domain::CLASS_TANK;
    g_place = domain::SLOT_WEAPON;
    g_subIndex = 0;
    g_sid.clear();
    g_result.clear();
    w->setVisible(true);
    paint();
    w->setVisible(false);
    diag::milestone("MENU: janela 'equipamento padrao' criada, oculta (abre "
                    "em Defesa > Equipamento)");
}

void setLoadoutPanelVisible(bool visible) {
    if (!alive()) {
        return;
    }
    g_win->setVisible(visible);
    g_open = visible;
    if (visible) {
        syncToPlace();
        paint();
    }
}

bool loadoutPanelVisible() {
    return g_open && alive() && g_win->getVisible();
}

void refreshLoadoutPanel() {
    if (g_open) {
        paint();
    }
}

} // namespace ui
} // namespace ls
