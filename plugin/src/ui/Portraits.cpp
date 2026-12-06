// Living Settlements -- ui/Portraits.cpp
// ASCII-only source.
//
// Verified symbols (KenshiLib Include/kenshi/gui/PortraitManager.h), both
// exported by the game's KenshiLib.dll:
//   static PortraitManager* PortraitManager::getInstance()            (:39)
//   void PortraitManager::setImageWidget(const hand&, MyGUI::ImageBox*,
//                                        bool force)                  (:50)
//
// NOT KNOWN: what exactly `force` does (the header only names it). We pass
// true when the widget changes person and false when it is only a repaint.
// The first call of each run leaves two lines in the log, one before and
// one after, so a crash inside the game's function is easy to read.
#include "ui/Portraits.h"
#include "core/Diagnostics.h"

#include <kenshi/gui/PortraitManager.h>
#include <kenshi/util/hand.h>
#include <mygui/MyGUI_ImageBox.h>

namespace ls {
namespace ui {

namespace {
bool g_firstCallDone = false;
bool g_noManagerLogged = false;
}

bool setPortrait(MyGUI::ImageBox* image, const hand& who, bool fresh) {
    if (image == 0 || !who.isValid()) {
        return false;
    }
    PortraitManager* pm = PortraitManager::getInstance();
    if (pm == 0) {
        if (!g_noManagerLogged) {
            g_noManagerLogged = true;
            diag::log("RETRATOS: o jogo nao tem gerente de retratos agora -- "
                      "o quadro mostra so os nomes (avisado uma vez)");
        }
        return false;
    }
    if (!g_firstCallDone) {
        diag::log("RETRATOS: primeira chamada a PortraitManager::"
                  "setImageWidget nesta execucao (EXPERIMENTAL)");
        diag::flush();
    }
    pm->setImageWidget(who, image, fresh);
    if (!g_firstCallDone) {
        g_firstCallDone = true;
        diag::log("RETRATOS: a primeira chamada voltou sem erro");
        diag::flush();
    }
    return true;
}

} // namespace ui
} // namespace ls
