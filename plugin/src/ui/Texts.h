// Living Settlements -- ui/Texts.h
// Menu texts in pt-BR and English (ADR-037). Every text of the menu comes
// from the table in ui/texts.tsv (generated into ui/TextTable.gen.h); none
// is written in the code. The language follows the game unless the player
// chose one in Ajustes (core/SaveState: languageSetting).
#ifndef LS_UI_TEXTS_H
#define LS_UI_TEXTS_H

#include "ui/TextTable.gen.h"

#include <string>

namespace ls {
namespace ui {

// True when the menu is showing Portuguese right now.
bool textsInPortuguese();

// The text in the current language (UTF-8).
const char* tr(TextId id);

// The text with {0} and {1} replaced.
std::string trf(TextId id, const std::string& a);
std::string trf(TextId id, const std::string& a, const std::string& b);
// ... and {2}.
std::string trf(TextId id, const std::string& a, const std::string& b,
                const std::string& c);

std::string num(int v);

// MyGUI reads '#' in a caption as a colour code: double it in texts that
// come from the game (names of people, bases and buildings).
std::string plain(const std::string& gameText);

} // namespace ui
} // namespace ls

#endif // LS_UI_TEXTS_H
