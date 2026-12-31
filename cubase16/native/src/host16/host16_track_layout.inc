// fable-tracks2 (2026-12-24): mono / stereo of an existing Audio, Group or FX track. Included by host16_tracks_write_structure.inc after
// host16_track_view.inc. 16.0.5.174: daily169_verify.py, test169a/014..025.
//   inspect_project_track_channel_settings:<scope>:track_ref=<hex>:kind=audio|group|fx|auto
//   set_project_track_channel_settings:<scope>:track_ref=<hex>:expected=mono|stereo:target=<the other>:expected_kind=audio|group|fx
// 15: unified-track-create-operation.inc:350-410 (read), :436-600 (set). Same grammar, names, refusals and reply members.
// Differs from 15:
//  - set: 15 presses the mixer's mono / stereo button. On 16 that button only flips, whatever was pressed (channelconfig MAP 6), and its value may not
//    show the current side (MAP 8). So the channel's own setter, slot 128, gets the wanted id once.
//  - Cubase's confirmation box belongs to the button and is not shown (MAP 7); the reply says so. 15 leaves an open box to the user.
//    In this build the manual button asks whether to change channel configuration. The switch leaves that preference alone.
//  - read back at once and reported; 15 answers "submitted" only and leaves the reading to its client, which still reads here too.
//  - the project's history is compared and reported, never assumed. MixConsole steps are written on Cubase's idle tick (mixhistory MAP 5), after this
//    request, so they are named as not read.
//  - the output bus is read before and after a change and named in the reply: the audio setter may choose another one (channelconfig MAP 9).
//  - a menu, a dialog or a project list that is just changing answers "busy" before the call, twice: the check every write of 16 makes before a host
//    call, because its requests are also served from the message loop of an open Cubase dialog. 15 :436-600 has no such check here.
//  - the read tries the bus model of a Group or FX directly; 15 first tries the track getter, which these tracks do not answer.
namespace yp = host16::track_layout_profile;
static const GateTable kLayoutTable = {yp::kSet, yp::kSetCount, nullptr, 0};
namespace yf = host16::mixer_write_profile::facts;
struct Layout { uintptr_t state, channel, model; int id; unsigned count; int32_t codes[64]; bool empty, outputKnown, inputKnown; int32_t output, input; const char *why, *detail; };   // id: 0 mono, 1 stereo, -1 another arrangement
struct LayoutReply { bool returned, projectOk, readOk, historyOk; Layout before, after; };
static LayoutReply ly;
static bool vectorCodes(uintptr_t at, Layout& r) {   // {begin, end} of 32-bit position codes
    uintptr_t b = 0, e = 0; if (!rdv(at, b) || !rdv(at + 8, e) || !b || e <= b || (e - b) % 4 || e - b > sizeof(r.codes)) return false;
    r.count = static_cast<unsigned>((e - b) / 4);
    return rd(b, r.codes, e - b);
}
static bool layoutNow(const LifeClass& c, uintptr_t obj, Layout& r) {   // the two getters 15 uses (readSpeaker above), without a wanted answer
    r = Layout{}; r.id = -1; bool got = false;
    if (!rdv(obj + ttp::kData, r.state) || !rdv(r.state + lp::kStateChannel, r.channel) || !r.channel) { r.channel = 0; r.why = "native_audio_track_state_unverified"; if (c.role) r.why = "formal_Group_FX_state_descriptor_unverified"; return false; }
    {   // the output route of this channel, as host16_routing.inc readMenu reads it
        const uintptr_t binding = r.channel + yf::kBusOutput; uintptr_t vt = 0, owner = 0;
        r.outputKnown = rdv(binding, vt) && vt == state.base + yf::kBusVt0 && rdv(binding + yf::kBusOwner, owner) && owner == r.channel && rdv(binding + yf::kBusCurrent, r.output);
        if (!r.outputKnown) r.output = 0;
        if (!c.role) {  // Existing Audio channels only. Same owner and vtable as native input routing.
            const uintptr_t input = r.channel + yf::kBusInput;
            r.inputKnown = rdv(input, vt) && vt == state.base + yf::kBusVt0 &&
                rdv(input + yf::kBusOwner, owner) && owner == r.channel && rdv(input + yf::kBusCurrent, r.input);
            if (!r.inputKnown) r.input = 0;
        }
    }
    if (!c.role) {
        LocalModel model(-1); wcall();
        got = reinterpret_cast<bool (*)(void*, void*)>(callAddress(sp.readAudio))(reinterpret_cast<void*>(obj), model.data) && vectorCodes(model.at(), r);
        model.drop(); if (!got) r.why = "native_audio_track_speaker_getter_unavailable";
    } else {
        uintptr_t bus = 0, vt = 0, engine = 0;
        if (!rdv(r.channel + lp::kChannelBus, bus) || !bus || !rdv(bus, vt) || !rdv(vt + lp::kBusEngineSlot, engine) || engine != state.base + lp::kBusEngineRva) { r.why = "native_bus_engine_unavailable_no_default_model_fallback"; return false; }   // without a bus the getter would build a global default
        wcall(); r.model = reinterpret_cast<uintptr_t>(reinterpret_cast<const void* (*)(void*)>(callAddress(sp.readBus))(reinterpret_cast<void*>(r.channel))); got = vectorCodes(r.model, r);
        if (!got) {   // 15 unified-track-channel-config.hpp:104-107
            uintptr_t v[3] = {1, 1, 1}; r.why = "native_bus_speaker_vector_unavailable_or_out_of_bounds"; r.empty = r.model && rd(r.model, v, sizeof(v)) && !v[0] && !v[1] && !v[2];
            r.detail = r.empty ? "native_bus_speaker_model_empty_unresolved" : "native_bus_speaker_model_unreadable_invalid_bounds_or_scope_changed";
        }
    }
    if (got) r.id = r.count == 1 && r.codes[0] == 0 ? 0 : r.count == 2 && r.codes[0] == 1 && r.codes[1] == 2 ? 1 : -1;
    return got;
}
static bool sameLayoutRead(const Layout& a, const Layout& b) { return a.state == b.state && a.channel == b.channel && a.model == b.model && a.why == b.why && a.empty == b.empty && a.outputKnown == b.outputKnown && a.output == b.output && a.inputKnown == b.inputKnown && a.input == b.input && a.count == b.count && !memcmp(a.codes, b.codes, a.count * 4ull); }
static const LifeClass* layoutClass(const PNode& n) { const LifeClass* c = lifeOfTrack(n.cls, n.obj); return c && c->kind && (!strcmp(c->kind, "audio") || !strcmp(c->kind, "group") || !strcmp(c->kind, "fx")) ? c : nullptr; }
static uintptr_t layoutSetter(uintptr_t channel, const char* row, bool bus) {   // the audio setter calls the one of Group and FX (channelconfig-r2 MAP 9): both bodies are checked before it
    if (!bus && !twImageGate(*fentry(kLayoutTable, "t.layout.group"))) return 0;
    return ftarget(kLayoutTable, channel, row);
}
static void emitCodes(FILE* f, const Layout& r) { fputc('[', f); for (unsigned i = 0; i < r.count; ++i) fprintf(f, "%s%d", i ? "," : "", r.codes[i]); fputc(']', f); }

static void opLayoutRead(FILE* f, const char* op) {
    if (!needLevel(f, 2)) return;
    unsigned pid = 0; unsigned long long root = 0, ref = 0; char kind[12]{}; int used = 0;
    if (!op || sscanf_s(op, "inspect_project_track_channel_settings:expected_pid=%u:expected_root=%llx:track_ref=%llx:kind=%11[a-z]%n", &pid, &root, &ref, kind, static_cast<unsigned>(sizeof(kind)), &used) != 4 || op[used] || !pid || !root || !ref ||
        (strcmp(kind, "audio") && strcmp(kind, "group") && strcmp(kind, "fx") && strcmp(kind, "auto"))) return refuse15(f, "fresh_Audio_Group_FX_track_configuration_scope_required");
    char canonical[220]; snprintf(canonical, sizeof(canonical), "inspect_project_track_channel_settings:expected_pid=%u:expected_root=%llx:track_ref=%llx:kind=%s", pid, root, ref, kind);
    if (strcmp(op, canonical)) return refuse15(f, "noncanonical_track_configuration_request");
    if (!viewBegin(f, pid, root, "current_project_unavailable", "current_project_unavailable", nullptr)) return;
    auto no = [&](const char* e) { fprintf(f, "\"read_only\":true,\"track_ref\":\"%llx\",\"native_mutation_calls\":0,\"two_reads_stable\":false,\"speaker_available\":false,\"output_available\":false,", ref); refuse15(f, e); };
    const int i = indexOf(sBefore, static_cast<uintptr_t>(ref)); if (i < 0) return no("fresh_unique_complete_formal_track_required");
    const LifeClass* c = layoutClass(sBefore.n[i]); if (!c) return no("audio_group_or_fx_track_required");
    if (strcmp(kind, "auto") && strcmp(kind, c->kind)) return no("track_kind_mismatch");
    lifeStart(); static Layout a, b; bool gates = false, got = false, names = false; const uintptr_t obj = sBefore.n[i].obj;
    auto work = [&] {
        NativeRegionCacheScope regions; gateLogReset(); gates = speakerGates(c->role != 0); if (!gates) return;
        names = tm::catalog(state.base, Reader{}, speakers); got = layoutNow(*c, obj, a); layoutNow(*c, obj, b);
    };
    if (!H16_GUARD(work, "host16_track_layout_read")) return lifeFault(f, "w2_track_layout_read");
    if (!gates) return gateRefusal(f, "native_configuration_reader_profile_changed");
    if (!sameLayoutRead(a, b)) return no("channel_configuration_changed_during_read");
    if (!a.channel) return no(a.why);   // 15 :296, :302
    const tm::Speaker* row = nullptr; if (got && names) for (const auto& s : speakers.rows) if (s.count == a.count && !memcmp(s.codes, a.codes, a.count * 4ull)) { row = &s; break; }
    fprintf(f, "\"read_only\":true,\"track_ref\":\"%llx\",\"native_mutation_calls\":0,\"kind\":\"%s\",\"ok\":true,\"two_reads_stable\":true,\"speaker_available\":%s,\"speaker_arrangement_id\":%d,\"native_speaker_position_codes\":", ref, c->kind, jb(got), row ? row->id : got ? a.id : -1);
    emitCodes(f, a); fputs(",\"channel_count\":", f); if (got) fprintf(f, "%u", a.count); else fputs("null", f);
    fputs(",\"registered_native_label\":", f);
    if (row && row->length < 128) { static wchar_t label[128]; for (unsigned k = 0; k < row->length; ++k) label[k] = static_cast<wchar_t>(row->label[k]); label[row->length] = 0; jw(f, label); } else fputs("null", f);
    const bool bus = c->role != 0, output = a.outputKnown;   // layoutNow already checked the binding twice, including Audio
    fprintf(f, ",\"speaker_reader_source\":\"%s\",\"original_track_speaker_getter_succeeded\":%s,\"native_bus_model_ref\":\"%llx\",\"native_bus_speaker_model_empty\":%s,\"speaker_reader_error\":",
            bus ? "formal_Group_FX_VSTBusChannel_model" : "original_track_interface", jb(got && !bus), static_cast<unsigned long long>(a.model), jb(a.empty));
    js(f, a.why); fputs(",\"speaker_reader_error_detail\":", f); js(f, a.detail);
    if (!bus) {
        fprintf(f, ",\"input_checked\":true,\"input_available\":%s,\"native_input_bus_id\":", jb(a.inputKnown));
        if (a.inputKnown) fprintf(f, "%d", a.input); else fputs("null", f);
    }
    fprintf(f, ",\"output_checked\":true,\"output_available\":%s,\"native_output_bus_id\":%d,\"scope\":\"%s\"", jb(output), output ? a.output : 0,
            bus ? "formal_Group_FX_native_speaker_getter_and_canonical_Mixer_outputBus_integer; no_SDK_mask_or_route_audio_claim" : "formal_Audio_track_native_speaker_getter_and_canonical_Mixer_outputBus_integer; no_route_audio_claim");
    lifeTail(f); fputs(",\"host_verified_on_build\":false}", f);
}

static void opLayoutSet(FILE* f, const char* op) {
    if (!needLevel(f, 12)) return;
    auto no = [&](const char* e) { fputs("\"mutation_submitted\":false,\"write_attempted\":false,\"confirmed\":false,\"setter_calls\":0,", f); refuse15(f, e); };
    unsigned pid = 0; unsigned long long root = 0, ref = 0; char expected[7]{}, target[7]{}, kind[6]{}; int used = 0;
    if (!op || strlen(op) >= 220 || sscanf_s(op, "set_project_track_channel_settings:expected_pid=%u:expected_root=%llx:track_ref=%llx:expected=%6[a-z]:target=%6[a-z]:expected_kind=%5[a-z]%n", &pid, &root, &ref, expected, static_cast<unsigned>(sizeof(expected)), target, static_cast<unsigned>(sizeof(target)), kind, static_cast<unsigned>(sizeof(kind)), &used) != 6 ||
        !used || op[used] || !pid || !root || !ref || (strcmp(kind, "audio") && strcmp(kind, "group") && strcmp(kind, "fx")) ||
        !((!strcmp(expected, "mono") && !strcmp(target, "stereo")) || (!strcmp(expected, "stereo") && !strcmp(target, "mono")))) return no("invalid_channel_configuration_transition");
    char canonical[220]; snprintf(canonical, sizeof(canonical), "set_project_track_channel_settings:expected_pid=%u:expected_root=%llx:track_ref=%llx:expected=%s:target=%s:expected_kind=%s", pid, root, ref, expected, target, kind);
    if (strcmp(op, canonical)) return no("noncanonical_channel_configuration_transition");
    static const char kScope[] = "channel_configuration_project_or_transport_changed";
    if (!viewBegin(f, pid, root, kScope, kScope, kScope)) return;
    if (lifeTake(ls.t)) return no("channel_configuration_unavailable_while_recording");   // 15 :456
    if (lifeReceiptOpen()) return no("pending_receipt_requires_explicit_resolution");
    if (const char* busy = hostBusyReason()) return busy15(f, busy);   // 15 looks at no history group here, only at recording
    const int i = indexOf(sBefore, static_cast<uintptr_t>(ref)); if (i < 0) return no("fresh_unique_complete_formal_track_required");
    const LifeClass* c = layoutClass(sBefore.n[i]); if (!c) return no("audio_group_or_fx_track_required");
    if (strcmp(kind, c->kind)) return no("track_kind_mismatch");
    const uintptr_t obj = sBefore.n[i].obj; const int from = strcmp(expected, "mono") ? 1 : 0, to = 1 - from; const std::string row = std::string("t.layout.") + kind;
    lifeStart(); rc::resetInPlace(ly); bool gates = false, got = false; uintptr_t set = 0;
    auto prepare = [&] { NativeRegionCacheScope regions; gateLogReset(); gates = speakerGates(c->role != 0); if (!gates) return; got = layoutNow(*c, obj, ly.before); if (got) set = layoutSetter(ly.before.channel, row.c_str(), c->role != 0); };
    if (!H16_GUARD(prepare, "host16_track_layout_prepare")) return lifeFault(f, "w12_track_layout");
    if (!gates) return gateRefusal(f, "native_configuration_reader_profile_changed");
    if (!got) return no(ly.before.channel ? "channel_configuration_expected_or_identity_changed" : "channel_configuration_track_channel_unavailable");   // 15 channelOf(), expectedModel()
    if (ly.before.id != from) return no("channel_configuration_expected_or_identity_changed");   // also when it is already the wanted one: the client reads first and answers "unchanged"
    if (!set) return gateRefusal(f, "channel_configuration_setter_not_qualified_for_this_build");
    static Layout again; bool still = false; const char* busyNow = nullptr;
    auto check = [&] {   // 15 current() and expectedModel(), directly before the call
        NativeRegionCacheScope regions; static TransportMemory now;
        if ((busyNow = hostBusyReason()) != nullptr) return;
        still = freshProject(ls.g.activeRoot, ws.scopeEpoch) && guardedTransportMemory(now, ls.g.activeRoot) && !lifeTake(now) && !moves11::peerPending() && readTree(pNow, ls.g.activeRoot) && pNow.token == sBefore.token &&
                layoutNow(*c, obj, again) && sameLayoutRead(ly.before, again) && granted(12);
    };
    if (!H16_GUARD(check, "host16_track_layout_check")) return lifeFault(f, "w12_track_layout");
    if (busyNow) return busy15(f, busyNow);
    if (!still) return no("channel_configuration_expected_or_identity_changed");
    lr.submitted = true;
    auto write = [&] { NativeRegionCacheScope regions; reinterpret_cast<void (*)(void*, int)>(callAddress(set))(reinterpret_cast<void*>(ly.before.channel), to); wcall(); };
    ly.returned = H16_GUARD(write, "host16_track_layout_set"); wuse();
    if (!ly.returned) return lifeFault(f, "w12_track_layout");
    auto read = [&] { NativeRegionCacheScope regions; ly.projectOk = freshProject(ls.g.activeRoot, ws.scopeEpoch); ly.readOk = ly.projectOk && readTree(sAfter, ls.g.activeRoot) && findNode(sAfter, obj) > 0 && layoutNow(*c, obj, ly.after); };
    if (!H16_GUARD(read, "host16_track_layout_readback")) return lifeFault(f, "w12_track_layout");
    ly.historyOk = ly.projectOk && guardedHistory(ls.h1, ls.g.activeRoot);
    const bool confirmed = ly.readOk && ly.after.id == to, none = ly.historyOk && ls.h1.token == ls.h0.token, one = ly.historyOk && !none && oneNewStep(ls.h0, ls.h1);
    if (confirmed) ++scount.verified;
    fprintf(f, "\"ok\":true,\"submitted\":true,\"mutation_submitted\":true,\"submit_count\":1,\"confirmed\":%s,\"status\":\"submitted\",\"setter_calls\":1,\"track_ref\":\"%llx\",\"kind\":\"%s\",\"expected\":\"%s\",\"target\":\"%s\",\"control\":\"channel_setter\",\"after\":", jb(confirmed), ref, c->kind, expected, target);
    js(f, !ly.readOk ? nullptr : ly.after.id == 0 ? "mono" : ly.after.id == 1 ? "stereo" : "other");
    fprintf(f, ",\"project_history\":\"%s\",\"history_label\":", none ? "no_step" : one ? "one_new_step" : ly.historyOk ? "changed_otherwise" : "unread");
    if (one && fullLabel(ls.h1.top)) jw(f, ls.h1.top.label.text); else fputs("null", f);
    auto busId = [&](const char* name, const Layout& r, bool read) { fprintf(f, ",\"%s\":", name); if (read && r.outputKnown) fprintf(f, "%d", r.output); else fputs("null", f); };
    if (!c->role) {
        fputs(",\"input_bus_id_before\":", f);
        if (ly.before.inputKnown) fprintf(f, "%d", ly.before.input); else fputs("null", f);
        fputs(",\"input_bus_id_after\":", f);
        if (ly.readOk && ly.after.inputKnown) fprintf(f, "%d", ly.after.input); else fputs("null", f);
    }
    busId("output_bus_id_before", ly.before, true); busId("output_bus_id_after", ly.after, ly.readOk);
    fprintf(f, ",\"output_bus_changed\":%s", ly.readOk && ly.before.outputKnown && ly.after.outputKnown ? jb(ly.before.output != ly.after.output) : "null");
    fputs(",\"mixconsole_history\":\"not_read_in_this_request\",\"host_confirmation_box\":\"not_shown_by_this_route\",\"automatic_retry\":false", f);
    lifeTail(f); fputs(",\"project_touched\":true,\"host_verified_on_build\":false}", f);
}
static bool layoutReport(FILE* f) {   // its own member: a setter that is not callable closes this request only
    const bool rows = freport(f, "track_layout", kLayoutTable, yp::kSetStage);
    fprintf(f, ",\"track_layout\":{\"all_match\":%s,\"read_open\":%s,\"write_open\":%s}", jb(rows), jb(lc::layoutReadOpen()), jb(lc::layoutWriteOpen()));
    return rows;
}
