// Living Settlements -- ui/HouseLabels.h
// How the menu names a house and its function (glossary, section 24 of the
// vision document: Casa, Funcao do predio). Shared by the page "Casas" and
// the board of residents.
#ifndef LS_UI_HOUSELABELS_H
#define LS_UI_HOUSELABELS_H

#include "ui/Texts.h"
#include "core/SaveState.h"   // HouseRecord

#include <string>
#include <vector>

namespace ls {
namespace ui {

// Name of a function ("Fazenda") and the sentence that explains it.
TextId houseFunctionText(int fn);
TextId houseFunctionDescText(int fn);

// "Fazenda 1": the function and the number of the house among the houses
// with the same function, in the order the player gave the functions.
std::string houseLabelAt(const std::vector<core::HouseRecord>& records,
                         size_t index);
// Same, by key; "" when the house has no function.
std::string houseLabel(const std::string& houseKey);
// ASCII form for the log: "Fazenda 1".
std::string houseLogLabelAt(const std::vector<core::HouseRecord>& records,
                            size_t index);

} // namespace ui
} // namespace ls

#endif // LS_UI_HOUSELABELS_H
