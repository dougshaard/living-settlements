// Living Settlements -- ui/MainMenu.h
// Step 0.5 of docs/refatoracao-2026-12/16-plano-consolidado.md: the base
// menu. One window with the sections of the design (Colonia, Territorio,
// Moradores, Trabalho, Logistica, Defesa, Saude, Diario, Ajustes), the state
// of the mod (Dormindo / Base encontrada / Operando) and, for each area, the
// three states of ADR-035 with its proposals.
//
// Same rules as the control panel: created in the TitleScreen hook with the
// game's own skins; a click only changes the state of the MOD (core/
// SaveState, core/Proposals). Nothing in the game is written from a click:
// the features act on the next round, behind the usual gates.
//
// Every text comes from ui/Texts (ADR-037).
#ifndef LS_UI_MAINMENU_H
#define LS_UI_MAINMENU_H

namespace MyGUI { class Gui; }

namespace ls {
namespace ui {

// Called by the TitleScreen hook (ui/ControlPanel.cpp). Creates the launcher
// button and the menu window, hidden.
void createMainMenu(MyGUI::Gui* gui);

// Repaints everything from the current state. Called every round and after
// every click. Cheap; does nothing before the menu exists.
void refreshMainMenu();

} // namespace ui
} // namespace ls

#endif // LS_UI_MAINMENU_H
