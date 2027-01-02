#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

// Include at file scope. The caller supplies only the notes of one target Part.
// No CC, other Part, host pointer dereference, or selection-store operation here.
namespace note_selection_plan {
using std::size_t;
using std::uintptr_t;

struct Note {
    uintptr_t id;
    uintptr_t primary;
    bool selected;
};

struct Change {
    uintptr_t primary;
    uintptr_t id;
    bool on;
};

struct Plan {
    std::vector<uintptr_t> before, wanted;
    std::vector<Change> changes;
};

namespace detail {
struct Index {
    uintptr_t key;
    size_t row;
};

// Stable byte passes on the integer identities, not the note order. Fixed word
// width gives linear time even for adversarial keys. Skip common high bytes.
inline void group(std::vector<Index>& rows, std::vector<Index>& scratch) {
    if (rows.size() < 2) return;
    scratch.resize(rows.size());
    for (unsigned shift = 0; shift < std::numeric_limits<uintptr_t>::digits; shift += 8) {
        const auto bucket = [shift](const Index& x) { return (x.key >> shift) & 255u; };
        std::array<size_t,256> pos{};
        for (const auto& x : rows) ++pos.at(bucket(x));
        if (pos.at(bucket(rows.front())) == rows.size()) continue;
        size_t base = 0;
        for (auto& n : pos) {
            const size_t frequency = n;
            n = base;
            base += frequency;
        }
        for (const auto& x : rows) scratch.at(pos.at(bucket(x))++) = x;
        rows.swap(scratch);
    }
}
}  // namespace detail

// nullptr = success. On any error out is empty. The input IDs may refer to
// out.before or out.wanted, so publish only after consuming the entire input.
inline const char* build(const Note* notes, size_t count, const uintptr_t* ids,
                         size_t nids, bool add, Plan& out) noexcept {
    const auto fail = [&out](const char* error) noexcept {
        out = Plan{};
        return error;
    };
    if ((count && !notes) || (nids && !ids)) return fail("missing_note_selection_input");
    try {
        std::vector<detail::Index> index, scratch;
        index.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            if (!notes[i].id || !notes[i].primary) return fail("invalid_note_identity");
            index.push_back({notes[i].primary, i});
        }
        detail::group(index, scratch);
        struct State { bool duplicate = false, requested = false; };
        std::vector<State> state(count);
        for (size_t i = 1; i < count; ++i) {
            if (index[i].key != index[i-1].key) continue;
            const auto& a = notes[index[i-1].row];
            const auto& b = notes[index[i].row];
            if (a.id != b.id) return fail("conflicting_note_identity");
            if (a.selected != b.selected) return fail("conflicting_note_selection");
            state[index[i].row].duplicate = true;
        }
        index.clear();
        for (size_t i = 0; i < count; ++i)
            if (!state[i].duplicate) index.push_back({notes[i].id, i});
        // Requests sort after notes of the same ID. count is an end sentinel,
        // never a note row. Each ID must resolve to exactly one primary.
        for (size_t i = 0; i < nids; ++i) {
            if (!ids[i]) return fail("invalid_requested_note_id");
            index.push_back({ids[i], count});
        }
        detail::group(index, scratch);
        for (size_t i = 0; i < index.size();) {
            const auto head = index[i++];
            if (head.row == count) return fail("note_id_not_in_part");
            while (i < index.size() && index[i].key == head.key) {
                if (index[i++].row != count) return fail("conflicting_note_identity");
                state[head.row].requested = true;
            }
        }
        Plan next;
        for (size_t i = 0; i < count; ++i) {
            if (state[i].duplicate) continue;
            const auto& n = notes[i];
            if (n.selected) next.before.push_back(n.id);
            if (state[i].requested || (add && n.selected)) next.wanted.push_back(n.id);
            else if (n.selected) next.changes.push_back({n.primary, n.id, false});
        }
        for (size_t i = 0; i < count; ++i) {
            const auto& n = notes[i];
            if (!state[i].duplicate && state[i].requested && !n.selected)
                next.changes.push_back({n.primary, n.id, true});
        }
        out = std::move(next);
        return nullptr;
    } catch (...) {
        return fail("note_selection_allocation_failed");
    }
}

inline const char* build(const std::vector<Note>& notes, const std::vector<uintptr_t>& ids,
                         bool add, Plan& out) noexcept {
    return build(notes.data(), notes.size(), ids.data(), ids.size(), add, out);
}
}  // namespace note_selection_plan
