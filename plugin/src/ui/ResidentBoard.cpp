// Living Settlements -- ui/ResidentBoard.cpp
// ASCII-only source: every text shown comes from ui/Texts (ADR-037).
//
// Layout, in pixels of the panel the menu gives us:
//   one header per column (role, how many, ">" when there is another page)
//   BOARD_ROWS tiles per column: [portrait][name]
//   one line at the bottom: who is selected and the "give back" button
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
#include "ui/Texts.h"
#include "core/Diagnostics.h"
#include "core/JobLedger.h"
#include "core/Roster.h"
#include "core/SaveState.h"

#include <kenshi/util/hand.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_TextBox.h>
#include <mygui/MyGUI_ImageBox.h>
#include <mygui/MyGUI_InputManager.h>
#include <mygui/MyGUI_MouseButton.h>
#include <mygui/MyGUI_Delegate.h>

#include <string>
#include <vector>

namespace ls {
namespace ui {

namespace {

const int BOARD_COLS = 6;
const int BOARD_ROWS = 8;
const int DRAG_START_PIXELS = 6;   // less than this is a click, not a drag

// Left to right: who the mod does not touch, then the five roles.
static const core::Role COL_ROLE[BOARD_COLS] = {
    core::ROLE_OUTSIDE, core::ROLE_FREE, core::ROLE_WORKER,
    core::ROLE_CARRIER, core::ROLE_GUARD, core::ROLE_MEDIC
};
static const TextId COL_TEXT[BOARD_COLS] = {
    T_ROLE_OUTSIDE, T_ROLE_FREE, T_ROLE_WORKER,
    T_ROLE_CARRIER, T_ROLE_GUARD, T_ROLE_MEDIC
};
// ASCII names for the log.
static const char* const COL_LOG[BOARD_COLS] = {
    "Fora do mod", "Livre", "Trabalhador", "Carregador", "Guarda", "Medico"
};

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
int              g_colPage[BOARD_COLS] = { 0 };
int              g_colPages[BOARD_COLS] = { 1, 1, 1, 1, 1, 1 };

MyGUI::TextBox*  g_selText = 0;
MyGUI::Button*   g_selGive = 0;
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

int columnOfRole(core::Role role) {
    for (int c = 0; c < BOARD_COLS; ++c) {
        if (COL_ROLE[c] == role) {
            return c;
        }
    }
    return 0;
}

int columnOfHand(const hand& h) {
    if (!core::isResidentHand(h)) {
        return 0;
    }
    return columnOfRole(core::roleOfHand(h));
}

// The column under a point of the screen, or -1 outside the columns.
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

void dropOn(int col) {
    const hand h = g_dragHand;
    const std::string name = g_dragName;
    const int from = columnOfHand(h);
    if (col < 0 || col == from || !h.isValid()) {
        return;
    }
    diag::milestone("QUADRO: \"" + name + "\" arrastado de '" + COL_LOG[from]
                    + "' para '" + COL_LOG[col] + "'");
    if (COL_ROLE[col] == core::ROLE_OUTSIDE) {
        if (core::isResidentHand(h)) {
            core::toggleResidentHand(h, name.c_str());
        }
    } else {
        // Creates the record of the resident when the person had none.
        core::setRoleHand(h, COL_ROLE[col], name.c_str());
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
        if (sender == g_head[c]) {
            g_colPage[c] = (g_colPage[c] + 1) % (g_colPages[c] > 0
                                                     ? g_colPages[c] : 1);
            break;
        }
    }
    changed();
}

// Same as "Devolver" of the list: the jobs the mod gave go back and the
// person leaves the mod, so that no area gives them again.
void onGive(MyGUI::Widget* /*sender*/) {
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

void buildResidentBoard(MyGUI::Gui* gui, MyGUI::Widget* page, float x,
                        float y, float w, float h) {
    g_board = 0;
    g_selText = 0;
    g_selGive = 0;
    g_pressed = false;
    g_moved = false;
    g_hoverCol = -1;
    g_selHand = hand();
    g_selName.clear();
    for (int c = 0; c < BOARD_COLS; ++c) {
        g_head[c] = 0;
        g_colPage[c] = 0;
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
    const int giveW = W / 5;
    g_selText = g_board->createWidget<MyGUI::TextBox>(
        SKIN_LINE, 0, lineTop + 2, W - giveW - 2 * gap, lineH - 2,
        MyGUI::Align::Default);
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
    const std::vector<core::RosterEntry>& roster = core::roster();
    std::vector<int> inCol[BOARD_COLS];
    bool selAlive = false;
    for (size_t i = 0; i < roster.size(); ++i) {
        if (!roster[i].h.isValid()) {
            continue;
        }
        inCol[columnOfHand(roster[i].h)].push_back(static_cast<int>(i));
        if (g_selHand.isValid() && roster[i].h == g_selHand) {
            selAlive = true;
        }
    }
    if (!selAlive) {
        g_selHand = hand();
        g_selName.clear();
    }
    for (int c = 0; c < BOARD_COLS; ++c) {
        const int n = static_cast<int>(inCol[c].size());
        int pages = (n + BOARD_ROWS - 1) / BOARD_ROWS;
        if (pages < 1) { pages = 1; }
        g_colPages[c] = pages;
        if (g_colPage[c] >= pages) { g_colPage[c] = pages - 1; }
        if (g_colPage[c] < 0) { g_colPage[c] = 0; }
        if (g_head[c] != 0) {
            g_head[c]->setCaption(trf(pages > 1 ? T_BOARD_COL_MORE
                                                : T_BOARD_COL,
                                      tr(COL_TEXT[c]), num(n)));
            g_head[c]->setStateSelected(c == g_hoverCol);
        }
        for (int r = 0; r < BOARD_ROWS; ++r) {
            const int idx = g_colPage[c] * BOARD_ROWS + r;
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
            const core::RosterEntry& e = roster[inCol[c][idx]];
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
    if (g_selHand.isValid()) {
        const int jobs = core::modJobCountOf(g_selHand);
        if (g_selText != 0) {
            g_selText->setCaption(trf(T_BOARD_SEL, plain(g_selName),
                                      tr(COL_TEXT[columnOfHand(g_selHand)]),
                                      num(jobs)));
        }
        if (g_selGive != 0) {
            g_selGive->setCaption(tr(T_RES_GIVEBACK));
        }
        show(g_selGive, jobs > 0);
    } else {
        if (g_selText != 0) {
            g_selText->setCaption(tr(T_BOARD_SEL_NONE));
        }
        show(g_selGive, false);
    }
}

} // namespace ui
} // namespace ls
