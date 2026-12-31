#pragma once
// No special rows. Compatibility constants for older qualification fixtures.
#include <string.h>
namespace host16_trial {
constexpr bool kOn = false;
constexpr const char* const kRows[] = {nullptr};
// A row below the bar may be called in a trial build when a lane listed it. Two things no list can open: a row whose call closure was
// not walked completely, and a row that reaches the product-feature query on 16.
template <class Row> inline bool opens(bool on, const char* const* listed, const Row& t) {
    if (!on || !t.closureClean || t.redReach16) return false;
    for (; *listed; ++listed) if (!strcmp(*listed, t.id)) return true;
    return false;
}
}
