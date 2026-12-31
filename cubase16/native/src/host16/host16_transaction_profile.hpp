#pragma once
// History fold on 16 (lane "transaction"). Data only: results/r20-map/I-project/rows.json (h.remove, h.setLabel, h.moveCommands), the entry's
// slots 1 and 2 as listed by r20-map/tools/q20.py vt16 0x41991b0 (r12-map: entry.addRef, entry.release). Every row is compared with the live object
// or the image again before use. Not host-verified.
#include <algorithm>
#include <string>
#include <vector>
#include "../bridge-undo-fold.hpp"
#include "../bridge-edit-ambient.hpp"         // 15, unchanged: fault record, receipt inventory, guarded history
#include "../bridge-collection-ceiling.hpp"
#include "host16_call_targets.hpp"
#include "host16_fixed_gate.hpp"
namespace host16_transaction {
namespace calls = host16::calls;
constexpr calls::CallTarget kSlots[] = {
    {"fold.entry.addRef", calls::Role::Call, ".?AVGAction@Steinberg@@", 0, 0x41991b0, 1, 0x15c8390, "0e:5bb5a08488dd6d96e4d10c996dedfec49b75eca6a8f062a13b7363e3f4746b0a", 0x15c8390, 14, 0x29f18e1a731064b7ull, host16::Confidence::High, true, nullptr, 0x39c19a0, "entry.addRef identical"},
    {"fold.entry.release", calls::Role::Call, ".?AVGAction@Steinberg@@", 0, 0x41991b0, 2, 0x3b89d20, "10:b704259208d8bcf2b85a754006347063b67813d4ee9c8c6c1ccc01f5e4af3755", 0x3b89d20, 65, 0x7f46e2ffe1fec733ull, host16::Confidence::High, true, nullptr, 0x39c19c0, "entry.release identical"},
    {"fold.history.remove", calls::Role::Call, ".?AVGUndoManager@Steinberg@@", 16, 0x4787568, 10, 0x38b6c70, "10:6aa97553bba88482c3c021ba233220177cdbab7ea9f3e9f885a41bf3f4d6fcaa", 0x38b6c70, 97, 0x6f870efb9bf9a322ull, host16::Confidence::High, true, nullptr, 0x4a77b30, "h.remove"},
};
enum Slot : unsigned { AddRef, Release, Remove };
// fold.move: the same eight virtual calls as its 15 twin, seven of them aligned by the qualifier, so it is below the bar. Live record test169d verifies this exact pair on 16.0.5.174.
constexpr host16::fixed::FixedTarget kFixed[] = {
    {"fold.label", 0x35df7f0, "10:8cca98a77f3ba5f64bff7aac59624473a028f6030cd5f4cd32c37c92415d5a31", 18, 0x2ba198b5f0afb5edull, 0x46aaaa0, 1000, 0, 0, 0, 5, true, host16::fixed::Evidence::StaticMatch15, nullptr, true, nullptr, 0},
    {"fold.move", 0x35df8a0, "10:30404ffad987f18e90a857bfac6d3309599cb6b3b94d47e6718d3f5d11689055", 183, 0x0f8437ad04757f45ull, 0x46abb50, 915, 8, 8, 7, 1, true, host16::fixed::Evidence::PairedHost16, "test169d/027,030,044-045,049-053", true, nullptr, 0},
};
enum Fixed : unsigned { Label, Move };
static_assert(host16::fixed::everyRowMeetsItsBar(kFixed), "a callable row must meet its bar");
// Build-time record: true after window O-fold (docs/live-checklist.md).
constexpr bool kFoldObserved = true;
inline bool testOpen() {
#ifdef HOST16_TRANSACTION_TEST_OPEN
    return HOST16_TRANSACTION_TEST_OPEN();
#else
    return false;
#endif
}
inline bool open() {
#ifdef HOST16_TRANSACTION_TEST_OPEN
    return testOpen(); // fixture can still exercise the pre-qualification profile
#else
    return kFoldObserved && host16::fixed::usable(kFixed[Label]) && host16::fixed::usable(kFixed[Move]);
#endif
}
constexpr const char kClosed[] = "history_fold_not_observed_on_16", kResolver[] = "window O-fold: two bridge edits folded, one Undo, one Redo, a saved copy";
constexpr const char* kOps[] = {"fold_history_entries", "transaction", "apply_to_set", "read_batch", "restore_parked_receipt"};
inline bool owns(const char* op, size_t n) { for (const char* name : kOps) if (strlen(name) == n && !memcmp(op, name, n)) return true; return false; }
}  // namespace host16_transaction
