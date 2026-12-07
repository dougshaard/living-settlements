// Living Settlements -- ui/MainMenu.cpp
// ASCII-only source: every text shown comes from ui/Texts (ADR-037).
// The menu is the only place where the player configures the mod (ADR-029)
// and it never reads the world: it shows what core and the features publish.
//
// Skins and templates used, all defined by the game in
// data/gui/templates/kenshi_templates.xml:
//   Kenshi_WindowCX                  (:348)  window with caption and close
//   Kenshi_Button1                   (:3)    button
//   Kenshi_Button2                   (:11)   same button, standard font: rows
//   Kenshi_TickButton1               (:19)   button with a "checked" look
//   Kenshi_TextboxStandardText       (:484)  one line of text
//   Kenshi_TextboxStandardText_Large (:505)  one line, large font
//   Kenshi_WordWrapEmpty             (:556)  paragraph that wraps
// and two skins: PanelEmpty (data/gui/skins/common_skins.xml:3), an
// invisible container, and Kenshi_GenericTextBoxSkin (data/gui/skins/
// kenshi_skins.xml:771), the light "paper" behind the dark standard text.
// The body of a Kenshi window is dark, so the pages sit on the paper and the
// two header lines, which sit on the dark body, get a light colour.
#include "ui/MainMenu.h"
#include "ui/ControlPanel.h"
#include "ui/ResidentBoard.h"
#include "ui/LoadoutPanel.h"
#include "ui/HouseLabels.h"
#include "ui/Texts.h"
#include "core/Diagnostics.h"
#include "core/JobLedger.h"
#include "core/LsConfig.h"
#include "core/Roster.h"
#include "core/Proposals.h"
#include "core/SaveState.h"
#include "core/TickHost.h"
#include "domain/HousePolicy.h"
#include "domain/EquipPolicy.h"
#include "domain/Requests.h"
#include "features/BaseSurvey.h"
#include "features/Construction.h"
#include "features/Houses.h"
#include "features/Logistics.h"
#include "features/Patrols.h"
#include "features/Barracks.h"
#include "features/Garrison.h"
#include "features/Armory.h"
#include "features/CombatStance.h"
#include "features/Staffing.h"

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
    PAGE_HOUSES,      // the houses and the function of each one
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
    T_NAV_COLONY, T_NAV_TERRITORY, T_NAV_HOUSES, T_NAV_RESIDENTS, T_NAV_WORK,
    T_NAV_LOGISTICS, T_NAV_DEFENSE, T_NAV_HEALTH, T_NAV_JOURNAL,
    T_NAV_SETTINGS
};

static const TextId AREA_DESC[core::AREA_COUNT] = {
    T_WORK_DESC, T_LOGISTICS_DESC, T_DEFENSE_DESC, T_HEALTH_DESC
};

static const TextId ROLE_TEXT[core::ROLE_COUNT] = {
    T_ROLE_FREE, T_ROLE_WORKER, T_ROLE_CARRIER, T_ROLE_GUARD, T_ROLE_MEDIC,
    T_ROLE_OUTSIDE
};

static const TextId TYPE_TEXT[features::ST_COUNT] = {
    T_TYPE_PRODUCTION, T_TYPE_STORAGE, T_TYPE_POWER, T_TYPE_TURRET,
    T_TYPE_BED, T_TYPE_TRAINING, T_TYPE_HOUSE, T_TYPE_WALL, T_TYPE_OTHER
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
static const int LOGISTICS_PROPOSAL_ROWS = 2;
static const int RESIDENT_ROWS = 9;
static const int CARRIER_ROWS = 3;
static const int STATION_LINES = 9;
static const int REQUEST_LINES = 5;
static const int HOUSE_ROWS = 5;
static const int HOUSE_FN_BUTTONS = 8;
// The function buttons of the page "Casas", left to right, two rows.
static const int HOUSE_FN_ORDER[HOUSE_FN_BUTTONS] = {
    domain::HOUSE_NONE, domain::HOUSE_FARM, domain::HOUSE_MINE,
    domain::HOUSE_WORKSHOP, domain::HOUSE_BUILDERS, domain::HOUSE_WAREHOUSE,
    domain::HOUSE_HOSPITAL, domain::HOUSE_BARRACKS
};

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
MyGUI::TextBox* g_colCounters = 0;
MyGUI::EditBox* g_colNotes = 0;

// ---- Territorio ----
MyGUI::TextBox* g_terTitle = 0;
MyGUI::EditBox* g_terList = 0;
MyGUI::TextBox* g_terRef = 0;
MyGUI::EditBox* g_terBuildings = 0;
MyGUI::EditBox* g_terNote = 0;
MyGUI::EditBox* g_terMulti = 0;
MyGUI::Button*  g_terRescan = 0;
MyGUI::TextBox* g_terLast = 0;

// ---- Casas ----
MyGUI::TextBox* g_houTitle = 0;
MyGUI::EditBox* g_houHint = 0;
MyGUI::Button*  g_houRow[HOUSE_ROWS] = { 0 };
std::string     g_houRowKey[HOUSE_ROWS];
MyGUI::Button*  g_houPrev = 0;
MyGUI::Button*  g_houNext = 0;
MyGUI::TextBox* g_houPageLabel = 0;
MyGUI::TextBox* g_houStations = 0;
MyGUI::TextBox* g_houSel = 0;
MyGUI::EditBox* g_houDesc = 0;
MyGUI::Button*  g_houFn[HOUSE_FN_BUTTONS] = { 0 };
int             g_houPage = 0;
std::string     g_houSelKey;               // the house chosen in the list
bool            g_houShowSel = false;      // turn to the page of that house
unsigned int    g_houClickSeen = 0;        // features::clickedHouseSerial

// ---- Moradores (three views: the board of portraits (ui/ResidentBoard),
// the list of people with their roles, and the vetoes) ----
MyGUI::TextBox* g_resTitle = 0;
MyGUI::EditBox* g_resHint = 0;
MyGUI::TextBox* g_resName[RESIDENT_ROWS] = { 0 };
MyGUI::TextBox* g_resVetoText[RESIDENT_ROWS] = { 0 };
MyGUI::Button*  g_resRole[RESIDENT_ROWS] = { 0 };
MyGUI::Button*  g_resGive[RESIDENT_ROWS] = { 0 };
hand            g_resRowHand[RESIDENT_ROWS];
std::string     g_resRowName[RESIDENT_ROWS];
core::VetoRecord g_resRowVeto[RESIDENT_ROWS];
bool            g_resRowHasVeto[RESIDENT_ROWS] = { false };
MyGUI::Button*  g_resPrev = 0;
MyGUI::Button*  g_resNext = 0;
MyGUI::TextBox* g_resPageLabel = 0;
MyGUI::Button*  g_resAll = 0;
MyGUI::Button*  g_resNone = 0;
MyGUI::Button*  g_resView = 0;
MyGUI::Button*  g_resMode = 0;             // board <-> list
int             g_resPage = 0;
bool            g_resVetoView = false;
bool            g_resBoardView = true;     // the board is the first view
// The Patrulhas view (glossary: Patrulha): the same page and the same board,
// with only the guards and one column per round. Opened from Defesa.
bool            g_resPatrolView = false;
MyGUI::Button*  g_defPatrols = 0;          // on the Defesa page
// The Classes view (glossary: Classe de guarda): the same board again, one
// column per guard class. Opened from Defesa. Never on with the Patrulhas
// view.
bool            g_resClassView = false;
MyGUI::Button*  g_defClasses = 0;          // on the Defesa page
MyGUI::Button*  g_defLoadout = 0;          // opens the Equipamento window

// ---- the four area pages ----
struct AreaPage {
    MyGUI::TextBox* title;
    MyGUI::Button*  state[3];      // index = core::AreaState
    MyGUI::EditBox* note;
    MyGUI::EditBox* content;
    MyGUI::TextBox* propsLabel;
    ProposalRow     rows[AREA_PROPOSAL_ROWS];
    int             rowCount;
};
AreaPage g_area[core::AREA_COUNT];
// Logistics only: who carries, and the post of each one.
MyGUI::Button*  g_carLabel = 0;
MyGUI::Button*  g_carRow[CARRIER_ROWS] = { 0 };
hand            g_carRowHand[CARRIER_ROWS];
int             g_carPage = 0;

// ---- Diario ----
MyGUI::TextBox* g_jouTitle = 0;
MyGUI::EditBox* g_jouHint = 0;
MyGUI::EditBox* g_jouLines = 0;

// ---- Ajustes ----
MyGUI::Button*  g_setLang = 0;
MyGUI::Button*  g_setPause = 0;
MyGUI::Button*  g_setGiveBack = 0;
MyGUI::Button*  g_setDevTools = 0;
MyGUI::Button*  g_setPanel = 0;            // building window on a click
MyGUI::Button*  g_setUnconfirm = 0;
MyGUI::EditBox* g_setSaveNote = 0;
MyGUI::TextBox* g_setVersion = 0;
bool            g_giveBackArmed = false;   // first click done, waiting the second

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

void setCaption(MyGUI::Button* b, const std::string& s) {
    if (b != 0) {
        b->setCaption(s);
    }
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

void addLine(std::string& text, const std::string& line) {
    if (!text.empty()) {
        text += "\n";
    }
    text += line;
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

std::string qtyItem(int qty, const std::string& item) {
    return trf(T_QTY_ITEM, num(qty), plain(item));
}

// "Por que?" of a proposal: the reason the area recorded with it.
std::string whyText(const core::Why& w) {
    switch (w.code) {
        case core::WHY_STATION_VACANT:
            return w.a >= 0 ? trf(T_WHY_VACANT_SKILL, num(w.a))
                            : std::string(tr(T_WHY_VACANT));
        case core::WHY_TURRET_UNMANNED:
            return trf(T_WHY_TURRET, num(w.a));
        case core::WHY_MEDIC_SHORT:
            return trf(T_WHY_MEDIC, num(w.a), tr(w.b != 0 ? T_YES : T_NO));
        case core::WHY_STATION_STARVED:
            return trf(T_WHY_STARVED, num(w.a));
        case core::WHY_STOCK_LOW:
            return trf(T_WHY_STOCK, num(w.a), num(w.b));
        case core::WHY_BUILDER_HOME:
            return trf(T_WHY_BUILDER_HOME, num(w.a));
        case core::WHY_SITE_WAITING:
            return trf(T_WHY_SITE, num(w.a), num(w.b));
        case core::WHY_HOUSE_STATION:
            return w.a >= 0 ? trf(T_WHY_HOUSE, num(w.a), num(w.b))
                            : trf(T_WHY_HOUSE_NOSKILL, num(w.b));
        case core::WHY_TRADE_STATION:
            return w.a >= 0 ? trf(T_WHY_TRADE, num(w.a), num(w.b))
                            : trf(T_WHY_TRADE_NOSKILL, num(w.b));
        default:
            return std::string();
    }
}

std::string jobText(int task, const std::string& subjectName) {
    if (task == static_cast<int>(JOB_MEDIC)) {
        return tr(T_JOB_MEDIC);
    }
    if (task == static_cast<int>(JOB_BUILDER)) {
        return tr(T_JOB_BUILDER);
    }
    if (task == static_cast<int>(USE_TURRET)
        || task == static_cast<int>(MAN_A_TURRET_PLAYER_JOB)) {
        return trf(T_JOB_TURRET, plain(subjectName));
    }
    return trf(T_JOB_WORK, plain(subjectName));
}

std::string proposalText(const core::ProposalView& p) {
    std::string s;
    if (p.kind == core::PROPOSAL_HAUL) {
        s = trf(T_PROP_HAUL, plain(p.workerName), qtyItem(p.quantity, p.itemName))
            + " " + trf(T_PROP_ROUTE, plain(p.fromName), plain(p.subjectName));
    } else if (p.task == static_cast<int>(JOB_MEDIC)) {
        s = trf(T_PROP_MEDIC, plain(p.workerName));
    } else if (p.task == static_cast<int>(USE_TURRET)) {
        s = trf(T_PROP_TURRET, plain(p.workerName), plain(p.subjectName));
    } else {
        s = trf(T_PROP_WORK, plain(p.workerName), plain(p.subjectName));
    }
    const std::string why = whyText(p.why);
    if (!why.empty()) {
        s = trf(T_PROP_WHY, s, why);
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
    return trf(T_AREA_STATUS_OBS, num(core::proposalCount(a)));
}

// What a request is waiting for, in the player's words.
std::string requestStateText(const features::RequestLine& r) {
    using namespace ls::domain;
    const std::string src = plain(r.source);
    switch (r.state) {
        case RQ_WAITING_STORAGE:
            return trf(T_RQ_IN_STORAGE, num(r.reasonA));
        case RQ_READY:
            if (r.reason == RR_WAITING_APPROVAL) {
                return tr(T_RQ_APPROVAL);
            }
            return trf(r.reason == RR_CARRIERS_BUSY ? T_RQ_BUSY : T_RQ_READY, src);
        case RQ_IN_TRANSIT:
            return trf(T_RQ_ON_WAY, plain(r.carrier), plain(r.dest));
        case RQ_WAITING_CRAFT:
        case RQ_WAITING_GATHER:
            if (r.reason == RR_PRODUCER_STARVED) {
                return trf(T_RQ_STARVED, src);
            }
            if (r.reason == RR_PRODUCER_UNSTAFFED) {
                return trf(T_RQ_UNSTAFFED, src);
            }
            return trf(T_RQ_WORKING, src);
        case RQ_NEEDS_YOU:
            if (r.reason == RR_NO_STORAGE_ROOM) {
                return trf(T_RQ_NO_ROOM, src);
            }
            if (r.reason == RR_NO_CARRIER) {
                return trf(T_RQ_NO_CARRIER, src);
            }
            if (r.reason == RR_CYCLE) {
                return tr(T_RQ_CYCLE);
            }
            if (r.reason == RR_STUCK_IN_STORAGE) {
                return trf(T_RQ_STUCK, num(r.reasonA));
            }
            return tr(T_RQ_NOBODY);
        case RQ_DELIVERED:
            return trf(T_RQ_E_MET, num(r.deliveredQty));
        case RQ_CANCELLED:
            if (r.reason == RR_GAVE_WAY) {
                return tr(T_RQ_E_GAVE_WAY);
            }
            return tr(r.reason == RR_OWNER_GONE ? T_RQ_E_OWNER_GONE : T_RQ_E_OFF);
        case RQ_IMPOSSIBLE:
            return trf(T_RQ_E_FAILED, num(r.reasonA));
        default:
            if (r.reason == RR_RETRY_LATER) {
                return trf(T_RQ_RETRY, num(r.reasonA));
            }
            if (r.reason == RR_REFUSED) {
                return tr(T_RQ_REFUSED);
            }
            return tr(T_RQ_OPEN);
    }
}

std::string requestLineText(const features::RequestLine& r) {
    std::string s;
    for (int d = 0; d < r.depth && d < 4; ++d) {
        s += "    ";
    }
    if (r.depth > 0) {
        s += "> ";
    } else if (r.critical) {
        s += "! ";
    }
    s += trf(T_LOG_REQ_STATE,
             trf(T_LOG_REQ, plain(r.owner), qtyItem(r.quantity, r.item)),
             requestStateText(r));
    return s;
}

std::string noticeText(const features::LogisticsNotice& n) {
    switch (n.kind) {
        case features::NOTICE_POST_MISSING:
            return trf(T_NOTICE_POST, plain(n.a));
        case features::NOTICE_OUTPUT_FULL:
            return trf(T_NOTICE_FULL, plain(n.a));
        case features::NOTICE_CARGO_WITH:
            return trf(T_NOTICE_CARGO, plain(n.a), qtyItem(n.n, n.b));
        case features::NOTICE_CARGO_ON_BODY:
            return trf(T_NOTICE_BODY, plain(n.a), qtyItem(n.n, n.b));
        default:
            return tr(T_NOTICE_DISABLED);
    }
}

std::string logisticsContent() {
    const features::LogisticsView& v = features::logisticsView();
    std::string text;
    addLine(text, trf(T_LOG_SUMMARY, num(static_cast<int>(v.open.size())),
                      num(v.inTransit))
                  + "  |  "
                  + trf(T_COL_DELIVERIES,
                        num(core::counter(core::COUNTER_DELIVERIES)),
                        num(core::counter(core::COUNTER_ITEMS_DELIVERED))));
    for (size_t i = 0; i < v.notices.size() && i < 2; ++i) {
        addLine(text, noticeText(v.notices[i]));
    }
    if (!v.running && v.open.empty()) {
        addLine(text, tr(T_LOG_NOT_RUNNING));
    } else if (v.open.empty()) {
        addLine(text, tr(T_LOG_NO_REQUESTS));
    }
    const int n = static_cast<int>(v.open.size());
    for (int i = 0; i < n && i < REQUEST_LINES; ++i) {
        addLine(text, requestLineText(v.open[i]));
    }
    if (n > REQUEST_LINES) {
        addLine(text, trf(T_MORE_LINES, num(n - REQUEST_LINES)));
    }
    if (!v.ended.empty()) {
        addLine(text, std::string(tr(T_LOG_ENDED)) + " "
                      + requestLineText(v.ended[0]));
    }
    return text;
}

// "Fazenda 1 (faltam 2), Mina 1 (faltam 1)": the houses asking for residents.
// `count`, when given, receives how many they are.
std::string houseDemandList(const features::HousesView& hv, int* count = 0) {
    std::string list;
    int n = 0;
    if (hv.known) {
        for (size_t i = 0; i < hv.houses.size(); ++i) {
            const features::HouseLine& h = hv.houses[i];
            if (h.missing <= 0 || core::houseFunction(h.key) != h.fn) {
                continue;
            }
            ++n;
            if (n <= 4) {
                if (!list.empty()) {
                    list += ", ";
                }
                std::string label = houseLabel(h.key);
                if (label.empty()) {
                    label = plain(h.name);
                }
                list += trf(T_WORK_DEMAND_ITEM, label, num(h.missing));
            }
        }
        if (n > 4) {
            list += ", ...";
        }
    }
    if (count != 0) {
        *count = n;
    }
    return list;
}

std::string workContent() {
    const features::BaseSurveyView& v = features::baseSurvey();
    if (!v.known) {
        return tr(T_AREA_NOT_READ);
    }
    std::string text;
    addLine(text, trf(T_WORK_SUMMARY, num(static_cast<int>(v.stations.size())))
                  + "  |  "
                  + trf(T_WORK_SLOTS, num(v.stationSlotsFilled),
                        num(v.stationSlots)));
    // Construction sites and who builds them (glossary: Obra, Construtor).
    const features::ConstructionView& cv = features::constructionView();
    if (cv.known && (cv.sites > 0 || cv.builders > 0)) {
        std::string line = trf(T_WORK_SITES, num(cv.sites), num(cv.builders),
                               num(cv.wanted));
        if (!cv.builderNames.empty()) {
            line += "  |  " + trf(T_WORK_BUILDERS, plain(cv.builderNames));
        }
        addLine(text, line);
    }
    const features::HousesView& hv = features::housesView();
    if (hv.known && hv.stationsWithHouse > 0) {
        addLine(text, trf(T_WORK_HOUSES, num(hv.stationsWithHouse),
                          num(hv.stations)));
    }
    // Demanda de moradores: the houses whose stations ask for more people.
    const std::string demand = houseDemandList(hv);
    if (!demand.empty()) {
        addLine(text, trf(T_WORK_DEMAND, demand));
    }
    // Profissoes (glossary): how many miners and refiners the base has.
    int miners = 0;
    int refiners = 0;
    {
        const std::vector<core::RosterEntry>& r = core::roster();
        for (size_t i = 0; i < r.size(); ++i) {
            if (!r[i].h.isValid()) {
                continue;
            }
            const int prof = core::professionOfHand(r[i].h);
            if (prof == domain::PROF_MINER) {
                ++miners;
            } else if (prof == domain::PROF_REFINER) {
                ++refiners;
            }
        }
    }
    const bool profLine = miners + refiners > 0;
    if (profLine) {
        addLine(text, trf(T_WORK_PROFS, num(miners), num(refiners)));
    }
    {
        // Glossary: Lista de veios.
        const features::VeinListView vv = features::veinListView();
        if (vv.total > 0) {
            addLine(text, trf(T_WORK_VEINS, num(vv.total), num(vv.notListed)));
        }
    }
    // Stations that need attention first (a free slot, or stopped).
    int shown = 0;
    const int n = static_cast<int>(v.stations.size());
    // Room for the lines above.
    const int stationLines = STATION_LINES - 2 - (demand.empty() ? 0 : 1)
                             - (profLine ? 1 : 0);
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < n && shown < stationLines; ++i) {
            const features::StationLine& s = v.stations[i];
            const bool attention = s.operators < s.operatorsMax
                || s.state == features::STATION_STARVED
                || s.state == features::STATION_FULL || s.broken;
            if (attention != (pass == 0)) {
                continue;
            }
            std::string line = trf(T_WORK_LINE, plain(s.name),
                s.operatorNames.empty() ? std::string(tr(T_WORK_NOBODY))
                                        : plain(s.operatorNames));
            line += trf(T_WORK_COUNT, num(s.operators), num(s.operatorsMax));
            if (!s.produces.empty()) {
                line += trf(T_WORK_MAKES, plain(s.produces));
            }
            if (s.broken) {
                line += tr(T_WORK_BROKEN);
            } else if (s.state == features::STATION_STARVED) {
                line += tr(T_WORK_STARVED);
            } else if (s.state == features::STATION_FULL) {
                line += tr(T_WORK_FULL);
            }
            addLine(text, line);
            ++shown;
        }
    }
    if (n > shown) {
        addLine(text, trf(T_MORE_LINES, num(n - shown)));
    }
    return text;
}

// Guards the player put on a round (from the state of the mod: it is right
// even before the next round of the game).
int guardsOnPatrol() {
    const std::vector<core::RosterEntry>& r = core::roster();
    int n = 0;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i].h.isValid() && r[i].role == core::ROLE_GUARD
            && !core::patrolOfHand(r[i].h).empty()) {
            ++n;
        }
    }
    return n;
}

// "Mineradores", "Refinadores" or the label of the house.
std::string patrolGroupLabel(const features::PatrolLine& p) {
    int prof = 0;
    std::string houseKey;
    if (p.target == "base") {
        return tr(T_PATROL_GROUP_BASE);     // glossary: Reserva
    }
    int number = 0;
    if (core::patrolTargetIsGroup(p.target, number)) {
        return tr(number == 1 ? T_PATROL_COL_GROUP1
                  : number == 2 ? T_PATROL_COL_GROUP2
                                : T_PATROL_COL_GROUP3);
    }
    if (core::patrolTargetIsProfession(p.target, prof)) {
        return tr(prof == domain::PROF_MINER ? T_PATROL_COL_MINERS
                                             : T_PATROL_COL_REFINERS);
    }
    if (core::patrolTargetIsHouse(p.target, houseKey)) {
        const std::string label = houseLabel(houseKey);
        if (!label.empty()) {
            return label;
        }
    }
    return plain(p.name);
}

// What a patrol is doing now ("" = nothing to say yet).
std::string patrolStateText(const features::PatrolLine& p) {
    switch (p.state) {
        case features::PATROL_WALKING:
            return trf(T_PATROL_ST_WALK, num(p.arrived), num(p.present));
        case features::PATROL_WATCHING:      return tr(T_PATROL_ST_WATCH);
        case features::PATROL_HELPING:       return tr(T_PATROL_ST_HELP);
        case features::PATROL_ATTACKING:     return tr(T_PATROL_ST_ATTACK);
        case features::PATROL_AT_BASE:       return tr(T_PATROL_ST_BASE);
        case features::PATROL_NO_FREE_GUARD: return tr(T_PATROL_ST_BUSY);
        case features::PATROL_RESERVE:       return tr(T_PATROL_ST_RESERVE);
        default:                             return std::string();
    }
}

std::string defenseContent() {
    const features::BaseSurveyView& v = features::baseSurvey();
    if (!v.known) {
        return tr(T_AREA_NOT_READ);
    }
    std::string text;
    addLine(text, trf(T_DEF_SUMMARY, num(static_cast<int>(v.turrets.size())),
                      num(v.turretsManned)));
    int patrolLines = 0;
    // The turrets as posts held by the mod's order (glossary: Posto).
    {
        const features::GarrisonView& gv = features::garrisonView();
        if (gv.known && gv.turrets > 0) {
            if (gv.orderDead) {
                addLine(text, tr(T_DEF_POST_DEAD));
                ++patrolLines;
            } else {
                std::string line = trf(T_DEF_POSTS, num(gv.onPost),
                                       num(gv.walking), num(gv.unmanned));
                if (gv.fixedJobs > 0) {
                    line += trf(T_DEF_POSTS_FIXED, num(gv.fixedJobs));
                }
                addLine(text, line);
                ++patrolLines;
                if (!gv.orderProven && !gv.observing) {
                    addLine(text, trf(T_DEF_POST_TESTING, num(gv.orderWay)));
                    ++patrolLines;
                }
            }
        }
    }
    // The classes and the Arsenal (glossary: Classe de guarda, Equipamento
    // padrao, Arsenal).
    {
        const features::ArmoryView& av = features::armoryView();
        int withClass = 0, dressed = 0;
        for (int c = 1; c < domain::CLASS_COUNT; ++c) {
            withClass += av.classes[c].guards;
            dressed += av.classes[c].dressed;
        }
        if (av.known && withClass > 0) {
            std::string line = trf(T_DEF_ARMORY, num(withClass), num(dressed),
                                   num(av.arsenals));
            if (av.fetching > 0) {
                line += trf(T_DEF_ARMORY_FETCHING, num(av.fetching));
            }
            addLine(text, line);
            ++patrolLines;
            if (av.arsenals == 0) {
                addLine(text, tr(T_DEF_ARMORY_NO_STORE));
                ++patrolLines;
            }
            if (!av.missing.empty()) {
                std::string items;
                for (size_t i = 0; i < av.missing.size() && i < 3; ++i) {
                    const features::ArmoryMissing& m = av.missing[i];
                    if (i > 0) {
                        items += ", ";
                    }
                    items += trf(T_DEF_ARMORY_MISSING_ITEM, plain(m.name),
                                 num(m.without));
                    if (m.beingMade > 0) {
                        items += trf(T_DEF_ARMORY_MAKING, num(m.beingMade));
                    } else if (m.noBench) {
                        items += tr(T_DEF_ARMORY_NO_BENCH);
                    }
                }
                if (av.missing.size() > 3) {
                    items += " " + trf(T_MORE_LINES,
                        num(static_cast<int>(av.missing.size()) - 3));
                }
                addLine(text, trf(T_DEF_ARMORY_MISSING, items));
                ++patrolLines;
            }
            if (av.dressDead) {
                addLine(text, tr(T_DEF_DRESS_DEAD));
                ++patrolLines;
            } else if (!av.dressProven && !av.observing) {
                addLine(text, trf(T_DEF_DRESS_TESTING, num(av.dressWay)));
                ++patrolLines;
            }
            if (av.craftDead) {
                addLine(text, tr(T_DEF_CRAFT_DEAD));
                ++patrolLines;
            }
        }
    }
    // Who fights (glossary: Postura de combate).
    {
        const features::StanceView& sv = features::combatStanceView();
        if (sv.known) {
            std::string line = sv.observing
                ? trf(T_DEF_STANCE_OBS, num(sv.pending))
                : trf(T_DEF_STANCE, num(sv.passive), num(sv.fighters));
            if (!sv.observing && sv.pending > 0) {
                line += trf(T_DEF_STANCE_PENDING, num(sv.pending));
            }
            addLine(text, line);
            ++patrolLines;
        }
    }
    // The Quartel (glossary: Quartel, Contingente, Equipamento de treino).
    {
        const features::BarracksView& bv = features::barracksView();
        if (bv.known && bv.guards > 0) {
            if (bv.lines.empty()) {
                addLine(text, tr(T_DEF_BARRACKS_NONE));
                ++patrolLines;
            }
            for (size_t i = 0; i < bv.lines.size() && i < 2; ++i) {
                const features::BarracksLine& b = bv.lines[i];
                std::string label = houseLabel(b.key);
                if (label.empty()) {
                    label = plain(b.name);
                }
                std::string line = trf(T_DEF_BARRACKS_LINE, label,
                                       num(b.guards), num(b.reserve));
                if (b.equipment > 0) {
                    line += trf(T_DEF_BARRACKS_TRAIN, num(b.training),
                                num(b.equipment));
                }
                line += trf(T_DEF_BARRACKS_BEDS, num(b.beds));
                if (b.equipment == 0) {
                    line += tr(T_DEF_BARRACKS_NO_EQUIP);
                }
                addLine(text, line);
                ++patrolLines;
            }
            if (!bv.lines.empty() && bv.homeless > 0) {
                addLine(text, trf(T_DEF_BARRACKS_HOMELESS, num(bv.homeless)));
                ++patrolLines;
            }
            bool anyEquipment = false;
            for (size_t i = 0; i < bv.lines.size() && !anyEquipment; ++i) {
                anyEquipment = bv.lines[i].equipment > 0;
            }
            if (anyEquipment && bv.orderDead) {
                addLine(text, tr(T_DEF_TRAIN_DEAD));
                ++patrolLines;
            } else if (anyEquipment && !bv.orderProven) {
                addLine(text, trf(T_DEF_TRAIN_TESTING, num(bv.orderWay)));
                ++patrolLines;
            }
        }
    }
    // The rounds (glossary: Patrulha) and the Reserva.
    const features::PatrolsView& pv = features::patrolsView();
    const bool anyRound = pv.known && !pv.lines.empty();
    if (!anyRound && guardsOnPatrol() == 0) {
        addLine(text, tr(T_DEF_PATROLS_NONE));
        ++patrolLines;
    } else if (!anyRound) {
        addLine(text, trf(T_DEF_PATROLS_WAIT, num(guardsOnPatrol())));
        ++patrolLines;
    } else {
        for (size_t i = 0; i < pv.lines.size() && i < 3; ++i) {
            const features::PatrolLine& p = pv.lines[i];
            // The Reserva has no round and no group of its own.
            std::string line = p.target == features::PATROL_RESERVE_TARGET
                ? trf(T_DEF_RESERVE_LINE, num(p.guards))
                : trf(T_DEF_PATROL_LINE, patrolGroupLabel(p), num(p.guards),
                      num(p.places))
                      + trf(T_DEF_PATROL_MEMBERS, num(p.members));
            if (p.alarms > 0) {
                line += trf(T_DEF_PATROL_ALARM, num(p.alarms));
            }
            const std::string doing = patrolStateText(p);
            if (!doing.empty()) {
                line += " - " + doing;
            }
            addLine(text, line);
            ++patrolLines;
        }
        if (pv.lines.size() > 3) {
            addLine(text, trf(T_MORE_LINES,
                              num(static_cast<int>(pv.lines.size()) - 3)));
            ++patrolLines;
        }
        if (pv.observing) {
            addLine(text, tr(T_DEF_PATROL_OBSERVING));
            ++patrolLines;
        }
    }
    int shown = 0;
    const int n = static_cast<int>(v.turrets.size());
    // Room for the lines above; two turrets are always shown.
    const int turretLines = patrolLines > 6 ? 2 : 8 - patrolLines;
    for (int pass = 0; pass < 2; ++pass) {   // empty turrets first
        for (int i = 0; i < n && shown < turretLines; ++i) {
            const features::TurretLine& t = v.turrets[i];
            if (t.gunner.empty() != (pass == 0)) {
                continue;
            }
            std::string line = trf(T_WORK_LINE, plain(t.name),
                t.gunner.empty() ? std::string(tr(T_DEF_EMPTY))
                                 : plain(t.gunner));
            if (t.broken) {
                line += tr(T_WORK_BROKEN);
            }
            addLine(text, line);
            ++shown;
        }
    }
    if (n > shown) {
        addLine(text, trf(T_MORE_LINES, num(n - shown)));
    }
    if (v.guards.empty()) {
        addLine(text, tr(T_DEF_NO_GUARDS));
    } else {
        std::string names;
        for (size_t i = 0; i < v.guards.size() && i < 8; ++i) {
            if (i > 0) {
                names += ", ";
            }
            // A guard by role shows the class the owner gave; somebody
            // with a turret job and another role, how many.
            names += v.guards[i].byRole
                ? trf(T_DEF_GUARD_CLASS, plain(v.guards[i].name),
                      guardClassLabel(v.guards[i].guardClass))
                : trf(T_DEF_GUARD_ITEM, plain(v.guards[i].name),
                      num(v.guards[i].turretJobs));
        }
        if (v.guards.size() > 8) {
            names += " " + trf(T_MORE_LINES,
                               num(static_cast<int>(v.guards.size()) - 8));
        }
        addLine(text, trf(T_DEF_GUARDS, names));
    }
    return text;
}

std::string healthContent() {
    const features::BaseSurveyView& v = features::baseSurvey();
    if (!v.known) {
        return tr(T_AREA_NOT_READ);
    }
    std::string text;
    addLine(text, trf(T_HEA_SUMMARY, num(v.wounded), num(v.medicsOnDuty)));
    addLine(text, trf(T_HEA_KITS, num(v.medicsWithKit)));
    if (v.medics.empty()) {
        addLine(text, tr(T_HEA_NONE));
    }
    const int n = static_cast<int>(v.medics.size());
    for (int i = 0; i < n && i < 7; ++i) {
        const features::MedicLine& m = v.medics[i];
        std::string what = tr(m.hasJob ? T_HEA_ON_DUTY : T_HEA_ROLE_ONLY);
        what += std::string(", ") + tr(m.kit ? T_HEA_KIT_YES : T_HEA_KIT_NO);
        if (m.skill >= 0) {
            what += ", " + trf(T_HEA_SKILL, num(m.skill));
        }
        addLine(text, trf(T_WORK_LINE, plain(m.name), what));
    }
    if (n > 7) {
        addLine(text, trf(T_MORE_LINES, num(n - 7)));
    }
    return text;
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
    setCaption(row.approve, tr(T_BTN_APPROVE));
    setCaption(row.refuse, tr(T_BTN_REFUSE));
}

// After any click that changes the state of the mod.
void afterChange() {
    core::applyAreaStates();
    refreshControlPanelCaptions(); // repaints the dev panel and this menu
    diag::flush();
}

bool proposalClickIn(ProposalRow& row, MyGUI::Widget* sender) {
    if (row.id == 0 || sender == 0) {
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
        for (int i = 0; i < g_area[a].rowCount && !handled; ++i) {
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
    g_resPatrolView = false;   // "Moradores" on the left opens the residents
    g_resClassView = false;
    g_giveBackArmed = false;   // a confirmation does not survive leaving
    repaint();
}

// Defesa -> the Patrulhas view (the board of the guards).
void onOpenPatrols(MyGUI::Widget* /*sender*/) {
    g_resPatrolView = true;
    g_resClassView = false;
    g_resVetoView = false;
    g_current = PAGE_RESIDENTS;
    repaint();
}

// Defesa -> the Classes view (the board of the guards, by class).
void onOpenClasses(MyGUI::Widget* /*sender*/) {
    g_resClassView = true;
    g_resPatrolView = false;
    g_resVetoView = false;
    g_current = PAGE_RESIDENTS;
    repaint();
}

// Defesa -> the window where the standard equipment of a class is chosen.
void onOpenLoadout(MyGUI::Widget* /*sender*/) {
    setLoadoutPanelVisible(!loadoutPanelVisible());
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

// The six roles in a ring. "Fora do mod" is not being a resident at all:
// the mod does not touch that person (ADR-034).
void onResidentRole(MyGUI::Widget* sender) {
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        if (sender != g_resRole[i]) {
            continue;
        }
        const hand h = g_resRowHand[i];
        if (!h.isValid()) {
            break;
        }
        const char* name = g_resRowName[i].c_str();
        if (!core::isResidentHand(h)) {
            core::setRoleHand(h, core::ROLE_FREE, name);
            break;
        }
        switch (core::roleOfHand(h)) {
            case core::ROLE_FREE:
                core::setRoleHand(h, core::ROLE_WORKER, name); break;
            case core::ROLE_WORKER:
                core::setRoleHand(h, core::ROLE_CARRIER, name); break;
            case core::ROLE_CARRIER:
                core::setRoleHand(h, core::ROLE_GUARD, name); break;
            case core::ROLE_GUARD:
                core::setRoleHand(h, core::ROLE_MEDIC, name); break;
            default:
                core::toggleResidentHand(h, name);   // out of the mod
                break;
        }
        break;
    }
    afterChange();
}

// People view: give back the jobs the mod gave to this person and take the
// person out of the mod, so no area gives them again. Veto view: undo.
void onResidentGive(MyGUI::Widget* sender) {
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        if (sender != g_resGive[i]) {
            continue;
        }
        if (g_resVetoView) {
            if (g_resRowHasVeto[i]) {
                const core::VetoRecord& v = g_resRowVeto[i];
                core::removeVetoRecord(v.worker, v.subject, v.task);
                diag::milestone("VETO desfeito pelo jogador: \"" + v.workerName
                                + "\" / \"" + v.subjectName + "\"");
            }
            break;
        }
        const hand h = g_resRowHand[i];
        if (h.isValid()) {
            core::requestGiveBackOf(h, g_resRowName[i].c_str());
            if (core::isResidentHand(h)) {
                core::toggleResidentHand(h, g_resRowName[i].c_str());
            }
        }
        break;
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

// In the Patrulhas view this button is "Ver moradores".
void onResidentView(MyGUI::Widget* /*sender*/) {
    if (g_resPatrolView || g_resClassView) {
        g_resPatrolView = false;
        g_resClassView = false;
    } else {
        g_resVetoView = !g_resVetoView;
    }
    g_resPage = 0;
    repaint();
}

// Board of portraits <-> the list with one button per person. In the
// Patrulhas view this button goes back to Defesa.
void onResidentMode(MyGUI::Widget* /*sender*/) {
    if (g_resPatrolView || g_resClassView) {
        g_resPatrolView = false;
        g_resClassView = false;
        g_current = PAGE_DEFENSE;
    } else {
        g_resBoardView = !g_resBoardView;
    }
    g_resPage = 0;
    repaint();
}

void onResidentAll(MyGUI::Widget* /*sender*/) {
    const std::vector<core::RosterEntry>& r = core::roster();
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i].h.isValid() && !core::isResidentHand(r[i].h)) {
            core::setRoleHand(r[i].h, core::ROLE_FREE, r[i].name.c_str());
        }
    }
    afterChange();
}

void onResidentNone(MyGUI::Widget* /*sender*/) {
    const std::vector<core::RosterEntry>& r = core::roster();
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i].h.isValid() && core::isResidentHand(r[i].h)) {
            core::toggleResidentHand(r[i].h, r[i].name.c_str());
        }
    }
    afterChange();
}

// ---- Casas ----
void onHouseRow(MyGUI::Widget* sender) {
    for (int i = 0; i < HOUSE_ROWS; ++i) {
        if (sender == g_houRow[i] && !g_houRowKey[i].empty()) {
            g_houSelKey = g_houRowKey[i];
            break;
        }
    }
    repaint();
}

void onHouseNav(MyGUI::Widget* sender) {
    if (sender == g_houPrev) {
        --g_houPage;
    } else if (sender == g_houNext) {
        ++g_houPage;
    }
    repaint();
}

// Gives the chosen house the function of the button.
void onHouseFunction(MyGUI::Widget* sender) {
    int fn = -1;
    for (int k = 0; k < HOUSE_FN_BUTTONS; ++k) {
        if (sender == g_houFn[k]) {
            fn = HOUSE_FN_ORDER[k];
            break;
        }
    }
    if (fn < 0 || g_houSelKey.empty()) {
        return;
    }
    const features::HousesView& v = features::housesView();
    for (size_t i = 0; i < v.houses.size(); ++i) {
        const features::HouseLine& h = v.houses[i];
        if (h.key != g_houSelKey) {
            continue;
        }
        core::HouseRecord rec;
        rec.key = h.key;
        rec.name = h.name;
        rec.fn = fn;
        rec.x = h.x;
        rec.y = h.y;
        rec.z = h.z;
        core::setHouseFunction(rec);
        break;
    }
    afterChange();
}

void onCarrierRow(MyGUI::Widget* sender) {
    if (sender == g_carLabel) {
        ++g_carPage;       // repaint wraps it
        repaint();
        return;
    }
    for (int i = 0; i < CARRIER_ROWS; ++i) {
        if (sender == g_carRow[i] && g_carRowHand[i].isValid()) {
            core::cyclePorterPost(g_carRowHand[i]);
            break;
        }
    }
    afterChange();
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

// Two clicks: the first one asks, the second one does it.
void onGiveBackAll(MyGUI::Widget* /*sender*/) {
    if (core::giveBackPending()) {
        return;
    }
    if (!g_giveBackArmed) {
        g_giveBackArmed = true;
        repaint();
        return;
    }
    g_giveBackArmed = false;
    core::requestGiveBackAll();
    afterChange();
}

void onDevTools(MyGUI::Widget* /*sender*/) {
    setDevToolsVisible(!devToolsVisible());
    repaint();
}

void onBuildingPanel(MyGUI::Widget* /*sender*/) {
    core::setBuildingPanelOnClick(!core::buildingPanelOnClick());
    afterChange();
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
    g_colAreasTitle = makeLine(g_colRun, 0.0f, 0.41f, 1.0f, 0.055f, false);
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        g_colAreaRow[a] = makeButton(g_colRun, SKIN_ROW, 0.0f,
                                     0.47f + 0.075f * a, 1.0f, 0.068f,
                                     onColonyAreaRow);
    }
    g_colCounters = makeLine(g_colRun, 0.0f, 0.775f, 1.0f, 0.055f, false);
    g_colNotes = makeParagraph(g_colRun, 0.0f, 0.835f, 1.0f, 0.16f);
}

void buildTerritory(MyGUI::Widget* page) {
    g_terTitle = makeLine(page, 0.0f, 0.00f, 1.0f, 0.07f, true);
    g_terList = makeParagraph(page, 0.0f, 0.08f, 1.0f, 0.13f);
    g_terRef = makeLine(page, 0.0f, 0.22f, 1.0f, 0.055f, false);
    g_terBuildings = makeParagraph(page, 0.0f, 0.28f, 1.0f, 0.38f);
    g_terNote = makeParagraph(page, 0.0f, 0.67f, 1.0f, 0.11f);
    g_terMulti = makeParagraph(page, 0.0f, 0.78f, 1.0f, 0.09f);
    g_terRescan = makeButton(page, SKIN_BUTTON, 0.0f, 0.89f, 0.34f, 0.08f,
                             onRescan);
    g_terLast = makeLine(page, 0.36f, 0.90f, 0.64f, 0.055f, false);
}

void buildHouses(MyGUI::Widget* page) {
    g_houTitle = makeLine(page, 0.0f, 0.00f, 1.0f, 0.07f, true);
    g_houHint = makeParagraph(page, 0.0f, 0.07f, 1.0f, 0.10f);
    for (int i = 0; i < HOUSE_ROWS; ++i) {
        g_houRow[i] = makeButton(page, SKIN_ROW, 0.0f, 0.18f + 0.062f * i,
                                 1.0f, 0.055f, onHouseRow);
        g_houRowKey[i].clear();
    }
    g_houPrev = makeButton(page, SKIN_BUTTON, 0.00f, 0.493f, 0.20f, 0.055f,
                           onHouseNav);
    g_houNext = makeButton(page, SKIN_BUTTON, 0.21f, 0.493f, 0.20f, 0.055f,
                           onHouseNav);
    g_houPageLabel = makeLine(page, 0.44f, 0.500f, 0.56f, 0.05f, false);
    g_houStations = makeLine(page, 0.0f, 0.556f, 1.0f, 0.05f, false);
    g_houSel = makeLine(page, 0.0f, 0.608f, 1.0f, 0.05f, false);
    // Description of the function, then the demand of the house.
    g_houDesc = makeParagraph(page, 0.0f, 0.660f, 1.0f, 0.157f);
    for (int k = 0; k < HOUSE_FN_BUTTONS; ++k) {
        const int col = k % 4;
        const int row = k / 4;
        g_houFn[k] = makeButton(page, SKIN_TOGGLE, 0.2525f * col,
                                0.825f + 0.082f * row, 0.2425f, 0.072f,
                                onHouseFunction);
    }
}

void buildResidents(MyGUI::Widget* page) {
    g_resTitle = makeLine(page, 0.0f, 0.00f, 1.0f, 0.07f, true);
    g_resHint = makeParagraph(page, 0.0f, 0.07f, 1.0f, 0.10f);
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        const float y = 0.18f + 0.066f * i;
        g_resName[i] = makeLine(page, 0.0f, y + 0.006f, 0.50f, 0.052f, false);
        g_resVetoText[i] = makeLine(page, 0.0f, y + 0.006f, 0.78f, 0.052f, false);
        g_resRole[i] = makeButton(page, SKIN_ROW, 0.51f, y, 0.27f, 0.058f,
                                  onResidentRole);
        g_resGive[i] = makeButton(page, SKIN_ROW, 0.79f, y, 0.21f, 0.058f,
                                  onResidentGive);
        g_resRowHand[i] = hand();
        g_resRowHasVeto[i] = false;
    }
    g_resPrev = makeButton(page, SKIN_BUTTON, 0.00f, 0.79f, 0.22f, 0.065f,
                           onResidentNav);
    g_resNext = makeButton(page, SKIN_BUTTON, 0.23f, 0.79f, 0.22f, 0.065f,
                           onResidentNav);
    g_resPageLabel = makeLine(page, 0.48f, 0.80f, 0.52f, 0.055f, false);
    g_resAll = makeButton(page, SKIN_BUTTON, 0.00f, 0.89f, 0.21f, 0.07f,
                          onResidentAll);
    g_resNone = makeButton(page, SKIN_BUTTON, 0.22f, 0.89f, 0.28f, 0.07f,
                           onResidentNone);
    g_resMode = makeButton(page, SKIN_BUTTON, 0.52f, 0.89f, 0.21f, 0.07f,
                           onResidentMode);
    g_resView = makeButton(page, SKIN_BUTTON, 0.74f, 0.89f, 0.26f, 0.07f,
                           onResidentView);
    // The board takes the place of the rows and of the page buttons.
    buildResidentBoard(MyGUI::Gui::getInstancePtr(), page, 0.0f, 0.18f, 1.0f,
                       0.69f);
    setResidentBoardChanged(afterChange);
}

void buildArea(MyGUI::Widget* page, int a) {
    AreaPage& p = g_area[a];
    const bool logistics = (a == core::AREA_LOGISTICS);
    p.title = makeLine(page, 0.0f, 0.00f, 1.0f, 0.07f, true);
    if (a == core::AREA_DEFENSE) {
        // At the right of the title: the Patrulhas view, the Classes
        // view and the window of the standard equipment.
        g_defPatrols = makeButton(page, SKIN_BUTTON, 0.34f, 0.00f, 0.21f,
                                  0.07f, onOpenPatrols);
        g_defClasses = makeButton(page, SKIN_BUTTON, 0.56f, 0.00f, 0.21f,
                                  0.07f, onOpenClasses);
        g_defLoadout = makeButton(page, SKIN_BUTTON, 0.78f, 0.00f, 0.22f,
                                  0.07f, onOpenLoadout);
    }
    for (int s = 0; s < 3; ++s) {
        p.state[s] = makeButton(page, SKIN_TOGGLE, 0.34f * s, 0.08f, 0.32f,
                                0.07f, onAreaState);
    }
    p.note = makeParagraph(page, 0.0f, 0.16f, 1.0f, 0.085f);
    p.content = makeParagraph(page, 0.0f, 0.25f, 1.0f, logistics ? 0.30f : 0.45f);
    if (logistics) {
        g_carLabel = makeButton(page, SKIN_ROW, 0.0f, 0.555f, 1.0f, 0.052f,
                                onCarrierRow);
        for (int i = 0; i < CARRIER_ROWS; ++i) {
            g_carRow[i] = makeButton(page, SKIN_ROW, 0.03f,
                                     0.612f + 0.057f * i, 0.97f, 0.052f,
                                     onCarrierRow);
            g_carRowHand[i] = hand();
        }
    }
    p.propsLabel = makeLine(page, 0.0f, logistics ? 0.79f : 0.71f, 1.0f,
                            0.05f, false);
    p.rowCount = logistics ? LOGISTICS_PROPOSAL_ROWS : AREA_PROPOSAL_ROWS;
    for (int i = 0; i < AREA_PROPOSAL_ROWS; ++i) {
        if (i < p.rowCount) {
            makeProposalRow(page, (logistics ? 0.845f : 0.765f) + 0.072f * i,
                            p.rows[i]);
        } else {
            p.rows[i].text = 0;
            p.rows[i].approve = 0;
            p.rows[i].refuse = 0;
            p.rows[i].id = 0;
        }
    }
}

void buildJournal(MyGUI::Widget* page) {
    g_jouTitle = makeLine(page, 0.0f, 0.00f, 1.0f, 0.08f, true);
    g_jouHint = makeParagraph(page, 0.0f, 0.08f, 1.0f, 0.10f);
    g_jouLines = makeParagraph(page, 0.0f, 0.19f, 1.0f, 0.80f);
}

void buildSettings(MyGUI::Widget* page) {
    g_setLang = makeButton(page, SKIN_ROW, 0.0f, 0.00f, 0.86f, 0.08f,
                           onLanguage);
    g_setPause = makeButton(page, SKIN_ROW, 0.0f, 0.10f, 0.86f, 0.08f,
                            onPauseAll);
    g_setGiveBack = makeButton(page, SKIN_ROW, 0.0f, 0.20f, 0.86f, 0.08f,
                               onGiveBackAll);
    g_setUnconfirm = makeButton(page, SKIN_ROW, 0.0f, 0.30f, 0.86f, 0.08f,
                                onUnconfirm);
    g_setDevTools = makeButton(page, SKIN_ROW, 0.0f, 0.40f, 0.86f, 0.08f,
                               onDevTools);
    g_setPanel = makeButton(page, SKIN_ROW, 0.0f, 0.50f, 0.86f, 0.08f,
                            onBuildingPanel);
    g_setSaveNote = makeParagraph(page, 0.0f, 0.63f, 1.0f, 0.18f);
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
    setCaption(g_colSleepRescan, tr(T_COL_SLEEP_RESCAN));
    setPara(g_colSleepRescanNote,
            std::string(tr(T_COL_SLEEP_RESCAN_NOTE)) + " "
            + trf(T_TER_LAST, num(static_cast<int>(g.round))));

    setText(g_colFoundTitle, trf(T_COL_FOUND_TITLE, firstBaseName(g)));
    setText(g_colFoundBody, tr(T_COL_FOUND_BODY));
    setPara(g_colFoundStep1, trf(T_COL_FOUND_STEP1, num(core::residentCount())));
    setPara(g_colFoundStep2, tr(T_COL_FOUND_STEP2));
    setPara(g_colFoundStep3, tr(T_COL_FOUND_STEP3));
    setCaption(g_colFoundConfirm, tr(T_COL_FOUND_CONFIRM));

    const features::LogisticsView& lv = features::logisticsView();
    const std::vector<core::ProposalView>& props = core::proposalViews();
    const int total = static_cast<int>(props.size());
    int unanswered = 0;
    for (size_t i = 0; i < props.size(); ++i) {
        if (!props[i].approved) {
            ++unanswered;
        }
    }
    int housesAsking = 0;
    const std::string houseDemand =
        houseDemandList(features::housesView(), &housesAsking);
    const int waiting = unanswered + lv.needsYou + housesAsking;
    // With nobody marked as resident the mod gives no job to anybody: that
    // is the first thing the player has to know (play session of
    // 2026-12-06: two areas Acting, zero residents, nothing happened).
    const bool noResidents = core::residentCount() == 0;
    if (noResidents) {
        setText(g_colNeeds, tr(T_COL_NO_RESIDENTS));
    } else {
        setText(g_colNeeds, waiting > 0 ? trf(T_COL_NEEDS_YOU, num(waiting))
                                        : std::string(tr(T_COL_NO_PROPOSALS)));
    }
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
        const core::Area area = static_cast<core::Area>(a);
        const std::string left =
            std::string(tr(NAV_TEXT[PAGE_WORK + a])) + " - "
            + tr(stateText(core::areaState(area)));
        setCaption(g_colAreaRow[a], trf(T_AREA_ROW, left, areaStatus(area)));
    }
    setText(g_colCounters,
            trf(T_COL_RESIDENTS, num(core::residentCount())) + "  |  "
            + trf(T_COL_JOBS_GIVEN,
                  num(static_cast<int>(core::jobRecords().size())))
            + "  |  "
            + trf(T_COL_DELIVERIES,
                  num(core::counter(core::COUNTER_DELIVERIES)),
                  num(core::counter(core::COUNTER_ITEMS_DELIVERED))));
    std::string notes;
    if (noResidents) {
        addLine(notes, tr(T_COL_NO_RESIDENTS_NOTE));
    }
    if (g.phase == core::PHASE_AWAY) {
        addLine(notes, trf(T_COL_AWAY_NOTE, plain(g.referenceName)));
    }
    if (lv.needsYou > 0) {
        addLine(notes, trf(T_COL_LOG_NEEDS, num(lv.needsYou)));
    }
    if (housesAsking > 0) {
        addLine(notes, trf(T_COL_HOUSE_DEMAND, houseDemand));
    }
    for (size_t i = 0; i < lv.notices.size() && i < 2; ++i) {
        addLine(notes, noticeText(lv.notices[i]));
    }
    if (core::vetoCount() > 0) {
        addLine(notes, trf(T_COL_VETOES, num(core::vetoCount())));
    }
    setPara(g_colNotes, notes);
}

void paintTerritory(const core::GateView& g) {
    setText(g_terTitle, trf(T_TER_TITLE, num(g.playerBaseCount)));
    std::string list;
    if (g.baseNames.empty()) {
        list = tr(T_TER_NONE);
    } else {
        for (size_t i = 0; i < g.baseNames.size(); ++i) {
            list += (i > 0 ? ", " : "");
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
    const features::BaseSurveyView& v = features::baseSurvey();
    std::string b;
    if (!v.known) {
        b = tr(T_TER_NOT_READ);
    } else {
        addLine(b, trf(T_TER_BUILDINGS, num(v.buildings)));
        if (v.unfinished > 0) {
            addLine(b, std::string("  ")
                       + trf(T_TER_UNFINISHED, num(v.unfinished)));
            // The first sites, with what each one still needs.
            for (size_t i = 0; i < v.sites.size() && i < 4; ++i) {
                const features::SiteLine& site = v.sites[i];
                addLine(b, std::string("    ")
                           + (site.missing.empty()
                                  ? trf(T_TER_SITE_READY, plain(site.name))
                                  : trf(T_TER_SITE_MISSING, plain(site.name),
                                        plain(site.missing))));
            }
        }
        for (int t = 0; t < features::ST_COUNT; ++t) {
            if (v.typeCount[t] > 0) {
                addLine(b, std::string("  ")
                           + trf(T_TYPE_LINE, tr(TYPE_TEXT[t]),
                                 num(v.typeCount[t])));
            }
        }
    }
    setPara(g_terBuildings, b);
    setPara(g_terNote, tr(T_TER_NOTE));
    setPara(g_terMulti, tr(T_TER_MULTI));
    show(g_terMulti, g.playerBaseCount > 1);
    setCaption(g_terRescan, tr(T_TER_RESCAN));
    setText(g_terLast, trf(T_TER_LAST, num(static_cast<int>(g.round))));
}

void clampPage(int& page, int items, int perPage, int& pages) {
    pages = (items + perPage - 1) / perPage;
    if (pages < 1) {
        pages = 1;
    }
    if (page >= pages) {
        page = pages - 1;
    }
    if (page < 0) {
        page = 0;
    }
}

void paintHouses() {
    const features::HousesView& v = features::housesView();
    // A click on a house in the world chooses it here.
    if (features::clickedHouseSerial() != g_houClickSeen) {
        g_houClickSeen = features::clickedHouseSerial();
        if (!features::clickedHouseKey().empty()) {
            g_houSelKey = features::clickedHouseKey();
            g_houShowSel = true;
        }
    }
    const int n = static_cast<int>(v.houses.size());
    int withFunction = 0;
    int selIndex = -1;
    for (int i = 0; i < n; ++i) {
        if (core::houseFunction(v.houses[i].key) != domain::HOUSE_NONE) {
            ++withFunction;
        }
        if (v.houses[i].key == g_houSelKey) {
            selIndex = i;
        }
    }
    if (selIndex < 0) {
        g_houSelKey.clear();     // the house is not in the list any more
    }
    if (g_houShowSel) {
        g_houShowSel = false;
        if (selIndex >= 0) {
            g_houPage = selIndex / HOUSE_ROWS;
        }
    }
    setText(g_houTitle, trf(T_HOUSES_TITLE, num(n), num(withFunction)));
    setPara(g_houHint, tr(!v.known ? T_HOUSES_NOT_READ
                                   : (n == 0 ? T_HOUSES_NONE : T_HOUSES_HINT)));
    int pages = 1;
    clampPage(g_houPage, n, HOUSE_ROWS, pages);
    for (int i = 0; i < HOUSE_ROWS; ++i) {
        const int idx = g_houPage * HOUSE_ROWS + i;
        if (idx >= n) {
            g_houRowKey[i].clear();
            show(g_houRow[i], false);
            continue;
        }
        const features::HouseLine& h = v.houses[idx];
        g_houRowKey[i] = h.key;
        // The function is read from the state at paint time: a click shows
        // at once, also while the game is paused.
        std::string label = houseLabel(h.key);
        if (label.empty()) {
            label = tr(T_HOUSE_FN_NONE);
        }
        std::string content;
        if (h.found) {
            content = trf(T_HOUSE_CONTENT, num(h.stationsInside),
                          num(h.storages), num(h.beds));
            if (h.stationsOutside > 0) {
                content += trf(T_HOUSE_OUTSIDE, num(h.stationsOutside));
            }
        } else {
            content = tr(T_HOUSE_MISSING);
        }
        content += trf(T_HOUSE_PEOPLE, num(core::houseResidentCount(h.key)));
        if (h.missing > 0) {
            content += trf(T_HOUSE_DEMAND, num(h.missing));
        }
        setChoice(g_houRow[i], trf(T_HOUSE_ROW, label, plain(h.name), content),
                  idx == selIndex);
        show(g_houRow[i], true);
    }
    setCaption(g_houPrev, tr(T_RES_PREV));
    setCaption(g_houNext, tr(T_RES_NEXT));
    show(g_houPrev, pages > 1);
    show(g_houNext, pages > 1);
    setText(g_houPageLabel, pages > 1
        ? trf(T_RES_PAGE, num(g_houPage + 1), num(pages)) : std::string());
    setText(g_houStations, v.known
        ? trf(T_HOUSES_STATIONS, num(v.stations), num(v.stationsWithHouse),
              num(v.stations - v.stationsWithHouse))
        : std::string());
    if (selIndex < 0) {
        setText(g_houSel, n > 0 ? std::string(tr(T_HOUSE_SEL_NONE))
                                : std::string());
        setPara(g_houDesc, std::string());
        for (int k = 0; k < HOUSE_FN_BUTTONS; ++k) {
            show(g_houFn[k], false);
        }
        return;
    }
    const features::HouseLine& sel = v.houses[selIndex];
    const int fn = core::houseFunction(sel.key);
    std::string label = houseLabel(sel.key);
    if (label.empty()) {
        label = tr(T_HOUSE_FN_NONE);
    }
    setText(g_houSel, trf(T_HOUSE_SEL, label, plain(sel.name)));
    std::string desc = tr(houseFunctionDescText(fn));
    // Demanda de moradores (glossary): what the stations of the house ask
    // for, who is missing, and the best free people to move in. Read in the
    // last round, so only shown while the function is still the one read.
    if (sel.slots > 0 && sel.fn == fn) {
        std::string demand = trf(T_HOUSE_SEL_DEMAND, num(sel.slots),
                                 num(sel.needed), num(sel.workers));
        if (sel.covered > 0) {
            demand += trf(T_HOUSE_SEL_COVERED, num(sel.covered));
        }
        addLine(desc, demand);
        if (sel.missing > 0) {
            addLine(desc, sel.candidates.empty()
                ? trf(T_HOUSE_SEL_MISSING_NOBODY, num(sel.missing))
                : trf(T_HOUSE_SEL_MISSING, num(sel.missing),
                      plain(sel.candidates)));
        }
    }
    if (!sel.stationNames.empty()) {
        addLine(desc, trf(T_HOUSE_SEL_STATIONS, plain(sel.stationNames)));
    }
    setPara(g_houDesc, desc);
    for (int k = 0; k < HOUSE_FN_BUTTONS; ++k) {
        setChoice(g_houFn[k], tr(houseFunctionText(HOUSE_FN_ORDER[k])),
                  HOUSE_FN_ORDER[k] == fn);
        show(g_houFn[k], true);
    }
}

void paintResidentsPeople() {
    const std::vector<core::RosterEntry>& r = core::roster();
    const int n = static_cast<int>(r.size());
    int residents = 0;
    for (int i = 0; i < n; ++i) {
        if (core::isResidentHand(r[i].h)) {
            ++residents;
        }
    }
    int pages = 1;
    clampPage(g_resPage, n, RESIDENT_ROWS, pages);
    setText(g_resTitle, trf(T_RES_TITLE, num(residents), num(n)));
    setPara(g_resHint, tr(T_RES_HINT));
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        const int idx = g_resPage * RESIDENT_ROWS + i;
        show(g_resVetoText[i], false);
        g_resRowHasVeto[i] = false;
        if (idx >= n) {
            g_resRowHand[i] = hand();
            g_resRowName[i].clear();
            show(g_resRole[i], false);
            show(g_resGive[i], false);
            if (n == 0 && i == 0) {
                setText(g_resName[i], tr(T_RES_EMPTY));
                show(g_resName[i], true);
            } else {
                show(g_resName[i], false);
            }
            continue;
        }
        g_resRowHand[i] = r[idx].h;
        g_resRowName[i] = r[idx].name;
        const bool res = core::isResidentHand(r[idx].h);
        const int jobs = core::modJobCountOf(r[idx].h);
        setText(g_resName[i], jobs > 0
                    ? trf(T_RES_JOBS, plain(r[idx].name), num(jobs))
                    : plain(r[idx].name));
        show(g_resName[i], true);
        core::Role role = res ? core::roleOfHand(r[idx].h) : core::ROLE_OUTSIDE;
        if (role < 0 || role >= core::ROLE_COUNT) {
            role = core::ROLE_OUTSIDE;
        }
        if (g_resRole[i] != 0) {
            g_resRole[i]->setCaption(tr(ROLE_TEXT[role]));
            g_resRole[i]->setStateSelected(res && role != core::ROLE_OUTSIDE);
        }
        show(g_resRole[i], true);
        setCaption(g_resGive[i], tr(T_RES_GIVEBACK));
        show(g_resGive[i], jobs > 0);
    }
    setText(g_resPageLabel, trf(T_RES_PAGE, num(g_resPage + 1), num(pages)));
    show(g_resAll, true);
    show(g_resNone, true);
    setCaption(g_resView, trf(T_RES_SHOW_VETOES, num(core::vetoCount())));
}

void paintResidentsVetoes() {
    const std::vector<core::VetoRecord> v = core::vetoRecords();
    const int n = static_cast<int>(v.size());
    int pages = 1;
    clampPage(g_resPage, n, RESIDENT_ROWS, pages);
    setText(g_resTitle, trf(T_VETO_TITLE, num(n)));
    setPara(g_resHint, tr(T_VETO_HINT));
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        const int idx = g_resPage * RESIDENT_ROWS + i;
        show(g_resName[i], false);
        show(g_resRole[i], false);
        g_resRowHand[i] = hand();
        if (idx >= n) {
            g_resRowHasVeto[i] = false;
            show(g_resGive[i], false);
            if (n == 0 && i == 0) {
                setText(g_resVetoText[i], tr(T_VETO_NONE));
                show(g_resVetoText[i], true);
            } else {
                show(g_resVetoText[i], false);
            }
            continue;
        }
        g_resRowVeto[i] = v[idx];
        g_resRowHasVeto[i] = true;
        setText(g_resVetoText[i],
                trf(v[idx].kind == core::VETO_REFUSED ? T_VETO_REFUSED
                                                      : T_VETO_REMOVED,
                    plain(v[idx].workerName),
                    jobText(v[idx].task, v[idx].subjectName)));
        show(g_resVetoText[i], true);
        setCaption(g_resGive[i], tr(T_VETO_UNDO));
        show(g_resGive[i], true);
    }
    setText(g_resPageLabel, trf(T_RES_PAGE, num(g_resPage + 1), num(pages)));
    show(g_resAll, false);
    show(g_resNone, false);
    setCaption(g_resView, tr(T_RES_SHOW_PEOPLE));
}

// The board of portraits: the rows of the list give their place to it.
void paintResidentsBoard() {
    const std::vector<core::RosterEntry>& r = core::roster();
    const int n = static_cast<int>(r.size());
    int residents = 0;
    for (int i = 0; i < n; ++i) {
        if (core::isResidentHand(r[i].h)) {
            ++residents;
        }
    }
    setText(g_resTitle, trf(T_RES_TITLE, num(residents), num(n)));
    setPara(g_resHint, tr(n == 0 ? T_RES_EMPTY : T_BOARD_HINT));
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        g_resRowHand[i] = hand();
        g_resRowName[i].clear();
        g_resRowHasVeto[i] = false;
        show(g_resName[i], false);
        show(g_resVetoText[i], false);
        show(g_resRole[i], false);
        show(g_resGive[i], false);
    }
    show(g_resAll, true);
    show(g_resNone, true);
    setCaption(g_resView, trf(T_RES_SHOW_VETOES, num(core::vetoCount())));
    // Only while the page is on screen: the board asks the game for the
    // portraits.
    if (g_current == PAGE_RESIDENTS) {
        paintResidentBoard();
    }
}

// The Patrulhas view: the board, with only the guards and the rounds.
void paintPatrolBoard() {
    const std::vector<core::RosterEntry>& r = core::roster();
    int guards = 0;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i].h.isValid() && r[i].role == core::ROLE_GUARD) {
            ++guards;
        }
    }
    setText(g_resTitle, trf(T_PATROL_TITLE, num(guardsOnPatrol()),
                            num(guards)));
    std::string hint = tr(guards == 0 ? T_PATROL_NO_GUARDS : T_PATROL_HINT);
    // What each patrol is doing now, from the last round of Defense.
    {
        const features::PatrolsView& pv = features::patrolsView();
        std::string now;
        for (size_t i = 0; pv.known && i < pv.lines.size() && i < 4; ++i) {
            const std::string doing = patrolStateText(pv.lines[i]);
            if (doing.empty()) {
                continue;
            }
            now += (now.empty() ? "" : "; ") + patrolGroupLabel(pv.lines[i])
                   + " " + doing;
        }
        if (!now.empty()) {
            addLine(hint, trf(T_PATROL_NOW, now));
        }
    }
    setPara(g_resHint, hint);
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        g_resRowHand[i] = hand();
        g_resRowName[i].clear();
        g_resRowHasVeto[i] = false;
        show(g_resName[i], false);
        show(g_resVetoText[i], false);
        show(g_resRole[i], false);
        show(g_resGive[i], false);
    }
    show(g_resAll, false);
    show(g_resNone, false);
    setCaption(g_resView, tr(T_RES_SHOW_PEOPLE));
    if (g_current == PAGE_RESIDENTS) {
        paintResidentBoard();
    }
}

// The Classes view: the board, with only the guards and the classes.
void paintClassBoard() {
    const std::vector<core::RosterEntry>& r = core::roster();
    int guards = 0, withClass = 0;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i].h.isValid() && r[i].role == core::ROLE_GUARD) {
            ++guards;
            if (core::guardClassOfHand(r[i].h) != domain::CLASS_RECRUIT) {
                ++withClass;
            }
        }
    }
    setText(g_resTitle, trf(T_CLASS_TITLE, num(withClass), num(guards)));
    std::string hint = tr(guards == 0 ? T_CLASS_NO_GUARDS : T_CLASS_HINT);
    {
        const features::ArmoryView& av = features::armoryView();
        if (av.known && withClass > 0) {
            int dressed = 0;
            for (int c = 1; c < domain::CLASS_COUNT; ++c) {
                dressed += av.classes[c].dressed;
            }
            addLine(hint, trf(T_CLASS_STATUS, num(dressed), num(av.fetching),
                              num(static_cast<int>(av.missing.size()))));
        }
    }
    setPara(g_resHint, hint);
    for (int i = 0; i < RESIDENT_ROWS; ++i) {
        g_resRowHand[i] = hand();
        g_resRowName[i].clear();
        g_resRowHasVeto[i] = false;
        show(g_resName[i], false);
        show(g_resVetoText[i], false);
        show(g_resRole[i], false);
        show(g_resGive[i], false);
    }
    show(g_resAll, false);
    show(g_resNone, false);
    setCaption(g_resView, tr(T_RES_SHOW_PEOPLE));
    if (g_current == PAGE_RESIDENTS) {
        paintResidentBoard();
    }
}

void paintResidents() {
    setCaption(g_resPrev, tr(T_RES_PREV));
    setCaption(g_resNext, tr(T_RES_NEXT));
    setCaption(g_resAll, tr(T_RES_ALL));
    setCaption(g_resNone, tr(T_RES_NONE));
    const bool classes = g_resClassView;
    // "patrol" below: one of the two views of the guards opened from Defesa.
    const bool patrol = g_resPatrolView || classes;
    const bool board = patrol || (g_resBoardView && !g_resVetoView);
    setResidentBoardMode(classes ? BOARD_CLASSES
                         : patrol ? BOARD_PATROLS : BOARD_RESIDENTS);
    // Off the page the board is hidden too: that also ends a drag whose
    // release would never come (the menu changed page by itself).
    showResidentBoard(board && g_current == PAGE_RESIDENTS);
    show(g_resPrev, !board);
    show(g_resNext, !board);
    show(g_resPageLabel, !board);
    show(g_resMode, patrol || !g_resVetoView);
    setCaption(g_resMode, tr(patrol ? T_PATROL_BACK
                                    : (g_resBoardView ? T_RES_SHOW_LIST
                                                      : T_RES_SHOW_BOARD)));
    if (classes) {
        paintClassBoard();
    } else if (patrol) {
        paintPatrolBoard();
    } else if (board) {
        paintResidentsBoard();
    } else if (g_resVetoView) {
        paintResidentsVetoes();
    } else {
        paintResidentsPeople();
    }
}

TextId carrierStatusText(int status) {
    switch (status) {
        case features::CARRIER_FREE:     return T_CAR_FREE;
        case features::CARRIER_HAS_JOBS: return T_CAR_JOBS;
        case features::CARRIER_SELECTED: return T_CAR_SELECTED;
        case features::CARRIER_ORDERED:  return T_CAR_ORDERED;
        case features::CARRIER_HUNGRY:   return T_CAR_HUNGRY;
        default:                         return T_CAR_DOWN;
    }
}

// The carriers come from the roster (so the list exists even with the area
// off); what each one is doing comes from the last round of Logistics.
void paintCarriers() {
    // Role and post are read from the state at paint time, not from the
    // roster mirror (refreshed once per round, never while paused): a click
    // shows its effect at once.
    const std::vector<core::RosterEntry>& r = core::roster();
    std::vector<size_t> who;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i].h.isValid()
            && core::roleOfHand(r[i].h) == core::ROLE_CARRIER) {
            who.push_back(i);
        }
    }
    const int n = static_cast<int>(who.size());
    int pages = 1;
    if (g_carPage * CARRIER_ROWS >= n) {
        g_carPage = 0;   // the label click walks the pages in a ring
    }
    clampPage(g_carPage, n, CARRIER_ROWS, pages);
    setCaption(g_carLabel, n > 0 ? trf(T_LOG_CARRIERS, num(n))
                                 : std::string(tr(T_LOG_NO_CARRIERS)));
    const features::LogisticsView& lv = features::logisticsView();
    for (int i = 0; i < CARRIER_ROWS; ++i) {
        const int idx = g_carPage * CARRIER_ROWS + i;
        if (idx >= n) {
            g_carRowHand[i] = hand();
            show(g_carRow[i], false);
            continue;
        }
        const core::RosterEntry& e = r[who[idx]];
        g_carRowHand[i] = e.h;
        std::string status = tr(T_CAR_UNKNOWN);
        std::string backpack;
        const std::string key = e.h.toString();
        for (size_t k = 0; k < lv.carriers.size(); ++k) {
            const features::CarrierLine& c = lv.carriers[k];
            if (c.h.toString() != key) {
                continue;
            }
            backpack = tr(c.backpack ? T_CAR_BACKPACK : T_CAR_NO_BACKPACK);
            status = c.status == features::CARRIER_ON_TRIP
                ? trf(T_CAR_TRIP, qtyItem(c.tripQty, c.tripItem))
                : std::string(tr(carrierStatusText(c.status)));
            break;
        }
        std::string cap = trf(T_CAR_ROW, plain(e.name), status);
        const std::string postName = core::porterPostName(e.h);
        cap += postName.empty() ? std::string(tr(T_CAR_NO_POST))
                                : trf(T_CAR_POST, plain(postName));
        cap += backpack;
        setCaption(g_carRow[i], cap);
        show(g_carRow[i], true);
    }
}

void paintArea(int a, const core::GateView& g) {
    AreaPage& p = g_area[a];
    const core::Area area = static_cast<core::Area>(a);
    const core::AreaState st = core::areaState(area);
    setText(p.title, tr(NAV_TEXT[PAGE_WORK + a]));
    if (area == core::AREA_DEFENSE) {
        setCaption(g_defPatrols, trf(T_DEF_PATROLS_BTN,
                                     num(guardsOnPatrol())));
        {
            const std::vector<core::RosterEntry>& r = core::roster();
            int withClass = 0;
            for (size_t i = 0; i < r.size(); ++i) {
                if (r[i].h.isValid() && r[i].role == core::ROLE_GUARD
                    && core::guardClassOfHand(r[i].h)
                           != domain::CLASS_RECRUIT) {
                    ++withClass;
                }
            }
            setCaption(g_defClasses, trf(T_DEF_CLASSES_BTN, num(withClass)));
        }
        setChoice(g_defLoadout, tr(T_DEF_LOADOUT_BTN), loadoutPanelVisible());
    }
    for (int s = 0; s < 3; ++s) {
        setChoice(p.state[s], tr(stateText(static_cast<core::AreaState>(s))),
                  static_cast<int>(st) == s);
    }
    if (g.phase != core::PHASE_OPERATING) {
        setPara(p.note, trf(T_AREA_SLEEP_NOTE, tr(phaseText(g.phase))));
    } else if (st == core::AREA_OBSERVING) {
        setPara(p.note, tr(T_AREA_OBS_NOTE));
    } else {
        setPara(p.note, tr(AREA_DESC[a]));
    }
    switch (area) {
        case core::AREA_WORK:      setPara(p.content, workContent()); break;
        case core::AREA_LOGISTICS: setPara(p.content, logisticsContent()); break;
        case core::AREA_DEFENSE:   setPara(p.content, defenseContent()); break;
        default:                   setPara(p.content, healthContent()); break;
    }
    if (area == core::AREA_LOGISTICS) {
        paintCarriers();
    }
    const std::vector<core::ProposalView>& props = core::proposalViews();
    int shown = 0, total = 0;
    for (size_t i = 0; i < props.size(); ++i) {
        if (props[i].area != area) {
            continue;
        }
        ++total;
        if (shown < p.rowCount) {
            paintProposalRow(p.rows[shown], &props[i]);
            ++shown;
        }
    }
    for (int i = shown; i < p.rowCount; ++i) {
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
            addLine(text, plain(lines[i]));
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
    setCaption(g_setLang, trf(T_SET_LANG, tr(lang)));
    setCaption(g_setPause, tr(T_SET_PAUSE));
    const std::string jobs = num(static_cast<int>(core::jobRecords().size()));
    if (core::giveBackPending()) {
        setCaption(g_setGiveBack, tr(T_SET_GIVEBACK_RUNNING));
    } else if (g_giveBackArmed) {
        setCaption(g_setGiveBack, trf(T_SET_GIVEBACK_CONFIRM, jobs));
    } else {
        setCaption(g_setGiveBack, trf(T_SET_GIVEBACK, jobs));
    }
    setCaption(g_setUnconfirm, tr(T_SET_UNCONFIRM));
    show(g_setUnconfirm, g.phase == core::PHASE_AWAY
                         || g.phase == core::PHASE_OPERATING);
    setCaption(g_setDevTools, tr(devToolsVisible() ? T_SET_DEVTOOLS_HIDE
                                                   : T_SET_DEVTOOLS_SHOW));
    setCaption(g_setPanel, tr(core::buildingPanelOnClick() ? T_SET_PANEL_ON
                                                            : T_SET_PANEL_OFF));
    setPara(g_setSaveNote, tr(T_SET_SAVE_NOTE));
    setText(g_setVersion, trf(T_SET_VERSION, LS_VERSION));
}

void repaint() {
    if (g_win == 0) {
        return;
    }
    {
        // Same guard as the dev tools window: never touch a window the game
        // already destroyed. The next title screen creates it again.
        MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
        if (gui == 0 || gui->findWidgetT("LSMainMenu", false) == 0) {
            g_win = 0;
            return;
        }
    }
    const core::GateView g = core::gateView();

    setCaption(g_launcher, trf(T_LAUNCHER, tr(phaseText(g.phase))));
    // A base was just found in this world: show the menu on "Colonia" once,
    // so the player sees "Base encontrada" (design: "um aviso aparece").
    // Also right after a load (the phase before was "no world"): a save
    // with a base that was never confirmed says so by itself.
    if (g.phase == core::PHASE_BASE_FOUND
        && (g_lastPhase == core::PHASE_NO_BASE
            || g_lastPhase == core::PHASE_NO_WORLD)) {
        g_current = PAGE_COLONY;
        g_win->setVisible(true);
    }
    g_lastPhase = g.phase;

    if (!g_win->getVisible()) {
        showResidentBoard(false); // ends a drag in course, if any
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
    paintHouses();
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
        "Kenshi_WindowCX", 0.18f, 0.08f, 0.64f, 0.80f, MyGUI::Align::Default,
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
    buildHouses(g_page[PAGE_HOUSES]);
    buildResidents(g_page[PAGE_RESIDENTS]);
    for (int a = 0; a < core::AREA_COUNT; ++a) {
        buildArea(g_page[PAGE_WORK + a], a);
    }
    buildJournal(g_page[PAGE_JOURNAL]);
    buildSettings(g_page[PAGE_SETTINGS]);

    g_current = PAGE_COLONY;
    g_resPage = 0;
    g_carPage = 0;
    g_houPage = 0;
    g_houSelKey.clear();
    g_houShowSel = false;
    g_resVetoView = false;
    g_resBoardView = true;
    g_resPatrolView = false;
    g_resClassView = false;
    g_giveBackArmed = false;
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
    refreshLoadoutPanel();
}

} // namespace ui
} // namespace ls
