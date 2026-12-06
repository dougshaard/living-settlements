// Living Settlements -- ui/Portraits.h
// The game's own portrait of a character, drawn into one of our widgets.
// Kept apart from the menu so that the heavy game header (kenshi/gui/
// PortraitManager.h pulls Ogre and the whole of MyGUI) is compiled once.
//
// Read only: nothing in the game is changed. The picture is the one the
// game already keeps for its portrait bar.
#ifndef LS_UI_PORTRAITS_H
#define LS_UI_PORTRAITS_H

class hand;
namespace MyGUI { class ImageBox; }

namespace ls {
namespace ui {

// Asks the game to put the portrait of `who` into `image`. `fresh` is true
// when the widget shows another person now (or nothing yet). Returns false
// when there is nothing to ask (no widget, invalid handle, no manager).
bool setPortrait(MyGUI::ImageBox* image, const hand& who, bool fresh);

} // namespace ui
} // namespace ls

#endif // LS_UI_PORTRAITS_H
