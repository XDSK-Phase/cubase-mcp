#pragma once
// Native Key Editor MIDI note selection highlighting on Cubase 16.0.5.174.
// Included inside host16_read_chain::wr, immediately after host16_part_select16.inc.
// Uses only the active Key Editor's own MMidiEventSelection store (never event.id @32).
// Never mutates MIDI notes, Undo history, or Project window clip selection.
namespace pr { namespace notePick {
namespace sb = strumBindings;
namespace np = note_selection_plan;
using M = mr::piano::Memory;

constexpr uintptr_t kStoreVt = 0x43a5218;
constexpr const char* kStoreName = ".?AVMMidiEventSelection@Steinberg@@";
constexpr uintptr_t kSelectRva = 0x2d9e820;
constexpr uintptr_t kDeselectRva = 0x2d9ea20;
constexpr uintptr_t kNoteSetSelRva = 0x27422c0;
constexpr uintptr_t kNoteIsSelRva = 0x2740d90;

constexpr calls::CallTarget kSelectTargets[] = {
    {"note.sel.select", calls::Role::Call, kStoreName, 0, kStoreVt, 28, kSelectRva,
     "10:49872aeb8bf3dc9c65a9c021a9e9199a75876f6040b3ae43a727b8b35b7accd7",
     kSelectRva, 82, 0x384a4df0a4b956cfull, host16::Confidence::High, true, nullptr, 0, "native_174_note_select"},
    {"note.sel.deselect", calls::Role::Call, kStoreName, 0, kStoreVt, 30, kDeselectRva,
     "10:49872aeb8bf3dc9c65a9c021a9e9199a75876f6040b3ae43a727b8b35b7accd7",
     kDeselectRva, 82, 0xd5d03283543e193full, host16::Confidence::High, true, nullptr, 0, "native_174_note_select"},
};
constexpr GateTable kSelectTable{kSelectTargets, 2, nullptr, 0};

constexpr calls::BodyPin kNoteFlagPins[] = {
    {"note.setSelected", kNoteSetSelRva, 25,
     "10:4b26c90f0bfa5a509d6c24058ed4011b27be51c9a3ab490fe7785dccfb3a9142", 0x7aacc5f73864bccdull},
    {"note.isSelected", kNoteIsSelRva, 7,
     "07:69945500f3887f0b3b7e6068b180bfc5e5c21efa655f55512540bd87b673c6d7", 0xab1e1a8c792287cbull},
};

struct Store {
    sb::Session s{};
    uintptr_t node = 0, model = 0, factory = 0, object = 0, observer = 0, context = 0, data = 0;
    uintptr_t begin = 0, end = 0, hold = 0, drop = 0, on = 0, off = 0;

    bool bound() const {
        M m;
        int mode = 0;
        const auto v = s.b.view;
        return v && model && factory && object && s.b.ctx && s.b.primary &&
            m.same(v + 0x70, model) && m.same(model + 0x10, object) && m.same(model + 0x18, factory) &&
            m.integer(model + 0x20, mode) && mode == 8 && m.same(factory + 8, v) &&
            m.same(object, state.base + kStoreVt) && m.same(object + 0x20, v + 0x38) &&
            m.same(object + 0x50, v + 312) && m.same(v + 0x38, observer) && m.same(v + 312, context) &&
            m.same(s.b.ctx + mr::piano::held, s.b.primary) && (!data || m.same(s.b.primary + mr::kPeData, data));
    }

    bool active() const {
        M m;
        int index = -1;
        return node && ws.scopeEpoch == s.epoch && bound() &&
            m.same(s.b.controller + host16_lifecycle::currentAt, s.b.unit) &&
            m.same(s.b.unit + mr::piano::unitOwner, s.b.controller) &&
            m.integer(s.b.unit + mr::piano::indexAt, index) && index == s.b.index &&
            m.same(node + 8, s.b.ctx);
    }

    bool here() const { return active() && sb::sameOwner(s); }

    bool attach() {
        M m;
        uintptr_t vt = 0;
        const auto v = s.b.view;
        if (!v || !m.is(v, mr::piano::keyView) || !m.is(s.b.controller, mr::piano::editor) ||
            !sb::sameOwner(s) || !m.word(v + 0x70, model) || !m.object(model) ||
            !m.word(model, vt) || !m.table(vt) || !sb::role(model, vt - state.base, ".?AVPTimeViewModel@Steinberg@@", 0) ||
            !m.word(model + 0x18, factory) || !m.object(factory) || !m.word(model + 0x10, object) ||
            !sb::role(object, kStoreVt, kStoreName, 0) ||
            !m.word(v + 0x38, observer) || !m.table(observer) ||
            !sb::role(v, observer - state.base, mr::piano::keyView.name, 0x38) ||
            !m.word(v + 312, context) || !m.table(context) ||
            !sb::role(v, context - state.base, mr::piano::keyView.name, 312) || !bound()) return false;
        static mr::piano::Owned contexts;
        if (!contexts.read(m, s.b.unit + mr::piano::unitContexts) || s.b.index < 0 ||
            s.b.index >= contexts.count || contexts.items[s.b.index].object != s.b.ctx) return false;
        node = contexts.items[s.b.index].node;
        hold = select16::target("g.sel.hold", 0);
        drop = select16::target("g.sel.drop", 0);
        begin = select16::target("g.sel.begin", 0);
        end = select16::target("g.sel.end", 0);
        on = ftarget(kSelectTable, object, "note.sel.select");
        off = ftarget(kSelectTable, object, "note.sel.deselect");
        const auto& noteClass = mr::kEvClasses[0];
        if (!hold || !drop || !begin || !end || !on || !off || noteClass.kind != mr::mt::Note) return false;
        if (!sb::matchSlot(kStoreVt, 1, hold - state.base) || !sb::matchSlot(kStoreVt, 2, drop - state.base) ||
            !sb::matchSlot(kStoreVt, 28, on - state.base) || !sb::matchSlot(kStoreVt, 30, off - state.base)) return false;
        if (!sb::matchSlot(noteClass.vt0, 39, kNoteSetSelRva) || !sb::matchSlot(noteClass.vt0, 40, kNoteIsSelRva) ||
            !pr::bodyCheck(&kNoteFlagPins[0], "note_flag_pin_missing").ok ||
            !pr::bodyCheck(&kNoteFlagPins[1], "note_flag_pin_missing").ok) return false;
        return here();
    }
};

static const char* actionName(np::Action action) {
    switch (action) {
    case np::Action::replace: return "replace";
    case np::Action::add: return "add";
    case np::Action::remove: return "remove";
    case np::Action::toggle: return "toggle";
    case np::Action::clear: return "clear";
    case np::Action::all: return "all";
    case np::Action::invert: return "invert";
    }
    return "replace";
}

static bool readSelected(const np::Change& item, uintptr_t owner, bool& selected) {
    const auto& c = mr::kEvClasses[0];
    uint32_t word = 0;
    M m;
    if (!item.primary || !item.id || item.primary + 32 != item.id || c.kind != mr::mt::Note ||
        !m.same(item.primary, state.base + c.vt0) || !m.same(item.id, state.base + c.vt32) ||
        !m.same(item.primary + 64, state.base + c.vt64) || !m.same(item.primary + mr::kOwner, owner) ||
        !rdv(item.primary + mr::kEvFlags, word)) return false;
    selected = (word & 1u) != 0;
    return true;
}

static const char* snapshot(Store& store, uintptr_t part, np::Plan& out, const std::vector<uintptr_t>& ids,
                            np::Action action, bool first, uint64_t& content, std::vector<uintptr_t>& others) {
    static Registry reg;
    static PartFrame pf;
    static mr::Rows rows;
    auto& s = store.s;
    if (!guardedRegistry(reg) || reg.activeRoot != s.root) return "active_project_changed";
    if (first) {
        mr::readDirectory(mr::dir, reg);
        if (!mr::dir.ok) return "editor_part_directory_unavailable";
        if (auto why = mr::piano::capture(mr::dir, s.b)) return why;
        if (!s.b.primary || s.b.primary > UINTPTR_MAX - 32 || (part && part != s.b.primary + 32))
            return "open_target_part_in_key_editor";
        if (!store.attach()) return "editor_note_selection_unavailable";
    }
    if (!guardedPart(pf, rows, s.b.primary + 32, reg, false, true) || pf.partEvent != s.b.primary ||
        pf.count > rows.size() || !store.here()) return "editor_part_changed";
    if (first) store.data = pf.data;
    if (!store.data || pf.data != store.data) return "editor_part_source_changed";
    content = pf.stored;
    try {
        std::vector<np::Note> notes;
        notes.reserve(pf.count);
        for (unsigned i = 0; i < pf.count; ++i) {
            const auto& row = rows[i];
            if (row.kind == mr::mt::Note) notes.push_back({row.id, row.at, row.selected});
            else if (row.selected) others.push_back(row.id);
        }
        return np::build(notes, ids, action, out);
    } catch (...) {
        return "selection_memory_unavailable";
    }
}

struct Result {
    np::Plan original, seen;
    std::vector<uintptr_t> otherBefore, otherAfter;
    uint64_t before = 0, after = 0;
    np::Action action = np::Action::replace;
    bool entered = false, began = false, ended = false, afterRead = false;
    size_t submitted = 0;
};

static const char* change(Store& st, Result& r) {
    using Count = unsigned(*)(void*);
    using Notify = void(*)(void*);
    using ChangeFn = bool(*)(void*, void*);
    auto* const p = reinterpret_cast<void*>(st.object);
    if (!st.here()) return "editor_note_selection_changed";
    const char* why = nullptr;
    r.entered = true;
    suspendNativeRegionCache();
    wcall();
    reinterpret_cast<Count>(callAddress(st.hold))(p);
    if (!st.here()) why = "editor_changed_before_note_selection";
    if (!why) {
        suspendNativeRegionCache();
        wcall();
        reinterpret_cast<Notify>(callAddress(st.begin))(p);
        r.began = true;
        if (!st.here()) why = "editor_changed_on_begin";
    }
    if (!why) for (const auto& item : r.original.changes) {
        bool selected = false;
        if (!st.active() || !readSelected(item, st.data, selected)) {
            why = "note_selection_changed_before_target";
            break;
        }
        if (selected == item.on) continue;
        // Native deselect returns false on success; verify the observed flag bit.
        ++r.submitted;
        suspendNativeRegionCache();
        wcall();
        reinterpret_cast<ChangeFn>(callAddress(item.on ? st.on : st.off))(p, reinterpret_cast<void*>(item.primary));
        if (!st.active() || !readSelected(item, st.data, selected) || selected != item.on) {
            why = "note_selection_not_observed";
            break;
        }
    }
    if (r.began && !state.hostFault && st.bound()) {
        suspendNativeRegionCache();
        wcall();
        reinterpret_cast<Notify>(callAddress(st.end))(p);
        r.ended = true;
    }
    if (!state.hostFault && M().same(st.object, state.base + kStoreVt)) {
        suspendNativeRegionCache();
        wcall();
        reinterpret_cast<Count>(callAddress(st.drop))(p);
    }
    if (!r.ended || !st.here()) return "editor_changed_during_note_selection";
    return why;
}

static void jsonIds(FILE* f, const std::vector<uintptr_t>& a) {
    fputc('[', f);
    bool sep = false;
    for (auto id : a) {
        fprintf(f, "%s\"%llx\"", sep ? "," : "", static_cast<unsigned long long>(id));
        sep = true;
    }
    fputc(']', f);
}

static bool parseActionSuffix(std::string& request, np::Action& action) {
    if (request.size() >= 6 && !request.compare(request.size() - 6, 5, ":add=")) {
        const char tail = request.back();
        if (tail != '0' && tail != '1') return false;
        action = tail == '1' ? np::Action::add : np::Action::replace;
        request.resize(request.size() - 6);
        return true;
    }
    const auto pos = request.rfind(":action=");
    if (pos == std::string::npos) return false;
    const std::string_view word(request.data() + pos + 8, request.size() - pos - 8);
    if (word == "replace") action = np::Action::replace;
    else if (word == "add") action = np::Action::add;
    else if (word == "remove") action = np::Action::remove;
    else if (word == "toggle") action = np::Action::toggle;
    else if (word == "clear") action = np::Action::clear;
    else if (word == "all") action = np::Action::all;
    else if (word == "invert") action = np::Action::invert;
    else return false;
    request.resize(pos);
    return true;
}

static void handle(FILE* f, const char* wire) {
    if (!needLevel(f, pc::kTransportRung)) return;
    if (auto why = hostCallRefusal()) return sb::emitFailure(f, why);
    Result r;
    Store st;
    sb::Args a;
    std::string request;
    try {
        if (wire) request = wire;
    } catch (...) {
        return sb::emitFailure(f, "note_selection_memory_unavailable");
    }
    if (!parseActionSuffix(request, r.action))
        return sb::emitFailure(f, "note_selection_mode_required");
    if (!sb::parse(request.c_str(), false, a) || a.anyEvents || a.extended || a.spreadRead)
        return sb::emitFailure(f, "explicit_note_ids_required");
    st.s.root = a.root;
    st.s.epoch = ws.scopeEpoch;
    static History hBefore, hAfter;
    const bool haveHistBefore = guardedHistory(hBefore, a.root);
    const auto callsBefore = state.hostCalls;
    const char* err = nullptr;
    auto body = [&] {
        err = snapshot(st, a.part, r.original, a.ids, r.action, true, r.before, r.otherBefore);
        if (err || r.original.changes.empty()) return;
        err = change(st, r);
        if (err) return;
        err = snapshot(st, a.part, r.seen, {}, np::Action::add, false, r.after, r.otherAfter);
        if (err) return;
        r.afterRead = true;
        if (r.seen.before != r.original.wanted || r.before != r.after)
            err = "editor_selection_or_notes_changed";
    };
    if (!H16_GUARD(body, "note_selection")) {
        if (r.entered || state.hostCalls != callsBefore) {
            state.hostFault = true;
            latch("note_selection", "read_chain_guarded_fault_during_host_call");
            wdrop("host_fault");
        }
        err = "editor_note_selection_fault";
    }
    if (err) return sb::emitFailure(f, err, r.entered);
    const bool haveHistAfter = guardedHistory(hAfter, a.root);
    const bool histUnchanged = haveHistBefore && haveHistAfter &&
        hBefore.token == hAfter.token &&
        hBefore.undoCount == hAfter.undoCount &&
        hBefore.redoCount == hAfter.redoCount &&
        saveBoundaryEqual(hBefore, hAfter);
    const auto& selected = r.afterRead ? r.seen.before : r.original.before;
    const bool changed = r.original.before != selected;
    fprintf(f, "\"ok\":true,\"operation\":\"set_midi_note_selection\",\"project_root\":\"%llx\",\"part_id\":\"%llx\","
            "\"submitted\":%s,\"changed\":%s,\"action\":\"%s\",\"add\":%s,\"selection_verified\":true,"
            "\"editor_view_verified\":true,\"active_editor_verified\":true,\"history_unchanged\":%s,"
            "\"project_touched\":false,\"selected_count\":%zu,\"selection_source\":\"key_editor\",\"before_note_ids\":",
            static_cast<unsigned long long>(a.root),
            static_cast<unsigned long long>(st.s.b.primary + 32),
            jb(r.submitted > 0), jb(changed), actionName(r.action), jb(r.action == np::Action::add),
            jb(histUnchanged), selected.size());
    jsonIds(f, r.original.before);
    fputs(",\"selected_note_ids\":", f);
    jsonIds(f, selected);
    if (r.afterRead && r.otherBefore != r.otherAfter) {
        fputs(",\"also_selected_before_non_notes\":", f);
        jsonIds(f, r.otherBefore);
        fputs(",\"also_selected_after_non_notes\":", f);
        jsonIds(f, r.otherAfter);
    }
    fputc('}', f);
}
}}
