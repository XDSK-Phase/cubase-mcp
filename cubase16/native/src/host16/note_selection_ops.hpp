#pragma once
#include "note_selection_plan.hpp"

namespace note_selection_plan {
enum class Action { replace, add, remove, toggle, clear, all, invert };

// Source is one Part's notes. Distinct IDs for the same primary are aliases;
// the first row identifies that note in both summaries and the single change.
// The legacy bool overloads retain their stricter one-ID-per-primary contract.
inline const char* build(const Note* notes, size_t count, const uintptr_t* ids,
                         size_t nids, Action action, Plan& out) noexcept {
    const auto fail = [&out](const char* error) noexcept {
        out = Plan{};
        return error;
    };
    if ((count && !notes) || (nids && !ids)) return fail("missing_note_selection_input");
    switch (action) {
    case Action::replace: case Action::add: case Action::remove: case Action::toggle: break;
    case Action::clear: case Action::all: case Action::invert:
        if (nids) return fail("whole_part_action_takes_no_ids");
        break;
    default: return fail("invalid_note_selection_action");
    }
    try {
        std::vector<detail::Index> index, scratch;
        index.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            if (!notes[i].id || !notes[i].primary) return fail("invalid_note_identity");
            index.push_back({notes[i].primary,i});
        }
        detail::group(index,scratch);
        std::vector<size_t> first(count);
        for (size_t i = 0; i < count;) {
            const auto head = index[i];
            do {
                const auto row = index[i++].row;
                if (notes[row].selected != notes[head.row].selected)
                    return fail("conflicting_note_selection");
                first[row] = head.row;
            } while (i < count && index[i].key == head.key);
        }
        index.clear();
        for (size_t i = 0; i < count; ++i) index.push_back({notes[i].id,first[i]});
        for (size_t i = 0; i < nids; ++i) {
            if (!ids[i]) return fail("invalid_requested_note_id");
            index.push_back({ids[i],count});
        }
        detail::group(index,scratch);
        std::vector<unsigned char> asked(count,0);
        for (size_t i = 0; i < index.size();) {
            const auto head = index[i++];
            if (head.row == count) return fail("note_id_not_in_part");
            while (i < index.size() && index[i].key == head.key) {
                const auto row = index[i++].row;
                if (row == count) asked[head.row] = 1;
                else if (row != head.row) return fail("conflicting_note_identity");
            }
        }
        std::vector<Note> unique;
        std::vector<uintptr_t> targets;
        for (size_t i = 0; i < count; ++i) {
            if (first[i] != i) continue;
            const auto& n = notes[i];
            unique.push_back(n);
            const bool hit = asked[i] != 0;
            bool on = false;
            switch (action) {
            case Action::replace: on = hit; break;
            case Action::add: on = hit || n.selected; break;
            case Action::remove: on = n.selected && !hit; break;
            case Action::toggle: on = n.selected != hit; break;
            case Action::clear: break;
            case Action::all: on = true; break;
            case Action::invert: on = !n.selected; break;
            }
            if (on) targets.push_back(n.id);
        }
        return build(unique,targets,false,out);
    } catch (...) {
        return fail("note_selection_allocation_failed");
    }
}
inline const char* build(const std::vector<Note>& notes, const std::vector<uintptr_t>& ids,
                         Action action, Plan& out) noexcept {
    return build(notes.data(), notes.size(), ids.data(), ids.size(), action, out);
}
} // namespace note_selection_plan
