// Living Settlements -- ui/Texts.cpp
#include "ui/Texts.h"
#include "core/SaveState.h"

#include <kenshi/LocaleInfo.h>  // LocaleManager::getInstance (:35),
                                // getCurrentLocale (:42), LocaleInfo::id (:19)

#include <sstream>

namespace ls {
namespace ui {

namespace {

// The game's language id is the name of its locale folder (locale/: en_GB,
// pt_BR, ...). Anything that is not Portuguese gets English.
//
// It also decides whether accents can be drawn: the fonts of the Portuguese
// locale cover characters 32-255 (locale/pt_BR/gui/fonts/kenshi_fonts.xml),
// the base ones only 32-126 (data/gui/fonts/kenshi_fonts.xml). Portuguese
// asked for while the game runs in another language uses the accent-free
// table, so no letter disappears.
bool gameIsPortuguese() {
    LocaleManager* lm = LocaleManager::getInstance();
    if (lm == 0) {
        return false;
    }
    LocaleInfo* li = lm->getCurrentLocale();
    if (li == 0) {
        return false;
    }
    return li->id.compare(0, 2, "pt") == 0;
}

std::string replaceOnce(const std::string& s, const char* mark,
                        const std::string& with) {
    const std::string::size_type at = s.find(mark);
    if (at == std::string::npos) {
        return s;
    }
    std::string out = s;
    out.replace(at, 3, with); // marks are 3 characters: {0} and {1}
    return out;
}

} // namespace

bool textsInPortuguese() {
    switch (core::languageSetting()) {
        case core::LANG_PT_BR: return true;
        case core::LANG_EN:    return false;
        default:               return gameIsPortuguese();
    }
}

const char* tr(TextId id) {
    if (id < 0 || id >= T_COUNT) {
        return "";
    }
    if (!textsInPortuguese()) {
        return TEXT_EN[id];
    }
    return gameIsPortuguese() ? TEXT_PT[id] : TEXT_PT_ASCII[id];
}

std::string trf(TextId id, const std::string& a) {
    return replaceOnce(tr(id), "{0}", a);
}

std::string trf(TextId id, const std::string& a, const std::string& b) {
    // One pass over the template, so a name that happens to contain "{1}"
    // is never taken for a placeholder.
    const std::string t = tr(id);
    std::string out;
    for (size_t i = 0; i < t.size(); ) {
        if (t.compare(i, 3, "{0}") == 0) {
            out += a;
            i += 3;
        } else if (t.compare(i, 3, "{1}") == 0) {
            out += b;
            i += 3;
        } else {
            out += t[i];
            ++i;
        }
    }
    return out;
}

std::string trf(TextId id, const std::string& a, const std::string& b,
                const std::string& c) {
    const std::string t = tr(id);
    std::string out;
    for (size_t i = 0; i < t.size(); ) {
        if (t.compare(i, 3, "{0}") == 0) {
            out += a;
            i += 3;
        } else if (t.compare(i, 3, "{1}") == 0) {
            out += b;
            i += 3;
        } else if (t.compare(i, 3, "{2}") == 0) {
            out += c;
            i += 3;
        } else {
            out += t[i];
            ++i;
        }
    }
    return out;
}

std::string num(int v) {
    std::ostringstream s;
    s << v;
    return s.str();
}

std::string plain(const std::string& gameText) {
    std::string out;
    out.reserve(gameText.size() + 4);
    for (size_t i = 0; i < gameText.size(); ++i) {
        out += gameText[i];
        if (gameText[i] == '#') {
            out += '#';
        }
    }
    return out;
}

} // namespace ui
} // namespace ls
