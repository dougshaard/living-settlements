// Living Settlements -- ui/ResidentBoard.h
// The board of residents ("quadro de moradores") of the Moradores page: one
// column per role and one per house with a function, each person a portrait
// with the name. Dragging a portrait to a role column gives that role;
// dragging it to a house column makes the person live there, with the role
// of the function of the house; a click shows what the mod gave to that
// person.
//
// Same rule as the rest of the menu: a drop only changes the state of the
// MOD (core/SaveState). Nothing in the game is written here; the features
// follow the new role on the next round, behind the usual gates.
#ifndef LS_UI_RESIDENTBOARD_H
#define LS_UI_RESIDENTBOARD_H

namespace MyGUI { class Gui; class Widget; }

namespace ls {
namespace ui {

// Creates the board inside `page`, at the given place (relative to the
// page), hidden. Called again every time the menu is created again: the old
// widgets died with the game's UI.
void buildResidentBoard(MyGUI::Gui* gui, MyGUI::Widget* page, float x,
                        float y, float w, float h);

// Called after the board changed the state of the mod (the menu repaints
// everything and applies the change).
typedef void (*BoardChangedFn)();
void setResidentBoardChanged(BoardChangedFn fn);

// Shows or hides the board. Hiding also ends a drag in course.
void showResidentBoard(bool visible);

// Fills the columns from the roster. Call only while the board is on
// screen: it asks the game for the portraits.
void paintResidentBoard();

} // namespace ui
} // namespace ls

#endif // LS_UI_RESIDENTBOARD_H
