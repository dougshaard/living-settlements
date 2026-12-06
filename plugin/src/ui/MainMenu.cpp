// Living Settlements -- ui/MainMenu.cpp
// ASCII-only source: every text shown comes from ui/Texts (ADR-037).
//
// Skins and templates used, all defined by the game in
// data/gui/templates/kenshi_templates.xml:
//   Kenshi_WindowCX                  (:348)  window with caption and close
//   Kenshi_Button1                   (:3)    button (already used by the panel)
//   Kenshi_Button2                   (:11)   same button, standard font: rows
//                                            with long text
//   Kenshi_TickButton1               (:19)   button with a "checked" look
//   Kenshi_TextboxStandardText       (:484)  one line of text
//   Kenshi_TextboxStandardText_Large (:505)  one line, large font
//   Kenshi_WordWrapEmpty             (:556)  paragraph that wraps
// and two skins: PanelEmpty (data/gui/skins/common_skins.xml:3), an
// invisible container, and Kenshi_GenericTextBoxSkin (data/gui/skins/
// kenshi_skins.xml:771), the light "paper" the game puts behind its dark
// standard text.
//
// Colours: the body of a Kenshi window is dark (Kenshi_UI.png, region of
// Kenshi_GenericWindowSkin: about rgb 42,38,36) and the standard text is
// almost black (kenshi_templates.xml:486). So the pages sit on the paper
// (about rgb 124,111,100) and the two header lines, which sit on the dark
// body, get a light colour.
#include "ui/MainMenu.h"
#include "ui/ControlPanel.h"
#include "ui/Texts.h"
#include "core/Diagnostics.h"
#include "core/LsConfig.h"
#include "core/Porters.h"
#include "core/Proposals.h"
#include "core/SaveState.h"
#include "core/TickHost.h"

#include <kenshi/Enums.h>            // JOB_MEDIC, USE_TURRET
#include <kenshi/util/hand.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Window.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_TextBox.h>
#include <mygui/MyGUI_EditBox.h>
#include <mygui/MyGUI_Colour.h>
#include <mygui/MyGUI_Delegate.h>

#include <string>
#include <vector>

namespace ls {
namespace ui {

namespace {

enum Page {
    PAGE_COLONY = 0,
    PAGE_TERRITORY,
    PAGE_RESIDENTS,
    PAGE_WORK,        // the four area pages are in the order of core::Area
    PAGE_LOGISTICS,
    PAGE_DEFENSE,
    PAGE_HEALTH,
    PAGE_JOURNAL,
    PAGE_SETTINGS,
    PAGE_COUNT
};

static const TextId NAV_TEXT[PAGE_COUNT] = {
    T_NAV_COLONY, T_NAV_TERRITORY, T_NAV_RESIDENTS, T_NAV_WORK,
    T_NAV_LOGISTICS, T_NAV_DEFENSE, T_NAV_HEALTH, T_NAV_JOURNAL,
    T_NAV_SETTINGS
};

static const TextId AREA_DESC[core::AREA_COUNT] = {
    T_WORK_DESC, T_LOGISTICS_DESC, T_DEFENSE_DESC, T_HEALTH_DESC
};

static const char* const SKIN_BUTTON = "Kenshi_Button1";
static const char* const SKIN_ROW    = "Kenshi_Button2";
static const char* const SKIN_TOGGLE = "Kenshi_TickButton1";
static const char* const SKIN_LINE   = "Kenshi_TextboxStandardText";
static const char* const SKIN_LARGE  = "Kenshi_TextboxStandardText_Large";
static const char* const SKIN_PARA   = "Kenshi_WordWrapEmpty";
static const char* const SKIN_PANEL  = "PanelEmpty";
static const char* const SKIN_PAPER  = "Kenshi_GenericTextBoxSkin";

// One proposal on screen: text plus Aprovar and Recusar. `id` is the
// proposal the row showed when it was painted (0 = empty row); the click
// acts on that id, never on the position.
struct ProposalRow {
    MyGUI::TextBox* text;
    MyGUI::Button*  approve;
    MyGUI::Button*  refuse;
    int             id;
};

static const int COLONY_PROPOSAL_ROWS = 4;
static const int AREA_PROPOSAL_ROWS = 3;
static const int RESIDENT_ROWS = 10;

// ---- window, header, navigation ----
MyGUI::Button*  g_launcher = 0;
MyGUI::Window*  g_win = 0;
MyGUI::TextBox* g_hdrPhase = 0;
MyGUI::TextBox* g_hdrDetail = 0;
MyGUI::Button*  g_nav[PAGE_COUNT] = { 0 };
MyGUI::Widget*  g_page[PAGE_COUNT] = { 0 };
int             g_current = PAGE_COLONY;
// Phase seen by the last repaint: the menu opens by itself the first time a
// base is found in the current world.
int             g_lastPhase = core::PHASE_NO_WORLD;

// ---- Colonia ----
MyGUI::Widget*  g_colNoWorld = 0;
MyGUI::TextBox* g_colNoWorldTitle = 0;
MyGUI::EditBox* g_colNoWorldBody = 0;

MyGUI::Widget*  g_colSleep = 0;
MyGUI::TextBox* g_colSleepKicker = 0;
MyGUI::TextBox* g_colSleepTitle = 0;
MyGUI::EditBox* g_colSleepBody = 0;
MyGUI::EditBox* g_colSleepWake = 0;
MyGUI::EditBox* g_colSleepHouse = 0;
MyGUI::EditBox* g_colSleepNext = 0;
MyGUI::Button*  g_colSleepRescan = 0;
MyGUI::EditBox* g_colSleepRescanNote = 0;

MyGUI::Widget*  g_colFound = 0;
MyGUI::TextBox* g_colFoundTitle = 0;
MyGUI::TextBox* g_colFoundBody = 0;
MyGUI::EditBox* g_colFoundStep1 = 0;
MyGUI::EditBox* g_colFoundStep2 = 0;
MyGUI::EditBox* g_colFoundStep3 = 0;
MyGUI::Button*  g_colFoundConfirm = 0;

MyGUI::Widget*  g_colRun = 0;
MyGUI::TextBox* g_colNeeds = 0;
ProposalRow     g_colRows[COLONY_PROPOSAL_ROWS];
MyGUI::TextBox* g_colMore = 0;
MyGUI::TextBox* g_colAreasTitle = 0;
MyGUI::Button*  g_colAreaRow[core::AREA_COUNT] = { 0 };
MyGUI::TextBox* g_colResidents = 0;
MyGUI::EditBox* g_colAway = 0;

// ---- Territorio ----
MyGUI::TextBox* g_terTitle = 0;
MyGUI::EditBox* g_terList = 0;
MyGUI::TextBox* g_terRef = 0;
MyGUI::EditBox* g_terNote = 0;
MyGUI::EditBox* g_terMulti = 0;
MyGUI::Button*  g_terRescan = 0;
MyGUI::TextBox* g_terLast = 0;

// ---- Moradores ----
MyGUI::TextBox* g_resTitle = 0;
MyGUI::EditBox* g_resHint = 0;
MyGUI::Button*  g_resRow[RESIDENT_ROWS] = { 0 };
hand            g_resRowHand[RESIDENT_ROWS];
std::string     g_resRowName[RESIDENT_ROWS];
MyGUI::Button*  g_resPrev = 0;
MyGUI::Button*  g_resNext = 0;
MyGUI::TextBox* g_resPageLabel = 0;
MyGUI::Button*  g_resAll = 0;
MyGUI::Button*  g_resNone = 0;
int             g_resPage = 0;

// ---- the four area pages ----
struct AreaPage {
    MyGUI::TextBox* title;
    MyGUI::EditBox* desc;
    MyGUI::TextBox* stateLabel;
    MyGUI::Button*  state[3];      // index = core::AreaState
    MyGUI::EditBox* obsNote;
    MyGUI::EditBox* sleepNote;
    MyGUI::TextBox* propsLabel;
    ProposalRow     rows[AREA_PROPOSAL_ROWS];
    MyGUI::Button*  openPorters;   // logistics only
    MyGUI::Button*  openDemands;   // logistics only
};
AreaPage g_area[core::AREA_COUNT];

// ---- Diario ----
MyGUI::TextBox* g_jouTitle = 0;
MyGUI::EditBox* g_jouHint = 0;
MyGUI::EditBox* g_jouLines = 0;

// ---- Ajustes ----
MyGUI::Button*  g_setLang = 0;
MyGUI::Button*  g_setPause = 0;
MyGUI::Button*  g_setDevTools = 0;
MyGUI::Button*  g_setUnconfirm = 0;
MyGUI::EditBox* g_setSaveNote = 0;
MyGUI::TextBox* g_setVersion = 0;

void repaint();

// ------------------------------------------------------------------
// small builders
// ------------------------------------------------------------------
MyGUI::TextBox* makeLine(MyGUI::Widget* parent, float x, float y, float w,
                         float h, bool large) {
    return parent->createWidgetReal<MyGUI::TextBox>(
        large ? SKIN_LARGE : SKIN_LINE, x, y, w, h, MyGUI::Align::Default);
}

MyGUI::EditBox* makeParagraph(MyGUI::Widget* parent, float x, float y,
                              float w, float h) {
    MyGUI::EditBox* e = parent->createWidgetReal<MyGUI::EditBox>(
        SKIN_PARA, x, y, w, h, MyGUI::Align::Default);
    // The template already asks for these; set again so the paragraph does
    // not depend on how the template's properties are applied.
    e->setEditMultiLine(true);
    e->setEditWordWrap(true);
    e->setEditReadOnly(true);
    e->setEditStatic(true);
    // Room for the longest page (the journal): MyGUI_EditBox.h:97.
    e->setMaxTextLength(8192);
    return e;
}

MyGUI::Widget* makePanel(MyGUI::Widget* parent, float x, float y, float w,
                         float h) {
    return parent->createWidgetReal<MyGUI::Widget>(
        SKIN_PANEL, x, y, w, h, MyGUI::Align::Default);
}

typedef void (*ClickFn)(MyGUI::Widget*);

MyGUI::Button* makeButton(MyGUI::Widget* parent, const char* skin, float x,
                          float y, float w, float h, ClickFn fn) {
    MyGUI::Button* b = parent->createWidgetReal<MyGUI::Button>(
        skin, x, y, w, h, MyGUI::Align::Default);
    b->eventMouseButtonClick += MyGUI::newDelegate(fn);
    return b;
}

// A button that shows which option is chosen: the skin's "checked" look
// plus brackets in the caption, so it reads even if the skin shows nothing.
void setChoice(MyGUI::Button* b, const std::string& caption, bool chosen) {
    if (b == 0) {
        return;
    }
    b->setCaption(chosen ? "[ " + caption + " ]" : caption);
    b->setStateSelected(chosen);
}

void setText(MyGUI::TextBox* t, const std::string& s) {
    if (t != 0) {
        t->setCaption(s);
    }
}

void setPara(MyGUI::EditBox* e, const std::string& s) {
    if (e != 0) {
        e->setCaption(s);
    }
}

void show(MyGUI::Widget* w, bool visible) {
    if (w != 0 && w->getVisible() != visible) {
        w->setVisible(visible);
    }
}

// ------------------------------------------------------------------
// texts built from the state
// ------------------------------------------------------------------
TextId phaseText(core::ModPhase p) {
    switch (p) {
        case core::PHASE_NO_BASE:    return T_PHASE_NO_BASE;
        case core::PHASE_BASE_FOUND: return T_PHASE_BASE_FOUND;
        case core::PHASE_AWAY:       return T_PHASE_AWAY;
        case core::PHASE_OPERATING:  return T_PHASE_OPERATING;
        default:                     return T_PHASE_NO_WORLD;
    }
}

TextId stateText(core::AreaState s) {
    switch (s) {
        case core::AREA_OBSERVING: return T_STATE_OBSERVING;
        case core::AREA_ACTING:    return T_STATE_ACTING;
        default:                   return T_STATE_OFF;
    }
}

std::string firstBaseName(const core::GateView& g) {
    if (g.baseNames.empty()) {
        return std::string("?");
    }
    return plain(g.baseNames[0]);
}

std::string proposalText(const core::ProposalView& p) {
    std::string s;
    if (p.task == static_cast<int>(JOB_MEDIC)) {
        s = trf(T_PROP_MEDIC, plain(p.workerName));
    } else if (p.task == static_cast<int>(USE_TURRET)) {
        s = trf(T_PROP_TURRET, plain(p.workerName), plain(p.subjectName));
    } else {
        s = trf(T_PROP_WORK, plain(p.workerName), plain(p.subjectName));
    }
    if (p.approved) {
        s += std::string(" ") + tr(T_PROP_APPROVED);
    }
    return s;
}

std::string areaStatus(core::Area a) {
    const core::AreaState st = core::areaState(a);
    if (st == core::AREA_OFF) {
        return tr(T_AREA_STATUS_OFF);
    }
    if (st == core::AREA_ACTING) {
        return tr(T_AREA_STATUS_ACT);
    }
    if (a == core::AREA_LOGISTICS) {
        return tr(T_AREA_STATUS_LOG_OBS);
    }
    return trf(T_AREA_STATUS_OBS, num(core::proposalCount(a)));
}

// ------------------------------------------------------------------
// proposal rows
// ------------------------------------------------------------------
void onProposalClick(MyGUI::Widget* sender);

void makeProposalRow(MyGUI::Widget* parent, float y, ProposalRow& row) {
    row.text = makeLine(parent, 0.00f, y + 0.008f, 0.63f, 0.055f, false);
    row.approve = makeButton(parent, SKIN_BUTTON, 0.64f, y, 0.17f, 0.065f,
                             onProposalClick);
    row.refuse = makeButton(parent, SKIN_BUTTON, 0.82f, y, 0.17f, 0.065f,
                            onProposalClick);
    row.id = 0;
}

void paintProposalRow(ProposalRow& row, const core::ProposalView* p) {
    if (p == 0) {
        row.id = 0;
        show(row.text, false);
        show(row.approve, false);
        show(row.refuse, false);
        return;
    }
    row.id = p->id;
    setText(row.text, proposalText(*p));
    show(row.text, true);
    // An approved proposal only waits for the next round: no buttons.
    show(row.approve, !p->approved);
    show(row.refuse, !p->approved);
    if (row.approve != 0) {
        row.approve->setCaption(tr(T_BTN_APPROVE));
    }
    if (row.refuse != 0) {
        row.refuse->setCaption(tr(T_BTN_REFUSE));
    }
}

// After any click that changes the state of the mod.
void afterChange() {
    core::applyAreaStates();
    refreshControlPanelCaptions(); // repaints the dev panel and this menu
    diag::flush();
}

bool proposalClickIn(ProposalRow& row, MyGUI::Widget* sender) {
    if (row.id == 0) {
        return false;
    }
    if (sender == row.approve) {
        core::approveProposal(row.id);
        return true;
    }
    if (sender == row.refuse) {
        core::refuseProposal(row.id);
        return true;
    }
    return false;
}

void onProposalClick(MyGUI::Widget* sender) {
    bool handled = false;
    for (int i = 0; i < COLONY_PROPOSAL_ROWS && !handled; ++i) {
        handled = proposalClickIn(g_colRows[i], sender);
    }
    for (int a = 0; a < core::AREA_COUNT && !handled; ++a) {
        for (int i = 0; i < AREA_PROPOSAL_ROWS && !handled; ++i) {
            handled = proposalClickIn(g_area[a].rows[i], sender);
        }
    }
    afterChange();
}

// ------------------------------------------------------------------
// click handlers
// ------------------------------------------------------------------
void onLauncher(MyGUI::Widget* /*sender*/) {
    if (g_win == 0) {
        return;
    }
    const bool nowVisible = !g_win->getVisible();
    g_win->setVisible(nowVisible);
    if (nowVisible) {
        repaint();
    }
}

void onWindowButton(MyGUI::Window* sender, const std::string& name) {
    if (sender != 0 && name == "close") {
        sender->setVisible(false);
    }
}

void onNav(MyGUI::Widget* sender) {
    for (int i = 0; i < PAGE_COUNT; ++i) {
        if (sender == g_nav[i]) {
            g_current = i;
            break;
        }
    }
    repaint();
}

void onRescan(MyGUI::Widget* /*sender*/) {
    // The reading happens on the next frame, on the main thread, and then
    // repaints the menu (core/TickHost.cpp).
    core::requestTerritoryRefresh();
}

void onConfirm(MyGUI::Widget* /*sender*/) {
    core::setBaseConfirmed(true);
    afterChange();
}

void onColonyAreaRow(MyGUI::Widget* sender) {
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        if (sender == g_colAreaRow[a]) {
            g_current = PAGE_WORK + a;
            break;
        }
    }
    repaint();
}

void onAreaState(MyGUI::Widget* sender) {
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        for (int s = 0; s < 3; ++s) {
            if (sender == g_area[a].state[s]) {
                core::setAreaState(static_cast<core::Area>(a),
                                   static_cast<core::AreaState>(s));
                afterChange();
                return;
            }
        }
    }
}

void onOpenPorters(MyGUI::Widget* /*sender*/) {
    togglePorterWindow();
}

void onOpenDemands(MyGUI::Widget* /*sender*/) {
    toggleDemandWindow();
}

void onResidentRow(MyGUI::Widget* sender) {
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        if (sender == g_resRow[i]) {
            if (g_resRowHand[i].isValid()) {
                core::toggleResidentHand(g_resRowHand[i],
                                         g_resRowName[i].c_str());
            }
            break;
        }
    }
    afterChange();
}

void onResidentNav(MyGUI::Widget* sender) {
    if (sender == g_resPrev) {
        --g_resPage;
    } else if (sender == g_resNext) {
        ++g_resPage;
    }
    repaint();
}

void markEveryone(bool resident) {
    const std::vector<core::RosterEntry>& r = core::roster();
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i].h.isValid() && core::isResidentHand(r[i].h) != resident) {
            core::toggleResidentHand(r[i].h, r[i].name.c_str());
        }
    }
    afterChange();
}

void onResidentAll(MyGUI::Widget* /*sender*/) {
    markEveryone(true);
}

void onResidentNone(MyGUI::Widget* /*sender*/) {
    markEveryone(false);
}

void onLanguage(MyGUI::Widget* /*sender*/) {
    switch (core::languageSetting()) {
        case core::LANG_FOLLOW_GAME:
            core::setLanguageSetting(core::LANG_PT_BR);
            break;
        case core::LANG_PT_BR:
            core::setLanguageSetting(core::LANG_EN);
            break;
        default:
            core::setLanguageSetting(core::LANG_FOLLOW_GAME);
            break;
    }
    afterChange();
}

void onPauseAll(MyGUI::Widget* /*sender*/) {
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        if (core::areaState(static_cast<core::Area>(a)) == core::AREA_ACTING) {
            core::setAreaState(static_cast<core::Area>(a), core::AREA_OBSERVING);
        }
    }
    afterChange();
}

void onDevTools(MyGUI::Widget* /*sender*/) {
    setDevToolsVisible(!devToolsVisible());
    repaint();
}

void onUnconfirm(MyGUI::Widget* /*sender*/) {
    core::setBaseConfirmed(false);
    afterChange();
}

// ------------------------------------------------------------------
// building the pages (once per title screen)
// ------------------------------------------------------------------
void buildColony(MyGUI::Widget* page) {
    g_colNoWorld = makePanel(page, 0.0f, 0.0f, 1.0f, 1.0f);
    g_colNoWorldTitle = makeLine(g_colNoWorld, 0.0f, 0.00f, 1.0f, 0.08f, true);
    g_colNoWorldBody = makeParagraph(g_colNoWorld, 0.0f, 0.10f, 1.0f, 0.25f);

    g_colSleep = makePanel(page, 0.0f, 0.0f, 1.0f, 1.0f);
    g_colSleepKicker = makeLine(g_colSleep, 0.0f, 0.00f, 1.0f, 0.05f, false);
    g_colSleepTitle = makeLine(g_colSleep, 0.0f, 0.05f, 1.0f, 0.08f, true);
    g_colSleepBody = makeParagraph(g_colSleep, 0.0f, 0.14f, 1.0f, 0.14f);
    g_colSleepWake = makeParagraph(g_colSleep, 0.0f, 0.29f, 1.0f, 0.12f);
    g_colSleepHouse = makeParagraph(g_colSleep, 0.0f, 0.42f, 1.0f, 0.13f);
    g_colSleepNext = makeParagraph(g_colSleep, 0.0f, 0.56f, 1.0f, 0.22f);
    g_colSleepRescan = makeButton(g_colSleep, SKIN_BUTTON, 0.0f, 0.82f, 0.48f,
                                  0.085f, onRescan);
    g_colSleepRescanNote = makeParagraph(g_colSleep, 0.50f, 0.82f, 0.50f, 0.12f);

    g_colFound = makePanel(page, 0.0f, 0.0f, 1.0f, 1.0f);
    g_colFoundTitle = makeLine(g_colFound, 0.0f, 0.00f, 1.0f, 0.08f, true);
    g_colFoundBody = makeLine(g_colFound, 0.0f, 0.10f, 1.0f, 0.06f, false);
    g_colFoundStep1 = makeParagraph(g_colFound, 0.0f, 0.18f, 1.0f, 0.14f);
    g_colFoundStep2 = makeParagraph(g_colFound, 0.0f, 0.33f, 1.0f, 0.16f);
    g_colFoundStep3 = makeParagraph(g_colFound, 0.0f, 0.50f, 1.0f, 0.10f);
    g_colFoundConfirm = makeButton(g_colFound, SKIN_BUTTON, 0.0f, 0.64f, 0.42f,
                                   0.09f, onConfirm);

    g_colRun = makePanel(page, 0.0f, 0.0f, 1.0f, 1.0f);
    g_colNeeds = makeLine(g_colRun, 0.0f, 0.00f, 1.0f, 0.055f, false);
    for (int i = 0; i < COLONY_PROPOSAL_ROWS; ++i) {
        makeProposalRow(g_colRun, 0.06f + 0.072f * i, g_colRows[i]);
    }
    g_colMore = makeLine(g_colRun, 0.0f, 0.352f, 1.0f, 0.05f, false);
    g_colAreasTitle = makeLine(g_colRun, 0.0f, 0.42f, 1.0f, 0.055f, false);
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        g_colAreaRow[a] = makeButton(g_colRun, SKIN_ROW, 0.0f,
                                     0.48f + 0.078f * a, 1.0f, 0.07f,
                                     onColonyAreaRow);
    }
    g_colResidents = makeLine(g_colRun, 0.0f, 0.80f, 1.0f, 0.055f, false);
    g_colAway = makeParagraph(g_colRun, 0.0f, 0.86f, 1.0f, 0.13f);
}

void buildTerritory(MyGUI::Widget* page) {
    g_terTitle = makeLine(page, 0.0f, 0.00f, 1.0f, 0.08f, true);
    g_terList = makeParagraph(page, 0.0f, 0.09f, 1.0f, 0.30f);
    g_terRef = makeLine(page, 0.0f, 0.41f, 1.0f, 0.055f, false);
    g_terNote = makeParagraph(page, 0.0f, 0.48f, 1.0f, 0.17f);
    g_terMulti = makeParagraph(page, 0.0f, 0.66f, 1.0f, 0.13f);
    g_terRescan = makeButton(page, SKIN_BUTTON, 0.0f, 0.84f, 0.34f, 0.085f,
                             onRescan);
    g_terLast = makeLine(page, 0.36f, 0.855f, 0.64f, 0.055f, false);
}

void buildResidents(MyGUI::Widget* page) {
    g_resTitle = makeLine(page, 0.0f, 0.00f, 1.0f, 0.07f, true);
    g_resHint = makeParagraph(page, 0.0f, 0.07f, 1.0f, 0.08f);
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        g_resRow[i] = makeButton(page, SKIN_ROW, 0.0f,
                                 0.16f + 0.064f * i, 1.0f, 0.058f,
                                 onResidentRow);
        g_resRowHand[i] = hand();
    }
    g_resPrev = makeButton(page, SKIN_BUTTON, 0.00f, 0.82f, 0.24f, 0.07f,
                           onResidentNav);
    g_resNext = makeButton(page, SKIN_BUTTON, 0.26f, 0.82f, 0.24f, 0.07f,
                           onResidentNav);
    g_resPageLabel = makeLine(page, 0.53f, 0.83f, 0.47f, 0.055f, false);
    g_resAll = makeButton(page, SKIN_BUTTON, 0.00f, 0.91f, 0.33f, 0.07f,
                          onResidentAll);
    g_resNone = makeButton(page, SKIN_BUTTON, 0.35f, 0.91f, 0.33f, 0.07f,
                           onResidentNone);
}

void buildArea(MyGUI::Widget* page, int a) {
    AreaPage& p = g_area[a];
    p.title = makeLine(page, 0.0f, 0.00f, 1.0f, 0.08f, true);
    p.desc = makeParagraph(page, 0.0f, 0.09f, 1.0f, 0.17f);
    p.stateLabel = makeLine(page, 0.0f, 0.27f, 1.0f, 0.055f, false);
    for (int s = 0; s < 3; ++s) {
        p.state[s] = makeButton(page, SKIN_TOGGLE, 0.34f * s, 0.33f, 0.32f,
                                0.08f, onAreaState);
    }
    p.obsNote = makeParagraph(page, 0.0f, 0.43f, 1.0f, 0.11f);
    p.sleepNote = makeParagraph(page, 0.0f, 0.55f, 1.0f, 0.10f);
    p.propsLabel = makeLine(page, 0.0f, 0.66f, 1.0f, 0.055f, false);
    p.openPorters = 0;
    p.openDemands = 0;
    if (a == core::AREA_LOGISTICS) {
        // Logistics has no proposals yet; it keeps its two working windows.
        for (int i = 0; i < AREA_PROPOSAL_ROWS; ++i) {
            p.rows[i].text = 0;
            p.rows[i].approve = 0;
            p.rows[i].refuse = 0;
            p.rows[i].id = 0;
        }
        p.openPorters = makeButton(page, SKIN_BUTTON, 0.00f, 0.72f, 0.40f,
                                   0.085f, onOpenPorters);
        p.openDemands = makeButton(page, SKIN_BUTTON, 0.42f, 0.72f, 0.40f,
                                   0.085f, onOpenDemands);
    } else {
        for (int i = 0; i < AREA_PROPOSAL_ROWS; ++i) {
            makeProposalRow(page, 0.72f + 0.072f * i, p.rows[i]);
        }
    }
}

void buildJournal(MyGUI::Widget* page) {
    g_jouTitle = makeLine(page, 0.0f, 0.00f, 1.0f, 0.08f, true);
    g_jouHint = makeParagraph(page, 0.0f, 0.08f, 1.0f, 0.10f);
    g_jouLines = makeParagraph(page, 0.0f, 0.19f, 1.0f, 0.80f);
}

void buildSettings(MyGUI::Widget* page) {
    g_setLang = makeButton(page, SKIN_ROW, 0.0f, 0.00f, 0.72f, 0.085f,
                           onLanguage);
    g_setPause = makeButton(page, SKIN_ROW, 0.0f, 0.11f, 0.72f, 0.085f,
                            onPauseAll);
    g_setUnconfirm = makeButton(page, SKIN_ROW, 0.0f, 0.22f, 0.72f, 0.085f,
                                onUnconfirm);
    g_setDevTools = makeButton(page, SKIN_ROW, 0.0f, 0.33f, 0.72f, 0.085f,
                               onDevTools);
    g_setSaveNote = makeParagraph(page, 0.0f, 0.47f, 1.0f, 0.16f);
    g_setVersion = makeLine(page, 0.0f, 0.92f, 1.0f, 0.055f, false);
}

// ------------------------------------------------------------------
// painting
// ------------------------------------------------------------------
void paintColony(const core::GateView& g) {
    show(g_colNoWorld, g.phase == core::PHASE_NO_WORLD);
    show(g_colSleep, g.phase == core::PHASE_NO_BASE);
    show(g_colFound, g.phase == core::PHASE_BASE_FOUND);
    show(g_colRun, g.phase == core::PHASE_AWAY
                   || g.phase == core::PHASE_OPERATING);

    setText(g_colNoWorldTitle, tr(T_COL_NOWORLD_TITLE));
    setPara(g_colNoWorldBody, tr(T_COL_NOWORLD_BODY));

    setText(g_colSleepKicker, tr(T_COL_SLEEP_KICKER));
    setText(g_colSleepTitle, tr(T_COL_SLEEP_TITLE));
    setPara(g_colSleepBody, tr(T_COL_SLEEP_BODY));
    setPara(g_colSleepWake, tr(T_COL_SLEEP_WAKE));
    setPara(g_colSleepHouse, tr(T_COL_SLEEP_HOUSE));
    setPara(g_colSleepNext, tr(T_COL_SLEEP_NEXT));
    if (g_colSleepRescan != 0) {
        g_colSleepRescan->setCaption(tr(T_COL_SLEEP_RESCAN));
    }
    setPara(g_colSleepRescanNote,
            std::string(tr(T_COL_SLEEP_RESCAN_NOTE)) + " "
            + trf(T_TER_LAST, num(static_cast<int>(g.round))));

    setText(g_colFoundTitle, trf(T_COL_FOUND_TITLE, firstBaseName(g)));
    setText(g_colFoundBody, tr(T_COL_FOUND_BODY));
    setPara(g_colFoundStep1, trf(T_COL_FOUND_STEP1, num(core::residentCount())));
    setPara(g_colFoundStep2, tr(T_COL_FOUND_STEP2));
    setPara(g_colFoundStep3, tr(T_COL_FOUND_STEP3));
    if (g_colFoundConfirm != 0) {
        g_colFoundConfirm->setCaption(tr(T_COL_FOUND_CONFIRM));
    }

    const std::vector<core::ProposalView>& props = core::proposalViews();
    const int total = static_cast<int>(props.size());
    setText(g_colNeeds, total > 0 ? trf(T_COL_NEEDS_YOU, num(total))
                                  : std::string(tr(T_COL_NO_PROPOSALS)));
    for (int i = 0; i < COLONY_PROPOSAL_ROWS; ++i) {
        paintProposalRow(g_colRows[i], i < total ? &props[i] : 0);
    }
    if (total > COLONY_PROPOSAL_ROWS) {
        setText(g_colMore, trf(T_COL_MORE_PROPOSALS,
                               num(total - COLONY_PROPOSAL_ROWS)));
        show(g_colMore, true);
    } else {
        show(g_colMore, false);
    }
    setText(g_colAreasTitle, tr(T_COL_AREAS_TITLE));
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        if (g_colAreaRow[a] == 0) {
            continue;
        }
        const core::Area area = static_cast<core::Area>(a);
        const std::string left =
            std::string(tr(NAV_TEXT[PAGE_WORK + a])) + " - "
            + tr(stateText(core::areaState(area)));
        g_colAreaRow[a]->setCaption(trf(T_AREA_ROW, left, areaStatus(area)));
    }
    setText(g_colResidents, trf(T_COL_RESIDENTS, num(core::residentCount())));
    if (g.phase == core::PHASE_AWAY) {
        setPara(g_colAway, trf(T_COL_AWAY_NOTE, plain(g.referenceName)));
        show(g_colAway, true);
    } else {
        show(g_colAway, false);
    }
}

void paintTerritory(const core::GateView& g) {
    setText(g_terTitle, trf(T_TER_TITLE, num(g.playerBaseCount)));
    std::string list;
    if (g.baseNames.empty()) {
        list = tr(T_TER_NONE);
    } else {
        for (size_t i = 0; i < g.baseNames.size(); ++i) {
            if (i > 0) {
                list += "\n";
            }
            list += plain(g.baseNames[i]);
        }
    }
    setPara(g_terList, list);
    if (g.referenceName.empty()) {
        setText(g_terRef, tr(T_TER_REF_NONE));
    } else {
        setText(g_terRef, trf(T_TER_REF, plain(g.referenceName),
                              g.referenceTown.empty()
                                  ? std::string(tr(T_TER_REF_NOWHERE))
                                  : plain(g.referenceTown)));
    }
    setPara(g_terNote, tr(T_TER_NOTE));
    setPara(g_terMulti, tr(T_TER_MULTI));
    show(g_terMulti, g.playerBaseCount > 1);
    if (g_terRescan != 0) {
        g_terRescan->setCaption(tr(T_TER_RESCAN));
    }
    setText(g_terLast, trf(T_TER_LAST, num(static_cast<int>(g.round))));
}

void paintResidents() {
    const std::vector<core::RosterEntry>& r = core::roster();
    const int n = static_cast<int>(r.size());
    int residents = 0;
    for (int i = 0; i < n; ++i) {
        if (core::isResidentHand(r[i].h)) {
            ++residents;
        }
    }
    int pages = (n + RESIDENT_ROWS - 1) / RESIDENT_ROWS;
    if (pages < 1) {
        pages = 1;
    }
    if (g_resPage >= pages) {
        g_resPage = pages - 1;
    }
    if (g_resPage < 0) {
        g_resPage = 0;
    }
    setText(g_resTitle, trf(T_RES_TITLE, num(residents), num(n)));
    setPara(g_resHint, tr(T_RES_HINT));
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        if (g_resRow[i] == 0) {
            continue;
        }
        const int idx = g_resPage * RESIDENT_ROWS + i;
        if (idx < n) {
            g_resRowHand[i] = r[idx].h;
            g_resRowName[i] = r[idx].name;
            const bool res = core::isResidentHand(r[idx].h);
            g_resRow[i]->setCaption(
                std::string(tr(res ? T_RES_MARK_RES : T_RES_MARK_VIS)) + "  "
                + plain(r[idx].name));
            g_resRow[i]->setStateSelected(res);
            show(g_resRow[i], true);
        } else {
            g_resRowHand[i] = hand();
            g_resRowName[i].clear();
            if (n == 0 && i == 0) {
                g_resRow[i]->setCaption(tr(T_RES_EMPTY));
                g_resRow[i]->setStateSelected(false);
                show(g_resRow[i], true);
            } else {
                show(g_resRow[i], false);
            }
        }
    }
    if (g_resPrev != 0) {
        g_resPrev->setCaption(tr(T_RES_PREV));
    }
    if (g_resNext != 0) {
        g_resNext->setCaption(tr(T_RES_NEXT));
    }
    setText(g_resPageLabel, trf(T_RES_PAGE, num(g_resPage + 1), num(pages)));
    if (g_resAll != 0) {
        g_resAll->setCaption(tr(T_RES_ALL));
    }
    if (g_resNone != 0) {
        g_resNone->setCaption(tr(T_RES_NONE));
    }
}

void paintArea(int a, const core::GateView& g) {
    AreaPage& p = g_area[a];
    const core::Area area = static_cast<core::Area>(a);
    const core::AreaState st = core::areaState(area);
    setText(p.title, tr(NAV_TEXT[PAGE_WORK + a]));
    setPara(p.desc, tr(AREA_DESC[a]));
    setText(p.stateLabel, tr(T_AREA_STATE_LABEL));
    for (int s = 0; s < 3; ++s) {
        setChoice(p.state[s], tr(stateText(static_cast<core::AreaState>(s))),
                  static_cast<int>(st) == s);
    }
    setPara(p.obsNote, tr(T_AREA_OBS_NOTE));
    show(p.obsNote, a != core::AREA_LOGISTICS && st == core::AREA_OBSERVING);
    if (g.phase != core::PHASE_OPERATING) {
        setPara(p.sleepNote, trf(T_AREA_SLEEP_NOTE, tr(phaseText(g.phase))));
        show(p.sleepNote, true);
    } else {
        show(p.sleepNote, false);
    }
    if (a == core::AREA_LOGISTICS) {
        show(p.propsLabel, false);
        if (p.openPorters != 0) {
            p.openPorters->setCaption(tr(T_LOG_OPEN_PORTERS));
        }
        if (p.openDemands != 0) {
            p.openDemands->setCaption(tr(T_LOG_OPEN_DEMANDS));
        }
        return;
    }
    const std::vector<core::ProposalView>& props = core::proposalViews();
    int shown = 0, total = 0;
    for (size_t i = 0; i < props.size(); ++i) {
        if (props[i].area != area) {
            continue;
        }
        ++total;
        if (shown < AREA_PROPOSAL_ROWS) {
            paintProposalRow(p.rows[shown], &props[i]);
            ++shown;
        }
    }
    for (int i = shown; i < AREA_PROPOSAL_ROWS; ++i) {
        paintProposalRow(p.rows[i], 0);
    }
    if (st == core::AREA_OBSERVING || total > 0) {
        setText(p.propsLabel, total > 0
                                  ? trf(T_AREA_PROPOSALS, num(total))
                                  : std::string(tr(T_AREA_NO_PROPOSALS)));
        show(p.propsLabel, true);
    } else {
        show(p.propsLabel, false);
    }
}

void paintJournal() {
    setText(g_jouTitle, tr(T_JOU_TITLE));
    setPara(g_jouHint, tr(T_JOU_HINT));
    const std::vector<std::string>& lines = diag::recentLines();
    std::string text;
    if (lines.empty()) {
        text = tr(T_JOU_EMPTY);
    } else {
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i > 0) {
                text += "\n";
            }
            text += plain(lines[i]);
        }
    }
    setPara(g_jouLines, text);
}

void paintSettings(const core::GateView& g) {
    TextId lang = T_LANG_GAME;
    switch (core::languageSetting()) {
        case core::LANG_PT_BR: lang = T_LANG_PT; break;
        case core::LANG_EN:    lang = T_LANG_EN; break;
        default:               lang = T_LANG_GAME; break;
    }
    if (g_setLang != 0) {
        g_setLang->setCaption(trf(T_SET_LANG, tr(lang)));
    }
    if (g_setPause != 0) {
        g_setPause->setCaption(tr(T_SET_PAUSE));
    }
    if (g_setUnconfirm != 0) {
        g_setUnconfirm->setCaption(tr(T_SET_UNCONFIRM));
        show(g_setUnconfirm, g.phase == core::PHASE_AWAY
                             || g.phase == core::PHASE_OPERATING);
    }
    if (g_setDevTools != 0) {
        g_setDevTools->setCaption(tr(devToolsVisible() ? T_SET_DEVTOOLS_HIDE
                                                       : T_SET_DEVTOOLS_SHOW));
    }
    setPara(g_setSaveNote, tr(T_SET_SAVE_NOTE));
    setText(g_setVersion, trf(T_SET_VERSION, LS_VERSION));
}

void repaint() {
    if (g_win == 0) {
        return;
    }
    const core::GateView g = core::gateView();

    if (g_launcher != 0) {
        g_launcher->setCaption(trf(T_LAUNCHER, tr(phaseText(g.phase))));
    }
    // A base was just found in this world: show the menu on "Colonia" once,
    // so the player sees "Base encontrada" (design: "um aviso aparece").
    if (g.phase == core::PHASE_BASE_FOUND
        && g_lastPhase == core::PHASE_NO_BASE) {
        g_current = PAGE_COLONY;
        g_win->setVisible(true);
    }
    g_lastPhase = g.phase;

    if (!g_win->getVisible()) {
        return; // nothing else to paint while closed
    }
    g_win->setCaption(tr(T_APP_TITLE));
    setText(g_hdrPhase, tr(phaseText(g.phase)));
    std::string detail;
    if (g.phase == core::PHASE_NO_WORLD) {
        detail = tr(T_HDR_NO_WORLD);
    } else if (g.playerBaseCount <= 0) {
        detail = tr(T_HDR_NO_BASE);
    } else if (g.playerBaseCount == 1) {
        detail = trf(T_HDR_BASE, firstBaseName(g));
    } else {
        detail = trf(T_HDR_BASES, num(g.playerBaseCount), firstBaseName(g));
    }
    setText(g_hdrDetail, detail);

    for (int i = 0; i < PAGE_COUNT; ++i) {
        setChoice(g_nav[i], tr(NAV_TEXT[i]), i == g_current);
        show(g_page[i], i == g_current);
    }
    paintColony(g);
    paintTerritory(g);
    paintResidents();
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        paintArea(a, g);
    }
    paintJournal();
    paintSettings(g);
}

} // namespace

void createMainMenu(MyGUI::Gui* gui) {
    if (gui == 0) {
        return;
    }
    // Always-visible launcher: opens and closes the menu and shows the
    // state of the mod at a glance.
    g_launcher = gui->createWidgetReal<MyGUI::Button>(
        SKIN_BUTTON, 0.835f, 0.005f, 0.16f, 0.042f, MyGUI::Align::Default,
        "Window", "LSLauncher");
    g_launcher->eventMouseButtonClick += MyGUI::newDelegate(onLauncher);

    g_win = gui->createWidgetReal<MyGUI::Window>(
        "Kenshi_WindowCX", 0.20f, 0.10f, 0.60f, 0.76f, MyGUI::Align::Default,
        "Window", "LSMainMenu");
    g_win->eventWindowButtonPressed += MyGUI::newDelegate(onWindowButton);
    MyGUI::Widget* c = g_win->getClientWidget();

    g_hdrPhase = makeLine(c, 0.02f, 0.010f, 0.34f, 0.065f, true);
    g_hdrDetail = makeLine(c, 0.37f, 0.022f, 0.62f, 0.05f, false);
    g_hdrPhase->setTextColour(MyGUI::Colour(0.93f, 0.88f, 0.78f));
    g_hdrDetail->setTextColour(MyGUI::Colour(0.78f, 0.74f, 0.66f));

    // One sheet of paper behind every page; the pages are its children.
    MyGUI::Widget* paper = c->createWidgetReal<MyGUI::Widget>(
        SKIN_PAPER, 0.205f, 0.090f, 0.790f, 0.900f, MyGUI::Align::Default);

    for (int i = 0; i < PAGE_COUNT; ++i) {
        // "Ajustes" sits apart, at the bottom, as in the design.
        const float y = (i == PAGE_SETTINGS) ? 0.905f : 0.095f + 0.084f * i;
        g_nav[i] = makeButton(c, SKIN_TOGGLE, 0.01f, y, 0.18f, 0.074f, onNav);
        g_page[i] = makePanel(paper, 0.035f, 0.045f, 0.930f, 0.910f);
    }
    buildColony(g_page[PAGE_COLONY]);
    buildTerritory(g_page[PAGE_TERRITORY]);
    buildResidents(g_page[PAGE_RESIDENTS]);
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        buildArea(g_page[PAGE_WORK + a], a);
    }
    buildJournal(g_page[PAGE_JOURNAL]);
    buildSettings(g_page[PAGE_SETTINGS]);

    g_current = PAGE_COLONY;
    g_resPage = 0;
    g_lastPhase = core::PHASE_NO_WORLD;
    // Painted once while visible so every widget has its text, then hidden:
    // the menu opens from the launcher.
    g_win->setVisible(true);
    repaint();
    g_win->setVisible(false);
    diag::milestone("MENU: janela 'Living Settlements' criada (botao 'LS: ...' "
                    "no alto a direita abre e fecha)");
}

void refreshMainMenu() {
    repaint();
}

} // namespace ui
} // namespace ls
