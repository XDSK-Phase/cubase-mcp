#pragma once
#include <cstdint>
#include "host16_write_core.hpp"

// P5 MIDI containers. No host dependencies or process-global allocation.
// One contiguous scan of all concrete MIDI children of the stable tracks walk.
// Targets are keyed by id, not by UI row; siblings preserve their exact relative
// order across removal/reordering. The separate tree token protects geometry.
namespace host16_parts_core {
using host16_write_core::Fnv;
constexpr unsigned kTargets = 512;   // kPartMax
// W11 uses only the original independently reviewed live-object slot.
// R20-C's low *fixed* correspondence does not qualify a direct entry.
constexpr unsigned kStartSimilarity = 713, kStartCalls15 = 16, kStartCalls16 = 16, kStartCallsAligned = 13;
constexpr bool kFixedSetStart = false;
struct Item {
    uintptr_t id = 0, track = 0, data = 0;
    uint64_t music = 0;
    unsigned count = 0;
};
struct Music {
    Item targeted[kTargets] = {};
    Fnv siblings;
    unsigned siblingCount = 0, present = 0;
    bool complete = false;
};
enum class Goal : uint8_t { Present, Absent };
inline const char* append(Music& out, const Item& item, const uintptr_t* ids, unsigned n, bool include, Goal goal) {
    if (!item.id || !item.track || !item.data || !n || n > kTargets || !ids || out.complete)
        return "invalid_midi_part_identity_or_scan";
    for (unsigned i = 0; i < n; ++i) if (ids[i] == item.id) {
        if (goal == Goal::Absent) return "deleted_part_still_present";
        if (out.targeted[i].id) return "duplicate_midi_part_identity";
        if (!include && item.count) return "nonempty_Part_requires_explicit_include_contents";
        out.targeted[i] = item;
        ++out.present;
        return nullptr;
    }
    out.siblings.add(item.id); out.siblings.add(item.track); out.siblings.add(item.data);
    out.siblings.add(item.count); out.siblings.add(item.music);
    ++out.siblingCount;
    return nullptr;
}
inline const char* finish(Music& out, unsigned n, Goal goal) {
    if (!n || n > kTargets || out.complete || out.present != (goal == Goal::Absent ? 0u : n))
        return "missing_or_unexpected_midi_part_in_tree";
    out.complete = true;
    return nullptr;
}
inline bool same(const Music& before, const Music& after, bool removed = false) {
    if (!before.complete || !after.complete || before.siblingCount != after.siblingCount ||
        before.siblings.h != after.siblings.h || after.present != (removed ? 0u : before.present)) return false;
    if (!removed) for (unsigned i = 0; i < kTargets; ++i) {
        const Item& a = before.targeted[i]; const Item& b = after.targeted[i];
        if (a.id != b.id || a.track != b.track || a.data != b.data || a.count != b.count || a.music != b.music) return false;
    }
    return true;
}
inline uint64_t planToken(uint64_t serial, uint64_t pid, uintptr_t root, uint64_t epoch, uint64_t request, uint64_t now,
                          uint64_t tree, uint64_t history, bool include, const Music& music) {
    Fnv h; h.add(serial); h.add(pid); h.add(root); h.add(epoch); h.add(request); h.add(now);
    h.add(tree); h.add(history); h.add(include); h.add(music.siblings.h);
    for (const auto& x : music.targeted) { h.add(x.id); h.add(x.data); h.add(x.music); }
    return h.h ? h.h : 1;
}
} // namespace host16_parts_core
