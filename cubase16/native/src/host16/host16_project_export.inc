// R18-E (2026-12-22): the headless audio export rung (W14) of the 16 write ladder. Built and offline-tested; NOT
// host-verified. Included by host16/host16_project.inc inside namespace host16_read_chain::wr::pr (after the save copy, before
// the ladder integration), so it uses the project rungs' sandbox, gates, replies and consumption.
//
// Operations (the 15 ids, the 15 grammars of p0_mixdown_headless_wire.hpp verbatim, the 15 reply members + 16 members):
//   W14  start_headless_audio_export:expected_pid=..:expected_root=..:directory_hex=..:file_stem_hex=..:sample_rate=..:
//       bit_depth=16|24|32|32f|64f:channel_serial=..:expected_channel_kind=..:start_seconds=..:length_seconds=..:overwrite=refuse
//       [:signal_path=wet|dry|complete|complete_master_fx]
//       = the 15 stock chain on 16 (host16_export_profile.hpp, generated from the 16 exe FILE):
//         rate list 0x16a3e60 (body-pinned) -> factory 0x1a80910 (body-pinned) -> iface (SKIAudioExport@16, vtable 0x4267810,
//         call_gate::check on the live object) -> setSettings slot 3 (0x1a7fa30) with the ctor's own record -> export slot 4
//         (0x1a7fa70) with the bridge's own Destination (the host calls +0x58 format (answered 1), +0x30 name, +0x38
//         directory; it never retains it) and the channel primary -> release slot 2.
//       Dialog-free: the export body runs the stock non-modal "AudioExport" progress window it creates and closes itself
//       (UProgressDialog ctor / close pinned); no file dialog, no runModal on this path. Synchronous on the serving thread.
//       Single use: a start that made any host call consumes the W14 grant.
//   any level (no host call): poll_headless_audio_export / cancel_headless_audio_export (the 15 replies over the bridge's own
//       job table and an independent RIFF/WAVE parse + SHA-256 of the product), inspect_headless_audio_export_signal_path
//       (the 15 deploy-21 pins at their 16 addresses, read only).
// Rules (in addition to every rule of the project rungs):
//   * If a sandbox is set, the product stays inside it: dir + '\' + stem + ".wav" by FINAL path (another
//     spelling of a folder inside it is served: the host gets the final path),
//     never an existing file (overwrite=refuse is the only 15 policy); the bridge writes no file itself.
//   * The channel: the bridge-local Mixer serial of inspect_mixer_channel_state resolved exactly once among the Channels
//     children (memory), the kind = its node name, its class one of the VSTChannel-derived node classes (RTTI hierarchy,
//     kExportChannelVt0; the export prologue repeats the FObject QI + isA("VSTChannel") cast itself).
//   * Never while the transport records (host_busy, yields). Playing is no reason to refuse: 15 has no such rule.
//   * [:status_token=<32 hex>:status_thread=<serving thread>] = the 15 observer (p0_mixdown_active_status.hpp, verbatim): a
//     process-local named mapping that another process samples while the synchronous run holds the serving thread. It pumps
//     nothing and calls nothing. The 15 order: opened after the factory, "active" at the name callback, "verifying" after
//     the export returned, "finished" once the job is stored; every other way out leaves it unpublished.
//   * Every gate before the first call: the three interface rows against the image vtable, every export body (FNV), the
//     destination pins. Red line: the bridge never calls or reads either red-line range; the export body's own reach into
//     the product-feature query inside the host is RECORDED (kExportRedReach, 15 twin parity) and reported, not gated.
namespace ex {
namespace xp = host16::export_profile;
namespace xf = host16::export_profile::facts;
namespace mw = p0_mixdown_headless_wire;
using p0_mixdown_active_status::ScopedStatus;
static_assert(1000 + 1 <= xf::kDestinationBufferUnits && 200 + 1 <= xf::kDestinationBufferUnits, "the 15 path limits fit the host's name buffer");

// The compile switch of the export start. The poll, cancel and signal-path reads make no host call and stay as they are.
static constexpr bool kExportProfile = true;
static constexpr const char* kExportOff = "audio_export_profile_not_independently_enabled";
static constexpr const char* kExportResolver = "live item A6: inspect_write_call_targets:rung=14 passes in the window (every export row, body and pin), channels and range read; then the reviewed export item A11";
// The compile switch of start_render_in_place (host16_project_rip.inc asks it first; that file has no owner, so the switch stands here).
static constexpr bool kRenderInPlaceProfile = true; // rip185a 009-023: four modes, retain, Undo/Redo
static constexpr const char* kRenderOff = "render_in_place_profile_not_independently_enabled";
static constexpr const char* kRenderResolver = "live item A14: inspect_write_call_targets:rung=13 passes in the window (every render row, body and pin); then a reviewed first render";
static bool renderOpen() {
#ifdef HOST16_PROJECT_RIP_TEST_OPEN
    return HOST16_PROJECT_RIP_TEST_OPEN();   // offline harness only
#else
    return kRenderInPlaceProfile;
#endif
}
static bool exportOpen() {
#ifdef HOST16_PROJECT_EXPORT_TEST_OPEN
    return HOST16_PROJECT_EXPORT_TEST_OPEN();   // offline harness only
#else
    return kExportProfile;
#endif
}

using TState = mw::TerminalState;
static const char* stateName(TState s) { return s == TState::Completed ? "completed" : "failed"; }

// Constant-initialized (aggregates, zero / constant member initializers only; no dynamic initializer, no atexit destructor).
struct Product { bool exists, readable; uint64_t size; char sha256[65]; mw::WaveFacts wave; };
struct Job {
    unsigned long long id; uintptr_t root; wchar_t target[pc::kMaxPath + 1];
    unsigned rate, bits, serial; bool floatFormat; double start, length; int32_t nativeResult;
    unsigned nameCalls, directoryCalls, formatCalls; unsigned long long startedMs, finishedMs;
    Product atFinish; TState state; const char* failure; int wantPath, pathBefore, pathAfter; bool pathApplied; const char* pathError; bool statusObservable;
};
constexpr unsigned kMaxJobs = 32;   // the 15 job table bound (oldest dropped)
struct ExportState { Job jobs[kMaxJobs]; unsigned count, head; unsigned long long nextJob, attempts, exported, completed, refusals; };
static ExportState xs{};

// ── gates over the export profile (the same call_gate::check / body digest as every other 16 call) ──
static const calls::CallTarget* xentry(const char* id) { for (const auto& t : xp::kExportTargets) if (!strcmp(t.id, id)) return &t; return nullptr; }
static bool xgate(uintptr_t object, const char* id, bool forCall) {
    const auto* e = xentry(id);
    if (!e || !object || !objectAddressOk(object)) {
        if (!gateLog.id) { gateLog.id = id; gateLog.why = !e ? "call_target_not_in_export_table" : "callee_object_not_in_committed_memory"; gateLog.object = object; }
        return false;
    }
    ++gateLog.checked;
    const auto g = cg::check(state.report.image, state.base, object, e, forCall, Reader{});
    if (!g.ok && !gateLog.id) { gateLog.id = id; gateLog.why = g.why; gateLog.object = object; if (g.seen.rttiOk) memcpy(gateLog.rtti, g.seen.rtti, sizeof(gateLog.rtti)); }
    return g.ok;
}
static uintptr_t xtarget(uintptr_t object, const char* id) { if (!xgate(object, id, true)) return 0; return state.base + xentry(id)->targetRva; }
static const calls::BodyPin* xbodyPin(const char* id) { for (const auto& b : xp::kExportBodies) if (!strcmp(b.id, id)) return &b; return nullptr; }
static cg::BodyResult xbody(const char* id) { return bodyCheck(xbodyPin(id), "body_pin_not_in_export_table"); }
// R18-F: the three called bodies as gate kind "fixed-address function" rows (prologue pin + digest + recorded HIGH 15 match)
static const host16::fixed::FixedTarget* xfixedRow(const char* id) { return host16::fixed::find(host16::fixed::kRows, id); }
static cg::BodyResult xfixed(const char* id) { return fixedCheck(xfixedRow(id), "fixed_function_not_in_the_shared_table"); }
static bool bytePin(const xp::BytePin& p) {
    static unsigned char want[128], got[128]; size_t n = 0;
    return ::compat16::length(p.hex, sizeof(want), n) && n && rd(state.base + p.rva, got, n) && ::compat16::matches(p.hex, got, n);
}
static bool signalPinsOk() { for (const auto& p : xp::kSignalPathPins) if (!bytePin(p)) return false; return true; }
// Every gate before the first call (also the report pass): the three interface rows against the IMAGE vtable (the object
// exists only after the factory call; the live object is gated again before each slot call), every body, the destination pins.
static bool imageReady(const char*& why) {
    for (const auto& e : xp::kExportTargets) {
        ++gateLog.checked;
        const auto g = cg::check(state.report.image, state.base, 0, &e, true, Reader{}, state.base + e.vtableRva);
        if (!g.ok) { if (!gateLog.id) { gateLog.id = e.id; gateLog.why = g.why; } why = "audio_export_call_gate_refused"; return false; }
    }
    for (size_t i = 0; i < xp::kExportBodyCount; ++i) {
        if (xp::kExportBodyCalled[i]) continue;   // R18-F: a called body is checked through its fixed-address function row below
        const auto r = xbody(xp::kExportBodies[i].id);
        if (!r.ok) { if (!gateLog.id) { gateLog.id = xp::kExportBodies[i].id; gateLog.why = r.why; } why = "audio_export_body_pin_mismatch"; return false; }
    }
    for (const auto& x : host16::fixed::kRows) {   // R18-F: the called fixed-address functions (pin + digest + HIGH 15 match; R19-I: the shared table)
        if (x.rung != pc::kExportRung) continue;
        const auto r = xfixed(x.id);
        if (!r.ok) { if (!gateLog.id) { gateLog.id = x.id; gateLog.why = r.why; } why = "audio_export_body_pin_mismatch"; return false; }
    }
    for (const auto& p : xp::kExportDataPins)
        if (!bytePin(p)) { if (!gateLog.id) { gateLog.id = p.id; gateLog.why = "export_data_pin_mismatch"; } why = "audio_export_destination_pin_mismatch"; return false; }
    return true;
}

// ── the channel (memory: the Mixer serial, the node name, the class) ──
static bool vstChannelClass(uintptr_t vt0) { for (uintptr_t v : xp::kExportChannelVt0) if (state.base + v == vt0) return true; return false; }
static bool resolveChannel(unsigned serial, const std::string& kind, uintptr_t& primary, const char*& why) {
    primary = 0;
    mx::resetRequest();
    if (!mx::pinsOk()) { why = mx::pinFailure ? mx::pinFailure : "mixer_code_pin_differs"; return false; }
    static mx::MixRoot r; mx::findRoot(r);
    if (r.error) { why = r.error; return false; }
    unsigned matches = 0; uintptr_t hit = 0;
    for (unsigned i = 0; i < r.ch.count; ++i) {
        const uintptr_t ch = mx::childAt(r.ch, i); uintptr_t vt0 = 0;
        if (!ch || !rdv(ch, vt0)) continue;
        for (unsigned k = 0; k < mx::handleCount; ++k)
            if (mx::handles[k].primary == ch && mx::handles[k].vt0 == vt0 && mx::handles[k].serial == serial) { ++matches; hit = ch; }
    }
    if (matches != 1) { why = "channel_serial_not_resolved_exactly_once"; return false; }
    const int cls = mx::classOf(hit);
    if (mx::mismatch) { why = mx::mismatchWhy ? mx::mismatchWhy : "mixer_node_class_vtable_differs_from_file"; return false; }
    static mx::MixName n;
    if (!mx::readName(hit, n) || !n.ok || n.truncated || kind != n.text) { why = "channel_kind_mismatch"; return false; }
    uintptr_t vt0 = 0;
    if (cls < 0 || !rdv(hit, vt0) || !vstChannelClass(vt0)) { why = "channel_is_not_a_VSTChannel"; return false; }
    primary = hit;
    return true;
}

// ── the bridge's own Destination (the 15 slot layout: +0x30 name, +0x38 directory, +0x58 format; never retained) ──
struct Destination {
    const void* const* vtbl; long refs;
    const wchar_t* name; size_t nameLength; const wchar_t* directory; size_t directoryLength;
    unsigned nameCalls, directoryCalls, formatCalls; char order[48]; size_t orderLength;
    int wantPath, pathBefore, pathAfter; bool pathTried, pathApplied; const char* pathError; unsigned* calls; ScopedStatus* status;
};
static Destination gDest{};
static void note(Destination* d, const char* what) {
    const size_t n = strlen(what);
    if (d->orderLength + n + 2 >= sizeof(d->order)) return;
    if (d->orderLength) d->order[d->orderLength++] = ',';
    memcpy(d->order + d->orderLength, what, n); d->orderLength += n; d->order[d->orderLength] = 0;
}
static int32_t destQuery(void*, const void*, void** out) { if (out) *out = nullptr; return static_cast<int32_t>(0x80004002); }
static uint32_t destAddRef(void* s) { return static_cast<uint32_t>(++static_cast<Destination*>(s)->refs); }
static uint32_t destRelease(void* s) { return static_cast<uint32_t>(--static_cast<Destination*>(s)->refs); }   // bridge-owned
static int32_t destFalse(void*) { return 1; }
static int32_t destCopy(const wchar_t* v, size_t n, wchar_t* buffer) {
    if (!buffer || n + 1 > xf::kDestinationBufferUnits) return 1;
    wmemcpy(buffer, v, n); buffer[n] = 0;   // the host's own name buffer (the 15 contract), at most the 15 limits + NUL
    return 0;
}
static int32_t destName(void* s, wchar_t* b) {
    auto d = static_cast<Destination*>(s);
    ++d->nameCalls; note(d, "file_name");
    if (d->status) d->status->enteredVendorCallback();   // 15 :152
    return destCopy(d->name, d->nameLength, b);
}
// Deploy 21 on 16: the export job's signal path (job+0xb4) set through the stock setter, only from the pinned call site.
static void applySignalPath(Destination* d, wchar_t* buffer, void* returnAddress) {
    d->pathTried = true;
    if (reinterpret_cast<uintptr_t>(returnAddress) != state.base + xf::kDirectoryReturnRva) { d->pathError = "signal_path_caller_not_stock_headless_entry"; return; }
    if (!signalPinsOk() || !xfixed("x.sigPath.setter").ok) { d->pathError = "signal_path_profile_bytes_mismatch"; return; }
    const uintptr_t ctrl = reinterpret_cast<uintptr_t>(buffer) - xf::kBufferToController;
    uintptr_t vt = 0, job = 0; int32_t before = -1, after = -1;
    if (!rdv(ctrl, vt) || vt != state.base + xf::kControllerVtRva) { d->pathError = "signal_path_stock_controller_not_found"; return; }
    if (!rdv(ctrl + xf::kControllerToJob, job) || !job || !objectAddressOk(job) || !rdv(job + xf::kJobSignalPath, before) || before < 0 || before > 3) {
        d->pathError = "signal_path_export_job_unreadable"; return;
    }
    d->pathBefore = before;
    reinterpret_cast<void (*)(void*, int32_t)>(callAddress(state.base + xfixedRow("x.sigPath.setter")->rva))(reinterpret_cast<void*>(job), d->wantPath); pcall(*d->calls);
    if (!rdv(job + xf::kJobSignalPath, after)) { d->pathError = "signal_path_readback_failed"; return; }
    d->pathAfter = after;
    d->pathApplied = after == d->wantPath;
    if (!d->pathApplied) d->pathError = "signal_path_readback_mismatch";
}
static int32_t destDirectory(void* s, wchar_t* b) {
    auto d = static_cast<Destination*>(s);
    ++d->directoryCalls; note(d, "directory");
    void* ra = _ReturnAddress();
#ifdef HOST16_EXPORT_TEST_RETURN_ADDRESS
    ra = HOST16_EXPORT_TEST_RETURN_ADDRESS(ra);   // offline harness: the stub export stands in for the stock call site
#endif
    if (d->wantPath >= 0 && !d->pathTried) applySignalPath(d, b, ra);
    return destCopy(d->directory, d->directoryLength, b);
}
static int32_t destFormat(void* s, void*) { auto d = static_cast<Destination*>(s); ++d->formatCalls; note(d, "format"); return 1; }
HOST16_FNTABLE static const void* const kDestinationVtable[12] = {
    reinterpret_cast<const void*>(&destQuery), reinterpret_cast<const void*>(&destAddRef), reinterpret_cast<const void*>(&destRelease), reinterpret_cast<const void*>(&destFalse),
    reinterpret_cast<const void*>(&destFalse), reinterpret_cast<const void*>(&destFalse), reinterpret_cast<const void*>(&destName), reinterpret_cast<const void*>(&destDirectory),
    reinterpret_cast<const void*>(&destFalse), reinterpret_cast<const void*>(&destFalse), reinterpret_cast<const void*>(&destFalse), reinterpret_cast<const void*>(&destFormat),
};

// ── the product (header-only RIFF/RF64 read + SHA-256: the 15 readProduct) ──
static void readProduct(const wchar_t* path, Product& p) {
    p = Product{};
    const DWORD a = GetFileAttributesW(path);
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) return;
    p.exists = true;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0) {
        auto readAt = [&](uint64_t off, unsigned char* dst, size_t n) {
            LARGE_INTEGER pos{}; pos.QuadPart = static_cast<LONGLONG>(off);
            if (n > 64 || !SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) return false;
            DWORD got = 0;
            return ReadFile(h, dst, static_cast<DWORD>(n), &got, nullptr) && got == n;
        };
        p.size = static_cast<uint64_t>(size.QuadPart);
        p.wave = mw::readWaveHeaders(readAt, static_cast<uint64_t>(size.QuadPart));
        p.readable = fs::sha256File(h, p.sha256);
    }
    CloseHandle(h);
}
static bool productMatches(const Job& j, const Product& p) {
    return p.exists && p.readable && p.wave.fmt && p.wave.data && !p.wave.error && p.wave.frames > 0 && p.wave.sampleRate == j.rate && p.wave.bits == j.bits &&
           p.wave.floatSamples == j.floatFormat && (j.floatFormat || p.wave.pcmSamples);
}
// Live W2d c-02 013: Cubase 16 answered 0 for a render that wrote the whole file. 15 knows that this flag is no proof of a stop and trusts the file
// (p0_mixdown_headless_native.inc:12-17), but its classifyTerminal still ends in "failed" (p0_mixdown_headless_wire.hpp:43-47). Here the whole file decides.
static long long expectedFrames(const Job& j) { return static_cast<long long>(j.length * j.rate + 0.5); }
static bool wholeProduct(const Job& j, const Product& p) {
    const long long d = static_cast<long long>(p.wave.frames) - expectedFrames(j);
    return productMatches(j, p) && p.wave.riffSizeConsistent && p.wave.wholeFrames && d >= -1 && d <= 1;
}
static bool rateSupported(uintptr_t list, unsigned rate, unsigned& listed) {
    uintptr_t begin = 0, end = 0; listed = 0;
    if (!list || !rdv(list, begin) || !rdv(list + 8, end) || end < begin || (end - begin) % xf::kRateRowStride || (end - begin) / xf::kRateRowStride > xf::kMaxRateRows) return false;
    bool found = false;
    for (uintptr_t row = begin; row < end; row += xf::kRateRowStride) {
        double value = 0;
        if (!rdv(row + xf::kRateRowValue, value)) return false;
        ++listed;
        if (value == static_cast<double>(rate)) found = true;
    }
    return found;
}

// ── replies (the 15 members, then the 16 ones) ──
static void emitProduct(FILE* f, const char* name, const Product& p) {
    fprintf(f, ",\"%s\":{\"exists\":%s,\"readable\":%s,\"bytes\":%llu,\"sha256\":", name, jb(p.exists), jb(p.readable), static_cast<unsigned long long>(p.size));
    js(f, p.readable ? p.sha256 : nullptr);
    fprintf(f, ",\"riff\":%s,\"wave\":%s,\"riff_size_consistent\":%s,\"format_tag\":%u,\"float_samples\":%s,\"pcm_samples\":%s,\"channels\":%u,\"sample_rate\":%u,\"bits\":%u,"
               "\"block_align\":%u,\"data_bytes\":%llu,\"frames\":%llu,\"whole_frames\":%s,\"structure_error\":",
            jb(p.wave.riff), jb(p.wave.wave), jb(p.wave.riffSizeConsistent), p.wave.formatTag, jb(p.wave.floatSamples), jb(p.wave.pcmSamples), p.wave.channels,
            p.wave.sampleRate, p.wave.bits, p.wave.blockAlign, static_cast<unsigned long long>(p.wave.dataBytes), static_cast<unsigned long long>(p.wave.frames), jb(p.wave.wholeFrames));
    js(f, p.exists ? p.wave.error : "file_absent");
    fputc('}', f);
}
static void emitJob(FILE* f, const Job& j, const Product& now, bool includeNow) {
    const long long expected = expectedFrames(j); const bool wholeAnyway = j.nativeResult == 0 && j.state == TState::Completed;
    fprintf(f, ",\"job_id\":%llu,\"project_root\":\"%llx\",\"state\":\"%s\",\"failure\":", j.id, static_cast<unsigned long long>(j.root), stateName(j.state));
    js(f, j.failure);
    fputs(",\"target_path\":", f); jw(f, j.target);
    fprintf(f, ",\"native_called\":\"0x%llx\",\"native_result\":%ld,\"audio_export_was_canceled\":%s,\"stock_cancel_flag_with_complete_file\":%s,\"render_cancel_observed\":false,"
               "\"export_successfull_boolean_used\":false,\"execution\":\"synchronous_on_bridge_thread\",\"running_state_observable\":%s,\"in_flight_cancel_supported\":false,"
               "\"destination_calls\":{\"file_name\":%u,\"directory\":%u,\"format\":%u},\"sample_rate\":%u,\"bits\":%u,\"float\":%s,\"start_seconds\":%.9g,\"length_seconds\":%.9g,"
               "\"expected_frames\":%lld,\"elapsed_ms\":%llu",
            static_cast<unsigned long long>(xentry("x.iface.export")->targetRva), static_cast<long>(j.nativeResult), jb(j.nativeResult == 0 && !wholeAnyway), jb(wholeAnyway), jb(j.statusObservable), j.nameCalls, j.directoryCalls,
            j.formatCalls, j.rate, j.bits, jb(j.floatFormat), j.start, j.length, expected, j.finishedMs - j.startedMs);
    emitProduct(f, "product_at_finish", j.atFinish);
    if (includeNow) {
        emitProduct(f, "product_now", now);
        const bool same = now.readable && j.atFinish.readable && !strcmp(now.sha256, j.atFinish.sha256);
        fprintf(f, ",\"product_unchanged_since_finish\":%s,\"frame_delta_vs_expected\":%lld", jb(same), now.wave.frames ? static_cast<long long>(now.wave.frames) - expected : 0ll);
    }
}
static void refuse(FILE* f, const char* why) { ++xs.refusals; projectError(f, why); }
static void readTail(FILE* f) { fputs(",\"host_calls_this_request\":0,", f); emitLevelMembers(f); fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f); }
static Job* findJob(unsigned long long id) { for (unsigned i = 0; i < xs.count; ++i) if (xs.jobs[i].id == id) return &xs.jobs[i]; return nullptr; }
static Job& newJob() {
    Job* j = nullptr;
    if (xs.count < kMaxJobs) j = &xs.jobs[xs.count++];
    else { j = &xs.jobs[xs.head]; xs.head = (xs.head + 1) % kMaxJobs; }   // the oldest is dropped (15: erase(begin))
    *j = Job{};
    return *j;
}
// ── start_headless_audio_export (W14) ──
struct Run { unsigned calls; const char* why; uintptr_t channel; unsigned listed; bool imageDiffers, attempted, exported, released; int32_t nativeResult; unsigned long long startedMs, finishedMs, job; ScopedStatus* status; };
// 15 looks at neither transport nor history for an export (p0_mixdown_headless_native.inc:270-368): only our own side is checked again
// after the host calls: the same active project and the level.
static bool exportBoundary(uintptr_t root) { return granted(pc::kExportRung) && freshProject(root, ws.scopeEpoch); }
static void runExport(const mw::StartRequest& req, Run& r,
                      const std::wstring& directory, const std::wstring& stem, const std::wstring& target) {
    using List = const void* (*)();
    using Factory = void* (*)();
    using SetSettings = int32_t (*)(void*, const void*, double, int32_t);
    using Export = int32_t (*)(void*, void*, void*, double, double);
    using Release = uint32_t (*)(void*);
    // every gate before the first call
    if (!imageReady(r.why)) { r.imageDiffers = true; return; }   // the live image differs from the 16 file the profile was derived from
    if (!resolveChannel(req.channelSerial, req.channelKind, r.channel, r.why)) return;
    if (!granted(pc::kExportRung) || !freshProject(req.root, ws.scopeEpoch)) { r.why = "export_owner_changed_before_prepare"; return; }
    // 1. the stock sample-rate list (the 15 rateSupported call)
    const uintptr_t list = reinterpret_cast<uintptr_t>(reinterpret_cast<List>(callAddress(state.base + xfixedRow("x.rateList")->rva))()); pcall(r.calls);
    if (!rateSupported(list, req.sampleRate, r.listed)) { r.why = "sample_rate_not_in_stock_export_list"; return; }
    // 2. the stock AudioExport object; its interface gated on the live object (class, this offset 16, exact vtable, slots, pins, bodies)
    void* iface = reinterpret_cast<Factory>(callAddress(state.base + xfixedRow("x.factory")->rva))(); pcall(r.calls);
    const uintptr_t o = reinterpret_cast<uintptr_t>(iface);
    if (!o) { r.why = "stock_audio_export_object_type_mismatch"; return; }
    const uintptr_t tRel = xtarget(o, "x.iface.release"), tSet = xtarget(o, "x.iface.setSettings"), tExp = xtarget(o, "x.iface.export");
    static unsigned char format[xf::kFormatBytes];
    if (!tRel || !tSet || !tExp || !rd(o + xf::kFormatRecord, format, sizeof(format))) {
        r.why = "stock_audio_export_object_type_mismatch";
        if (tRel) { reinterpret_cast<Release>(callAddress(tRel))(iface); pcall(r.calls); r.released = true; }   // else leaked: never call an unproven release
        return;
    }
    // the 15 observer, opened where 15 opens it (:351); a request that names one never renders unobserved
    if (!req.statusToken.empty()) {
        if (!r.status->open(req.statusToken, req.pid, req.statusThread, req.root, requestIdNow, r.job)) {
            r.why = "audio_export_status_observer_unavailable_before_render";
            reinterpret_cast<Release>(callAddress(tRel))(iface); pcall(r.calls); r.released = true;
            return;
        }
        gDest.status = r.status;
    }
    // 3. setSettings with the ctor's own (WAV) record, the rate and the 15 format id; 4. export; 5. release
    reinterpret_cast<SetSettings>(callAddress(tSet))(iface, format, static_cast<double>(req.sampleRate), req.formatId); pcall(r.calls);
#ifdef HOST16_READ_CHAIN_TEST_STEP
    HOST16_READ_CHAIN_TEST_STEP("project_export_before_last_read");
#endif
    // Settings/factory calls can re-enter. Never export a different channel,
    // a newly occupied path, or the next active project.
    std::wstring dirNow, pathNow; uintptr_t sameChannel = 0;
    if (fs::newExportFileInSandbox(fileSandbox(), directory, stem, L".wav", dirNow, pathNow) ||
        !lw::samePathInsensitive(pathNow, target)) r.why = "export_destination_changed_before_submit";
    else if (!resolveChannel(req.channelSerial, req.channelKind, sameChannel, r.why) || !sameChannel || sameChannel != r.channel)
        r.why = "export_channel_changed_before_submit";
    else if (!exportBoundary(req.root) || xtarget(o, "x.iface.export") != tExp)
        r.why = "active_project_identity_mismatch";
    else {
        r.startedMs = nowMs(); r.attempted = true; pcall(r.calls);
        r.nativeResult = reinterpret_cast<Export>(callAddress(tExp))(iface, &gDest, reinterpret_cast<void*>(r.channel), req.startSeconds, req.lengthSeconds);
        r.exported = true; r.finishedMs = nowMs();
    }
    reinterpret_cast<Release>(callAddress(tRel))(iface); pcall(r.calls); r.released = true;
}
static const char* pathName(int v) { static const char* const names[] = {"wet", "dry", "complete", "complete_master_fx"}; return v >= 0 && v <= 3 ? names[v] : nullptr; }
static void opStart(FILE* f, const char* op) {
    if (!exportOpen()) return refuse15(f, kExportOff, kExportResolver);
    if (!needLevel(f, pc::kExportRung)) return;
    const char* wire = strchr(op, ':');
    mw::StartRequest req;
    if (const char* bad = wire ? mw::parseStart(wire + 1, req) : "invalid_audio_export_wire") return refuse(f, bad);
    if (req.pid != GetCurrentProcessId()) return refuse(f, "audio_export_pid_or_thread_mismatch");
    if (req.statusThread && req.statusThread != GetCurrentThreadId()) return refuse(f, "audio_export_status_thread_mismatch");   // 15 :277
    const std::wstring root(fileSandbox());   // new_wav=1 names a new file in an existing directory.
    std::wstring directory, stem, finalDirectory, target;
    if (!fs::toWide(req.directoryUtf8, directory) || !fs::toWide(req.stemUtf8, stem)) return refuse(f, "path_utf8_invalid");
    if (const char* bad = fs::newExportFileInSandbox(root, directory, stem, L".wav", finalDirectory, target)) return refuse(f, bad);
    if (const char* refusal = hostCallRefusal()) return refuse(f, refusal);
    gateLogReset();
    static Registry g;
    if (!guardedRegistry(g)) { if (g.identityMismatch) latch("4_registry", g.error); return refuse(f, g.error ? g.error : "registry_unavailable"); }
    if (!g.activeRoot || g.activeRoot != req.root) return refuse(f, "active_project_identity_mismatch");
    if (const char* busy = hostBusyReason()) return wbusy(f, busy);   // a menu or dialog owns the message loop
    ScopedStatus status;   // outside the guarded body: a host fault must not leave a mapping that says "running"
    static Run xrun; xrun = Run{}; xrun.job = xs.nextJob + 1; xrun.status = &status;
    gDest = Destination{};
    gDest.vtbl = kDestinationVtable; gDest.refs = 1; gDest.name = stem.c_str(); gDest.nameLength = stem.size();
    gDest.directory = finalDirectory.c_str(); gDest.directoryLength = finalDirectory.size();
    gDest.wantPath = req.signalPath; gDest.pathBefore = gDest.pathAfter = -1; gDest.calls = &xrun.calls; gDest.status = nullptr;
    ++xs.attempts;
    auto body = [&] { NativeRegionCacheScope regions; runExport(req, xrun, directory, stem, target); };
    const bool guarded = H16_GUARD(body, "host16_project_export");
    gDest.status = nullptr;   // the mapping ends with this request
    if (xrun.calls) consumeRung(pc::kExportRung, "audio_export_consumed_the_w14_rung");
    if (!guarded) {
        state.hostFault = true; latch("w14_export", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        ++xs.refusals;
        fputs("\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"executed\":", f); fputs(xrun.exported ? "true" : xrun.attempted ? "null" : "false", f);
        fprintf(f, ",\"submitted\":%s,\"result_unknown\":%s", jb(xrun.attempted), jb(xrun.attempted));
        fprintf(f, ",\"host_calls_this_request\":%u,\"write_level_consumed\":%s,", xrun.calls, jb(xrun.calls != 0)); emitLevelMembers(f);
        fputs(",\"gate\":", f); emitGateLog(f, true); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
        return;
    }
    if (!xrun.exported) {
        if (xrun.imageDiffers) latch("w14_export", gateLog.why ? gateLog.why : xrun.why);
        else if (mx::mismatch) latch("w14_export", mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch");
        else if (gateLog.why && strstr(gateLog.why, "mismatch")) latch("w14_export", gateLog.why);
        ++xs.refusals;
        fputs("\"ok\":false,\"error\":", f); js(f, xrun.why ? xrun.why : "audio_export_not_started");
        fprintf(f, ",\"executed\":false,\"submitted\":false,\"native_called\":null,\"stock_rate_list_size\":%u,\"host_calls_this_request\":%u,\"write_level_consumed\":%s,",
                xrun.listed, xrun.calls, jb(xrun.calls != 0));
        emitLevelMembers(f); fputs(",\"gate\":", f); emitGateLog(f, true);
        // rateList, factory and settings act on the transient export object. Only
        // the export itself can touch the project. A fault still goes to the earlier branch.
        fputs(",\"project_touched\":false,\"host_verified_on_build\":false}", f);
        return;
    }
    status.verifying();
    wuse(); ++xs.exported;
    Job& job = newJob();
    job.id = ++xs.nextJob; job.root = req.root; job.statusObservable = status.observable();
    wmemcpy(job.target, target.c_str(), target.size()); job.target[target.size()] = 0;
    job.rate = req.sampleRate; job.bits = req.bits; job.floatFormat = req.floatFormat; job.serial = req.channelSerial; job.start = req.startSeconds; job.length = req.lengthSeconds;
    job.nativeResult = xrun.nativeResult; job.startedMs = xrun.startedMs; job.finishedMs = xrun.finishedMs;
    job.nameCalls = gDest.nameCalls; job.directoryCalls = gDest.directoryCalls; job.formatCalls = gDest.formatCalls;
    job.wantPath = gDest.wantPath; job.pathBefore = gDest.pathBefore; job.pathAfter = gDest.pathAfter; job.pathApplied = gDest.pathApplied; job.pathError = gDest.pathError;
    readProduct(job.target, job.atFinish);
    const auto result = mw::classifyTerminal(job.nativeResult, job.atFinish.exists, productMatches(job, job.atFinish));
    job.state = result.state; job.failure = result.failure;
    if (job.nativeResult == 0 && wholeProduct(job, job.atFinish)) { job.state = TState::Completed; job.failure = nullptr; }
    if (job.state == TState::Completed) ++xs.completed;
    const bool projectStable = freshProject(req.root, ws.scopeEpoch);
    status.finished();
    fprintf(f, "\"ok\":%s", jb(job.state == TState::Completed && projectStable));
    emitJob(f, job, job.atFinish, false);
    fprintf(f, ",\"channel_serial\":%u,\"channel_kind\":", req.channelSerial); js(f, req.channelKind.c_str());
    fprintf(f, ",\"native_vstchannel_verified\":true,\"stock_rate_list_size\":%u,\"active_project_unchanged\":%s,\"target_existed_before\":false,\"overwrite\":\"refuse\","
               "\"progress_window\":\"stock_UProgressDialog_AudioExport\",\"dialog_path_used\":false",
            xrun.listed, jb(projectStable));
    fputs(",\"signal_path\":{\"requested\":", f); js(f, pathName(job.wantPath)); fputs(",\"before\":", f); js(f, pathName(job.pathBefore));
    fputs(",\"after\":", f); js(f, pathName(job.pathAfter)); fprintf(f, ",\"applied\":%s,\"error\":", jb(job.pathApplied)); js(f, job.pathError); fputc('}', f);
    // the 16 members
    fputs(",\"vstchannel_verified_by\":\"rtti_class_allowlist_and_the_stock_prologue_cast\",\"destination_call_order\":", f); js(f, gDest.order);
    fprintf(f, ",\"destination_released_by_host\":%s,\"interface_released\":%s,\"sandbox_root\":", jb(gDest.refs == 1), jb(xrun.released)); jw(f, root.c_str());
    fputs(",\"red_line\":{\"bridge_calls_or_reads_it\":false,\"export_body_reach_recorded\":", f);
    bool reach16 = false, reach15 = false;
    for (const auto& r : xp::kExportRedReach) if (!strcmp(r.id, "x.iface.export")) { reach16 = r.reaches16; reach15 = r.reaches15; }
    fprintf(f, "%s,\"fifteen_twin_reaches_too\":%s,\"gated\":false}", jb(reach16), jb(reach15));
    fprintf(f, ",\"host_calls_this_request\":%u,\"write_level_consumed\":true,", xrun.calls); emitLevelMembers(f);
    fputs(",\"gate\":", f); emitGateLog(f, true);
    fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}

// ── poll / cancel (no host call; the 15 replies) ──
static void opPoll(FILE* f, const char* op, bool cancel) {
    const char* wire = strchr(op, ':');
    mw::JobRequest req;
    if (const char* bad = wire ? mw::parseJob(wire + 1, req) : "invalid_audio_export_job_wire") return refuse(f, bad);
    if (req.pid != GetCurrentProcessId()) return refuse(f, "audio_export_pid_mismatch");
    Job* j = findJob(req.job);
    if (!j) return refuse(f, "unknown_audio_export_job");
    static Product now; readProduct(j->target, now);
    if (!cancel) {
        const bool stillValid = j->state != TState::Completed || productMatches(*j, now);
        fprintf(f, "\"ok\":%s,\"terminal\":true", jb(stillValid));
        emitJob(f, *j, now, true);
        fputs(",\"verification\":\"independent_RIFF_WAVE_parse_and_SHA256\"", f);
        return readTail(f);
    }
    // The stock run ended inside start_headless_audio_export (synchronous): report the terminal truth, claim no cancellation.
    fputs("\"ok\":false,\"error\":\"job_already_terminal_synchronous_run_no_in_flight_cancel\",\"cancel_applied\":false", f);
    emitJob(f, *j, now, true);
    fprintf(f, ",\"stock_cancel_observed\":false,\"stock_cancel_flag_reported\":%s,\"leftover_file_present\":%s,\"cleanup_performed\":false,"
               "\"stock_cancel_path\":\"UProgressDialog AudioExport during the run (param 0x1e AudioExportWasCanceled)\"",
            jb(j->nativeResult == 0), jb(now.exists));
    readTail(f);
}
// Deploy 21, read only: are the signal-path pins of this exact image intact (no export, no write)?
static void opInspectSignalPath(FILE* f) {
    bool ok = false;
    auto body = [&] { NativeRegionCacheScope regions; ok = state.base && signalPinsOk() && xfixed("x.sigPath.setter").ok; };
    if (!H16_GUARD(body, "host16_project_export_signal_pins")) ok = false;
    fprintf(f, "\"ok\":true,\"read_only\":true,\"signal_path_supported\":%s,\"values\":[\"wet\",\"dry\",\"complete\",\"complete_master_fx\"],\"stock_default_field\":\"export job +0xb4\"", jb(ok));
    readTail(f);
}

// ── report / ladder members ──
static void report(FILE* f, bool* stageOk) {
    fputs(",\"export_targets\":[", f);
    bool all = true;
    for (size_t i = 0; i < xp::kExportTargetCount; ++i) {
        const auto& e = xp::kExportTargets[i];
        cg::GateResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = cg::check(state.report.image, state.base, 0, &e, true, Reader{}, state.base + e.vtableRva); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_project_export_report_gate")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        all = all && r.ok;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, e.id); fputs(",\"rung\":14,\"object_source\":\"image_vtable_not_instantiated_before_use\",\"expected_class\":", f); js(f, e.rttiClass);
        fprintf(f, ",\"slot\":%u,\"expected_target_rva\":", e.slot); jhex(f, e.targetRva); fprintf(f, ",\"export_gate_ok\":%s,\"rung_why\":", jb(r.ok)); js(f, r.why); fputc('}', f);
    }
    fputs("],\"export_bodies\":[", f);
    for (size_t i = 0; i < xp::kExportBodyCount; ++i) {
        cg::BodyResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = xbody(xp::kExportBodies[i].id); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_project_export_report_body")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        all = all && r.ok;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, xp::kExportBodies[i].id); fprintf(f, ",\"called\":%s,\"export_digest_ok\":%s,\"rung_why\":", jb(xp::kExportBodyCalled[i]), jb(r.ok)); js(f, r.why); fputc('}', f);
    }
    fputs("],\"export_fixed_functions\":[", f);   // R18-F: gate kind "fixed-address function"
    bool comma = false;
    for (const auto& x : host16::fixed::kRows) {
        if (x.rung != pc::kExportRung) continue;
        cg::BodyResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = xfixed(x.id); };
        if (!state.report.passed) r.why = "read_chain_self_check_failed";
        else if (!H16_GUARD(body, "host16_project_export_report_fixed")) { rc::resetInPlace(r); r.why = "read_chain_guarded_read_fault"; }
        all = all && r.ok;
        if (comma) fputc(',', f);
        comma = true;
        fputs("{\"id\":", f); js(f, x.id); fputs(",\"fifteen_rva\":", f); jhex(f, x.rva15);
        fprintf(f, ",\"fifteen_match_permille\":%u,\"calls_aligned\":\"%u/%u/%u\"", x.similarityPermille, x.callsAligned, x.calls16, x.calls15);
        fprintf(f, ",\"fixed_gate_ok\":%s,\"rung_why\":", jb(r.ok)); js(f, r.why); fputc('}', f);
    }
    bool data = false, signal = false;
    auto pins = [&] { NativeRegionCacheScope regions; data = true; for (const auto& p : xp::kExportDataPins) data = data && bytePin(p); signal = signalPinsOk(); };
    if (!state.report.passed || !H16_GUARD(pins, "host16_project_export_report_pins")) data = signal = false;
    all = all && data;
    fprintf(f, "],\"export_destination_pins_ok\":%s,\"export_signal_path_pins_ok\":%s,\"export_red_line_reach\":[", jb(data), jb(signal));
    for (size_t i = 0; i < sizeof(xp::kExportRedReach) / sizeof(xp::kExportRedReach[0]); ++i) {
        const auto& r = xp::kExportRedReach[i];
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, r.id); fprintf(f, ",\"reaches_inside_host\":%s,\"fifteen_twin_reaches\":%s,\"path\":", jb(r.reaches16), jb(r.reaches15)); js(f, r.path16);
        fputs(",\"bridge_calls_it\":false,\"gated\":false}", f);
    }
    fputc(']', f);
    if (!all) stageOk[pc::kExportRung] = false;
}
static void ladderMembers(FILE* f) {
    fprintf(f, ",\"export\":{\"attempts\":%llu,\"exported\":%llu,\"completed\":%llu,\"refusals\":%llu,\"jobs_kept\":%u,\"status_observer\":true,\"new_wav_directory_v1\":%s}", xs.attempts, xs.exported, xs.completed, xs.refusals, xs.count, jb(!hasFileRoot()));
}
static void ladderTargets(FILE* f, bool& comma) { for (const auto& t : xp::kExportTargets) { if (comma) fputc(',', f); comma = true; js(f, t.id); } }

// ── routing ──
static constexpr const char* kOps[] = {"start_headless_audio_export", "poll_headless_audio_export", "cancel_headless_audio_export", "inspect_headless_audio_export_signal_path"};
static bool owns(const char* op, size_t n) { for (const char* name : kOps) if (strlen(name) == n && !memcmp(name, op, n)) return true; return false; }
static void dispatch(FILE* f, const char* op, size_t n) {
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    if (is("start_headless_audio_export")) return opStart(f, op);
    if (is("poll_headless_audio_export")) return opPoll(f, op, false);
    if (is("cancel_headless_audio_export")) return opPoll(f, op, true);
    return opInspectSignalPath(f);
}
}  // namespace ex
