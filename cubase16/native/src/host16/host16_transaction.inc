// One tool call or cubase_batch = one undo step, as 15: every write that added exactly one history entry names it (fold_entry), and
// fold_history_entries joins the listed entries into the oldest one. Port of baseline-D156/native/bridge-transaction.inc (standaloneTopBefore,
// standaloneRegister, foldHistoryEntries); the regrouping itself is 15's own host-free file, bridge-undo-fold.hpp, unchanged.
// Included by host16_read_chain.inc after writeDispatch and every module.
#include <new>
#include <string>
#include <unordered_map>
#include <vector>
#include "../bridge-undo-fold.hpp"
#include "host16_transaction_profile.hpp"
static void dispatch(FILE* f, const char* op, bool overflow, const host_profile::HostProfileResolution& host);   // host16_read_chain.inc, below: one item of a batch runs the whole of it
namespace wr { namespace fold16 {
namespace tx = host16_transaction; namespace uf = bridge_undo_fold;

// ── the bridge's own entries. 15 keeps a reference on each; here an entry is known by node, address, predecessor and label (no host call per write) ──
struct Own { uintptr_t root = 0, history = 0, node = 0, older = 0; std::wstring label;
    uint64_t request = 0, epoch = 0, previous = 0, moved = 0, undoMark = 0;
    uint64_t undoHeads = 0, currentHeads = 0;
    uint32_t lastAdd = 0; bool tagged = false, spent = false, dedicated = false;
};
static std::unordered_map<uintptr_t, Own>& own() { static std::unordered_map<uintptr_t, Own> v; return v; }
static uintptr_t entryOf(uintptr_t node) { uintptr_t e = 0; return node && rdv(node + wf::kNodeEntry, e) ? e : 0; }
static const Own* ours(const History& h, uintptr_t node, const Entry& e) {
    const auto it = own().find(e.entry); uintptr_t older = 0;
    return it != own().end() && it->second.epoch == state.scopeEpoch && fullLabel(e) && it->second.root == h.root && it->second.history == h.history && it->second.node == node &&
           rdv(node + wf::kNodeOlder, older) && older == it->second.older && it->second.label == e.label.text ? &it->second : nullptr;
}

// No new host calls or retained objects. Use the existing owner and the original add
// time for an untouched native action, a unique bridge label for a group, or the
// exact link observed in one of our own completed history moves. Not the label alone.
static void bindTop(const History& h, uint64_t previous, bool tagged, uint64_t owner204 = requestIdNow) {
    if (!h.top.entry) return;
    // Discard identities from replaced projects. The handle allocator recycles addresses
    // (observed for deletions and renames in 055–061, same running process).
    static uint64_t registryEpoch = 0;
    if (registryEpoch != state.scopeEpoch) { own().clear(); registryEpoch = state.scopeEpoch; }
    auto& q = own()[h.top.entry];
    q = Own{h.root, h.history, h.top.node, h.olderNode, h.top.label.text};
    q.request = owner204; q.epoch = state.scopeEpoch; q.lastAdd = h.lastTime;
    q.previous = previous; q.tagged = tagged && wcsstr(q.label.c_str(), L" [mcp#") != nullptr;
}
static const Own* trusted(const History& h) {
    if (!h.ok || h.busy || !h.top.entry || h.top.stateValue != 1) return nullptr;
    auto* q = ours(h,h.top.node,h.top);
    if (!q || !q->request || q->epoch != state.scopeEpoch) return nullptr;
    return q->tagged || (q->moved && h.token == q->moved) ||
        (!h.redo.entry && q->lastAdd == h.lastTime && !q->undoMark) ? q : nullptr;
}
// project_history(id) is the same heads-only read as project_history().
 // A witnessed Undo/Redo ties both heads to a specific before/after pair without
 // walking the full stack for the optional request-position read.
static uint64_t headKey(const History& h) {
    wc::Fnv t;
    t.add(h.history); t.add(h.root); t.add(h.impl); t.add(h.lastTime); t.add(h.olderNode);
    for (const auto* e : {&h.top,&h.redo}) {
        t.add(e->entry); t.add(e->node); t.add(e->stateValue);
        t.add(e->label.ok); t.add(e->label.truncated); t.bytes(e->label.text,sizeof(e->label.text));
    }
    return t.h;
}
static HeadOwners headOwners(const History& h) {
    HeadOwners found{};
    if (!tx::open() || !h.ok || h.busy) return found;
    // No fresh history traversal and no token grant. Report only what our
    // registration already knows; the live command decides eligibility.
    auto use = [](const Own* q) { return q->spent ? "consumed" : q->dedicated ? "dedicated" : "registered"; };
    if (h.top.entry && h.top.stateValue == 1) {
        const auto* direct = trusted(h);
        if (direct) {found.undo = direct->request; found.undoUse = use(direct);}
        else if (const auto* prior = ours(h,h.top.node,h.top)) {
            if (prior->currentHeads && prior->currentHeads == headKey(h)) {found.undo = prior->request; found.undoUse = use(prior);}
        }
    }
    if (h.redo.entry && h.redo.stateValue == 2) {
        if (const auto* prior = ours(h,h.redo.node,h.redo)) {
            if (prior->tagged || (prior->undoHeads && prior->undoHeads == headKey(h))) {found.redo = prior->request; found.redoUse = use(prior);}
        }
    }
    return found;
}
static bool registeredStep(const History& h,uint64_t entry,uint64_t owner) {
    if (!tx::open() || bridge_edit::txr().on || !entry || !owner || h.top.entry != entry ||
        !h.countsComplete || !h.undoCount) return false;
    const auto* q = trusted(h);
    return q && !q->spent && !q->dedicated && q->request == owner;
}
static bool spendStep(const TransportMemory&,const void* data) {
    const auto& r = *static_cast<const Registered*>(data);
    // Called after IsEnabled and the last context/history check. Even a lost reply
    // cannot replay this owner through a different stdio client or a later Redo.
    if (!registeredStep(*r.frame,r.entry,r.owner)) return false;
    own().at(r.entry).spent = true;
    return true;
}
static void witnessedStep(const History& before,const History& after,bool undo) {
    if (!tx::open() || !before.token || !after.token) return;
    if (undo) {
        const auto* hit = trusted(before);
        if (!hit) return;
        auto& q = own().at(before.top.entry);
        q.undoMark = after.token; q.moved = 0; q.undoHeads = headKey(after); q.currentHeads = 0;
        const auto* earlier = ours(after,after.top.node,after.top);
        if (q.previous && earlier && earlier->request == q.previous && earlier->epoch == state.scopeEpoch) {
            auto& next = own().at(after.top.entry);
            next.moved = after.token; next.currentHeads = headKey(after);
        }
    } else if (const auto* row = ours(after,after.top.node,after.top)) {
        if (row->epoch != state.scopeEpoch || row->undoMark != before.token) return;
        auto& q = own().at(after.top.entry); q.undoMark = 0; q.moved = after.token;
        q.undoHeads = 0; q.currentHeads = headKey(after);
    }
}

// ── registration around every write ──
static bool lastInput(DWORD& tick) {
#ifdef HOST16_TRANSACTION_TEST_INPUT
    return HOST16_TRANSACTION_TEST_INPUT(tick);
#else
    LASTINPUTINFO li{}; li.cbSize = sizeof li; if (!GetLastInputInfo(&li)) return false; tick = li.dwTime; return true;
#endif
}
static bool heads(History& h) {   // memory only; the caller's gate log stays as it is
    static Registry g; static GateLog kept; kept = gateLog; bool ok = false;
    auto body = [&] { NativeRegionCacheScope regions; if (guardedRegistry(g) && g.activeRoot) readHistoryOnce(h, g.activeRoot, true); ok = h.ok; };
    rc::resetInPlace(h);
    if (!H16_GUARD(body, "host16_fold_heads")) ok = false;
    gateLog = kept; return ok;
}
static void topBefore(Top& t, bool headsOnly204) {
    static History h; if (state.latchedForGood() || state.hostFault || state.processLatched || !heads(h) || h.busy) return;   // 15: only an ungrouped history. A take holds a group open; what appears when it ends is the recording
    t.have = true; t.root = h.root; t.history = h.history; t.node = h.top.node; t.entry = h.top.entry; t.inputKnown = lastInput(t.input);
    t.redo = h.redo.entry;
    if (auto* q = trusted(h)) t.previous = q->request;
    else if (h.redo.entry && !headsOnly204) {
        const auto* prior = ours(h,h.top.node,h.top);
        if (prior && prior->moved) {
            static History checked;
            if (guardedHistory(checked,h.root) && checked.top.node == h.top.node &&
                checked.top.entry == h.top.entry && checked.redo.node == h.redo.node)
                if (const auto* proof = trusted(checked)) t.previous = proof->request;
        }
    }
}
// An async editor command cannot use requestIdNow (a later, unrelated exchange).
// Keep the same ownership rules as registerNew. A missing observation is never
// a reason to send a second command, suppress a note readback, or infer a change.
static const char* finishStrum204(const Top& before, uintptr_t root204, uint64_t request204,
                                  bool single204, uintptr_t& after204) {
    static History h;
    if (!before.have || !root204 || before.root != root204 ||
        state.latchedForGood() || state.hostFault || state.processLatched ||
        !heads(h) || h.busy || h.root != before.root || h.history != before.history)
        return "unavailable";
    after204 = h.top.entry;
    if (h.top.node == before.node && h.top.entry == before.entry && h.redo.entry == before.redo)
        return "same_head";
    DWORD now204 = 0;
    if (!single204 || !request204 || !tx::open() || bridge_edit::txr().on ||
        !h.top.entry || h.redo.entry || h.top.entry == before.entry || h.top.node == before.node ||
        h.olderNode != before.node || entryOf(h.olderNode) != before.entry ||
        h.top.entry == before.redo || trusted(h) || !fullLabel(h.top) || h.top.stateValue != 1 ||
        !before.inputKnown || !lastInput(now204) || now204 != before.input)
        return "changed_unattributed";
    bindTop(h,before.previous,false,request204);
    return "registered";
}
// V200 WatchSubmit, bound to the 16 submitter's own serialised label and verified effect.
// The outer dispatch owns a request id, each batch item owns its own id, and 16's
// internal labels carry a PID and serial, not that request id. Never parse a prefix.
// Take value copies only, from the already checked one-step result. No extra history walk.
struct Submit222 {
    uint64_t request = 0, epoch = 0;
    uintptr_t root = 0, history = 0, impl = 0, prevNode = 0, prevEntry = 0;
    uintptr_t node = 0, entry = 0;
    uint32_t lastTime = 0;
    bool seen = false, delayed224 = false;
    wchar_t label[96]{};
    bool deferredEntry224(const History& h) const {
        return seen && delayed224 && !entry && request && request==requestIdNow &&
            epoch==state.scopeEpoch && h.ok && !h.busy && !h.redo.entry && h.root==root &&
            h.impl==impl && h.history==history && h.olderNode==prevNode && h.top.entry &&
            h.top.entry!=prevEntry && h.top.node!=prevNode && h.top.stateValue==1 &&
            fullLabel(h.top) && sameLabel(h.top,label);
    }
    bool matches(const History& h) const {
        return seen && request && request==requestIdNow && epoch==state.scopeEpoch &&
            h.ok && !h.busy && !h.redo.entry && h.root==root && h.impl==impl &&
            h.history==history && h.lastTime==lastTime && h.olderNode==prevNode &&
            entry && h.top.entry==entry && h.top.node==node && h.top.stateValue==1 &&
            fullLabel(h.top) && sameLabel(h.top,label);
    }
};
static thread_local Submit222 currentSubmit222{};
struct WatchSubmit222 {
    Submit222 saved;
    explicit WatchSubmit222(const Top& before) : saved(currentSubmit222) {
        currentSubmit222 = {};
        if (!before.have || !requestIdNow) return;
        auto& s=currentSubmit222;
        s.request=requestIdNow; s.epoch=state.scopeEpoch;
        s.root=before.root; s.history=before.history;
        s.prevNode=before.node; s.prevEntry=before.entry;
    }
    ~WatchSubmit222() { currentSubmit222=saved; }
    WatchSubmit222(const WatchSubmit222&)=delete;
    WatchSubmit222& operator=(const WatchSubmit222&)=delete;
};
static void confirmSubmit222(const History& a,const History& b,const wchar_t* label,bool verified,bool late224) {
    auto& s=currentSubmit222;
    if (!s.request) return;
    // One unambiguous submission. A second submission cannot rehabilitate the first.
    if (s.seen) { s.entry=0; s.delayed224=false; return; }
    s.seen=true;
    if (late224 && !verified && !b.ok && a.ok && !a.busy && a.impl && label && *label &&
        s.request==requestIdNow && s.epoch==state.scopeEpoch && a.root==s.root && a.history==s.history &&
        a.top.node==s.prevNode && a.top.entry==s.prevEntry && wcslen(label)<96) {
        s.impl=a.impl; s.delayed224=true; wcscpy_s(s.label,label);
        return;
    }
    if (!verified || !label || !*label || s.request!=requestIdNow || s.epoch!=state.scopeEpoch ||
        a.root!=s.root || a.history!=s.history || a.top.node!=s.prevNode || a.top.entry!=s.prevEntry ||
        b.root!=s.root || b.history!=s.history || b.impl!=a.impl || b.olderNode!=s.prevNode ||
        !b.ok || b.busy || b.redo.entry || !fullLabel(b.top) || b.top.stateValue!=1 ||
        !sameLabel(b.top,label) || wcslen(label)>=96) return;
    s.impl=b.impl; s.node=b.top.node; s.entry=b.top.entry; s.lastTime=b.lastTime;
    wcscpy_s(s.label,label);
}

// Every handler ends its reply with the closing brace of the object.
static void append(FILE* f, const char* members) { if (!fflush(f) && !fseek(f, -1, SEEK_END)) { fputs(members, f); fputc('}', f); } }
static void registerNew(FILE* f, const Top& before) {
    static History h;
    if (!before.have || state.latchedForGood() || state.hostFault || state.processLatched || !heads(h) || h.busy || h.root != before.root || h.history != before.history) return;
    if (!h.top.entry || (h.top.node == before.node && h.top.entry == before.entry)) return;
    if (h.olderNode != before.node || entryOf(h.olderNode) != before.entry)
        return append(f, ",\"fold_entry\":null,\"fold_entry_note\":\"more than one History entry or an unreadable stack: not registered for fold\"");
    if ((before.command && h.top.entry == before.redo) || trusted(h)) return;   // a command can redo a manual edit too
    const bool witnessed=currentSubmit222.matches(h);
    const bool delayed224=currentSubmit222.deferredEntry224(h);
    if (currentSubmit222.seen && !witnessed && !delayed224 && fullLabel(h.top) && h.top.stateValue==1)
        return append(f, ",\"fold_entry\":null,\"fold_entry_note\":\"the submitted edit was unverified or its History entry changed before registration\"");
    DWORD now = 0;
    if (!witnessed && (!before.inputKnown || !lastInput(now) || now != before.input))
        return append(f, ",\"fold_entry\":null,\"fold_entry_note\":\"user input reached Windows while the op ran (or could not be read): the new History entry may be a hand edit, not registered for fold\",\"fold_input_check_note\":\"only keyboard and mouse input is seen (GetLastInputInfo); an entry made from a MIDI controller, remote device or MIDI learn is not detected\"");
    if (!fullLabel(h.top) || h.top.stateValue != 1)
        return append(f, ",\"fold_entry\":null,\"fold_entry_note\":\"the new History entry is not a stock foldable entry\"");
    bindTop(h,before.previous,false); own().at(h.top.entry).dedicated = before.dedicated;
    char m[330];
    if (delayed224) {
        snprintf(m,sizeof m,",\"fold_entry\":\"%llx\",\"fold_entry_registered\":true,\"fold_owners_v1\":true,\"fold_history_only\":true,\"fold_input_check_note\":\"same input clock and exact new History label; Part result still unknown\"",
                 static_cast<unsigned long long>(h.top.entry));
        return append(f,m);
    }
    if (witnessed) {
        snprintf(m, sizeof m, ",\"fold_entry\":\"%llx\",\"fold_entry_registered\":true,\"fold_owners_v1\":true,\"fold_submit_witness\":true",
                 static_cast<unsigned long long>(h.top.entry));
        return append(f,m);
    }
    snprintf(m, sizeof m, ",\"fold_entry\":\"%llx\",\"fold_entry_registered\":true,\"fold_owners_v1\":true,\"fold_input_check_note\":\"no keyboard or mouse input was seen while the op ran; MIDI controller, remote device or MIDI-learn input is not visible to this check\"", static_cast<unsigned long long>(h.top.entry));
    append(f, m);
}

// ── host primitives for uf::finish ──
static bool faulted = false; static unsigned long long callsBefore = 0; static uintptr_t root = 0;
template <class Body> static bool guarded(Body body, const char* step) {
    if (faulted) return false;
    if (H16_GUARD(body, step)) return true;
    faulted = true; state.hostFault = true; latch("history_fold", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault"); return false;
}
static uintptr_t slotOf(void* object, tx::Slot i) {
    const auto& t = tx::kSlots[i]; uintptr_t a = 0; const uintptr_t o = reinterpret_cast<uintptr_t>(object);
    guarded([&] { NativeRegionCacheScope regions; if (objectAddressOk(o) && cg::check(state.report.image, state.base, o, &t, true, Reader{}).ok) a = state.base + t.targetRva; }, "host16_fold_gate");
    return a;
}
static uintptr_t fixedOf(tx::Fixed i) {
    host16::fixed::FixedResult r;
    guarded([&] { NativeRegionCacheScope regions; r = host16::fixed::check(state.base, &tx::kFixed[i], [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{}); }, "host16_fold_gate");
    return r.ok || (r.bodyOk && tx::testOpen()) ? state.base + tx::kFixed[i].rva : 0;
}
template <class F, class... A> static bool call(uintptr_t target, const char* step, A... a) {
    return target && guarded([&] { wcall(); reinterpret_cast<F>(callAddress(target))(a...); }, step);
}
static uintptr_t num(const void* p) { return reinterpret_cast<uintptr_t>(p); }
static bool hSame(const uf::Session& s) { static History h; return heads(h) && h.root == root && h.history == num(s.history); }
static unsigned hPending() { return ai::readPending() ? 1u : 0u; }
static bool hInhibited(void*) { static History h; return !heads(h) || h.busy; }
static void* hNode(void* h) { uintptr_t n = 0; return rdv(num(h) + wf::kHistoryCurrent, n) ? reinterpret_cast<void*>(n) : nullptr; }
static void* hOlder(void* n) { uintptr_t o = 0; return rdv(num(n) + wf::kNodeOlder, o) ? reinterpret_cast<void*>(o) : nullptr; }
static void* hEntry(void* n) { uintptr_t e = 0; return reinterpret_cast<void*>(rdv(num(n) + wf::kNodeEntry, e) ? e : uintptr_t(1)); }
static void* hTop(void* h) { void* n = hNode(h); return n ? hEntry(n) : nullptr; }
static bool hFoldable(void* e) { uint32_t s = 0; return slotOf(e, tx::AddRef) && slotOf(e, tx::Release) && rdv(num(e) + wf::kEntryState, s) && s == 1; }
static bool hRetain(void* e) { return call<uint32_t (*)(void*)>(slotOf(e, tx::AddRef), "host16_fold_retain", e); }
static void hRelease(void* e) { call<uint32_t (*)(void*)>(slotOf(e, tx::Release), "host16_fold_release", e); }
static bool hMove(void* into, void* from) { return call<bool (*)(void*, void*)>(fixedOf(tx::Move), "host16_fold_move", into, from); }
static bool hLabel(void* e, const wchar_t* t) { return call<void (*)(void*, const wchar_t*)>(fixedOf(tx::Label), "host16_fold_label", e, t); }
static bool hRemove(void* h, void* e) {
    const uintptr_t t = slotOf(h, tx::Remove); bool r = false;
    return t && guarded([&] { wcall(); r = reinterpret_cast<bool (*)(void*, void*)>(callAddress(t))(h, e); }, "host16_fold_remove") && r;
}
static bool hLabelled(void* e, const wchar_t* t) { static Text x; bool ok = false; guarded([&] { NativeRegionCacheScope regions; ok = readFString(num(e) + wf::kEntryLabel, x) && !x.truncated && !wcscmp(x.text, t); }, "host16_fold_label_read"); return ok; }
static const uf::Host& host() {
    static const uf::Host h{nullptr, nullptr, hSame, hPending, hInhibited, hTop, hNode, hOlder, hEntry, hFoldable, hRetain, hRelease, hMove, hLabel, hRemove, hLabelled, nullptr, nullptr};
    return h;
}

// ── fold_history_entries:entries=<hex,hex,...>[:label=<hex utf8>] ──
static void blocking(FILE* f) {   // the kinds that keep a receipt open, by the family that has to retain or undo it
    fputs("\"fold_blocking_receipts\":[", f); bool any = false;
    auto one = [&](bool on, const char* kind, unsigned long long id = 0) { if (on) { fprintf(f, "%s{\"kind\":\"%s\",\"receipt\":\"%llu\"}", any ? "," : "", kind, id); any = true; } };
    one(rr.pending, "track_rename"); one(aw::receipt16.valid, "channel_automation", aw::receipt16.serial); one(aw::pendingLane(), "channel_automation_lane");
    one(pr::rip::pending, "render_in_place"); if (!any) one(ai::readPending(), "other_family"); fputs("],", f);
}
static void refuse(FILE* f, const char* why, const char* resolver = nullptr) {
    ++ws.refusals; fputs("\"folded\":false,\"history_command_called\":false,\"executed\":false,\"write_attempted\":false,", f); blocking(f);
    if (resolver) { fputs("\"live_observation_that_resolves_it\":", f); js(f, resolver); fputc(',', f); }
    fprintf(f, "\"host_calls_this_request\":%llu,\"ok\":false,\"error\":", state.hostCalls - callsBefore); js(f, why); fputc('}', f);
}
static int nibble(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static bool labelText(const char* p, const char* end, std::wstring& out) {
    std::string raw; if ((end - p) % 2 || p == end) return false;
    for (; p < end; p += 2) {
        const int a = nibble(p[0]), b = nibble(p[1]); if (a < 0 || b < 0) return false;
        const unsigned char c = static_cast<unsigned char>(a * 16 + b); if (c < 0x20 || c == 0x7f || c == '"' || c == '\\') return false;
        raw.push_back(static_cast<char>(c));
    }
    if (raw.find("[mcp#") != std::string::npos) return false;   // the bridge's own token
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), nullptr, 0); if (n <= 0 || n > 200) return false;
    out.assign(static_cast<size_t>(n), L'\0'); MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), &out[0], n); return true;
}
static std::wstring labelToken() {
    static const unsigned nonce = static_cast<unsigned>((GetTickCount64() >> 4) ^ GetCurrentProcessId()) & 0xffffu; static unsigned long long seq = 0;
    wchar_t t[48]{}; swprintf_s(t, L" [mcp#%04x.%llu]", nonce, ++seq); return t;
}
static void serve(FILE* f, const char* op) {
    callsBefore = state.hostCalls; faulted = false; wcheck();
    if (bridge_edit::txr().on) return refuse(f, "fold_history_entries_refused_inside_transaction_send_it_alone");
    if (!tx::open()) return refuse(f, tx::kClosed, tx::kResolver);
    const char* arg = strchr(op, ':');
    if (!arg || strncmp(arg, ":entries=", 9)) return refuse(f, "fold_history_entries_entries_hex_list_required");
    const char* list = arg + 9; const char* end = strchr(list, ':'); std::wstring label;
    if (!end) end = list + strlen(list);
    else if (strncmp(end, ":label=", 7) || strchr(end + 1, ':') || !labelText(end + 7, end + strlen(end), label)) return refuse(f, "fold_history_entries_only_label_hex_utf8_1_to_200_printable_chars");
    // 15-style plain hexadecimal entries remain valid. New clients bind each
    // address to the original registration, even after undo and address reuse.
    std::vector<uintptr_t> want; std::unordered_map<uintptr_t, uint64_t> listed;
    bool taggedList = false;
    auto readId = [](const char* p, const char* end, uint64_t& value) {
        if (end <= p || end-p > 16) return false;
        value = 0;
        for (; p < end; ++p) {
            const int d = nibble(*p);
            if (d < 0) return false;
            value = (value << 4) | static_cast<unsigned>(d);
        }
        return value != 0;
    };
    for (const char* p = list; p < end;) {
        const char* comma = static_cast<const char*>(memchr(p, ',', static_cast<size_t>(end - p))); const char* stop = comma ? comma : end;
        const char* at = static_cast<const char*>(memchr(p,'@',static_cast<size_t>(stop-p)));
        uint64_t e = 0, rid = 0;
        if (!readId(p,at ? at : stop,e)) return refuse(f, "fold_history_entries_entry_ids_hex");
        if (want.empty()) taggedList = (at != nullptr);
        if (taggedList != (at != nullptr) || (at && !readId(at+1,stop,rid)))
            return refuse(f, "fold_history_entry_owner_required_for_each_listed_step");
        if (!listed.emplace(e, rid).second) return refuse(f, "fold_history_entries_duplicate_entry_id");
        want.push_back(e); if (!comma) break; p = comma + 1;
    }
    if (want.empty()) return refuse(f, "fold_history_entries_entries_hex_list_required");
    wchar_t steps[64]{}; swprintf_s(steps, L"MCP batch (%zu steps)", want.size());
    if (label.empty()) label = steps;
    label += labelToken();
    if (const char* b = hostCallRefusal()) return refuse(f, b);
    if (const char* b = hostBusyReason()) return wbusy(f, b);
    static Registry g; static History h0, h1;
    if (!guardedRegistry(g) || !g.activeRoot) return refuse(f, "no_current_project");
    root = g.activeRoot;
    if (!guardedHistory(h0, root)) return refuse(f, h0.error ? h0.error : "project_history_unavailable");
    if (h0.busy) return refuse(f, "history_inhibited_or_grouped_at_open");
    if (!h0.countsComplete) return refuse(f, "undo_stack_not_readable");
    const auto* activeOwner = trusted(h0);
    uint64_t expectedOwner = activeOwner ? activeOwner->request : 0;
    std::vector<uintptr_t> top; uintptr_t node = h0.top.node; size_t bad = 0; bool badListed = false, badOurs = false, readable = true;
    guarded([&] {
        NativeRegionCacheScope regions; static Entry e; nodeVtOk = false;
        for (size_t k = 0; k < want.size() && node; ++k) {
            if (!isNode(node)) { readable = false; return; }
            readEntry(node, e); if (!e.entry) return;
            top.push_back(e.entry);
            if (!bad) {
                const auto item = listed.find(e.entry);
                const bool in = item != listed.end();
                const auto* row = ours(h0,node,e);
                // No inference from adjacent addresses. Every newer step must have
                // witnessed this exact predecessor when that newer edit began.
                const bool mine = row && expectedOwner && row->request == expectedOwner &&
                    (!in || !taggedList || item->second == expectedOwner);
                if (!in || !mine) { bad = k + 1; badListed = in; badOurs = mine; }
                expectedOwner = mine ? row->previous : 0;
            }
            if (!rdv(node + wf::kNodeOlder, node)) { readable = false; return; }
        }
    }, "host16_fold_stack");
    if (faulted || !readable) return refuse(f, "undo_stack_not_readable");
    if (top.size() != want.size()) return refuse(f, "fewer_entries_on_the_undo_stack_than_listed");
    if (bad) {
        fprintf(f, "\"blocking_position_from_top\":%zu,\"blocking_entry\":\"%llx\",\"blocking_entry_listed\":%s,\"blocking_entry_is_ours\":%s,", bad, static_cast<unsigned long long>(top[bad - 1]), jb(badListed), jb(badOurs));
        return refuse(f, "top_entry_is_not_one_of_this_bridges_listed_transaction_entries_never_folds_user_entries");
    }
    if (top.size() == 1) {
        fprintf(f, "\"ok\":true,\"folded\":false,\"history_command_called\":false,\"host_calls_this_request\":0,\"entries_before\":%u,\"entries_after\":%u,\"resulting_entry\":\"%llx\",\"note\":\"one entry: nothing to fold\"}", h0.undoCount, h0.undoCount, static_cast<unsigned long long>(top[0]));
        return;
    }
    const uint64_t priorRequest = own().at(top.back()).previous;
    uf::Session range; range.history = reinterpret_cast<void*>(h0.history); range.preTop = reinterpret_cast<void*>(entryOf(node)); range.bracketable = true;
    if (!fixedOf(tx::Label) || !fixedOf(tx::Move) || !slotOf(range.history, tx::Remove)) range.openError = "unsupported_history_fold_profile", range.bracketable = false;
    wuse();
    const uf::Outcome o = uf::finish(host(), range, true, label.c_str());
    const uintptr_t keep = top.back(); const bool hostRan = state.hostCalls != callsBefore, done = o.verified && !faulted;
    const bool counted = !faulted && guardedHistory(h1, root) && h1.countsComplete;
    if (!faulted && o.folded) {
        for (size_t k = 0; k + 1 < top.size(); ++k) own().erase(top[k]);
        if (done && counted && h1.top.entry == keep && fullLabel(h1.top)) { bindTop(h1,priorRequest,true); noteOwned(h1); }
        else own().erase(keep);
    }
    fprintf(f, "\"ok\":%s,\"folded\":%s,\"history_command_called\":%s,\"verified\":%s,\"executed\":%s,\"write_attempted\":%s,\"host_calls_this_request\":%llu,\"entries_listed\":%zu,\"entries_before\":%u,\"entries_after\":",
            jb(done), jb(o.folded), jb(o.folded), jb(o.verified), jb(hostRan), jb(hostRan), state.hostCalls - callsBefore, top.size(), h0.undoCount);
    if (counted) fprintf(f, "%u", h1.undoCount); else fputs("null", f);
    fputs(",\"resulting_entry\":", f); if (done) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(keep)); else fputs("null", f);
    fputs(",\"label\":", f); jw(f, label.c_str());
    fprintf(f, ",\"removed_entries\":%zu,\"emptied_entries_left\":%zu,\"undo_route\":\"one_Cubase_Undo_reverts_the_whole_batch\",", o.removed, o.emptyLeft);
    if (o.folded && h0.savedTop == keep) fputs("\"saved_inside_batch_note\":\"the project was saved after the first step of this batch; Cubase compares the top history entry with the saved one, so it may show the project as unchanged until the next edit: save again\",", f);
    if (!faulted) blocking(f);
    fputs("\"error\":", f); js(f, faulted ? "host_fault_state_unknown" : o.error); fputc('}', f);
}

#include "host16_batch.inc"   // read_batch, transaction, apply_to_set
#include "host16_reply_members.inc"   // "recording":true, the member 15's request wrapper adds

// 15's readOnlyOp: only a write is watched.
static bool reads(const char* op) { for (const char* p : {"inspect_", "read_", "preview_", "plan_", "list_", "set_write_level", "prepare_master_loudness:", "native_clipboard_copy", "native_clipboard_inspect", "native_clipboard_clear"}) if (!strncmp(op, p, strlen(p))) return true; return false; }
// These operations submit a uniquely labelled History entry or none. Do not let
// a refusal, an early return or a failed check claim a concurrent human edit,
// even when the system input tick stayed unchanged (remote control).
static bool mustWitness312(const char* op, size_t n) {
    for (const char* id : {"create_tracks", "remove_tracks_any", "edit_track_versions", "duplicate_selected_tracks", "create_selected_tracks_new_folder",
            "set_project_track_color", "rename_track_by_ref", "reorder_project_tracks", "move_tracks_to_folder",
            "edit_project_chords", "edit_midi_lyrics", "edit_arranger_sections", "edit_arranger_chain", "create_marker", "edit_marker", "delete_marker", "delete_midi_parts", "move_midi_parts_by_delta",
            "edit_midi_part_geometry", "size_midi_parts_moves_contents", "slip_midi_parts_by_delta",
            "stretch_midi_part_content", "split_midi_part", "glue_midi_parts", "apply_16_midi_edit", "create_midi_part",
            "replace_audio_clip", "native_copy_paste_events", "native_to_real_copy", "native_clipboard_paste",
            "set_midi_note_selection", "edit_transpose_settings", "edit_length_settings", "edit_scale_settings"})
        if (strlen(id)==n && !memcmp(op,id,n)) return true;
    return false;
}
static void dispatchOne(FILE* f, const char* op, size_t n) {
    if (n == 20 && tx::owns(op, n) && !strncmp(op, "fold", 4)) return serve(f, op);
    if (tx::owns(op, n)) return batch16::serve(f, op, n);
    const bool editorStrum204 = !strncmp(op,"dispatch_command:MIDI|",sizeof("dispatch_command:MIDI|")-1) &&
        (strstr(op,":strum_editor=") || strstr(op,":strum_trial="));
    Top before; const bool watch = !editorStrum204 && tx::open() && !reads(op) && !bridge_edit::txr().on;   // 15 standaloneFoldCandidate: not inside a transaction
    if (watch) {
        topBefore(before);
        auto is = [&](const char* id) { return strlen(id) == n && !memcmp(op,id,n); };
        before.command = is("execute_16_command");
        before.dedicated = is("apply_16_midi_edit") || is("create_tracks") || is("remove_tracks_any") ||
            (before.command && strstr(op,":category=AddTrack") && strstr(op,":name=Chord"));
    }
    WatchSubmit222 submission(before);
    writeDispatch(f, op, n);
    // A pre-submit refusal is not a host command. Do not claim a concurrent human edit.
    if (watch && !currentSubmit222.seen &&
        !strncmp(op,"apply_16_note_expression_",sizeof("apply_16_note_expression_")-1)) return;
    if (watch && !currentSubmit222.seen && mustWitness312(op,n)) return;
    if (watch) registerNew(f, before);
}
static void dispatch(FILE* f, const char* op, size_t n) {
    const bool taking = !reads(op) && recordingNow();
    Retain retain(op, n);
    dispatchOne(f, retain.op, n);
    retain.finish(f);
    if (taking) sayRecording(f);
}
}}  // namespace wr::fold16
