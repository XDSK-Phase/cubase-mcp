// Instrument preset state: capture, apply, inspect, restore, settle (15: instrument-preset-state-operation.inc).
// Included after the insert preset module. The receipt, its phases, the archive files and every decision are 15's own code
// (instrument-preset-state-core.hpp, instrument-preset-state-archive.hpp, unchanged). This file supplies what differs on 16:
// how the instrument is found, the SDK calls through the guarded call path, and the two host notifications.
//
// Wire: that of 15, with track_id=<epoch>-<serial> where 15 has track_ref=<hex>. The reply members are those of 15.
// The interfaces are taken for one request and given back. 15 keeps them with the receipt; here the receipt keeps the identity
// (instrument node, component, controller, class) and every action compares it.
//
// Refusals and their 15 source (N = baseline-D156/native/instrument-preset-state-operation.inc, C = instrument-preset-state-core.hpp,
// R = instrument-state-reader-core.hpp): docs/refusals.json.
namespace pp {
namespace inststate {
namespace is = host16_instrument_state;
namespace ips = instrument_preset_state;
namespace lc = host16_plugin_load_core;
namespace abi = host16_preset;
using ips::Bytes; using ips::Frame; using ips::Outcome; using ips::Pair; using ips::Receipt;
constexpr char kOp[] = "instrument_preset_state", kLook[] = "inspect_instrument_component";
struct Notice { bool called = false, accepted = false, unknown = false; int32_t result = -1; std::string error; };
struct Owned {
    Receipt core;
    uintptr_t channelEpoch = 0, slotController = 0;
    bool dirtyRequired = false; unsigned dirtySequence = 0;
    Notice dirty, refresh;
    std::unique_ptr<ips::DurableArchive> archive;
};
static std::unique_ptr<Owned>& owned() { static auto* p = new std::unique_ptr<Owned>; return *p; }
static uint64_t nextSerial = 1;
static bool pending() { return owned() != nullptr; }
static void clear() { owned().reset(); is::receiptOpen = false; is::receiptRoot = 0; }
static std::string hash(const Bytes& b) { char out[65]{}; return abi::digest(b, out) ? out : ""; }
static std::string witness(const Frame& v) {   // N witness()
    if (!v.state.complete) return {};
    const std::string comp = hash(v.state.comp), cont = v.state.cont.empty() ? std::string("-") : hash(v.state.cont);
    if (!ips::validHash(comp) || (cont != "-" && !ips::validHash(cont))) return {};
    const std::string pair = comp + ":" + cont;
    return hash(Bytes(pair.begin(), pair.end()));
}

// ── request ──
struct Ask { std::string action, sha; std::wstring path, archive; unsigned pid = 0, serial = 0; uintptr_t root = 0, epoch = 0, ownerNode = 0, ownerController = 0; uint64_t receipt = 0; bool keep = false; };
static bool decodePath(lc::Text text, std::wstring& out) {   // N decodePath(): UTF-16 code units, high byte first
    out.clear();
    if (text == "-") return true;
    if (text.empty() || text.size() > 4096 || text.size() % 4) return false;
    for (size_t i = 0; i < text.size(); i += 4) {
        unsigned v = 0;
        for (size_t k = i; k < i + 4; ++k) { const int d = lc::ClassID::digit(text[k]); if (d < 0 || (text[k] >= 'A' && text[k] <= 'F')) return false; v = v * 16 + static_cast<unsigned>(d); }
        if (!v) return false;
        out.push_back(static_cast<wchar_t>(v));
    }
    return out.size() > 3 && out[1] == L':' && (out[2] == L'\\' || out[2] == L'/');
}
static bool scope(lc::Text& text, Ask& a) {
    using p0_insert_preset::consume; lc::Text v;
    if (!consume(text, "expected_pid=", v) || !lc::number(v, a.pid) || !consume(text, "expected_root=", v) || !lc::number(v, a.root, 16) || !consume(text, "track_id=", v)) return false;
    const auto dash = v.find('-');
    return dash != v.npos && lc::number(v.substr(0, dash), a.epoch, 16) && lc::number(v.substr(dash + 1), a.serial) && a.serial;
}
static const char* parse(lc::Text text, Ask& a) {
    using p0_insert_preset::consume; lc::Text v, path, archive;
    if (text.empty() || text.back() == ':' || !consume(text, "action=", v)) return "closed_Instrument_state_action_required";
    a.action.assign(v);
    if (!scope(text, a)) return "closed_Instrument_state_action_required";
    if (text.substr(0,11)=="owner_node=") {
        if (a.action!="capture" || !consume(text,"owner_node=",v) || !lc::number(v,a.ownerNode,16) || !a.ownerNode ||
            !consume(text,"owner_controller=",v) || !lc::number(v,a.ownerController,16) || !a.ownerController)
            return "exact_capture_instrument_owner_required";
    }
    if (!consume(text, "receipt=", v) || !lc::number(v, a.receipt) || !consume(text, "path_hex=", path) || !consume(text, "file_sha256=", v)) return "closed_Instrument_state_action_required";
    a.sha.assign(v);
    if (!consume(text, "archive_hex=", archive) || !consume(text, "keep=", v) || (v != "0" && v != "1") || !text.empty()) return "closed_Instrument_state_action_required";
    a.keep = v == "1";
    static constexpr const char* kActions[] = {"capture", "apply", "apply_dirty", "probe_dirty", "inspect", "restore", "settle", "rebaseline", "settle_seen"};
    bool known = false; for (const char* k : kActions) known = known || a.action == k;
    if (!known) return "unknown_Instrument_state_action";
    if (!decodePath(path, a.path) || !decodePath(archive, a.archive)) return "canonical_absolute_path_hex_required";
    const bool capture = a.action == "capture", apply = a.action == "apply" || a.action == "apply_dirty";
    if (capture ? a.archive.empty() || !a.path.empty() : apply ? a.path.empty() || !a.archive.empty() : !a.path.empty() || !a.archive.empty()) return "mode_specific_Instrument_state_paths_required";
    return nullptr;
}
static bool readPreset(const std::wstring& path, const std::string& expected, ips::Preset& out, std::string& error) {   // N readPreset()
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { error = "immutable_local_preset_open_failed"; return false; }
    struct Close { HANDLE h; ~Close() { CloseHandle(h); } } close{h};
    LARGE_INTEGER n{};
    if (!GetFileSizeEx(h, &n) || n.QuadPart < 48 || n.QuadPart > 64 * 1024 * 1024) { error = "bounded_preset_file_required"; return false; }
    Bytes bytes(static_cast<size_t>(n.QuadPart)); DWORD done = 0;
    if (!ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &done, nullptr) || done != bytes.size()) { error = "complete_preset_read_required"; return false; }
    const std::string actual = hash(bytes);
    if (expected.size() != 64 || actual != expected) { error = "exact_original_preset_file_SHA256_required"; return false; }
    if (!ips::parseContainer(bytes, out, error)) return false;
    out.fileSha256 = actual; return true;
}

// ── one instrument, for one request ──
struct Target {
    pv::Query q; synth_observation::Frame seen; lc::Binding bound; Node node{};
    TransportMemory t0{}, t1{}; wr::History h0{}, h1{};
    bool recording = false;
};
static Target& target() { static Target* p; if (!p) p = new Target(); return *p; }
static bool taking(const TransportMemory& t) { return t.recording.read && t.recording.value; }
// The same project, instrument and class. Capturing a plug-in does not consume the project cursor.
// While a take runs the history belongs to the take (bridge-edit-ambient.hpp) and is not compared.
static const char* unchanged(Target& x) {
    const uintptr_t root = x.q.wire.guard.root;
    if (!guardedTransportMemory(x.t1, root) || !x.t1.playing.read || !x.t0.playing.read) return "transport_unreadable_for_Instrument_state_diagnostic";
    if (!wr::guardedHistory(x.h1, root) || wr::userBusy(&x.t1, &x.h1, wr::Take::Serve) || (!taking(x.t0) && !taking(x.t1) && x.h1.token != x.h0.token)) return "before_read_owner_tree_Mixer_history_transport_changed";
    const char* why = nullptr;
    auto look = [&] {
        NativeRegionCacheScope regions; lc::Binding now{}; now.channel = x.bound.channel;
        why = pl::instanceBinding(x.bound.channel, now);
        if (!why && !now.same(x.bound)) why = "before_read_owner_tree_Mixer_history_transport_changed";
    };
    return H16_GUARD(look, "host16_instrument_state_binding") ? why : "read_chain_guarded_read_fault";
}
// The open result of the load that brought this very instrument: 15 lets a preset follow it (N:73-83: same project, channel and class).
static unsigned long long ownLoad(const Ask& a, const Target& x) {
    namespace sel = pl::select; const auto& p = sel::pending;
    return host16_plugin_select::receiptOpen && p.action == sel::Action::Load && p.scope.instrument && p.scope.root == a.root && p.scope.epoch == a.epoch &&
           p.scope.pid == a.pid && p.scope.serial == a.serial && p.cid == x.bound.cid &&
           p.slot && p.slot == x.bound.slot && p.loaded(x.bound) ? p.request : 0;
}
static bool peers(unsigned long long load) {   // every other open result
    bool& loading = host16_plugin_select::receiptOpen; const bool mine = is::receiptOpen, was = loading;
    is::receiptOpen = false; if (load) loading = false;
    const bool others = wr::moves11::peerPending(); is::receiptOpen = mine; loading = was; return others;
}
static bool wrapperOk(const lc::Binding& b) {
    const char* why = nullptr;
    return b.hasComponent && b.componentWrapperVt == state.base + is::kComponentWrapperVt &&
           rc::rttiIs(state.report.image, b.componentWrapperVt, is::kComponentWrapperClass, 0, Reader{}, &why);
}
static const char* open(const Ask& a, Target& x) {
    if (const char* why = hostCallRefusal()) return why;
    gateLogReset(); rc::resetInPlace(pcalls);
    static Registry project;
    if (!guardedRegistry(project)) {
        if (project.identityMismatch) latch("4_registry", project.error);
        return project.error ? project.error : "stable_active_registry_and_broker_required";
    }
    if (is::receiptOpen && !pl::select::projectOpen(project, is::receiptRoot)) clear();   // 15: bridge-receipt-abandon.inc, the project is closed
    if (a.pid != GetCurrentProcessId() || a.root != project.activeRoot || mx::handlesRoot != a.root) return "expected_active_project_root_mismatch";
    if (mx::epoch != a.epoch) return "fresh_unique_formal_Project_InstrumentTrack_required";
    x = Target{};
    if (!guardedTransportMemory(x.t0, a.root) || !x.t0.recording.read) return "transport_unreadable_for_Instrument_state_diagnostic";
    x.recording = taking(x.t0);
    if (!wr::guardedHistory(x.h0, a.root) || wr::userBusy(&x.t0, &x.h0, wr::Take::Serve)) return "clean_supported_native_history_required";
    const char* why = nullptr;
    auto look = [&] {
        NativeRegionCacheScope regions;
        x.bound.channel = pl::select::channelOf(a.serial, why); if (why) return;
        // P326. Sampler Control uses the same receiver and the existing VST3 state contract.
        // The class and occupancy are looked up again on each request, including settlement.
        uintptr_t vt326=0;
        const bool sampler326=rdv(x.bound.channel,vt326) && vt326==state.base+mx::inst::kSamplerClass;
        const uintptr_t kind326=sampler326 ? mx::inst::kSamplerClass : mx::inst::kInstrumentClass;
        if ((why = pl::pinsForChannel(x.bound.channel,kind326))) return;
        why = pl::instanceBinding(x.bound.channel, x.bound);
        if (!why && sampler326) {
            lc::ClassID expected326{};
            if (!expected326.parse("D1B42E80F1124DFEAFEDE2480EFB4298") || !(x.bound.cid==expected326)) {
                why="sampler_control_identity_changed"; return;
            }
            x.seen.sampler325=true;
            x.seen.primary325=synth_observation::Frame::PrimaryRead325::SamplerPayload;
        }
    };
    if (!H16_GUARD(look, "host16_instrument_state_open")) return "read_chain_guarded_read_fault";
    if (mx::mismatch) {
        why = mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch";
        latch("plugin_param", why); pdrop("identity_mismatch"); return why;
    }
    if (why) return why;
    // Compare only with the current slot's published identities, before capture,
    // creating a journal, or obtaining any SDK interfaces. Never dereference input.
    if (a.ownerNode && (a.ownerNode!=x.bound.node || a.ownerController!=x.bound.controller))
        return "instrument_owner_changed_before_capture";
    if (!x.bound.occupied()) return "loaded_source_proven_Instrument_required";
    if (!wrapperOk(x.bound)) return "pinned_formal_Instrument_device_component_controller_roles_required";
    auto& w = x.q.wire;
    char head[40]{}; snprintf(head, sizeof(head), "%llx-%u", static_cast<unsigned long long>(a.epoch), a.serial);
    w.head = head; w.section = "Instrument"; w.slot = w.child = 0; w.guard = {true, a.pid, a.root, x.bound.node, x.bound.controller};
    x.q.epoch = a.epoch; x.q.serial = a.serial; x.q.slot = pc::kInstrument;
    x.seen.guard = w.guard; x.seen.serial = a.serial; x.seen.slot = x.bound.slot;
    bool good = false;
    auto resolve = [&] { NativeRegionCacheScope regions; good = resolveNodeWithEvidence(a.serial, pc::kInstrument, x.node, &x.seen) && gateNode(x.node, false); };
    if (!H16_GUARD(resolve, "host16_instrument_state_node")) return "read_chain_guarded_read_fault";
    if (good && !x.node.mismatch) return nullptr;
    return x.node.why ? x.node.why : "plugin_call_gate_refused";   // nothing was called; 15 only refuses this request
}

// The calls 15's core asks for (15: FormalSessionOps).
struct Ops {
    Target& x; sdkval::Session& s; sdkval::Session& comp;
    int componentOnlyMode = -1; unsigned reads = 0; const char* why = nullptr;
    bool current() {
        if (pcalls.fault || s.failure || comp.failure) return false;
        const char* now = s.checkpoint();
        if (!now) now = unchanged(x);
        if (now) why = now;
        return !now;
    }
    bool capture(Frame& out) {
        preset::Chunk a, b; ++reads;
        const char* bad = a.get(s, comp, true);
        if (!bad && !a.available) bad = "component_state_or_supported_controller_state_incomplete";
        if (!bad) bad = b.get(s, s, false);
        const int absent = b.unsupported ? 1 : b.available ? 0 : -1;
        if (!bad && (absent < 0 || (componentOnlyMode >= 0 && absent != componentOnlyMode))) bad = "component_state_or_supported_controller_state_incomplete";
        if (bad) { why = bad; return false; }
        componentOnlyMode = absent;
        char cid[33]{}; x.bound.cid.print(cid);
        out.identity = {static_cast<uint32_t>(x.q.wire.guard.pid), static_cast<uintptr_t>(x.q.wire.guard.root), x.q.serial, x.bound.channel, x.bound.node, comp.c.ec, s.c.ec, cid, true};
        out.state = {std::move(a.bytes), absent ? Bytes{} : std::move(b.bytes), true};
        return true;
    }
    int submit(sdkval::Session& to, unsigned index, const char* name, const Bytes& bytes) {
        abi::Sink sink; int32_t n = -1, result = -1;
        if (sink.stream->write(const_cast<unsigned char*>(bytes.data()), static_cast<int32_t>(bytes.size()), &n) || size_t(n) != bytes.size() || sink.stream->seek(0, 0, nullptr)) return -1;
        using Fn = int32_t (*)(void*, void*);
        if (!to.call<Fn>(index, name, [&](Fn fn, void* p) { result = fn(p, sink.stream); })) return -1;
        Bytes kept; bool pristine = false;
        return sink.stream->take(kept, pristine) && kept == bytes ? result : -1;   // N:20 a stream that was written to or kept is no clean call
    }
    int setComponent(const Bytes& b) { ++ps.writes; return submit(comp, 12, "IComponent::setState", b); }
    int setControllerComponent(const Bytes& b) { return submit(s, 5, "IEditController::setComponentState", b); }
    int setController(const Bytes& b) { return submit(s, 6, "IEditController::setState", b); }
};

// ── the host's two notifications ──
static bool rowOk(uintptr_t view, const calls::CallTarget& t) {
    ++gateLog.checked;
    if (!objectAddressOk(view)) { if (!gateLog.id) { gateLog.id = t.id; gateLog.why = "callee_object_not_in_committed_memory"; gateLog.object = view; } return false; }
    const auto g = cg::check(state.report.image, state.base, view, &t, true, Reader{});
    if (!g.ok && !gateLog.id) { gateLog.id = t.id; gateLog.why = g.why; gateLog.object = view; }
    return g.ok;
}
static bool notifiable(uintptr_t node) {
    bool ok = false;
    auto look = [&] { NativeRegionCacheScope regions; ok = rowOk(node + is::kDirtyView, is::kDirty) && rowOk(node + is::kRestartView, is::kRestart); };
    return H16_GUARD(look, "host16_instrument_state_handler") && ok;
}
template <class Call> static void notice(Ops& ops, Notice& n, uintptr_t view, const calls::CallTarget& t, const char* declined, Call call) {   // D = instrument-preset-host-dirty.hpp:44-74
    n = Notice{};
    if (!ops.current() || !rowOk(view, t)) { n.error = "qualified_current_host_handler_required_no_dirty_call"; return; }
    const uintptr_t at = callAddress(state.base + t.targetRva);
    auto body = [&] { ++state.hostCalls; ++ps.hostCalls; n.called = true; n.result = call(at, reinterpret_cast<void*>(view)); };
    if (!H16_GUARD(body, "host16_instrument_state_notice")) {
        state.hostFault = true; latch("plugin_param", "read_chain_guarded_fault_during_host_call"); pdrop("host_fault");
        n.unknown = true; n.error = "read_chain_guarded_fault_during_host_call"; return;
    }
    n.accepted = n.result == 0; if (!n.accepted) n.error = declined;
    if (!ops.current()) { n.accepted = false; n.unknown = true; n.error = "owner_changed_after_host_notification_no_retry"; }
}
static void markDirty(Ops& ops, Notice& n) {
    notice(ops, n, ops.x.node.node + is::kDirtyView, is::kDirty, "host_setDirty_rejected_state_not_replayed",
           [](uintptr_t at, void* p) { return reinterpret_cast<int32_t (*)(void*, uint8_t)>(at)(p, uint8_t{1}); });
}
static void refreshValues(Ops& ops, Notice& n) {
    notice(ops, n, ops.x.node.node + is::kRestartView, is::kRestart, "parameter_invalidation_declined_no_retry",
           [](uintptr_t at, void* p) { return reinterpret_cast<int32_t (*)(void*, int32_t)>(at)(p, is::kPresetChange); });
}

// ── replies ──
static void refuse(FILE* f, const char* why) {
    ++ps.refusals;
    if (pending() || !strcmp(why,"only_exact_same_target_original_Instrument_load_and_preset_receipts_allowed"))
        fputs("\"receipt_pending\":true,\"automatic_retry_allowed\":false,",f);
    fputs("\"ok\":false,\"read_only\":true,\"mutation_submitted\":false,\"state_setter_called\":false,\"error\":", f); js(f, why);
    fputs(",\"host_calls_this_request\":0,\"project_touched\":false,\"gate\":", f); emitGateLog(f, true); emitCalls(f); fputc(',', f); emitPLevel(f); fputc('}', f);
}
static void noticeText(FILE* f, const Notice& v) {
    fprintf(f, ",\"parameter_cache_refresh\":{\"called\":%s,\"accepted\":%s,\"unknown\":%s,\"result\":%d,\"flags\":%d,\"error\":", jb(v.called), jb(v.accepted), jb(v.unknown), v.result, is::kPresetChange);
    js(f, v.error.empty() ? nullptr : v.error.c_str()); fputc('}', f);
}
static bool dirtyJournal(Owned& r, const char* stage) {   // N dirtyJournal()
    if (!r.archive) return false;
    const auto path = r.archive->directory + L"/notification-" + std::to_wstring(r.core.number) + L"-" + std::to_wstring(r.dirtySequence++) + L".json";
    FILE* f = nullptr; if (_wfopen_s(&f, path.c_str(), L"wbx") || !f) return false;
    fprintf(f, "{\"receipt_id\":%llu,\"phase\":%u,\"stage\":\"%s\",\"required\":%s,\"called\":%s,\"accepted\":%s,\"unknown\":%s,\"result\":%d,\"error\":", static_cast<unsigned long long>(r.core.number),
            static_cast<unsigned>(r.core.phase), stage, jb(r.dirtyRequired), jb(r.dirty.called), jb(r.dirty.accepted), jb(r.dirty.unknown), r.dirty.result);
    js(f, r.dirty.error.empty() ? nullptr : r.dirty.error.c_str()); noticeText(f, r.refresh); fputc('}', f);
    const bool good = !ferror(f) && fflush(f) == 0 && _commit(_fileno(f)) == 0; return fclose(f) == 0 && good;
}
struct Answer { Outcome z; std::string lead; uint64_t settled = 0; unsigned long long load = 0; const char* refused = nullptr; bool recording = false, session = false, released = false; unsigned reads = 0; };
static void add(std::string& s, const char* key, const std::string& value) { s += std::string("\"") + key + "\":" + (value.empty() ? "null" : "\"" + value + "\"") + ","; }
static void addFlag(std::string& s, const char* key, bool v) { s += std::string("\"") + key + "\":" + jb(v) + ","; }
static void emit(FILE* f, const Answer& a, const std::string& action) {   // N emit(), member for member
    const Outcome& z = a.z; const Owned* p = owned().get(); const auto text = [&](const char* key, const std::string& v) { fprintf(f, ",\"%s\":", key); js(f, p ? v.c_str() : nullptr); };
    const auto ull = [](uint64_t v) { return static_cast<unsigned long long>(v); };
    if (a.recording) fputs("\"recording\":true,", f);
    fputs(a.lead.c_str(), f);
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"mutation_submitted\":%s,\"state_setter_called\":%s,\"result_unknown\":%s,\"action\":\"%s\",\"receipt_id\":%llu,\"receipt_pending\":%s,\"phase\":%u,"
               "\"component_setState_calls\":%u,\"controller_setComponentState_calls\":%u,\"controller_setState_calls\":%u,\"component_result\":%d,\"controller_component_result\":%d,\"controller_result\":%d,"
               "\"full_original_state_bytes_restored\":%s,\"composed_Instrument_load_receipt_id\":%llu,\"original_load_receipt_consumed\":false",
            jb(z.ok), jb(!z.submitted), jb(z.submitted), jb(z.submitted), jb(z.resultUnknown), action.c_str(), ull(p && !a.settled ? p->core.number : 0), jb(p && !a.settled), p ? static_cast<unsigned>(p->core.phase) : 0u,
            z.componentCalls, z.controllerComponentCalls, z.controllerCalls, z.componentOutcome, z.controllerComponentOutcome, z.controllerOutcome, jb(z.originalRestored && z.byteVerified), a.load);
    fprintf(f, ",\"receipt_created\":%s,\"receipt_settled\":%s,\"settled_receipt_id\":%llu,\"expected_state_known\":%s,\"archive_transition_count\":%zu,\"original_component_bytes\":%zu,\"original_controller_bytes\":%zu",
            jb(z.ok && action == "capture"), jb(a.settled != 0), ull(a.settled), jb(p && p->core.expectedKnown), p && p->archive ? p->archive->paths.size() : size_t(0), p ? p->core.original.state.comp.size() : size_t(0),
            p ? p->core.original.state.cont.size() : size_t(0));
    text("processor_FUID_ASCII", p ? p->core.original.identity.processorFuid : ""); text("original_component_sha256", p ? hash(p->core.original.state.comp) : ""); text("original_controller_sha256", p ? hash(p->core.original.state.cont) : "");
    const bool known = p && p->core.expectedKnown;
    fputs(",\"last_owned_component_sha256\":", f); js(f, known ? hash(p->core.expected.state.comp).c_str() : nullptr); fputs(",\"last_owned_controller_sha256\":", f); js(f, known ? hash(p->core.expected.state.cont).c_str() : nullptr);
    fprintf(f, ",\"host_dirty_notification_scope\":\"last_owned_state_transition\",\"inspect_does_not_replay_notification\":true,\"dirty_notification_required\":%s,\"host_dirty_notification_called\":%s,"
               "\"host_dirty_notification_accepted\":%s,\"host_dirty_notification_unknown\":%s,\"host_dirty_notification_result\":%d",
            jb(p && p->dirtyRequired), jb(p && p->dirty.called), jb(p && p->dirty.accepted), jb(p && p->dirty.unknown), p ? p->dirty.result : -1);
    if (p) {
        noticeText(f, p->refresh); const auto& n = p->core.captureNoise;
        fprintf(f, ",\"controller_state\":\"%s\",\"state_unstable\":%s,\"capture_read_noise\":{\"differing_bytes\":%zu,\"length_stable\":%s,\"component_bytes\":[%zu,%zu],\"controller_bytes\":[%zu,%zu]}",
                p->core.componentOnly ? "absent" : "present", jb(p->core.unstable), n.differingBytes, jb(n.lengthStable()), n.compA, n.compB, n.contA, n.contB);
    }
    fprintf(f, ",\"restore_byte_verified\":%s,\"preset_controller_chunk_ignored\":%s,\"controller_setComponentState_not_supported\":%s,\"released_untouched\":%s,\"rebaselined\":%s,\"restore_verdict\":",
            jb(z.originalRestored && z.byteVerified), jb(z.controllerChunkIgnored), jb(z.controllerComponentNotSupported), jb(z.releasedUntouched), jb(z.rebaselined));
    const bool restoring = action == "restore";
    js(f, !restoring || !z.submitted ? nullptr : z.originalRestored && z.byteVerified ? "byte_identical" : z.reencoded ? "restored_reencoded_same_length" : z.originalRestored ? "restored_identity_only_unstable_state" : z.ok ? "restored" : "not_restored");
    if (restoring && z.restoreDiff.measured) { const auto& d = z.restoreDiff; fprintf(f, ",\"restore_difference\":{\"differing_bytes\":%zu,\"component_bytes\":[%zu,%zu],\"controller_bytes\":[%zu,%zu],\"lengths_equal\":%s}", d.differingBytes, d.compA, d.compB, d.contA, d.contB, jb(d.lengthStable())); }
    if (z.reencoded) fputs(",\"restore_reencoded_note\":\"all restore setters returned kResultOk with the captured original bytes; the plug-in now serializes the same-length state differently (re-encoding). Byte equality is NOT claimed: compare parameters or the program name to accept\"", f);
    fputs(",\"acceptance_basis\":\"SDK_call_results_and_stable_complete_state_readback_not_preset_byte_or_sound_equivalence\",\"host_project_dirty_observed\":false,\"project_save_or_persistence_verified\":false,"
          "\"native_Undo_called\":false,\"automatic_retry\":false,\"plugin_load_or_remove_called\":false,\"DSP_verified\":false,\"error\":", f);
    js(f, z.error.empty() ? nullptr : z.error.c_str());
    fprintf(f, ",\"state_reads\":%u,\"references_released\":%s,\"host_calls_this_request\":%u,\"project_touched\":%s,\"latched\":%s,\"gate\":", a.reads, a.session ? jb(a.released) : "null",
            p && z.submitted ? unsigned(p->dirty.called) + unsigned(p->refresh.called) : 0u, jb(z.submitted), jb(state.latchedForGood()));
    emitGateLog(f, true); emitCalls(f); fputc(',', f); emitPLevel(f); fputc('}', f);
}

// ── the actions (N operation()) ──
static void explain(Outcome& z, const Ops& ops) { if (!z.ok && !z.submitted && ops.why && !z.error.empty()) z.error += std::string(":") + ops.why; }
static void inspectState(Ops& ops, const Receipt& c, Answer& a) {
    Frame now; ips::ReadDiff noise; Outcome& z = a.z;
    z.ok = ips::observeFrame(ops, c, now, &noise); if (!z.ok) z.error = "current_state_incomplete_inspect_no_mutation";
    if (z.ok && !c.unstable && c.phase == Receipt::Applied && c.expectedKnown && c.everSetter && c.applyAttempts == 1 && !c.restoreAttempts && now.identity == c.original.identity && !ips::same(now, c.expected)) {
        const std::string seen = witness(now); if (ips::validHash(seen)) add(a.lead, "observed_pair_sha256", seen);
    }
    const bool clock = z.ok && c.expectedKnown && !c.unstable && ips::phaseClockMatch(now, c.expected);
    addFlag(a.lead, "current_state_matches_owned_expected", clock || (z.ok && c.expectedKnown && ips::matches(c, now, c.expected)));
    add(a.lead, "match_basis", c.unstable ? "identity_only_state_unstable" : clock ? "phase_plant_zip_clock_only" : "exact_bytes");
    a.lead += "\"fresh_read_pair_differing_bytes\":" + std::to_string(noise.differingBytes) + ",\"fresh_component_bytes\":" + std::to_string(z.ok ? now.state.comp.size() : 0) + ",";
    add(a.lead, "fresh_component_sha256", z.ok ? hash(now.state.comp) : ""); add(a.lead, "fresh_controller_sha256", z.ok ? hash(now.state.cont) : "");
}
static void notifyHost(Ops& ops, Owned& r, Outcome& z, bool applying, std::string& lead) {
    if (!dirtyJournal(r, "before_setDirty_true")) { z.ok = false; z.error = "dirty_intent_journal_failed_state_owned_no_state_retry"; return; }
    markDirty(ops, r.dirty);
    if (z.ok && r.dirty.accepted && !r.dirty.unknown) refreshValues(ops, r.refresh);
    Frame after; const Pair pair = ips::readPair(ops, after);
    const bool stable = (pair == Pair::Stable || (pair == Pair::Unstable && r.core.unstable)) && ips::matches(r.core, after, r.core.expected);
    if (!stable && ips::deferPostNotify(r.core, z, pair, after, applying && r.dirty.accepted && !r.dirty.unknown && r.refresh.accepted && !r.refresh.unknown)) {
        addFlag(lead, "post_notify_reinspect_required", true); addFlag(lead, "post_notify_pair_stable", pair == Pair::Stable);
        add(lead, "post_notify_component_sha256", hash(after.state.comp)); add(lead, "post_notify_controller_sha256", hash(after.state.cont));
    } else if (!stable) { r.core.phase = Receipt::Unknown; r.core.expectedKnown = false; z.resultUnknown = true; z.ok = false; z.error = "state_changed_after_dirty_notification_no_retry"; }
    if (!r.dirty.accepted) { z.ok = false; if (z.error.empty()) z.error = r.dirty.error; }
    if (r.dirty.unknown) z.resultUnknown = true;
    if (r.refresh.unknown) { z.ok = false; z.resultUnknown = true; if (z.error.empty()) z.error = r.refresh.error; }
    if (!dirtyJournal(r, "after_setDirty_true") || !(*r.archive)(r.core)) { z.ok = false; z.resultUnknown = true; r.core.phase = Receipt::Unknown; r.core.expectedKnown = false; z.error = "dirty_result_journal_failed_no_replay"; }
}
static void act(const Ask& q, Ops& ops, Answer& a) {
    Outcome& z = a.z;
    if (q.action == "capture") {
        auto next = std::make_unique<Owned>(); next->archive = std::make_unique<ips::DurableArchive>(q.archive);
        next->slotController = ops.x.bound.controller;
        next->channelEpoch = q.epoch;
        z = ips::capture(ops, next->core, nextSerial++, *next->archive, true); explain(z, ops);
        if (z.ok) { next->core.componentOnly = ops.componentOnlyMode == 1; owned() = std::move(next); is::receiptOpen = true; is::receiptRoot = q.root; }
        return;
    }
    Owned& r = *owned(); const auto& was = r.core.original.identity;
    ops.componentOnlyMode = r.core.componentOnly ? 1 : 0;
    char cid[33]{}; ops.x.bound.cid.print(cid);
    if (was.processorFuid != cid || was.project != q.root || was.track != q.serial || was.device != ops.x.bound.node || r.slotController != ops.x.bound.controller || r.channelEpoch != q.epoch) { a.refused = "original_same_project_Instrument_instance_required"; return; }
    const bool applying = q.action == "apply" || q.action == "apply_dirty";
    if (q.action == "apply" && r.core.phase == Receipt::Captured && !r.core.everSetter) { r.dirtyRequired = false; r.dirty = {}; r.refresh = {}; }
    const bool notify = q.action == "apply_dirty" || (q.action == "restore" && r.dirtyRequired);
    if (notify) {
        if (!notifiable(ops.x.node.node)) { z.error = "formal_device_IComponentHandler_unavailable"; return; }
        r.dirtyRequired = true; r.dirty = {}; r.refresh = {};
        if (!dirtyJournal(r, "qualified_before_state_setters")) { z.error = "durable_dirty_policy_journal_required_no_state_submit"; return; }
    }
    if (applying) {
        ips::Preset preset; std::string error;
        if (!readPreset(q.path, q.sha, preset, error)) { z.error = error; return; }
        z = ips::apply(ops, r.core, preset, *r.archive); explain(z, ops);
        const bool seen = r.core.expectedKnown && z.submitted;
        a.lead += std::string("\"preset_component_serialized_bytes_match\":") + (seen ? jb(r.core.expected.state.comp == preset.comp) : "null") +
                  ",\"preset_controller_serialized_bytes_match\":" + (seen && preset.hasCont && !r.core.componentOnly ? jb(r.core.expected.state.cont == preset.cont) : "null") + ",";
    } else if (q.action == "restore") { z = ips::restore(ops, r.core, *r.archive); explain(z, ops); }
    else if (q.action == "rebaseline") { z = ips::rebaseline(ops, r.core, *r.archive, true); explain(z, ops); }
    else if (q.action == "settle_seen") {
        if (!q.keep || !ips::validHash(q.sha)) { a.refused = "explicit_keep_and_observed_pair_token_required"; return; }
        z = ips::releaseObserved(ops, r.core, q.sha, *r.archive, witness);
        if (z.ok) { addFlag(a.lead, "released_observed_state", true); addFlag(a.lead, "preset_matches_observation", false); a.settled = q.receipt; }
    } else if (q.action == "settle") { z = ips::settle(ops, r.core, q.keep, *r.archive); explain(z, ops); if (z.ok) a.settled = q.receipt; }
    else inspectState(ops, r.core, a);
    if (notify && z.submitted && r.core.expectedKnown) notifyHost(ops, r, z, q.action == "apply_dirty", a.lead);
}
// The interfaces of one request: taken, used, given back. `use` gets the component's own session.
template <class Use> static const char* with(Target& x, Answer& a, Use use) {
    Controller c{};
    if (!acquire(x.node, c)) return "official_IComponent_and_IEditController_QI_required";
    sdkval::Session s{x.q, x.node, c}; s.observation = &x.seen;
    const char* why = nullptr;
    if (!s.begin()) why = "official_IComponent_and_IEditController_QI_required";
    else {
        Controller held{}; held.ec = x.bound.component;   // [[node+5A8h]+28h], borrowed: asked for its interface, never released
        sdkval::Session raw{x.q, x.node, held}; raw.observation = &x.seen;
        preset::Ref comp(s);
        why = comp.query(raw, abi::componentIid, "queryInterface(IComponent)", false);
        if (!why && (!comp.sdk.bind(12) || !comp.sdk.bind(13) || !s.bind(5) || !s.bind(6) || !s.bind(7))) why = "official_IComponent_and_IEditController_QI_required";
        if (!why) { Ops ops{x, s, comp.sdk}; use(ops); a.reads = ops.reads; }
    }
    s.finish(); a.session = true; a.released = c.released && !pcalls.fault && !s.failure;
    return why;
}
static void operation(FILE* f, lc::Text text) {
    Ask q; if (const char* why = parse(text, q)) return refuse(f, why);
    if (!is::enabled()) { ++ps.refusals; fputs("\"ok\":false,\"error\":", f); js(f, is::kNotObserved); fputs(",\"live_observation_that_resolves_it\":", f); js(f, is::kResolver);
        fputs(",\"state_setter_called\":false,\"mutation_submitted\":false,\"host_calls_this_request\":0,\"project_touched\":false}", f); return; }
    if (pending()) { static Registry project; if (guardedRegistry(project) && !pl::select::projectOpen(project, is::receiptRoot)) clear(); }
    if (q.action == "probe_dirty" ? q.receipt != 0 : q.action == "capture" ? pending() || q.receipt : !pending() || q.receipt != owned()->core.number) return refuse(f, "exact_original_pending_Instrument_state_receipt_required");
    if (q.action=="settle" && q.keep && q.receipt && pending()) {
        const auto& receipt=*owned();
        const auto& origin=receipt.core.original.identity;
        if (q.pid!=GetCurrentProcessId() || q.root!=origin.project || q.serial!=origin.track || q.epoch!=receipt.channelEpoch)
            return refuse(f,"original_same_project_Instrument_instance_required");
    }
    Answer a;
    if (q.action == "settle" && q.keep) {   // an untouched capture is released without the plug-in and without a session (N:163-167)
        auto& r = *owned();
        if (r.core.phase == Receipt::Captured && !r.core.everSetter && !r.core.applyAttempts && !r.core.restoreAttempts) {
            gateLogReset(); rc::resetInPlace(pcalls);
            a.z = ips::releaseUntouched(r.core, *r.archive); if (a.z.ok) a.settled = q.receipt;
            emit(f, a, q.action); if (a.z.ok) clear(); return;
        }
    }
    if (!needPLevel(f, 2)) return;
    Target& x = target();
    if (const char* why = open(q, x)) return refuse(f, why);
    a.recording = x.recording; a.load = ownLoad(q, x);
    if (peers(a.load)) return refuse(f, "only_exact_same_target_original_Instrument_load_and_preset_receipts_allowed");
    if (q.action == "probe_dirty") {
        const bool good = notifiable(x.node.node);
        fprintf(f, "\"ok\":%s,\"read_only\":true,\"mutation_submitted\":false,\"state_setter_called\":false,\"host_dirty_notification_called\":false,\"qualified_host_handler2\":%s,\"canonical_host_owner_matched\":%s,"
                   "\"setDirty_false_permitted\":false,\"project_save_or_persistence_verified\":false,\"error\":", jb(good), jb(good), jb(good));
        js(f, good ? nullptr : "formal_device_IComponentHandler_unavailable"); fputs(",\"gate\":", f); emitGateLog(f, true); fputs(",\"host_calls_this_request\":0,\"project_touched\":false}", f); return;
    }
    const char* why = nullptr;
    try { why = with(x, a, [&](Ops& ops) { act(q, ops, a); }); }
    catch (...) {   // out of memory in our own code
        if (pending() && owned()->core.everSetter) { owned()->core.phase = Receipt::Unknown; owned()->core.expectedKnown = false; a.z.submitted = a.z.resultUnknown = true; }
        a.z.ok = false; a.z.error = "state_setter_exception_no_replay_inspect_recorded_state";
    }
    if (why) return refuse(f, pcalls.fault ? "controller_fault" : why);
    if (a.refused) return refuse(f, a.refused);
    puse(); if (a.z.ok && a.z.submitted) ++ps.verified;
    emit(f, a, q.action);
    if (a.settled) clear();
}

// Read only: which object is the component, does it answer IComponent, and are its states readable. No setter, no notification.
static void look(FILE* f, lc::Text text) {
    Ask q; if (!scope(text, q) || !text.empty()) return refuse(f, "closed_Instrument_state_action_required");
    if (!needPLevel(f, 1)) return;
    Target& x = target();
    if (const char* why = open(q, x)) return refuse(f, why);
    Answer a; Frame one, two; bool first = false, second = false, same = false; uintptr_t component = 0, controller = 0, viaController = 0, ids[2]{}; int32_t direct = -1; const char* stopped = nullptr;
    const char* why = with(x, a, [&](Ops& ops) {
        component = ops.comp.c.ec; controller = ops.s.c.ec;
        {
            preset::Ref idA(ops.s), idB(ops.s), other(ops.s);
            stopped = idA.query(ops.comp, abi::unknownIid, "component.queryInterface(FUnknown)", false);
            if (!stopped) stopped = idB.query(ops.s, abi::unknownIid, "controller.queryInterface(FUnknown)", false);
            if (!stopped) stopped = other.query(ops.s, abi::componentIid, "controller.queryInterface(IComponent)", true);
            ids[0] = idA.c.ec; ids[1] = idB.c.ec; direct = other.c.qiResult; viaController = other.c.ec;
        }
        if (stopped) return;
        first = ops.capture(one); second = first && ops.capture(two); same = second && one.state == two.state;
        if (!second) stopped = ops.why;
    });
    if (why) return refuse(f, pcalls.fault ? "controller_fault" : why);
    const bool handlers = notifiable(x.node.node), split = direct != 0;
    // One object behind both interfaces: the controller must name the same component. A plug-in with separate parts has no such second witness.
    const bool confirmed = component && !stopped && (split || (viaController == component && ids[0] == ids[1]));
    char cid[33]{}; x.bound.cid.print(cid); puse();
    fprintf(f, "\"ok\":%s,\"operation\":\"%s\",\"read_only\":true,\"track_id\":\"%s\",\"class_id\":\"%s\",\"wrapper_class_rva\":\"%llx\",\"component_answers_IComponent\":%s,\"component_confirmed\":%s,\"separate_controller\":%s,"
               "\"component_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\",\"component_equals_the_controllers\":%s,\"both_states_read\":%s,\"two_reads_equal\":%s,\"controller_state\":\"%s\",\"component_bytes\":%zu,\"controller_bytes\":%zu,\"component_sha256\":",
            jb(confirmed && second), kLook, x.q.wire.head.c_str(), cid, static_cast<unsigned long long>(x.bound.componentWrapperVt - state.base), jb(component != 0), jb(confirmed), jb(split), static_cast<unsigned long long>(component),
            static_cast<unsigned long long>(controller), split ? "null" : jb(viaController == component), jb(second), jb(same), !second ? "unread" : one.state.cont.empty() ? "absent" : "present", one.state.comp.size(), one.state.cont.size());
    js(f, second ? hash(one.state.comp).c_str() : nullptr); fputs(",\"controller_sha256\":", f); js(f, second ? hash(one.state.cont).c_str() : nullptr);
    fprintf(f, ",\"handler_calls_match\":%s,\"preset_state_available\":%s,\"references_released\":%s,\"state_setter_called\":false,\"host_calls_this_request\":0,\"project_touched\":false,\"error\":", jb(handlers), jb(is::enabled() && handlers), jb(a.released));
    js(f, stopped ? stopped : confirmed ? nullptr : "component_identity_does_not_match_controller"); fputs(",\"gate\":", f); emitGateLog(f, true); emitCalls(f); fputc(',', f); emitPLevel(f); fputc('}', f);
}
static bool owns(lc::Text name) { return name == kOp || name == kLook; }
static void dispatch(FILE* f, const char* op, size_t n) {
    lc::Text rest(op + n); if (!rest.empty() && rest.front() == ':') rest.remove_prefix(1);
    lc::Text(op, n) == kLook ? look(f, rest) : operation(f, rest);
}
}  // namespace inststate
}  // namespace pp
