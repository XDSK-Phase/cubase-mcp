#pragma once
// P5 C-O5. W1 is memory only. W14 publishes a new file as in 15, subject to
// an explicit sandbox if bound. Where the events lie in project ticks is asked from the host for each Part (host16_part_smf16.inc).
namespace p5 {
namespace sm = host16_parts_smf;
namespace fs = host16_project_fs;
namespace lw = p0_project_lifecycle_wire;

struct Request {
    unsigned pid = 0; uintptr_t root = 0, id = 0; unsigned depth = 0;
    uint32_t path[tr::kMaxDepth + 2] = {};
    std::wstring destination;
};
static bool parse(const char* args, Request& q, bool audit, bool scopedFile = true) {
    unsigned long long root = 0; int used = 0;
    if (!args || sscanf_s(args, "expected_pid=%u:expected_root=%llx:part_path=%n", &q.pid, &root, &used) != 2 ||
        !used || !q.pid || !root) return false;
    char prefix[128]{};
    snprintf(prefix, sizeof(prefix), "expected_pid=%u:expected_root=%llx:part_path=", q.pid, root);
    if (strlen(prefix) != static_cast<size_t>(used) || strncmp(args,prefix,used)) return false;
    q.root = root;
    const char* path = args + used;
    const char* key = strchr(path, ':');
    if (!key || strncmp(key, ":part_id=", 9) || !partPathParse(path, key - path, q.path, q.depth)) return false;
    const char* value = key + 9;
    const char* end = strchr(value, ':');
    uint64_t id = 0;
    if (*value == '0' || !wc::parseHex64(value, end ? static_cast<size_t>(end - value) : strlen(value), id) ||
        id <= ttp::kGeneric) return false;
    q.id = id;
    if (audit) return !end;
    constexpr char field[] = ":dest_path_utf8_hex=";
    if (!end || strncmp(end, field, sizeof(field)-1)) return false;
    if (!scopedFile) return !(q.destination = p0_smf_disk::decodePath(end + sizeof(field)-1)).empty();
    else {
    std::string utf8;
    if (!lw::hexDecode(end + sizeof(field)-1, utf8) ||
        !fs::toWide(utf8, q.destination)) return false;
    return !host16_project_core::lexicalPathError(q.destination);
    }
}
struct Units {
    mr::Domain16 track{}, content{};
    bool read(uintptr_t list, uintptr_t data) {
        return mr::domainOf(list, track) && mr::domainOf(data, content);
    }
    static bool equal(const mr::Domain16& a, const mr::Domain16& b) {
        // +8 is a provider pointer in tick domains, not a floating point
        // period. +16 belongs to the providers, not the periodic unit.
        return a.kind == b.kind && !memcmp(&a.period, &b.period, sizeof(a.period)) &&
               (a.periodic() || a.payload == b.payload);
    }
    bool same(const Units& b) const { return equal(track, b.track) && equal(content, b.content); }
};
struct Frame {
    pm::Item item{};
    PartTarget part{};
    uintptr_t list = 0;
    uint64_t tree = 0;
    Units units{};
    bool instrument = false, storedWitness = false;
    unsigned midiCount = 0, scoreCount = 0;
    clock16::LengthDomains lengths{};
};
// An unpopulated tempo cache is immaterial ONLY if the project's 480 PPQ are
// already the units stored in every field consumed by makeSMF.
enum class Purpose { Export, Audit, Insert };
static const char* snapshot(const Request& q, Frame& frame, Purpose purpose, bool cold=false) {
    if (!readTree(pNow, q.root)) return pNow.error ? pNow.error : "smf_tree_read_failed";
    frame.tree = pNow.token;
    if (const char* why = resolvePart(q.id, q.path, q.depth, frame.part)) return why;
    frame.instrument = !strcmp(frame.part.container, "a.instrumentTrack.container(memory)");
    const char* why = nullptr;
    auto read = [&] {
        NativeRegionCacheScope regions;
        if ((why = beginPartContent()) != nullptr) return;
        if (!twbody(pp::kPpq).ok) { why = "smf_480_ppqn_pin_mismatch"; return; }
        mr::DirPart dp{};
        mr::ScoreView301 inventory304{};
        inventory304.siblings303 = true;
        if ((why = concretePart(frame.part.obj, frame.part.track, frame.part.g, dp, frame.item, false, true, &inventory304)) != nullptr) return;
        if (frame.item.count < mr::rowCount) { why = "smf_row_count_changed"; return; }
        frame.midiCount = mr::rowCount;
        frame.scoreCount = frame.item.count - mr::rowCount;
        frame.list = dp.list;
        if (!frame.units.read(dp.list, dp.data)) { why="smf_part_time_domains_unreadable"; return; }
        // Import never converts an existing note's duration. Its content
        // and identity remain covered by the ordinary insert transaction.
        if (purpose == Purpose::Insert) return;
        if ((why = clock16::captureLengths(frame.lengths)) != nullptr) return;
        if (cold) {
            mr::Clock16 clock;
            mr::clockOf(dp,clock); // retain the descriptor pins for both cold paths
            if (clock.why || clock.track != frame.units.track.kind || clock.content != frame.units.content.kind) {
                why="smf_requires_a_host_confirmed_tempo_map_for_time_conversion"; return;
            }
            frame.storedWitness = clock.stored() && !frame.lengths.periodic;
            // A real export can ask its existing Part converter. It still
            // needs a validated host cache before any bytes can escape.
            if (purpose == Purpose::Audit && !frame.storedWitness)
                why="smf_requires_a_host_confirmed_tempo_map_for_time_conversion";
        }
    };
    if (!H16_GUARD(read, "host16_p5_smf_frame")) return "smf_guarded_frame_fault";
    if (mr::identityMismatch) latch("midi_read", why ? why : "midi_read_identity_mismatch");
    return why;
}
static bool sameFrame(const Frame& a, const Frame& b) {
    return a.list == b.list && a.instrument == b.instrument && a.storedWitness == b.storedWitness && a.units.same(b.units) &&
           !memcmp(a.part.g, b.part.g, sizeof(a.part.g)) &&
           a.item.id == b.item.id && a.item.track == b.item.track && a.item.data == b.item.data &&
           a.lengths.stamp == b.lengths.stamp && a.lengths.ticks == b.lengths.ticks &&
           a.lengths.periodic == b.lengths.periodic && a.item.count == b.item.count &&
           a.midiCount == b.midiCount && a.scoreCount == b.scoreCount && a.item.music == b.item.music;
}
static bool tempoReady(uintptr_t root,bool& requireTicks) {
    requireTicks=false;
    tbr::resetTimeBase();
    auto read = [&] { NativeRegionCacheScope regions; tbr::readTempo(root); };
    if (!H16_GUARD(read, "host16_p5_smf_tempo")) { tbr::markFault(); return false; }
    if (!tbr::tempo.snap || !tbr::tempo.secondsOk || !tbr::tempo.secondsSource) return false;
    if (wc::secondsSourceConfirmed(tbr::tempo.secondsSource)) return true;
    requireTicks=!strcmp(tbr::tempo.secondsSource,"tempo_map_replica_bridge_recomputed");
    return requireTicks;
}
static bool payload(const mr::MRow& r) {
    if (!r.sysex || r.payloadWhy || r.sysexCount < 2 || static_cast<unsigned>(r.sysexCount) > mr::kSysexMaxBytes) return false;
    bool ok = false;
    auto read = [&] {
        NativeRegionCacheScope regions;
        ok = mr::payloadUnchanged(r) && rd(r.sysexData, mr::sysexBytes, r.sysexCount) &&
             mr::payloadHash(mr::sysexBytes, r.sysexCount) == r.payloadHash;
    };
    return H16_GUARD(read, "host16_p5_smf_payload") && ok;
}
static const char* makeSMF(const Frame& frame, sm::Product& result, bool place) {
    auto conversion = [](double, double) { return true; };   // 15 rounds to the nearest tick and counts it (p0_smf_export_operation.inc:42-50); no second conversion decides
    const bool own = place && !clock16::stored;   // at least one start or duration required conversion
    if (!(own ? result.begin(0, 0, clock16::endTick, conversion) : result.begin(frame.part.g[0], frame.part.g[2], frame.part.g[1], conversion))) return "smf_part_end_roundtrip_failed";
    if (frame.midiCount != mr::rowCount || frame.midiCount > mr::kMaxPartEvents ||
        frame.item.count != frame.midiCount + frame.scoreCount) return "smf_row_count_changed";
    for (unsigned i = 0; i < frame.midiCount; ++i) {
        mr::MRow row = mr::midiRows()[i];
        if (own) { row.local = clock16::spans()[i].start; row.length = clock16::spans()[i].end - clock16::spans()[i].start; }
        result.stats.failedRow = i+1; result.stats.failedId = row.id;
        // The existing MRow capture maps absent/empty lists to zero.
        // Count notes once, irrespective of attribute type or multiplicity.
        if (row.kind == mr::mt::Note) {
            if (row.attrWhy) result.stats.noteAttributesKnown = false;
            else if (row.attrHash) ++result.stats.noteAttributes;
        }
        if (row.sysex && !payload(row)) return "smf_sysex_payload_changed_or_unreadable";
        if (const char* why = result.add(row, row.sysex ? mr::sysexBytes : nullptr,
                                       row.sysex ? static_cast<size_t>(row.sysexCount) : 0u, conversion)) return why;
    }
    result.stats.failedRow = 0; result.stats.failedId = 0;
    return result.encode();
}
static void reply(FILE* f, const Request& q, const Frame& frame, bool audit, const char* why, const sm::Product& p, const sm::Publication& publication) {
    const auto& counts = p.stats;
    const char* domainWhy = audit ? "the_memory_audit_asks_the_host_nothing" : nullptr;
    const bool verified = !why && publication.verified && publication.moved;
    const bool ok = audit ? !why : verified;
    fprintf(f, "\"ok\":%s,\"read_only\":%s,\"effect_verified\":%s,\"file_published\":%s,\"project_edited\":false,"
               "\"submitted\":false,\"host_calls_this_request\":%llu,\"content_in_project_ticks\":%s,\"automatic_retry\":false,\"host_verified_on_build\":false,"
               "\"part_id\":\"%llx\",\"track_ref\":\"%llx\",\"track_kind\":\"%s\",\"stored_children\":%u,"
               "\"owner_0x38_raw\":%d,\"track_timebase_verified\":%s,\"domain_limit\":",
               jb(ok), jb(audit), jb(verified), jb(publication.moved), static_cast<unsigned long long>(audit ? 0 : clock16::calls), audit ? "null" : jb(clock16::stored), static_cast<unsigned long long>(q.id),
               static_cast<unsigned long long>(frame.part.track + ttp::kGeneric), frame.instrument ? "instrument" : "midi", frame.item.count,
               frame.units.track.kind, jb(!domainWhy));
    js(f, domainWhy);
    if (frame.storedWitness) fputs(",\"time_source\":\"stored_ticks_both_domains_verified_no_seconds_conversion\"",f);
    if (frame.lengths.ticks || frame.lengths.periodic)
        fprintf(f,",\"expression_length_domains\":{\"ticks\":%u,\"periodic\":%u}",frame.lengths.ticks,frame.lengths.periodic);
    if (audit && !why) {
        char digest[65]{};
        fprintf(f, ",\"candidate_only\":{\"stored_start\":%.17g,\"stored_length\":%.17g,\"stored_offset\":%.17g,"
                   "\"stored_origin\":%.17g,\"candidate_end_tick\":%llu,\"byte_count\":%zu,\"sha256\":",
                   frame.part.g[0], frame.part.g[1], frame.part.g[2], p.origin,
                   static_cast<unsigned long long>(p.track.end), p.bytes.size());
        js(f, sm::byteDigest(p.bytes, digest) ? digest : nullptr);
        fputc('}', f);
    }
    fprintf(f, ",\"families\":{\"notes\":%u,\"controls\":%u,\"program\":%u,\"pressure\":%u,\"pitch_bend\":%u,\"poly_pressure\":%u,\"sysex\":%u},"
               "\"stored_flags_not_encoded\":{\"muted\":%u,\"note_expression\":%u,\"curve_owners\":%u,\"score_events\":%u,\"note_attributes\":",
               counts.families[1], counts.families[2], counts.families[3], counts.families[4],
               counts.families[5], counts.families[6], counts.families[7], counts.muted, counts.expressions, counts.curved,
               frame.scoreCount);
    // encode() only keeps bytes for a complete, round-tripped SMF.
    if (!p.bytes.empty() && counts.noteAttributesKnown) fprintf(f, "%u", counts.noteAttributes);
    else fputs("null", f);
    fprintf(f, "},\"write_level_consumed\":%s,\"stage_cleanup_failed\":%s,\"failure_row_1_based\":",
               jb(publication.attempted), jb(publication.stageCleanupFailed));
    if (counts.failedRow) fprintf(f, "%u,\"failure_event_id\":\"%llx\"", counts.failedRow, static_cast<unsigned long long>(counts.failedId));
    else fputs("null", f);
    fprintf(f, ",\"after\":{\"file_verified\":%s,\"byte_count\":%zu,\"midi_event_count\":%zu,\"sha256\":", jb(verified),
               publication.moved ? p.bytes.size() : size_t(0), p.track.events.size());
    js(f, verified ? publication.digest : nullptr);
    fprintf(f, ",\"format\":0,\"ppqn\":480,\"rounded_tick_count\":%u,\"max_tick_rounding_error\":", counts.rounded);
    if (!p.bytes.empty()) fprintf(f, "%.17g", counts.maxTickRoundingError);
    else fputs("null", f);
    fputs(",\"tempo_map_exported\":false,\"meter_map_exported\":false,\"scope\":\"explicit_Part_stored_MIDI_1_0_events\"},\"error\":", f);
    js(f, why); fputs(",\"project_touched\":false}", f);
}

// A refused export after measuring the Part already made read calls.
// The zero-call preflight refusal would misrepresent this as no work.
static void conversionRefusal(FILE* f, const char* why) {
    if (!clock16::calls && !clock16::faulted) return refuseWrite(f,why);
    ++ws.refusals;
    fputs("\"ok\":false,\"error\":",f); js(f,why); emitLatchCause(f);
    fprintf(f,",\"submitted\":false,\"effect_verified\":false,\"file_published\":false,"
              "\"track_timebase_verified\":false,\"automatic_retry\":false,"
              "\"host_calls_this_request\":%llu,\"conversion_fault\":%s,",
            static_cast<unsigned long long>(clock16::calls),jb(clock16::faulted));
    emitLevelMembers(f);
    fprintf(f,",\"project_touched\":%s,\"host_verified_on_build\":false}",clock16::faulted ? "null" : "false");
}

static void exchange(FILE* f, const char* args, bool audit) {
    if (!audit && !host16_part_smf::exportOpen()) return refuseWrite(f, host16_part_smf::kOff);
    constexpr unsigned fileRung = host16_project_core::kExportRung;
    const unsigned level = audit ? 1 : fileRung;
    if (!needLevel(f, level)) return;
    sm::Publication publication{};
    try {
        Request q{};
        const bool scopedFile = !audit && pr::ps.smfFileScope;
        const std::wstring fileRoot = scopedFile ? pr::sandbox() : std::wstring{};
        if (!parse(args, q, audit, scopedFile) || !requestIdNow || q.pid != GetCurrentProcessId())
            return refuseWrite(f, "canonical_project_part_and_new_midi_destination_required");
        if (const char* why = hostCallRefusal()) return refuseWrite(f, why);
        const uintptr_t epoch = state.scopeEpoch;
        if (!freshProject(q.root, epoch)) return refuseWrite(f, "active_project_identity_mismatch");
        static History h; static TransportMemory transport;
        if (!guardedHistory(h, q.root) || !h.countsComplete || !guardedTransportMemory(transport, q.root))
            return refuseWrite(f, "smf_requires_readable_history_and_transport");
        if (const char* busy = userBusy(&transport, &h, Take::Refuse)) return wbusy(f, busy);   // 15 p0_smf_export_operation.inc:129: an idle history; playing or recording alone is no reason
        gateLogReset();
        bool requireTicks=false;
        if (!tempoReady(q.root,requireTicks)) return refuseWrite(f, "smf_requires_a_host_confirmed_tempo_map");
        static clock16::Timeline tempoBefore;
        tempoBefore.capture();
        static Frame frame, other;
        rc::resetInPlace(frame);
        const Purpose purpose = audit ? Purpose::Audit : Purpose::Export;
        if (const char* why = snapshot(q, frame, purpose, requireTicks)) return refuseWrite(f, why);
        if (!audit && frame.storedWitness) {
            clock16::stored=true; clock16::calls=0; clock16::faulted=false;
        } else if (!audit) {
            const bool tickOwners = frame.units.track.ticks() && frame.units.content.ticks();
            if (const char* why = clock16::measure(q.root, frame.part.obj, frame.part.track, frame.part.container,
                                                   frame.part.g, frame.lengths, tickOwners)) {
                conversionRefusal(f, why); return;
            }
            if (requireTicks) {
                // The Part conversion can materialize a cold cache. A
                // recomputation alone is never evidence that this happened.
                bool cold=false;
                if (!tempoReady(q.root,cold) || cold)
                    return conversionRefusal(f,"smf_requires_a_host_confirmed_tempo_map_for_time_conversion");
                if (!tempoBefore.current()) return conversionRefusal(f,"project_or_time_map_changed_before_midi_publish");
            }
        }
        auto check = [&]() -> const char* {
            if (epoch != state.scopeEpoch || !granted(level) || !freshProject(q.root, epoch))
                return "smf_changed_project_scope_before_publish";
            rc::resetInPlace(other);
            if (const char* why = snapshot(q, other, purpose, requireTicks)) return why;
            if (!sameFrame(frame, other)) return "smf_target_or_music_changed_before_publish";
            bool again=false;
            if (!tempoReady(q.root,again) || (again && !frame.storedWitness) || !tempoBefore.current())
                return "project_or_time_map_changed_before_midi_publish";
            static History now; static TransportMemory play;
            if (!guardedHistory(now, q.root) || !now.countsComplete || now.history != h.history || now.token != h.token || !guardedTransportMemory(play, q.root) || userBusy(&play, &now, Take::Refuse))
                return "smf_history_transport_or_control_changed";
            if (!audit && (scopedFile != pr::ps.smfFileScope ||
                (scopedFile && !lw::samePathInsensitive(fileRoot, pr::sandbox()))))
                return "smf_file_scope_changed_before_publish";
            return nullptr;
        };
        sm::Product product{};
        const char* why = makeSMF(frame, product, !audit);
        if (!why && audit) why = check();
        if (!why && !audit) {
            if (!scopedFile) {   // the writer of 15, unchanged
                why = check();
                if (!why) { publication.attempted = true; why = p0_smf_disk::publish(q.pid, requestIdNow, q.destination, product.bytes, publication.moved); publication.verified = !why && sm::byteDigest(product.bytes, publication.digest); }
            } else if (fileRoot.empty()) why = "sandbox_root_required_at_the_w14_raise";
            else {
                why = sm::publish(fileRoot, q.destination, requestIdNow, product.bytes, publication, check);
            }
        }
        if (publication.attempted) pr::consumeRung(fileRung, "midi_publication_consumed_the_w14_rung");
        wuse();
        reply(f, q, frame, audit, why, product, publication);
    } catch (const std::exception&) {
        if (publication.attempted) pr::consumeRung(fileRung, "midi_publication_consumed_the_w14_rung");
        fprintf(f, "\"ok\":false,\"error\":\"midi_export_allocation_or_size_failure\",\"file_published\":%s,"
                   "\"stage_cleanup_failed\":%s,\"effect_verified\":false,\"automatic_retry\":false,\"project_touched\":false}",
                   jb(publication.moved), jb(publication.stageCleanupFailed));
    }
}
static void status(FILE* f) {
    const bool open = host16_part_smf::exportOpen();
    fprintf(f, ",\"midi_part_features\":{\"empty_only\":true,\"full_midi_children\":true,\"part_registry_observation\":false,\"cooperative_part_move\":true,\"bounds_only_v1\":true,"
               "\"detached_part_observation\":%s,\"smf_memory_audit\":true,\"smf_export\":%s,\"smf_export_midi\":%s,"
               "\"smf_export_instrument\":%s,\"smf_export_linear\":%s,\"smf_import\":%s,\"create\":true,\"host_verified\":false}",
               jb(false), jb(open), jb(open), jb(open), jb(open), jb(host16_part_smf::importOpen()));
}
} // namespace p5
