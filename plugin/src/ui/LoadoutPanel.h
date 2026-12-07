// Living Settlements -- ui/LoadoutPanel.h
// The window "Equipamento padrao" (glossary, section 24 of the vision
// document: Classe de guarda, Equipamento padrao, Catalogo de equipamento).
// Opened from the Defesa page. Here the owner says, for each guard class,
// the exact piece of each place: he picks the class, the place, walks the
// catalogue by subcategory (katanas, sabres...; crossbows, bolts; cloth,
// light, medium and heavy armour) and chooses the piece.
//
// A click only changes the state of the MOD (core/SaveState: the standard
// equipment of the classes). Nothing in the game is written from a click:
// features/Armory dresses the guards on the next rounds, behind the usual
// gates.
//
// Every text comes from ui/Texts (ADR-037).
#ifndef LS_UI_LOADOUTPANEL_H
#define LS_UI_LOADOUTPANEL_H

#include <string>

namespace MyGUI { class Gui; }

namespace ls {
namespace ui {

// Called by the TitleScreen hook (ui/ControlPanel.cpp), after the menu.
// Creates the window, hidden.
void createLoadoutPanel(MyGUI::Gui* gui);

void setLoadoutPanelVisible(bool visible);
bool loadoutPanelVisible();

// Repaints the window when it is open. Called with the menu (every round
// and after every click). Does nothing before the window exists.
void refreshLoadoutPanel();

// The name of a guard class (domain::GuardClass) in the menu's language.
std::string guardClassLabel(int guardClass);

} // namespace ui
} // namespace ls

#endif // LS_UI_LOADOUTPANEL_H
