// Living Settlements -- ui/ResidentBoard.cpp
// ASCII-only source: every text shown comes from ui/Texts (ADR-037).
//
// Layout, in pixels of the panel the menu gives us:
//   one header per column (role or house, how many, ">" when there is
//   another page)
//   BOARD_ROWS tiles per column: [portrait][name]
//   one line at the bottom: who is selected, the two buttons that scroll the
//   columns, and the "give back" button
//
// Columns (glossary, section 24 of the vision document: Papel, Casa, Funcao
// do predio, Morador da casa). The board has BOARD_COLS places on screen and
// a longer list of columns behind them:
//   place 0 and 1, always there: "Fora do mod" and "Livre";
//   the other places scroll through: one column per house with a function
//   (in the order the player gave the functions), then Trabalhador,
//   Carregador, Guarda and Medico (the people with that role and no house).
//   then Minerador and Refinador (glossary: Profissao): workers with no
//   house who take only the stations of that trade.
// A drop on a house column makes the person live there (the role comes from
// the function); a drop on a role column takes the person out of the house
// and out of the profession; a drop on a profession column gives it.
//
// The same board is the Patrulhas view (BOARD_PATROLS, opened from Defesa):
// only the people with the role Guarda, and the columns are the garrison of
// the base and the groups a guard may watch on a round.
//
// And the Classes view (BOARD_CLASSES, opened from Defesa too): the guards
// again, one column per guard class; the button at the bottom locks the
// equipment of the selected guard.
//
// Drag, done by hand with three events of MyGUI (mygui/MyGUI_WidgetInput.h):
//   eventMouseButtonPressed  (:154)  remember who was pressed
//   eventMouseDrag           (:130)  after a few pixels, show the "ghost"
//                                    under the pointer and light the column
//   eventMouseButtonReleased (:163)  drop: the column under the pointer
// MyGUI keeps sending drag and release to the widget that was pressed, so
// the three handlers sit on the tile (portrait and name alike).
//
// The ghost is its own root widget on the game's layer "DragAndDrop"
// (data/gui/core/core_layer.xml:43), above every window.
//
// Skins, all from the game: ImageBox (data/gui/skins/common_skins.xml:7),
// PanelEmpty (:3), Kenshi_Button2 and Kenshi_TickButton1 (data/gui/
// templates/kenshi_templates.xml:11, :19), Kenshi_TextboxStandardText (:484).
#include "ui/ResidentBoard.h"
#include "ui/Portraits.h"
#include "ui/HouseLabels.h"
#include "ui/LoadoutPanel.h"   // guardClassLabel
#include "ui/Texts.h"
#include "core/Diagnostics.h"
#include "core/JobLedger.h"
#include "core/Roster.h"
#include "core/SaveState.h"
#include "domain/HousePolicy.h"   // Profession
#include "domain/EquipPolicy.h"   // GuardClass

#include <kenshi/util/hand.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_TextBox.h>
#include <mygui/MyGUI_ImageBox.h>
#include <mygui/MyGUI_InputManager.h>
#include <mygui/MyGUI_MouseButton.h>
#include <mygui/MyGUI_Delegate.h>

#include <map>
#include <string>
#include <vector>

namespace ls {
namespace ui {

namespace {

const int BOARD_COLS = 6;          // places on screen
const int BOARD_PINNED = 2;        // "Fora do mod" and "Livre" never scroll
const int BOARD_ROWS = 8;
const int DRAG_START_PIXELS = 6;   // less than this is a click, not a drag

enum ColumnKind {
    COL_ROLE = 0,       // a role
    COL_HOUSE = 1,      // a house with a function
    COL_PROF = 2,       // a profession
    COL_PATROL = 3,     // BOARD_PATROLS: a round, or the garrison
    COL_CLASS = 4       // BOARD_CLASSES: a guard class
};

// One column of the list behind the board.
struct Column {
    ColumnKind  kind;
    core::Role  role;       // COL_ROLE
    std::string houseKey;   // COL_HOUSE
    int         prof;       // COL_PROF: domain::Profession
    std::string patrol;     // COL_PATROL: the target; "" = the garrison
    int         cls;        // COL_CLASS: domain::GuardClass
    std::string id;         // stable name of the column: its page is kept by it
    std::string caption;    // shown in the header
    std::string logName;    // ASCII, for the log
    Column() : kind(COL_ROLE), role(core::ROLE_FREE), prof(0), cls(0) {}
};

BoardMode g_mode = BOARD_RESIDENTS;

TextId roleText(core::Role r) {
    switch (r) {
        case core::ROLE_FREE:    return T_ROLE_FREE;
        case core::ROLE_WORKER:  return T_ROLE_WORKER;
        case core::ROLE_CARRIER: return T_ROLE_CARRIER;
        case core::ROLE_GUARD:   return T_ROLE_GUARD;
        case core::ROLE_MEDIC:   return T_ROLE_MEDIC;
        default:                 return T_ROLE_OUTSIDE;
    }
}

Column roleColumn(core::Role r) {
    Column c;
    c.role = r;
    c.id = std::string("role:") + core::roleLogName(r);
    c.caption = tr(roleText(r));
    c.logName = core::roleLogName(r);
    return c;
}

Column profColumn(int prof) {
    Column c;
    c.kind = COL_PROF;
    c.prof = prof;
    c.id = std::string("prof:") + domain::professionLogName(prof);
    c.caption = tr(prof == domain::PROF_MINER ? T_PROF_MINER
                                              : T_PROF_REFINER);
    c.logName = domain::professionLogName(prof);
    return c;
}

Column patrolColumn(const std::string& target, const std::string& caption,
                    const std::string& logName) {
    Column c;
    c.kind = COL_PATROL;
    c.patrol = target;
    c.id = "patrol:" + target;
    c.caption = caption;
    c.logName = logName;
    return c;
}

std::vector<Column> g_cols;        // the whole list, rebuilt at every paint
int g_scroll = 0;                  // first scrolling column on screen
int g_placeCol[BOARD_COLS] = { 0, 1, 2, 3, 4, 5 };  // column of each place;
                                                    // -1 = empty place
std::map<std::string, int> g_pageOf;   // column id -> page of that column

// Rebuilds the list of columns from the state of the mod.
void rebuildColumns() {
    g_cols.clear();
    const std::vector<core::HouseRecord> houses = core::houseRecords();
    if (g_mode == BOARD_CLASSES) {
        for (int k = 0; k < domain::CLASS_COUNT; ++k) {
            Column c;
            c.kind = COL_CLASS;
            c.cls = k;
            c.id = std::string("class:") + domain::guardClassLogName(k);
            c.caption = guardClassLabel(k);
            c.logName = domain::guardClassLogName(k);
            g_cols.push_back(c);
        }
    } else if (g_mode == BOARD_PATROLS) {
        g_cols.push_back(patrolColumn(std::string(), tr(T_PATROL_COL_BASE),
                                      "guarnicao"));
        // The patrols the player makes (glossary: Patrulha).
        static const TextId groupText[core::PATROL_GROUPS] = {
            T_PATROL_COL_GROUP1, T_PATROL_COL_GROUP2, T_PATROL_COL_GROUP3
        };
        for (int n = 1; n <= core::PATROL_GROUPS; ++n) {
            const char num[2] = { static_cast<char>('0' + n), 0 };
            g_cols.push_back(patrolColumn(core::patrolTargetOfGroup(n),
                                          tr(groupText[n - 1]),
                                          std::string("Patrulha ") + num));
        }
        g_cols.push_back(patrolColumn(
            core::patrolTargetOfProfession(domain::PROF_MINER),
            tr(T_PATROL_COL_MINERS), "Mineradores"));
        g_cols.push_back(patrolColumn(
            core::patrolTargetOfProfession(domain::PROF_REFINER),
            tr(T_PATROL_COL_REFINERS), "Refinadores"));
        for (size_t i = 0; i < houses.size(); ++i) {
            g_cols.push_back(patrolColumn(
                core::patrolTargetOfHouse(houses[i].key),
                houseLabelAt(houses, i), houseLogLabelAt(houses, i)));
        }
    } else {
        g_cols.push_back(roleColumn(core::ROLE_OUTSIDE));
        g_cols.push_back(roleColumn(core::ROLE_FREE));
        for (size_t i = 0; i < houses.size(); ++i) {
            Column c;
            c.kind = COL_HOUSE;
            c.houseKey = houses[i].key;
            c.id = "house:" + houses[i].key;
            c.caption = houseLabelAt(houses, i);
            c.logName = houseLogLabelAt(houses, i);
            g_cols.push_back(c);
        }
        g_cols.push_back(roleColumn(core::ROLE_WORKER));
        g_cols.push_back(roleColumn(core::ROLE_CARRIER));
        g_cols.push_back(roleColumn(core::ROLE_GUARD));
        g_cols.push_back(roleColumn(core::ROLE_MEDIC));
        g_cols.push_back(profColumn(domain::PROF_MINER));
        g_cols.push_back(profColumn(domain::PROF_REFINER));
    }

    const int total = static_cast<int>(g_cols.size());
    const int window = BOARD_COLS - BOARD_PINNED;
    int maxScroll = total - BOARD_PINNED - window;
    if (maxScroll < 0) { maxScroll = 0; }
    if (g_scroll > maxScroll) { g_scroll = maxScroll; }
    if (g_scroll < 0) { g_scroll = 0; }
    for (int p = 0; p < BOARD_COLS; ++p) {
        const int col = p < BOARD_PINNED ? p : BOARD_PINNED + g_scroll
                                                   + (p - BOARD_PINNED);
        g_placeCol[p] = col < total ? col : -1;
    }
}

bool canScroll() {
    return static_cast<int>(g_cols.size()) > BOARD_COLS;
}

static const char* const SKIN_IMAGE  = "ImageBox";
static const char* const SKIN_PANEL  = "PanelEmpty";
static const char* const SKIN_TILE   = "Kenshi_Button2";
static const char* const SKIN_HEADER = "Kenshi_TickButton1";
static const char* const SKIN_LINE   = "Kenshi_TextboxStandardText";
static const char* const GHOST_NAME  = "LSDragGhost";
static const char* const GHOST_LAYER = "DragAndDrop";

MyGUI::Widget*   g_board = 0;
MyGUI::Button*   g_head[BOARD_COLS] = { 0 };
MyGUI::ImageBox* g_img[BOARD_COLS][BOARD_ROWS] = { { 0 } };
MyGUI::Button*   g_name[BOARD_COLS][BOARD_ROWS] = { { 0 } };
hand             g_tileHand[BOARD_COLS][BOARD_ROWS];
hand             g_tileShown[BOARD_COLS][BOARD_ROWS];   // portrait on screen
std::string      g_tileName[BOARD_COLS][BOARD_ROWS];
int              g_colPages[BOARD_COLS] = { 1, 1, 1, 1, 1, 1 };

MyGUI::TextBox*  g_selText = 0;
MyGUI::Button*   g_selGive = 0;
MyGUI::Button*   g_colsPrev = 0;
MyGUI::Button*   g_colsNext = 0;
hand             g_selHand;
std::string      g_selName;

MyGUI::Widget*   g_ghost = 0;
MyGUI::ImageBox* g_ghostImg = 0;
MyGUI::Button*   g_ghostName = 0;

int g_colWidth = 1;      // pixels
int g_columnsBottom = 1; // pixels from the top of the board: end of the tiles

// One press at a time. The person is kept by handle, not by tile: a round
// may repaint the board in the middle of a drag.
bool        g_pressed = false;
bool        g_moved = false;
hand        g_dragHand;
std::string g_dragName;
int         g_pressX = 0;
int         g_pressY = 0;
int         g_hoverCol = -1;

BoardChangedFn g_changed = 0;

bool ghostAlive() {
    if (g_ghost == 0) {
        return false;
    }
    MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
    if (gui == 0 || gui->findWidgetT(GHOST_NAME, false) == 0) {
        g_ghost = 0;      // the game destroyed its UI: ours went with it
        g_ghostImg = 0;
        g_ghostName = 0;
        return false;
    }
    return true;
}

void showGhost(bool visible) {
    if (ghostAlive() && g_ghost->getVisible() != visible) {
        g_ghost->setVisible(visible);
    }
}

void lightColumn(int col) {
    if (col == g_hoverCol) {
        return;
    }
    g_hoverCol = col;
    for (int c = 0; c < BOARD_COLS; ++c) {
        if (g_head[c] != 0) {
            g_head[c]->setStateSelected(c == col);
        }
    }
}

void endDrag() {
    g_pressed = false;
    g_moved = false;
    g_dragHand = hand();
    g_dragName.clear();
    showGhost(false);
    lightColumn(-1);
}

// Is this person on the board in the mode it is in?
bool onBoard(const hand& h) {
    return g_mode == BOARD_RESIDENTS
        || core::roleOfHand(h) == core::ROLE_GUARD;
}

// Column of the list a person belongs to: the house the person lives in,
// otherwise the profession, otherwise the role. In the Patrulhas view: the
// round the guard is on (the garrison when none, or when the group is gone).
int columnOfHand(const hand& h) {
    if (g_mode == BOARD_CLASSES) {
        const int cls = domain::clampGuardClass(core::guardClassOfHand(h));
        return cls < static_cast<int>(g_cols.size()) ? cls : 0;
    }
    if (g_mode == BOARD_PATROLS) {
        const std::string target = core::patrolOfHand(h);
        for (size_t c = 0; c < g_cols.size(); ++c) {
            if (g_cols[c].kind == COL_PATROL && g_cols[c].patrol == target) {
                return static_cast<int>(c);
            }
        }
        return 0;
    }
    if (!core::isResidentHand(h)) {
        return 0;
    }
    const std::string home = core::homeOfHand(h);
    if (!home.empty()) {
        for (size_t c = 0; c < g_cols.size(); ++c) {
            if (g_cols[c].kind == COL_HOUSE && g_cols[c].houseKey == home) {
                return static_cast<int>(c);
            }
        }
    }
    const int prof = core::professionOfHand(h);
    if (prof != domain::PROF_NONE) {
        for (size_t c = 0; c < g_cols.size(); ++c) {
            if (g_cols[c].kind == COL_PROF && g_cols[c].prof == prof) {
                return static_cast<int>(c);
            }
        }
    }
    const core::Role role = core::roleOfHand(h);
    for (size_t c = 0; c < g_cols.size(); ++c) {
        if (g_cols[c].kind == COL_ROLE && g_cols[c].role == role) {
            return static_cast<int>(c);
        }
    }
    return 0;
}

// The PLACE under a point of the screen, or -1 outside the columns.
int columnAt(int left, int top) {
    if (g_board == 0) {
        return -1;
    }
    const int x = left - g_board->getAbsoluteLeft();
    const int y = top - g_board->getAbsoluteTop();
    if (x < 0 || y < 0 || y >= g_columnsBottom || g_colWidth <= 0) {
        return -1;
    }
    const int col = x / g_colWidth;
    return (col >= 0 && col < BOARD_COLS) ? col : -1;
}

bool tileOf(MyGUI::Widget* sender, int& col, int& row) {
    for (int c = 0; c < BOARD_COLS; ++c) {
        for (int r = 0; r < BOARD_ROWS; ++r) {
            if (sender != 0
                && (sender == g_img[c][r] || sender == g_name[c][r])) {
                col = c;
                row = r;
                return true;
            }
        }
    }
    return false;
}

void changed() {
    if (g_changed != 0) {
        g_changed();
    }
}

// place: where the portrait was dropped (-1 = outside the columns).
void dropOn(int place) {
    const hand h = g_dragHand;
    const std::string name = g_dragName;
    if (place < 0 || place >= BOARD_COLS || !h.isValid()) {
        return;
    }
    rebuildColumns();    // the state may have changed during the drag
    const int col = g_placeCol[place];
    if (!onBoard(h)) {
        return;          // not a guard any more (Patrulhas view)
    }
    const int from = columnOfHand(h);
    if (col < 0 || col == from) {
        return;
    }
    const Column to = g_cols[col];
    diag::milestone(std::string(g_mode == BOARD_PATROLS ? "PATRULHAS"
                                : g_mode == BOARD_CLASSES ? "CLASSES" : "QUADRO")
                    + ": \"" + name + "\" arrastado de '"
                    + g_cols[from].logName + "' para '" + to.logName + "'");
    if (to.kind == COL_CLASS) {
        // The class of the guard: his standard equipment, what he trains.
        core::setGuardClassHand(h, to.cls, name.c_str());
    } else if (to.kind == COL_PATROL) {
        // The round of the guard; "" = back to the garrison of the base.
        core::setPatrolHand(h, to.patrol, name.c_str());
    } else if (to.kind == COL_PROF) {
        // A worker with no house, for the stations of that trade only.
        core::setProfessionHand(h, to.prof, name.c_str());
    } else if (to.kind == COL_HOUSE) {
        // Lives there from now on; the role comes from the function.
        core::moveToHouse(h, to.houseKey, name.c_str());
    } else if (to.role == core::ROLE_OUTSIDE) {
        if (core::isResidentHand(h)) {
            core::toggleResidentHand(h, name.c_str());
        }
    } else {
        // A role column: out of the house and of the profession, with that
        // role. Creates the record of the resident when the person had none.
        core::leaveHouseHand(h, name.c_str());
        core::setProfessionHand(h, domain::PROF_NONE, name.c_str());
        core::setRoleHand(h, to.role, name.c_str());
    }
    g_selHand = h;       // who was moved stays selected
    g_selName = name;
}

void onTilePress(MyGUI::Widget* sender, int left, int top,
                 MyGUI::MouseButton id) {
    if (id != MyGUI::MouseButton::Left) {
        return;
    }
    int c = 0;
    int r = 0;
    if (!tileOf(sender, c, r) || !g_tileHand[c][r].isValid()) {
        return;
    }
    g_pressed = true;
    g_moved = false;
    g_dragHand = g_tileHand[c][r];
    g_dragName = g_tileName[c][r];
    g_pressX = left;
    g_pressY = top;
}

void onTileDrag(MyGUI::Widget* /*sender*/, int left, int top,
                MyGUI::MouseButton /*id*/) {
    if (!g_pressed) {   // only a left press sets it
        return;
    }
    if (!g_moved) {
        int dx = left - g_pressX;
        int dy = top - g_pressY;
        if (dx < 0) { dx = -dx; }
        if (dy < 0) { dy = -dy; }
        if (dx + dy < DRAG_START_PIXELS) {
            return;
        }
        g_moved = true;
        if (ghostAlive()) {
            if (g_ghostName != 0) {
                g_ghostName->setCaption(plain(g_dragName));
            }
            setPortrait(g_ghostImg, g_dragHand, true);
        }
        showGhost(true);
    }
    if (ghostAlive()) {
        g_ghost->setPosition(left + 14, top + 10);
    }
    lightColumn(columnAt(left, top));
}

void onTileRelease(MyGUI::Widget* /*sender*/, int left, int top,
                   MyGUI::MouseButton id) {
    if (!g_pressed || id != MyGUI::MouseButton::Left) {
        return;
    }
    if (g_moved) {
        dropOn(columnAt(left, top));
    } else {
        g_selHand = g_dragHand;   // a click: select
        g_selName = g_dragName;
    }
    endDrag();
    changed();
}

// The header of a column turns its pages.
void onHeader(MyGUI::Widget* sender) {
    for (int c = 0; c < BOARD_COLS; ++c) {
        if (sender == g_head[c] && g_placeCol[c] >= 0
            && g_placeCol[c] < static_cast<int>(g_cols.size())) {
            int& page = g_pageOf[g_cols[g_placeCol[c]].id];
            page = (page + 1) % (g_colPages[c] > 0 ? g_colPages[c] : 1);
            break;
        }
    }
    changed();
}

// The two buttons at the bottom scroll the columns that are not pinned.
void onScrollColumns(MyGUI::Widget* sender) {
    if (sender == g_colsPrev) {
        --g_scroll;
    } else if (sender == g_colsNext) {
        ++g_scroll;
    }
    changed();   // the repaint clamps the scroll
}

// Same as "Devolver" of the list: the jobs the mod gave go back and the
// person leaves the mod, so that no area gives them again.
void onGive(MyGUI::Widget* /*sender*/) {
    if (g_mode == BOARD_CLASSES) {
        // In the Classes view this button locks or unlocks the equipment
        // of the selected guard (the Arsenal leaves a locked guard alone).
        if (g_selHand.isValid()) {
            core::setEquipLockedHand(g_selHand,
                                     !core::equipLockedHand(g_selHand),
                                     g_selName.c_str());
        }
        changed();
        return;
    }
    if (g_selHand.isValid()) {
        core::requestGiveBackOf(g_selHand, g_selName.c_str());
        if (core::isResidentHand(g_selHand)) {
            core::toggleResidentHand(g_selHand, g_selName.c_str());
        }
    }
    changed();
}

void wireTile(MyGUI::Widget* w) {
    w->eventMouseButtonPressed += MyGUI::newDelegate(onTilePress);
    w->eventMouseDrag += MyGUI::newDelegate(onTileDrag);
    w->eventMouseButtonReleased += MyGUI::newDelegate(onTileRelease);
}

void show(MyGUI::Widget* w, bool visible) {
    if (w != 0 && w->getVisible() != visible) {
        w->setVisible(visible);
    }
}

void buildGhost(MyGUI::Gui* gui, int tileH, int nameW) {
    g_ghost = 0;
    g_ghostImg = 0;
    g_ghostName = 0;
    if (gui == 0) {
        return;
    }
    g_ghost = gui->createWidget<MyGUI::Widget>(
        SKIN_PANEL, 0, 0, tileH + nameW, tileH, MyGUI::Align::Default,
        GHOST_LAYER, GHOST_NAME);
    if (g_ghost == 0) {
        return;
    }
    g_ghostImg = g_ghost->createWidget<MyGUI::ImageBox>(
        SKIN_IMAGE, 0, 0, tileH, tileH, MyGUI::Align::Default);
    g_ghostName = g_ghost->createWidget<MyGUI::Button>(
        SKIN_TILE, tileH, 0, nameW, tileH, MyGUI::Align::Default);
    // The ghost never takes the mouse: the pointer "sees through" it.
    g_ghost->setNeedMouseFocus(false);
    if (g_ghostImg != 0) {
        g_ghostImg->setNeedMouseFocus(false);
    }
    if (g_ghostName != 0) {
        g_ghostName->setNeedMouseFocus(false);
    }
    g_ghost->setVisible(false);
}

} // namespace

void setResidentBoardChanged(BoardChangedFn fn) {
    g_changed = fn;
}

void setResidentBoardMode(BoardMode mode) {
    if (mode == g_mode) {
        return;
    }
    if (g_pressed) {
        endDrag();
    }
    g_mode = mode;
    g_scroll = 0;
    g_selHand = hand();
    g_selName.clear();
    for (int c = 0; c < BOARD_COLS; ++c) {
        for (int r = 0; r < BOARD_ROWS; ++r) {
            g_tileShown[c][r] = hand();   // every portrait is asked again
        }
    }
}

void buildResidentBoard(MyGUI::Gui* gui, MyGUI::Widget* page, float x,
                        float y, float w, float h) {
    g_board = 0;
    g_selText = 0;
    g_selGive = 0;
    g_colsPrev = 0;
    g_colsNext = 0;
    g_pressed = false;
    g_moved = false;
    g_hoverCol = -1;
    g_selHand = hand();
    g_selName.clear();
    g_scroll = 0;
    g_pageOf.clear();
    for (int c = 0; c < BOARD_COLS; ++c) {
        g_head[c] = 0;
        g_colPages[c] = 1;
        for (int r = 0; r < BOARD_ROWS; ++r) {
            g_img[c][r] = 0;
            g_name[c][r] = 0;
            g_tileHand[c][r] = hand();
            g_tileShown[c][r] = hand();
            g_tileName[c][r].clear();
        }
    }
    if (page == 0) {
        return;
    }
    g_board = page->createWidgetReal<MyGUI::Widget>(
        SKIN_PANEL, x, y, w, h, MyGUI::Align::Default);
    if (g_board == 0) {
        return;
    }
    const int W = g_board->getWidth();
    const int H = g_board->getHeight();
    const int gap = 3;
    int headH = H / 13;
    if (headH < 22) { headH = 22; }
    if (headH > 34) { headH = 34; }
    const int lineH = headH;                       // the line at the bottom
    int tileH = (H - headH - lineH - 3 * gap) / BOARD_ROWS - gap;
    if (tileH < 18) { tileH = 18; }
    if (tileH > 64) { tileH = 64; }
    g_colWidth = W / BOARD_COLS;
    if (g_colWidth < 1) { g_colWidth = 1; }
    const int nameW = g_colWidth - tileH - 2 * gap;
    g_columnsBottom = headH + gap + BOARD_ROWS * (tileH + gap);

    for (int c = 0; c < BOARD_COLS; ++c) {
        const int left = c * g_colWidth;
        g_head[c] = g_board->createWidget<MyGUI::Button>(
            SKIN_HEADER, left, 0, g_colWidth - gap, headH,
            MyGUI::Align::Default);
        g_head[c]->eventMouseButtonClick += MyGUI::newDelegate(onHeader);
        for (int r = 0; r < BOARD_ROWS; ++r) {
            const int top = headH + gap + r * (tileH + gap);
            g_img[c][r] = g_board->createWidget<MyGUI::ImageBox>(
                SKIN_IMAGE, left, top, tileH, tileH, MyGUI::Align::Default);
            g_name[c][r] = g_board->createWidget<MyGUI::Button>(
                SKIN_TILE, left + tileH + gap, top,
                nameW > 8 ? nameW : 8, tileH, MyGUI::Align::Default);
            wireTile(g_img[c][r]);
            wireTile(g_name[c][r]);
        }
    }
    const int lineTop = H - lineH;
    const int giveW = W / 6;
    const int navW = W / 8;
    g_selText = g_board->createWidget<MyGUI::TextBox>(
        SKIN_LINE, 0, lineTop + 2, W - giveW - 2 * navW - 4 * gap, lineH - 2,
        MyGUI::Align::Default);
    g_colsPrev = g_board->createWidget<MyGUI::Button>(
        SKIN_TILE, W - giveW - 2 * navW - 2 * gap, lineTop, navW, lineH,
        MyGUI::Align::Default);
    g_colsNext = g_board->createWidget<MyGUI::Button>(
        SKIN_TILE, W - giveW - navW - gap, lineTop, navW, lineH,
        MyGUI::Align::Default);
    g_colsPrev->eventMouseButtonClick += MyGUI::newDelegate(onScrollColumns);
    g_colsNext->eventMouseButtonClick += MyGUI::newDelegate(onScrollColumns);
    g_selGive = g_board->createWidget<MyGUI::Button>(
        SKIN_TILE, W - giveW, lineTop, giveW, lineH, MyGUI::Align::Default);
    g_selGive->eventMouseButtonClick += MyGUI::newDelegate(onGive);

    buildGhost(gui, tileH, nameW > 60 ? nameW : 60);
    g_board->setVisible(false);
}

void showResidentBoard(bool visible) {
    if (g_board == 0) {
        return;
    }
    if (!visible && g_pressed) {
        endDrag();
    }
    show(g_board, visible);
}

void paintResidentBoard() {
    if (g_board == 0) {
        return;
    }
    // A drag whose release never came (the pressed tile was hidden, the
    // window lost the mouse): MyGUI_InputManager.h:65.
    if (g_pressed && !MyGUI::InputManager::getInstance().isCaptureMouse()) {
        endDrag();
    }
    rebuildColumns();
    const std::vector<core::RosterEntry>& roster = core::roster();
    std::vector<std::vector<int> > inList(g_cols.size());
    bool selAlive = false;
    for (size_t i = 0; i < roster.size(); ++i) {
        if (!roster[i].h.isValid() || !onBoard(roster[i].h)) {
            continue;
        }
        inList[columnOfHand(roster[i].h)].push_back(static_cast<int>(i));
        if (g_selHand.isValid() && roster[i].h == g_selHand) {
            selAlive = true;
        }
    }
    if (!selAlive) {
        g_selHand = hand();
        g_selName.clear();
    }
    for (int c = 0; c < BOARD_COLS; ++c) {
        const int col = g_placeCol[c];
        if (col < 0) {
            // A place with no column behind it (cannot happen with the six
            // columns that always exist; kept so nothing stale is shown).
            show(g_head[c], false);
            for (int r = 0; r < BOARD_ROWS; ++r) {
                g_tileHand[c][r] = hand();
                g_tileShown[c][r] = hand();
                g_tileName[c][r].clear();
                show(g_img[c][r], false);
                show(g_name[c][r], false);
            }
            continue;
        }
        const std::vector<int>& inCol = inList[col];
        const int n = static_cast<int>(inCol.size());
        int pages = (n + BOARD_ROWS - 1) / BOARD_ROWS;
        if (pages < 1) { pages = 1; }
        g_colPages[c] = pages;
        int& colPage = g_pageOf[g_cols[col].id];
        if (colPage >= pages) { colPage = pages - 1; }
        if (colPage < 0) { colPage = 0; }
        if (g_head[c] != 0) {
            g_head[c]->setCaption(trf(pages > 1 ? T_BOARD_COL_MORE
                                                : T_BOARD_COL,
                                      g_cols[col].caption, num(n)));
            g_head[c]->setStateSelected(c == g_hoverCol);
        }
        show(g_head[c], true);
        for (int r = 0; r < BOARD_ROWS; ++r) {
            const int idx = colPage * BOARD_ROWS + r;
            MyGUI::Button* nameBtn = g_name[c][r];
            if (idx >= n) {
                g_tileHand[c][r] = hand();
                g_tileShown[c][r] = hand();
                g_tileName[c][r].clear();
                show(g_img[c][r], false);
                // An empty column still shows where to drop.
                const bool hint = (n == 0 && r == 0);
                if (hint && nameBtn != 0) {
                    nameBtn->setCaption(tr(T_BOARD_DROP_HERE));
                    nameBtn->setStateSelected(false);
                }
                show(nameBtn, hint);
                continue;
            }
            const core::RosterEntry& e = roster[inCol[idx]];
            g_tileHand[c][r] = e.h;
            g_tileName[c][r] = e.name;
            if (nameBtn != 0) {
                nameBtn->setCaption(plain(e.name));
                nameBtn->setStateSelected(g_selHand.isValid()
                                          && e.h == g_selHand);
            }
            show(nameBtn, true);
            show(g_img[c][r], true);
            const bool fresh = !(g_tileShown[c][r] == e.h);
            if (setPortrait(g_img[c][r], e.h, fresh)) {
                g_tileShown[c][r] = e.h;
            }
        }
    }
    if (g_selHand.isValid() && g_mode == BOARD_CLASSES) {
        const bool locked = core::equipLockedHand(g_selHand);
        if (g_selText != 0) {
            g_selText->setCaption(trf(
                T_CLASS_SEL, plain(g_selName),
                g_cols[columnOfHand(g_selHand)].caption,
                tr(locked ? T_CLASS_SEL_LOCKED : T_CLASS_SEL_FREE)));
        }
        if (g_selGive != 0) {
            g_selGive->setCaption(tr(locked ? T_CLASS_UNLOCK : T_CLASS_LOCK));
        }
        show(g_selGive, true);
    } else if (g_selHand.isValid()) {
        const int jobs = core::modJobCountOf(g_selHand);
        if (g_selText != 0) {
            g_selText->setCaption(trf(T_BOARD_SEL, plain(g_selName),
                                      g_cols[columnOfHand(g_selHand)].caption,
                                      num(jobs)));
        }
        if (g_selGive != 0) {
            g_selGive->setCaption(tr(T_RES_GIVEBACK));
        }
        // Giving back takes the person out of the mod: a thing of the
        // Moradores view only.
        show(g_selGive, jobs > 0 && g_mode == BOARD_RESIDENTS);
    } else {
        if (g_selText != 0) {
            g_selText->setCaption(tr(g_mode == BOARD_PATROLS
                                         ? T_PATROL_SEL_NONE
                                         : g_mode == BOARD_CLASSES
                                               ? T_CLASS_SEL_NONE
                                               : T_BOARD_SEL_NONE));
        }
        show(g_selGive, false);
    }
    // The scroll buttons exist only when there are more columns than places.
    const bool scroll = canScroll();
    const int maxScroll = static_cast<int>(g_cols.size()) - BOARD_COLS;
    if (g_colsPrev != 0) {
        g_colsPrev->setCaption(tr(T_BOARD_COLS_PREV));
    }
    if (g_colsNext != 0) {
        g_colsNext->setCaption(tr(T_BOARD_COLS_NEXT));
    }
    show(g_colsPrev, scroll && g_scroll > 0);
    show(g_colsNext, scroll && g_scroll < maxScroll);
}

} // namespace ui
} // namespace ls
