// The MixConsole history of the active project, read from memory only. Included by host16_mixer_write.inc.
// Map: results/astra-values/fable-static/mixhistory (MAP.md, map.json; SEAL.json 2026-12-24). After a Cubase update its "relocate"
// recipes and check_map.py give these numbers again. Each object is checked by vtable and class name when it is read; what does not
// match is "not known", and that blocks nothing.
//   [holder global] +0xf8 = the active project = the map's key; [map] = std::map head (0: no history made yet in this session)
//   map node: left +0, parent +8, right +0x10, nil +0x19, key +0x20, value +0x28 (the node ends at 0x30)
//   value = GUndoManager@16: current node +0x90; GActionNode: entry +8, older +0x10, newer +0x18; no stored counts
//   entry = GDeviceAction: change list +0xd0, project +0x110, its node +0xb8, targets +0x38 (count +0x34) = GDeviceChange@16, title +0x30
// 0x5948f88, read before, holds filtered views and exists only after a MixConsole undo or redo. The lookup functions create on a miss
// and are never called.
namespace mixhist {
constexpr uintptr_t kHolderRva = 0x59110d0, kMapRva = 0x5948f70, kActionVtRva = 0x4586040, kChangeVtRva = 0x4585fe0;
constexpr uint32_t kKeyInHolder = 0xf8, kNodeLeft = 0, kNodeParent = 8, kNodeRight = 0x10, kNodeNil = 0x19, kNodeKey = 0x20, kNodeValue = 0x28;
constexpr uint32_t kTargetCount = 0x34, kTargets = 0x38, kBackNode = 0xb8, kChanges = 0xd0, kProject = 0x110;
constexpr unsigned kDeepest = 64;   // 15: bridge_ceiling::kNestingDepth (bridge-collection-ceiling.hpp:15); a balanced map never gets near it
constexpr uint32_t kListNext = 0, kListValue = 0x10, kChangeMade = 0xd8, kTitle = 0x30;
constexpr char kActionClass[] = ".?AVGDeviceAction@MixerHistory@Steinberg@@", kChangeClass[] = ".?AVGDeviceChange@MixerHistory@Steinberg@@";
}
// A wrong address would look like a project without steps. So a zero is "not confirmed" (complete:false) until this process has read one listed step
// at this address with all checks passed; from then on a zero is a zero. No switch and no second build.
static bool mixZeroConfirmed = false;
constexpr unsigned kMaxMixHistories = 1;   // the active project's; other lanes size their rows with this name
struct MixHists {
    uintptr_t key = 0; bool keyed = false; unsigned count = 0, nodes = 0, unknown = 0; char unknownClass[96] = {};
    bool ok = false, walked = false, zero = false, complete = false, constructed = false;   // walked: every link and class was as expected
    const char* why = nullptr; uintptr_t hist[kMaxMixHistories] = {};
    unsigned hiddenUndo = 0, hiddenRedo = 0; uint64_t size = 0, token = 0, layout = 0; uintptr_t valueVtRva = 0;
};
struct MixStep { uintptr_t entry = 0; bool undone = false; };
static wr::History mixHistA[kMaxMixHistories], mixHistB[kMaxMixHistories];
static bool mixActionOk = false, mixChangeOk = false;   // per read: one class check by name, then exact vtable compares
static bool mixClass(uintptr_t vt, uintptr_t rva, const char* cls, uint32_t offset, bool& checked) {
    if (vt != state.base + rva) return false;
    const char* why = nullptr;
    return checked = checked || rc::rttiIs(state.report.image, vt, cls, offset, Reader{}, &why);
}
enum class Shown { Yes, No, Unknown };
// The tab's own filter (GDeviceActionFilter slot 1): a GDeviceAction of this project with at least one change made.
static Shown mixShown(uintptr_t node, uintptr_t entry, uintptr_t project, MixHists& m) {
    using namespace mixhist;
    uintptr_t vt = 0;
    if (!objectAddressOk(entry) || !rdv(entry, vt)) return Shown::Unknown;
    if (!mixClass(vt, kActionVtRva, kActionClass, 0, mixActionOk)) {
        const auto v = vtableAddressOk(vt) ? rc::rttiOfVtable(state.report.image, vt, Reader{}) : decltype(rc::rttiOfVtable(state.report.image, vt, Reader{})){};
        copyName(m.unknownClass, sizeof(m.unknownClass), v.ok ? v.name : "unreadable_class");
        return v.ok && strcmp(v.name, kActionClass) ? Shown::No : Shown::Unknown;
    }
    uintptr_t back = 0, owner = 0, head = 0, at = 0;
    if (!rdv(entry + kBackNode, back) || back != node || !rdv(entry + kProject, owner) || !rdv(entry + kChanges, head) || !head || !rdv(head + kListNext, at)) return Shown::Unknown;
    if (owner != project) return Shown::No;
    uintptr_t mark = at; unsigned power = 1, lam = 0;
    while (at != head) {
        uintptr_t value = 0, made = 0, next = 0;
        if (!at || !rdv(at + kListValue, value) || !value || !rdv(value + kChangeMade, made)) return Shown::Unknown;
        if (made) return Shown::Yes;
        if (!rdv(at + kListNext, next)) return Shown::Unknown;
        if ((at = next) == mark) return Shown::Unknown;   // a cycle that is not the list's own end
        if (++lam == power) { mark = at; power <<= 1; lam = 0; }
    }
    return Shown::No;
}
static uint32_t mixTitles(uintptr_t entry, uint32_t index, wr::Text& t) {   // the titles this entry has; the one asked for
    using namespace mixhist;
    rc::resetInPlace(t); int32_t count = 0; uintptr_t items = 0, item = 0, vt = 0;
    if (!rdv(entry + kTargetCount, count) || count <= 0 || !rdv(entry + kTargets, items) || !items) { t.why = "MixConsole_step_has_no_title"; return 0; }
    if (index >= static_cast<uint32_t>(count) || !rdv(items + 8ull * index, item) || !objectAddressOk(item) || !rdv(item, vt) || !mixClass(vt, kChangeVtRva, kChangeClass, 16, mixChangeOk))
        t.why = "MixConsole_step_title_class_not_known";
    else wr::readFString(item + kTitle, t);
    return static_cast<uint32_t>(count);
}
// One side of the history, nearest step first: older from the current node to the sentinel (entry 0), or newer to the end.
static bool mixWalk(uintptr_t from, uint32_t link, bool undone, MixHists& m, wr::Entry& nearest, uintptr_t* second, unsigned& count, unsigned& hidden, std::vector<MixStep>* steps) {
    uintptr_t at = from, mark = from; unsigned power = 1, lam = 0;
    while (at) {
        uintptr_t entry = 0, next = 0;
        if (!wr::isNode(at) || !rdv(at + wf::kNodeEntry, entry) || !rdv(at + link, next)) return false;
        if (!entry) return !undone;   // the sentinel ends the undo side; a redo entry is never empty
        const Shown shown = mixShown(at, entry, m.key, m);
        if (shown == Shown::Unknown) { ++m.unknown; return false; }
        if (shown == Shown::No) ++hidden;
        else {
            if (!count++) { nearest.node = at; nearest.entry = entry; copyName(nearest.cls, sizeof(nearest.cls), mixhist::kActionClass); mixTitles(entry, 0, nearest.label); }
            else if (second && count == 2) *second = at;   // wr::oneNewStep compares it with the top before
            if (steps) steps->push_back({entry, undone});
        }
        if ((at = next) && at == mark) return false;
        if (++lam == power) { mark = at; power <<= 1; lam = 0; }
    }
    return undone;   // only the redo side ends in an empty link; the undo side ends at its sentinel
}
static void mixHistOnce(wr::History& h, uintptr_t history, MixHists& m, std::vector<MixStep>* steps) {
    rc::resetInPlace(h); wr::nodeVtOk = false; h.history = history;
    if (!wr::wgate(history, "w.history.top(memory)", false) || !wr::wgate(history, "w.history.redoTop(memory)", false) || !wr::wgate(history, "w.history.busy(memory)", false)) {
        h.error = "history_gate_refused"; h.mismatch = true; return;
    }
    uintptr_t current = 0, newer = 0;
    if (!rdv(history + wf::kHistoryBusyCount, h.busyCount) || !rdv(history + wf::kHistoryGroup, h.group) || !rdv(history + wf::kHistoryLastTime, h.lastTime) || !rdv(history + wf::kHistoryCurrent, current)) { h.error = "history_fields_unreadable"; return; }
    h.busy = h.busyCount > 0 || h.group != 0;
    if (current && !wr::isNode(current)) { h.error = "history_current_node_not_a_validated_GActionNode"; return; }
    if (current && !rdv(current + wf::kNodeNewer, newer)) { h.error = "history_links_unreadable"; return; }
    const bool undo = mixWalk(current, wf::kNodeOlder, false, m, h.top, &h.olderNode, h.undoCount, m.hiddenUndo, steps);
    const bool redo = mixWalk(newer, wf::kNodeNewer, true, m, h.redo, nullptr, h.redoCount, m.hiddenRedo, steps);
    h.countsComplete = undo && redo;
    uintptr_t again = 0; uint32_t stamp = 0;
    if (!rdv(history + wf::kHistoryCurrent, again) || current != again || !rdv(history + wf::kHistoryLastTime, stamp) || stamp != h.lastTime) { h.error = "mixconsole_history_changed_during_read"; return; }
    wc::Fnv t; t.add(history); t.add(h.top.node); t.add(h.top.entry); t.add(h.undoCount); t.add(h.redoCount); t.add(h.redo.node); t.add(h.redo.entry); t.add(h.lastTime);
    t.add(h.countsComplete); t.bytes(h.top.label.text, sizeof(h.top.label.text)); t.bytes(h.redo.label.text, sizeof(h.redo.label.text));
    h.token = t.h; h.ok = true; h.error = nullptr;
}
static void readMixHists(MixHists& m, wr::History* hs, std::vector<MixStep>* steps = nullptr) {
    using namespace mixhist;
    rc::resetInPlace(m); rc::resetInPlace(hs[0]); mixActionOk = mixChangeOk = false; if (steps) steps->clear();
    const uintptr_t map = state.base + kMapRva;
    uintptr_t holder = 0, head = 0, at = 0, value = 0, vt = 0; uint64_t size = 0;
    if (!rdv(state.base + kHolderRva, holder) || !holder || !rdv(holder + kKeyInHolder, m.key)) { m.why = "active_project_unreadable"; return; }
    if (!m.key) { m.why = "no_current_project"; return; }
    if (!rdv(map, head) || !rdv(map + 8, size)) { m.why = "mixconsole_history_map_unreadable"; return; }
    if ((size && !head) || (head && (!objectAddressOk(head) || !rdv(head + kNodeParent, at)))) { m.why = "mixconsole_history_map_invalid"; return; }
    m.constructed = head != 0; m.size = size;
    // std::map lookup by key, as Cubase does it. No row under the key: Cubase makes the history with the project's first step.
    while (head && at != head) {
        uint8_t nil = 1; uintptr_t key = 0;
        if (m.nodes >= kDeepest) { m.why = "history_map_deeper_than_memory_safety_ceiling"; return; }   // 15's words
        if (m.nodes++ >= size || !objectAddressOk(at) || !rdv(at + kNodeNil, nil) || nil || !rdv(at + kNodeKey, key)) { m.why = "mixconsole_history_map_invalid_node"; return; }
        if (key == m.key) { m.keyed = true; break; }
        if (!rdv(at + (m.key < key ? kNodeLeft : kNodeRight), at)) { m.why = "mixconsole_history_map_invalid_node"; return; }
    }
    if (m.keyed) {
        if (!rdv(at + kNodeValue, value) || !objectAddressOk(value) || !rdv(value, vt)) { m.why = "mixconsole_history_object_unreadable"; return; }
        m.valueVtRva = vt - state.base;
        if (vt != state.base + wf::kHistoryVtRva) {   // no error: the entries are not read, and the reply names the class
            const auto v = vtableAddressOk(vt) ? rc::rttiOfVtable(state.report.image, vt, Reader{}) : decltype(rc::rttiOfVtable(state.report.image, vt, Reader{})){};
            m.unknown = 1; copyName(m.unknownClass, sizeof(m.unknownClass), v.ok ? v.name : "unreadable_class");
        } else {
            m.hist[0] = value; m.count = 1; mixHistOnce(hs[0], value, m, steps);
            if (!hs[0].ok) { m.why = hs[0].error; return; }
        }
    }
    uintptr_t headAgain = 0, keyAgain = 0; uint64_t sizeAgain = 0;
    if (!rdv(map, headAgain) || headAgain != head || !rdv(map + 8, sizeAgain) || sizeAgain != size || !rdv(holder + kKeyInHolder, keyAgain) || keyAgain != m.key) { m.why = "mixconsole_history_changed_during_read"; return; }
    wc::Fnv layout; layout.add(m.key); layout.add(value); m.layout = layout.h;   // which history, not which step
    wc::Fnv t; t.add(m.layout); if (m.count) t.add(hs[0].token); m.token = t.h;
    m.ok = true; m.walked = !m.unknown && (!m.count || hs[0].countsComplete);
    m.zero = m.walked && !(m.count && (hs[0].undoCount || hs[0].redoCount)); if (m.walked && !m.zero) mixZeroConfirmed = true;
    m.complete = m.walked && (!m.zero || mixZeroConfirmed);
}
static bool guardedMixHists(MixHists& m, wr::History* hs, std::vector<MixStep>* steps = nullptr) {
    bool ok = false;
    auto body = [&] { NativeRegionCacheScope regions; readMixHists(m, hs, steps); ok = m.ok; };
    if (!H16_GUARD(body, "host16_mixer_write_mixhist")) { rc::resetInPlace(m); m.why = "read_chain_guarded_read_fault"; return false; }
    return ok;
}
// One step back or forward. No label: 15 does not ask for one either. Only an undo adds a redo step, and only a redo takes one away
// without clearing the rest; so a step that Cubase had not listed yet and lists while it undoes it (undo count equal) is recognised too.
static bool mixMovement(const MixHists& ma, const wr::History& a, const MixHists& mb, const wr::History& b, bool undo) {
    if (!ma.ok || !mb.ok || !ma.walked || !mb.walked || ma.key != mb.key || !mb.count || (ma.count && ma.hist[0] != mb.hist[0])) return false;
    if (undo) {
        if (!b.redo.entry) return false;
        if (a.undoCount == b.undoCount + 1 && b.redoCount == a.redoCount + 1) return a.top.entry == b.redo.entry;
        return a.undoCount == b.undoCount && b.redoCount == 1 && a.redo.entry != b.redo.entry && a.top.entry == b.top.entry;
    }
    return a.redo.entry && a.redo.entry == b.top.entry && b.undoCount == a.undoCount + 1 && a.redoCount == b.redoCount + 1;
}
// A compare value for the callers that watch this history during their own edit. What cannot be read gives one fixed value: 15 reads it for no
// edit, so "not known" blocks none. An open group is "not known" too. Cubase lists a step only on its idle tick, so a new value can also mean
// that an earlier step was listed meanwhile: report it, judge nothing by it.
static bool mixHistToken(uint64_t& token, bool* known = nullptr) {
    static MixHists m; static wr::History hs[kMaxMixHistories]; const bool ok = guardedMixHists(m, hs);
    token = ok ? m.token : 0; if (known) *known = ok && m.complete && !(m.count && hs[0].busy);
    return true;
}
static constexpr char kOtherMixHistory[] = "history_class_is_not_the_project_History_class_entries_not_read";   // 15's words
static constexpr char kNoMixHistory[] = "no_MixConsole_history_created_yet_in_this_session", kNoMixHistoryHere[] = "no_MixConsole_history_for_this_mixer_yet";
static constexpr char kZeroNotConfirmed[] = "no_MixConsole_step_read_the_History_tab_may_still_list_steps";
static const char* mixHistWhy(const MixHists& m) { return !m.ok ? m.why : m.complete ? nullptr : m.zero ? kZeroNotConfirmed : !m.count ? kOtherMixHistory : "mixconsole_history_incomplete"; }
static void emitMixHists(FILE* f, const MixHists& m, const wr::History* hs, const std::vector<MixStep>* steps = nullptr) {
    if (!m.ok) {   // 15 gives the object also when the read failed
        fputs("{\"ok\":false,\"error\":", f); js(f, m.why);
        fprintf(f, ",\"read\":false,\"complete\":false,\"map_constructed\":%s,\"map_size\":%llu,\"history_found\":false,\"history\":null,\"history_class_is_project_History_class\":false,"
                   "\"top_entry\":null,\"top_entry_label\":null,\"redo_entry\":null,\"redo_entry_label\":null,\"undo_count\":null,\"redo_count\":null,\"note\":", jb(m.constructed), static_cast<unsigned long long>(m.size));
        js(f, m.why); fputc('}', f); return;
    }
    fprintf(f, "{\"ok\":true,\"histories\":%u,\"map_nodes_read\":%u,\"complete\":%s,\"token\":\"%016llx\",\"layout_token\":\"%016llx\",\"map_constructed\":%s,\"note\":", m.count, m.nodes, jb(m.complete), static_cast<unsigned long long>(m.token), static_cast<unsigned long long>(m.layout), jb(m.constructed));
    js(f, !m.complete ? mixHistWhy(m) : m.count ? nullptr : m.constructed ? kNoMixHistoryHere : kNoMixHistory);
    fprintf(f, ",\"lookup_key\":\"%llx\",\"history_under_lookup_key\":%s", static_cast<unsigned long long>(m.key), jb(m.keyed));
    // 15's members (emitTop, mixconsole-history-operation.inc:166-184), same names
    const wr::Entry none, &top = m.count ? hs[0].top : none, &redo = m.count ? hs[0].redo : none;
    auto id = [&](const char* name, uintptr_t v) { fprintf(f, ",\"%s\":", name); if (v) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(v)); else fputs("null", f); };
    auto label = [&](const char* name, const wr::Entry& e) { fprintf(f, ",\"%s\":", name); if (e.entry && e.label.ok) jw(f, e.label.text); else fputs("null", f); };
    fprintf(f, ",\"read\":true,\"map_size\":%llu,\"history_found\":%s", static_cast<unsigned long long>(m.size), jb(m.valueVtRva != 0));
    id("history", m.count ? m.hist[0] : 0); id("history_vtable_rva", m.valueVtRva); fprintf(f, ",\"history_class_is_project_History_class\":%s", jb(m.count != 0));
    id("top_entry", top.entry); label("top_entry_label", top); id("redo_entry", redo.entry); label("redo_entry_label", redo);
    if (m.complete) fprintf(f, ",\"undo_count\":%u,\"redo_count\":%u,\"entries_the_tab_does_not_show\":%u", m.count ? hs[0].undoCount : 0u, m.count ? hs[0].redoCount : 0u, m.hiddenUndo + m.hiddenRedo);
    else fputs(",\"undo_count\":null,\"redo_count\":null", f);
    if (m.zero) fprintf(f, ",\"no_steps_read\":true,\"no_steps_confirmed\":%s,\"entries_not_shown\":%u", jb(mixZeroConfirmed), m.hiddenUndo + m.hiddenRedo);
    if (m.unknownClass[0]) { fputs(",\"other_class\":", f); js(f, m.unknownClass); }
    fputs(",\"items\":[", f); if (m.count) wr::emitHistory(f, hs[0]); fputc(']', f);
    if (steps && m.walked) {   // nearest first on both sides, as the tab lists them; which of several titles the tab prints is not known
        constexpr unsigned kListed = 100; unsigned listed[2] = {}; bool comma = false; static wr::Text t;
        fputs(",\"steps\":[", f);
        for (const MixStep& s : *steps) {
            if (listed[s.undone] == kListed) continue;
            ++listed[s.undone]; if (comma) fputc(',', f); comma = true;
            fprintf(f, "{\"undone\":%s,\"titles\":[", jb(s.undone)); uint32_t n = 1;
            for (uint32_t i = 0; i < n && i < 16; ++i) { n = mixTitles(s.entry, i, t); if (!n) break; if (i) fputc(',', f); if (t.ok) jw(f, t.text); else fputs("null", f); }
            fprintf(f, "],\"changes\":%u}", n);
        }
        fprintf(f, "],\"steps_not_listed\":%u", hs[0].undoCount + hs[0].redoCount - listed[0] - listed[1]);
    }
    fputc('}', f);
}
// Cubase lists a step on its idle tick, after this request: the count before is given, the step itself is for a later read. Never part of ok.
static MixHists mixEffect0; static wr::History mixEffectA[kMaxMixHistories];
static void mixBefore() { guardedMixHists(mixEffect0, mixEffectA); }
static void emitMixEffect(FILE* f) {
    const MixHists& a = mixEffect0; const bool known = a.ok && a.complete;
    fputs(",\"mixconsole_history\":{\"read\":", f); fputs(jb(known), f); fputs(",\"why\":", f); js(f, known ? "Cubase_lists_a_step_after_the_request_read_again_later" : mixHistWhy(a));
    if (known) fprintf(f, ",\"undo_count_before\":%u", a.count ? mixEffectA[0].undoCount : 0u); else fputs(",\"undo_count_before\":null", f);
    fputs(",\"undo_count_after\":null,\"new_top_in_this_reply\":null,\"new_top\":null,\"entry_may_follow_after_this_reply\":true,\"read_with\":\"inspect_mixconsole_history\",\"undo_with\":\"undo_mixconsole_step\"}", f);
}
