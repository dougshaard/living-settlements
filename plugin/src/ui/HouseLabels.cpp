// Living Settlements -- ui/HouseLabels.cpp
// ASCII-only source: every text shown comes from ui/Texts (ADR-037).
#include "ui/HouseLabels.h"
#include "domain/HousePolicy.h"

#include <sstream>

namespace ls {
namespace ui {

TextId houseFunctionText(int fn) {
    switch (fn) {
        case domain::HOUSE_FARM:      return T_HOUSE_FN_FARM;
        case domain::HOUSE_MINE:      return T_HOUSE_FN_MINE;
        case domain::HOUSE_WORKSHOP:  return T_HOUSE_FN_WORKSHOP;
        case domain::HOUSE_BUILDERS:  return T_HOUSE_FN_BUILDERS;
        case domain::HOUSE_WAREHOUSE: return T_HOUSE_FN_WAREHOUSE;
        case domain::HOUSE_HOSPITAL:  return T_HOUSE_FN_HOSPITAL;
        case domain::HOUSE_BARRACKS:  return T_HOUSE_FN_BARRACKS;
        default:                      return T_HOUSE_FN_NONE;
    }
}

TextId houseFunctionDescText(int fn) {
    switch (fn) {
        case domain::HOUSE_FARM:      return T_HOUSE_DESC_FARM;
        case domain::HOUSE_MINE:      return T_HOUSE_DESC_MINE;
        case domain::HOUSE_WORKSHOP:  return T_HOUSE_DESC_WORKSHOP;
        case domain::HOUSE_BUILDERS:  return T_HOUSE_DESC_BUILDERS;
        case domain::HOUSE_WAREHOUSE: return T_HOUSE_DESC_WAREHOUSE;
        case domain::HOUSE_HOSPITAL:  return T_HOUSE_DESC_HOSPITAL;
        case domain::HOUSE_BARRACKS:  return T_HOUSE_DESC_BARRACKS;
        default:                      return T_HOUSE_DESC_NONE;
    }
}

namespace {

int ordinalAt(const std::vector<core::HouseRecord>& records, size_t index) {
    int n = 0;
    for (size_t i = 0; i <= index && i < records.size(); ++i) {
        if (records[i].fn == records[index].fn) {
            ++n;
        }
    }
    return n;
}

} // namespace

std::string houseLabelAt(const std::vector<core::HouseRecord>& records,
                         size_t index) {
    if (index >= records.size()) {
        return std::string();
    }
    return trf(T_HOUSE_LABEL, tr(houseFunctionText(records[index].fn)),
               num(ordinalAt(records, index)));
}

std::string houseLabel(const std::string& houseKey) {
    if (houseKey.empty()) {
        return std::string();
    }
    const std::vector<core::HouseRecord> records = core::houseRecords();
    for (size_t i = 0; i < records.size(); ++i) {
        if (records[i].key == houseKey) {
            return houseLabelAt(records, i);
        }
    }
    return std::string();
}

std::string houseLogLabelAt(const std::vector<core::HouseRecord>& records,
                            size_t index) {
    if (index >= records.size()) {
        return std::string();
    }
    std::ostringstream s;
    s << domain::houseFunctionLogName(records[index].fn) << " "
      << ordinalAt(records, index);
    return s.str();
}

} // namespace ui
} // namespace ls
