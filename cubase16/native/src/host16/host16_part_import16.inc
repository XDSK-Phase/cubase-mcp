// import_midi_file_headless: one track of a .mid file into an existing MIDI Part, one history entry (lane "partgeo"). Inside namespace wr.
// 15: p0_smf_import_operation.inc (grammar, checks, reply, receipt controls), p0_smf_import_plan.hpp (same events, with FF05 and FF01 counts).
// The events become rows of the ordinary MIDI edit of 16 (applyParsed): staging, Submit, readback and Undo are the ones of that edit.
namespace import16 {
using p0_smf_import::Content; using p0_smf_import::Item; using p0_smf_import::Kind;
struct Owner { uint64_t request = 0; unsigned long long serial = 0; uintptr_t root = 0; };
static Owner owner;                          // the import whose receipt is still held
static std::string& sysexText() { static auto* const p = new std::string; return *p; }   // borrowed by the rows while the edit runs; nothing is constructed when the DLL loads

template<class T> static bool number(std::string_view s, T& v) {
    if (s.empty() || (s.size() > 1 && s.front() == '0')) return false;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v); return r.ec == std::errc{} && r.ptr == s.data() + s.size();
}
static bool take(std::string_view& wire, std::string_view key, std::string_view& field) {
    if (wire.substr(0, key.size()) != key) return false;
    wire.remove_prefix(key.size()); field = wire.substr(0, wire.find(':')); wire.remove_prefix(field.size()); return !field.empty();
}
struct Request { p5::Request part; unsigned track = 0; p0_smf::Tick origin = 0; std::wstring path; };
static bool parse(const char* args, Request& q) {
    const char* tail = args ? strstr(args, ":source_track=") : nullptr; if (!tail) return false;
    const std::string target(args, tail); std::string_view wire(tail), track, origin, source;
    return p5::parse(target.c_str(), q.part, true) && take(wire, ":source_track=", track) && take(wire, ":project_tick=", origin) && take(wire, ":source_path_utf8_hex=", source) &&
           wire.empty() && number(track, q.track) && number(origin, q.origin) && !(q.path = p0_smf_disk::decodePath(source)).empty();
}
// A position in ticks of the Part; it may be a fraction, as on 15. Negative before the content zero of a Part whose left edge was pulled out:
// 15 takes such events (p0_smf_import_operation.inc:118-128 asks for the edges of the Part only).
static const char* rowsOf(const Request& q, const Content& content, const PartFrame& pf, unsigned ppqn, size_t& count) {
    static constexpr const char outside[] = "midi_file_events_outside_destination_part";
    if (!ppqn) return outside;
    if (content.items.size() > wc::kMaxRows) return "file_track_exceeds_native_single_insert_transaction_capacity";
    // The file route bypasses parseRows. Reserve the same dynamic table it
    // would, even on a cold bridge or after a much smaller previous edit.
    reqRows.restart();
    if (!reqRows.room(content.items.size())) return host16_rows::kNoMemory;
    size_t text = 0; for (const Item& x : content.items) { if (x.sysex.size() > wc::kMaxSysEx) return "sysex_payload_size_unrepresentable"; text += x.sysex.size() * 2; }
    sysexText().clear(); sysexText().reserve(text);   // the rows point into it: it must not move
    const double first = pf.clock.start, last = pf.clock.end;   // project ticks, whatever unit the Part is stored in
    count = 0;
    for (const Item& x : content.items) {
        if (q.origin >= 0x20000000000000ull || x.start >= 0x20000000000000ull || x.end >= 0x20000000000000ull) return outside;
        const double a = static_cast<double>(q.origin) + static_cast<double>(x.start) * 480.0 / ppqn, b = static_cast<double>(q.origin) + static_cast<double>(x.end) * 480.0 / ppqn;
        // D156 p0_smf_import_operation.inc:91-97. The wire parser's local
        // tick limit is unrelated to the project's exact integer range.
        if (a >= 0x1.0p53 || b >= 0x1.0p53 || a < first || a >= last || b > last) return outside;
        wc::Row& r = reqRows[count++]; r = wc::Row{};
        if (!std::isfinite(r.tick = a - pf.origin)) return outside;
        r.beforeZero = r.hasTick = r.hasChannel = r.hasValue = true; r.channel = static_cast<int>(x.channel); r.value = static_cast<int>(x.value); r.number = static_cast<int>(x.key);
        switch (x.kind) {
            case Kind::Note:
                r.op = wc::RowOp::InsertNote; r.hasNumber = r.hasLength = true; if (b <= a) return "midi_note_length_collapsed_in_project_time_map";
                if (!std::isfinite(r.length = b - a)) return outside;
                if (x.release >= 0) { r.hasRelease = true; r.release = x.release; } break;
            case Kind::Control: r.op = wc::RowOp::InsertCC; r.hasNumber = true; break;
            case Kind::Program: r.op = wc::RowOp::InsertFamily; r.family = wc::Family::Program; break;
            case Kind::Pressure: r.op = wc::RowOp::InsertFamily; r.family = wc::Family::Pressure; break;
            case Kind::Bend: r.op = wc::RowOp::InsertFamily; r.family = wc::Family::Bend; break;
            case Kind::PolyPressure: r.op = wc::RowOp::InsertFamily; r.family = wc::Family::Poly; r.hasNumber = true; break;
            case Kind::SysEx: {
                r.op = wc::RowOp::InsertSysex; r.hasChannel = r.hasValue = false; const size_t at = sysexText().size();
                for (const uint8_t c : x.sysex) { static constexpr char d[] = "0123456789abcdef"; sysexText().push_back(d[c >> 4]); sysexText().push_back(d[c & 15]); }
                r.hex = sysexText().data() + at; r.hexCount = x.sysex.size(); break;
            }
        }
    }
    return nullptr;
}
// The import projects file ticks before entering the shared MIDI edit.
// That edit independently resolves the destination again and may stage
// many rows. Keep the original units and map through both boundaries.
struct Projection {
    uintptr_t root = 0, list = 0, data = 0;
    p5::Units units{};
    mr::Clock16 clock{};
    p5::clock16::Timeline tempo;
    bool begin(uintptr_t project, const p5::Frame& target, const PartFrame& pf) {
        root = project; list = target.list; data = target.item.data;
        units = target.units; clock = pf.clock;
        if (pf.data != data || pf.binding.list != list || pf.binding.track != target.part.track ||
            clock.track != units.track.kind || clock.content != units.content.kind ||
            pf.start != target.part.g[0] || pf.length != target.part.g[1] || pf.offset != target.part.g[2]) return false;
        // For a tick Part no map has been used yet. The first live map is
        // already read by applyParsed; do not consult a previous request.
        if (clock.stored()) return true;
        if (!tempo.readable(root) || !tbr::tempo.secondsOk) return false;
        tempo.capture();
        return true;
    }
};
static Projection projection;
static const char* checkTime(bool beforeSubmit) {
    const auto& original = projection.clock;
    const auto& live = frames[0].clock;
    if (frames[0].data != projection.data || frames[0].binding.list != projection.list ||
        original.track != live.track || original.content != live.content ||
        original.start != live.start || original.end != live.end || original.origin != live.origin ||
        original.zero != live.zero || original.period != live.period) return "midi_import_destination_time_domain_changed";
    bool same = false;
    auto read = [&] {
        NativeRegionCacheScope regions;
        p5::Units now;
        same = now.read(projection.list, projection.data) && now.same(projection.units);
        if (same && beforeSubmit) tbr::readTempo(projection.root);
    };
    if (!H16_GUARD(read, "host16_import_time")) {
        tbr::markFault(); return "midi_import_time_snapshot_unreadable";
    }
    if (!same) return "midi_import_destination_time_domain_changed";
    auto& tempo = projection.tempo;
    if (!tempo.readable(projection.root) || (!original.stored() && !tbr::tempo.secondsOk))
        return "midi_import_time_snapshot_unreadable";
    if (!beforeSubmit && original.stored()) tempo.capture();
    else if (!tempo.current()) return "project_or_time_map_changed_before_midi_import";
    return nullptr;
}
static void run(FILE* f, const char* args) try {
    if (!needLevel(f, 4)) return;
    Request q; if (!requestIdNow || !parse(args, q) || q.part.pid != GetCurrentProcessId()) return refuseWrite(f, "explicit_project_destination_part_and_midi_source_required");
    if (const char* why = hostCallRefusal()) return refuseWrite(f, why);
    p0_smf::Bytes bytes; if (const char* why = p0_smf_disk::read(q.path, bytes)) return refuseWrite(f, why);
    p0_smf::File file; char digest[65]{}; Content content;
    if (!p0_smf::read(p0_smf::view(bytes), file) || q.track >= file.tracks.size() || !host16_parts_smf::byteDigest(bytes, digest)) return refuseWrite(f, "valid_smf_and_zero_based_file_track_required");
    if (file.division & 0x8000) return refuseWrite(f, "smpte_division_import_requires_time_based_projection");
    if (const char* why = p0_smf_import::projectTrack(file.tracks[q.track], static_cast<size_t>(INT_MAX), content)) return refuseWrite(f, why);
    static Registry g; static TransportMemory t; static History h; static p5::Frame frame; rc::resetInPlace(frame); gateLogReset();
    if (!freshProject(q.part.root, state.scopeEpoch) || !guardedRegistry(g) || g.activeRoot != q.part.root) return refuseWrite(f, "qualified_active_project_and_480_ppqn_native_profile_required");
    if (!guardedTransportMemory(t, g.activeRoot) || !guardedHistory(h, g.activeRoot)) return refuseWrite(f, "project_history_and_transport_required");
    if (const char* busy = userBusy(&t, &h, Take::Serve)) return wbusy(f, busy);   // 15 existing_part_insert.inc:139,205: a take is served, any other open group waits
    if (const char* why = p5::snapshot(q.part, frame, p5::Purpose::Insert)) return refuseWrite(f, why);
    uintptr_t data = 0; bool own = false;
    auto shared = [&] { NativeRegionCacheScope regions; own = split16::dataOf(frame.part.obj, data) && split16::alone(data, frame.part.obj); };
    if (!H16_GUARD(shared, "host16_part_import_shared") || !own) return refuseWrite(f, "complete_unshared_destination_part_required");
    static EditReq e; rc::resetInPlace(e); e.part = q.part.id; e.root = g.activeRoot; e.hasPart = e.hasHistory = true;
    if (!guardedPart(frames[0], frameRows[0], e.part, g)) return refuseWrite(f, frames[0].error);
    if (!projection.begin(e.root, frame, frames[0])) return refuseWrite(f,"midi_import_destination_time_domain_changed");
    e.smfTimeCheck = &checkTime;
    if (const char* why = rowsOf(q, content, frames[0], file.division, e.count)) return refuseWrite(f, why);
    e.expectedPart = frames[0].token; e.expectedHistory = h.token;
    rc::resetInPlace(editOutcome); editOutcome.watched = true;
    fputs("\"edit\":{", f); applyParsed(f, e); editOutcome.watched = false; sysexText().clear();
    const EditOutcome& o = editOutcome; const bool verified = o.ok && (o.own || o.take);
    if (verified && o.own) owner = Owner{requestIdNow, o.serial, e.root};
    const char* const why = verified ? nullptr : o.untouched ? "cubase_did_not_apply_the_insert_while_recording" : o.why ? o.why : "midi_import_effect_or_history_unverified";
    fprintf(f, ",\"ok\":%s,\"mutation_request_id\":%llu,\"receipt_id\":%llu,\"submitted\":%s,\"effect_verified\":%s,\"independent_fresh_readback\":%s,\"history_ownership\":%s,\"restored_by_owned_undo\":%s,"
               "\"source_track\":%u,\"source_ppqn\":%u,\"ignored_meta_event_count\":%zu,\"ignored_lyric_event_count\":%zu,\"ignored_text_event_count\":%zu,\"source_sha256\":\"%s\",\"part_id\":\"%llx\",\"state_unknown\":%s,\"after\":{\"new_event_ids\":[",
            jb(verified), static_cast<unsigned long long>(requestIdNow), verified && o.own ? o.serial : 0ull, jb(o.submitted), jb(verified), jb(o.readback), jb(o.own), jb(o.restored), q.track, unsigned(file.division),
            content.ignoredMetaEvents, content.ignoredLyrics, content.ignoredText, digest, static_cast<unsigned long long>(e.part), jb(o.unknown));
    if (verified) for (unsigned i = 0; i < o.created; ++i) fprintf(f, "%s\"%llx\"", i ? "," : "", static_cast<unsigned long long>(newIds[i]));
    fputs("]}", f); if (o.take) { fputs(",\"recording\":true", f); takeReply(f, o.ok, o.untouched); }   // 15 insert_transaction_core.hpp:42-48: content alone, no receipt
    fputs(",\"error\":", f); js(f, o.busy ? "host_busy" : why);
    if (o.busy) { fputs(",\"busy_reason\":", f); js(f, why); fputs(",\"counted_as_failure\":false,\"retry\":\"later\",\"yielded_to_user\":true", f); }
    fprintf(f, ",\"project_touched\":%s}", o.unknown ? "null" : jb(o.submitted && !o.restored && !o.untouched));
} catch (const std::exception&) { editOutcome.watched = false; refuseWrite(f, "midi_import_allocation_failed"); }

enum class Control { Retain, Undo, Reconcile, Acknowledge };
static void control(FILE* f, const char* args, Control action) {
    if (!needLevel(f, 4)) return;
    unsigned pid = 0; unsigned long long root = 0; int used = 0; uint64_t request = 0, serial = 0; std::string_view a, b, c;
    if (!args || sscanf_s(args, "expected_pid=%u:expected_root=%llx:%n", &pid, &root, &used) != 2 || !used || pid != GetCurrentProcessId()) return refuseWrite(f, "fresh_midi_import_receipt_scope_required");
    std::string_view wire(args + used);
    if (!take(wire, "mutation_request_id=", a) || !take(wire, ":receipt_id=", b) || (action == Control::Acknowledge && (!take(wire, ":acknowledge_unknown_effect=", c) || c != "1")) || !wire.empty() ||
        !number(a, request) || !number(b, serial) || !request || !serial || owner.request != request || owner.serial != serial || owner.root != root)
        return refuseWrite(f, "matching_midi_import_mutation_and_receipt_required");
    if (action == Control::Acknowledge) return refuseWrite(f, "acknowledgement_requires_unverified_midi_import");   // 16 keeps a receipt only for a verified import
    if (action == Control::Undo) {
        char op[120]; snprintf(op, sizeof(op), "undo_16_midi_edit:receipt=%llu:expected_root=%llx", static_cast<unsigned long long>(serial), root);
        rc::resetInPlace(undoRun); rc::resetInPlace(editOutcome); editOutcome.watched = true; fputs("\"edit\":{", f); opUndoEdit(f, op); editOutcome.watched = false;
        const bool ok = undoRun.executed && !undoRun.takeover && undoRun.historyBack && undoRun.restoredContent;
        if (ok) owner = Owner{};
        fprintf(f, ",\"ok\":%s,\"undo_called\":%s,\"restored_before_snapshot\":%s,\"native_undo_verified\":%s,\"error\":", jb(ok), jb(undoRun.cmd.attempted), jb(ok), jb(ok));
        js(f, ok ? nullptr : editOutcome.busy ? "host_busy" : editOutcome.why ? editOutcome.why : undoRun.why ? undoRun.why : "midi_import_undo_unverified");
        if (editOutcome.busy) { fputs(",\"busy_reason\":", f); js(f, editOutcome.why); fputs(",\"counted_as_failure\":false,\"retry\":\"later\"", f); }
        fputc('}', f); return;
    }
    static Registry g; static History h; static TransportMemory t; KeptReceipt* const kept = receipt.valid && receipt.serial == serial ? nullptr : keptReceipt(serial);
    if (!guardedRegistry(g) || g.activeRoot != root || !guardedHistory(h, root) || !guardedTransportMemory(t, root)) return refuseWrite(f, "verified_midi_import_receipt_in_active_project_required");
    if (action == Control::Retain) {   // 15 releases without another look at the Part
        Receipt* const held = kept ? &kept->r : receipt.valid && receipt.serial == serial ? &receipt : nullptr;
        if (!held || held->root != root) return refuseWrite(f, "matching_midi_import_receipt_not_held");
        held->valid = false;
        owner = Owner{}; fputs("\"ok\":true,\"retained_effect_verified\":true,\"owned_receipt_released\":true,\"history_undo_executed\":false,\"project_touched\":false}", f); return;
    }
    if (const char* busy = userBusy(&t, &h, Take::Refuse)) return wbusy(f, busy);   // 15 existing_part_insert.inc:291
    const Receipt* const r = kept ? &kept->r : receipt.valid && receipt.serial == serial ? &receipt : nullptr;   // reconcile: only when the Part is as before the import, as 15
    if (!r || h.top.entry != r->previousEntry || !guardedPart(frames[1], frameRows[1], r->part, g) || frames[1].token != r->beforeToken) return refuseWrite(f, "insert_reconcile_requires_exact_before_and_verified_history_boundary");
    if (kept) kept->r.valid = false; else receipt.valid = false;
    owner = Owner{}; fputs("\"ok\":true,\"read_only\":true,\"native_undo_called\":false,\"before_snapshot_and_history_verified\":true,\"receipt_reconciled\":true,\"next_insert_allowed\":true,\"project_touched\":false}", f);
}
static bool dispatch(FILE* f, const char* op, size_t n) {
    static constexpr struct { const char* name; Control c; } controls[] = {{"retain_midi_file_import", Control::Retain}, {"undo_midi_file_import", Control::Undo}, {"reconcile_midi_file_import", Control::Reconcile}, {"acknowledge_midi_file_import", Control::Acknowledge}};
    auto is = [&](const char* name) { return n == strlen(name) && !strncmp(op, name, n); };
    if (is("import_midi_file_headless")) { run(f, argsOf(op)); return true; }
    for (const auto& x : controls) if (is(x.name)) { control(f, argsOf(op), x.c); return true; }
    return false;
}
}  // namespace import16
