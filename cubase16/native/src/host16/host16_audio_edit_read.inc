#pragma once
// P9 batch 1: the read that hands out the state token (15 reply shape, one event). Used by the inspect operations once the token
// read profile is on. Bounds and placement may add a token to each checked row at the same read level. Inside wr::ae.
static const char* tokenClosed() { return profile() == Profile::Closed ? kProfileOff : editGateRefusal(); }
static bool tokenServed() { return !tokenClosed(); }   // the build serves it; the read itself also needs write level 2
static bool readsModel(const char* op, bool properties) { return !properties && strstr(argsOf(op), ":volume_model=") != nullptr; }
static bool readsToken(const char* op, bool properties) {   // is this read answered here?
    if (readsModel(op, properties)) return true;            // memory only: any level, both switches off
    if (tokenClosed() || !granted(2)) return false;
    const char* a = argsOf(op);
    return properties ? (strstr(a, ":event_id=") || strstr(a, ":items=")) : strstr(a, ":event_path=") != nullptr;
}
static ac::Frame seen;
static const char* observe(uintptr_t root, uintptr_t id, const ac::Path& path, bool properties=false) {   // one event into `seen`: two equal frames, project and history unchanged
    if (const char* why = audioIdle(root, h0)) return why;
    char none[65] = {}; open(ac::Kind::None); job.root = root; job.addTarget(id, path, none);
    rc::resetInPlace(run); rc::resetInPlace(flow); gateLogReset(); failed = nullptr; seen.complete = false;
    if (!readTree(pNow, root)) return pNow.error;
    if (const char* why = resolve()) return why;
    const uint64_t tree = pNow.token; const char* why = nullptr;
    auto look = [&] { NativeRegionCacheScope regions; if (!gatesOk() || !acquireTracks() || !readTwice(seen, trackOf(job.target[0]), id, properties)) why = failure(); releaseAll(); };
    if (!H16_GUARD(look, "host16_audio_edit_read")) { fault16("w2_audio_read"); return "audio_scoped_read_fault"; }
    balance(); wuse();   // a kept context is reported; the frames, the project and the history decide
    if (!why && (!readTree(pNow, root) || pNow.token != tree || !guardedHistory(hNow, root) || hNow.token != h0.token)) why = "stable_complete_typed_Audio_project_frame_required";
    return why;
}
static const char* eventToken(uintptr_t root, uintptr_t event, char (&token)[65]) {
    static Registry g; token[0] = 0;
    if (const char* closed = tokenClosed()) return closed;
    if (!granted(2)) return "write_level_2_required";
    if (const char* refusal = hostCallRefusal()) return refusal;
    if (!guardedRegistry(g) || g.activeRoot != root) return "expected_active_root_mismatch";
    if (const char* why = observe(root, event, ac::Path{})) return why;
    memcpy(token, seen.token, sizeof(token)); return nullptr;
}
// A page read: the same full frame, read twice, for every row. One row that cannot be read has no token and says why; the page stays.
struct PageToken { char token[65]; bool linked; const char* why; };
static PageToken pageToken[a9::kN];
static const char* pageTokens(uintptr_t root, unsigned count, uint64_t tree) {
    static const ac::Path anywhere{}; const char none[65] = {}; run.why = nullptr;
    if (count > a9::kN) return "audio_request_missing";
    for (unsigned first = 0; first < count; first += ac::kMaxTargets) {
        if (const char* why = a9::audioCapture().stable(first==0)) return why;
        const unsigned n = count - first < ac::kMaxTargets ? count - first : ac::kMaxTargets; bool held16 = false;
        open(ac::Kind::None); job.root = root; failed = nullptr;
        for (unsigned i = 0; i < n; ++i) if (!job.addTarget(a9::records[first + i].raw.event, anywhere, none)) return "audio_request_missing";
        if (const char* why = resolve()) return why;
        auto look = [&] {
            NativeRegionCacheScope regions; held16 = gatesOk() && acquireTracks();
            for (unsigned i = 0; i < n; ++i) {
                PageToken& p = pageToken[first + i]; ac::Frame& v = job.target[i].before; p.token[0] = 0; p.why = nullptr;
                if (held16) failed = nullptr;
                if (!held16 || !readTwice(v, trackOf(job.target[i]), job.target[i].id)) p.why = failure();
                else if (!ac::scope::same(v.raw, a9::records[first + i].raw) ||
                         !ac::scope::sameContext(v.parent, a9::records[first + i].witness) ||
                         !ac::bits(v.seconds.length, a9::records[first + i].seconds.length) ||
                         !ac::bits(v.seconds.start, a9::records[first + i].seconds.start) || !ac::bits(v.seconds.end, a9::records[first + i].seconds.end)) p.why = "audio_event_changed_between_its_getters";
                else {
                    memcpy(p.token, v.token, sizeof(p.token)); p.linked=ac::linked(v);
                    if (a9::query.clipPage && first+i<a9::kClipPage) {
                        static_assert(ac::kMaxName==255,"clip display capacity");
                        auto& view=a9::clipView[first+i];
                        for (uint32_t j=0;j<=v.nameLength;++j) view.display[j]=static_cast<wchar_t>(v.name[j]);
                        view.rate=v.sampleRate; view.frames=v.clipFrames;
                        view.units=ac::sampleDomain(v) ? "source_frames" : ac::trackDomain(v) ? "track_time" : "unknown";
                    }
                }
            }
            releaseAll();
        };
        if (!H16_GUARD(look, "host16_audio_page_tokens")) { fault16("w2_audio_page"); return "audio_scoped_read_fault"; }
        balance(); wuse();
        if (tr::identityMismatch) { latch("p9_audio_page", "audio_tree_runtime_identity_mismatch"); wdrop("audio_tree_runtime_identity_mismatch"); return "audio_tree_runtime_identity_mismatch"; }
    }
    return a9::audioCapture().refreshTree318(root) && pNow.token == tree ? nullptr : "audio_event_tree_changed_between_snapshots";
}
// Observation E-A4: explicit direct events, memory only. No
// certificate, editor context, command, host call or write grant.
static ModelObservation modelFirst[ac::kMaxTargets], modelAgain;
static const char* modelProject(uintptr_t root, unsigned long long epoch, bool first = false) {
    if (const char* why = audioObservationHealth()) return why;
    static Registry g;
    if (!guardedRegistry(g)) {
        if (g.identityMismatch) { latch("4_registry", g.error); wdrop("registry_unavailable"); }
        return g.error ? g.error : "registry_unavailable";
    }
    if (!root || g.activeRoot != root || scopeRoot() != root) return "expected_active_root_mismatch";
    if (!first && state.scopeEpoch != epoch) return "active_project_changed_during_volume_model_read";
    return audioObservationHealth();
}
static const char* modelHistory(History& h, uintptr_t root) {
    gateLogReset();
    const bool ok = guardedHistory(h, root);
    if (!ok && h.mismatch) { latch("w1_history", h.error); wdrop("history_identity_mismatch"); }
    if (!ok || !h.ok || h.root != root || !h.history || !h.countsComplete || (h.busy && !audioTake(root, h)))
        return "qualified_idle_active_project_history_required";
    return audioObservationHealth();
}
static void inspectModels(FILE* f, const char* op) {
    static const ac::Path anywhere{}; const char none[65] = {};
    ac::Text s{argsOf(op), strlen(argsOf(op))}; ac::Scope scope{}; open(ac::Kind::None);
    bool good = ac::head(s, scope) && ac::take(s, "volume_model=") && s.n && s.p[s.n - 1] != ',' && scope.pid == GetCurrentProcessId();
    while (good && s.n) { uintptr_t id = 0; good = ac::reference(ac::until(s, ','), id) && job.addTarget(id, anywhere, none); }
    if (!good) return refuse15(f, "expected_current_project_and_unique_Audio_event_ids");
    const unsigned long long callsBefore = state.hostCalls;
    static History before, after;
    job.root = scope.root;
    const char* why = nullptr; bool unknown = false;
    auto look = [&] {
        if ((why = modelProject(scope.root, 0, true))) return;
        const auto epoch = state.scopeEpoch;
        if ((why = modelHistory(before, scope.root))) return;
        uint64_t tree = 0;
        for (unsigned pass = 0; pass < 2; ++pass) {
            if (pass && (why = modelProject(scope.root, epoch))) return;
            if (!readTree(pNow, scope.root)) { why = pNow.error ? pNow.error : "audio_event_tree_unreadable"; return; }
            if (!pass) tree = pNow.token;
            else if (tree != pNow.token) { why = "audio_event_tree_changed_between_snapshots"; return; }
            if ((why = resolve())) return;
            NativeRegionCacheScope regions;
            for (unsigned i = 0; i < job.targets; ++i) {
                ModelObservation& row = pass ? modelAgain : modelFirst[i];
                why = captureModel(job.target[i].id - ttp::kGeneric, row);
                if (tr::identityMismatch) {
                    why = "audio_tree_runtime_identity_mismatch";
                    latch("p9_volume_model", why); wdrop(why); return;
                }
                if (why) return;
                if (pass && memcmp(&modelFirst[i], &row, sizeof(row))) { why = "volume_curve_object_changed_between_two_reads"; return; }
                unknown |= row.unknownVt != 0;
            }
        }
        if ((why = modelProject(scope.root, epoch)) || (why = modelHistory(after, scope.root))) return;
        if (before.history != after.history || before.token != after.token || !saveBoundaryEqual(before, after)) {
            why = "active_project_history_changed_during_volume_model_read"; return;
        }
        why = modelProject(scope.root, epoch);
    };
    if (!H16_GUARD(look, "host16_audio_edit_volume_model")) { fault16("p9_volume_model"); why = "audio_scoped_read_fault"; }
    if (!why && callsBefore != state.hostCalls) why = "volume_model_observation_not_memory_only";
    const bool stable = !why;
    if (stable && unknown) why = "volume_curve_object_unknown_class";
    const bool emptyAccepted = emptyModelServed();
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"observation\":\"E-A4\",\"two_reads_equal\":%s,\"history_unchanged\":%s,\"native_mutation_calls\":0,\"host_calls_this_request\":%llu,\"offsets_verified_on_16\":false,\"empty_model_accepted\":%s,\"error\":",
            jb(!why), jb(stable), jb(stable), state.hostCalls - callsBefore, jb(emptyAccepted));
    js(f, why); fputs(",\"events\":[", f);
    if (!why) for (unsigned i = 0; i < job.targets; ++i) { if (i) fputc(',', f); emitModel(f, modelFirst[i], emptyAccepted); }
    fputc(']', f);
    if (stable && unknown) {
        fputs(",\"rejected_classes\":[", f);
        bool first = true;
        for (unsigned i = 0; i < job.targets; ++i) if (modelFirst[i].unknownVt) {
            if (!first) fputc(',', f);
            emitModel(f, modelFirst[i], false); first = false;
        }
        fputc(']', f);
    }
    fprintf(f, ",\"reply_complete\":%s}", jb(!why));
}
// Read a single 15 part_id + event_id or a mixed page of direct and Part.child
// identities. This is internal to set_properties. No extra operator step.
static void inspectParts(FILE* f, const char* op) {
    static Registry g;
    ac::Text s{argsOf(op),strlen(argsOf(op))}; ac::Scope scope{}; ac::Path path{}; char none[65]={};
    bool good=ac::head(s,scope) && scope.pid==GetCurrentProcessId();
    open(ac::Kind::None); job.root=scope.root;
    const bool direct=good && ac::take(s,"compact=1:");
    const bool page=good && ac::take(s,"items=");
    if (direct && !page) good=false;
    if (page) {
        good=s.n && s.p[s.n-1]!=',';
        while (good && s.n) {
            uintptr_t id=0,part=0;
            good=job.targets<(direct ? ac::kDirectProperties : ac::kMaxItems)
                 && ac::propertyRef(ac::until(s,','),id,part) && (!direct || !part) && job.addTarget(id,path,none);
            if (good) job.target[job.targets-1].part=part;
        }
    } else {
        uintptr_t id=0,part=0;
        good=good && ac::propertyParent(s,part) && part && ac::take(s,"event_id=") && ac::reference(s,id) && id!=part && job.addTarget(id,path,none);
        if (good) job.target[0].part=part;
    }
    if (!good || !job.targets) return refuse15(f,"explicit_current_audio_properties_pid_root_and_event_required");
    if (const char* why=hostCallRefusal()) return refuse15(f,why);
    if (!guardedRegistry(g) || g.activeRoot!=scope.root) return refuse15(f,"expected_active_root_mismatch");
    if (const char* why=audioIdle(scope.root,h0)) return refuse15(f,why);
    rc::resetInPlace(run); rc::resetInPlace(flow); gateLogReset(); failed=nullptr;
    if (!readTree(pNow,scope.root)) return refuse15(f,pNow.error);
    if (const char* why=resolve()) return refuse15(f,why);
    const uint64_t tree=pNow.token;
    const unsigned long long callsBefore=state.hostCalls;
    const char* why=nullptr; int bad=-1;
    auto look=[&] {
        NativeRegionCacheScope regions;
        if (!gatesOk() || !acquireTracks()) why=failure();
        for (unsigned i=0;i<job.targets && !why;++i) {
            Target& t=job.target[i];
            if (!readTwice(t.before,trackOf(t),t.id)) { why=failure(); bad=static_cast<int>(i); }
        }
        if (!why && !childLists()) why=failure();
        releaseAll();
    };
    if (!H16_GUARD(look,"host16_audio_part_properties_read")) { fault16("w2_audio_read"); why="audio_scoped_read_fault"; }
    else { balance(); wuse(); }
    if (!why && (!readTree(pNow,scope.root) || pNow.token!=tree || !guardedHistory(hNow,scope.root) || hNow.token!=h0.token))
        why="stable_complete_typed_Audio_project_frame_required";
    fprintf(f,"\"ok\":%s,\"read_only\":true,\"active_root\":\"%llx\",\"two_complete_snapshots_stable\":%s,"
              "\"history_unchanged\":%s,\"native_mutation_calls\":0,\"error\":",
              jb(!why),static_cast<unsigned long long>(scope.root),jb(!why),jb(!why));
    js(f,why);
    if (bad>=0) fprintf(f,",\"failed_item\":%d",bad);
    if (why && gateLog.id) { fputs(",\"gate\":",f); emitGateLog(f,true); }
    fputs(",\"supported_properties\":[\"gain_db\",\"muted\"],",f);
    fputs(page?"\"items\":" : "\"properties\":",f);
    if (why) fputs("null",f);
    else {
        if (page) fputc('[',f);
        for (unsigned i=0;i<job.targets;++i) {
            if (i) fputc(',',f);
            const auto& v=job.target[i].before;
            if (!direct) { emitEvent(f,v); continue; }
            fprintf(f,"{\"event_id\":\"%llx\",\"source_clip\":\"%llx\",",
                    static_cast<unsigned long long>(v.raw.event),static_cast<unsigned long long>(v.raw.clip));
            a9::emitIdentity(f,v.raw,v.token);
            fputc(',',f); a9::emitPropertyFields(f,v.raw); emitPitch407(f,fp424::pitch(v)); fp424::emitStretch435(f,v); fp424::emit(f,v);
            fprintf(f,",\"project_start_seconds\":%.17g,\"project_end_seconds\":%.17g,\"formal_length_seconds\":%.17g",
                    v.seconds.start,v.seconds.end,v.seconds.length); fputc('}',f);
        }
        if (page) fputc(']',f);
    }
    fputc(',',f); emitLedger(f);
    fprintf(f,",\"host_calls_this_request\":%llu,\"host_verified_on_build\":false}",state.hostCalls-callsBefore);
}
static void inspect(FILE* f, const char* op, bool properties) {
    if (readsModel(op, properties)) return inspectModels(f, op);
    if (properties && (strstr(argsOf(op),":part_id=") || strstr(argsOf(op),":items="))) return inspectParts(f,op);
    static Registry g; ac::Text s{argsOf(op), strlen(argsOf(op))}; ac::Scope scope{}; ac::Path path{}; uintptr_t id = 0;
    if (!ac::head(s, scope) || (!properties && (!ac::take(s, "event_path=") || !ac::path(ac::until(s, ':'), path))) || !ac::take(s, "event_id=") || !ac::reference(s, id) || scope.pid != GetCurrentProcessId())
        return refuse15(f, properties ? "explicit_current_audio_properties_pid_root_and_event_required" : "expected_current_project_and_unique_Audio_paths_track_ids_and_event_ids");
    if (const char* refusal = hostCallRefusal()) return refuse15(f, refusal);
    if (!guardedRegistry(g) || g.activeRoot != scope.root) return refuse15(f, "expected_active_root_mismatch");
    const unsigned long long callsBefore = state.hostCalls; const char* why = observe(scope.root, id, path, properties);
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"active_root\":\"%llx\",\"target_path_relocated_by_identity\":%s,\"two_complete_snapshots_stable\":%s,\"two_scoped_snapshots_stable\":%s,\"history_unchanged\":%s,\"serialization_called\":false,"
               "\"native_mutation_calls\":0,\"observed_Audio_events\":1,\"error\":", jb(!why), static_cast<unsigned long long>(scope.root), jb(relocated), jb(!why), jb(!why), jb(!why));
    js(f, why); if (why && gateLog.id) { fputs(",\"gate\":", f); emitGateLog(f, true); }
    fputs(properties ? ",\"supported_properties\":[\"gain_db\",\"muted\"],\"properties\":" : ",\"scope\":\"explicit_direct_event_only\",\"event\":", f);
    if (why) fputs("null", f);
    else emitEvent(f, seen, properties, !properties);
    fputc(',', f); emitLedger(f); fprintf(f, ",\"host_calls_this_request\":%llu,\"host_verified_on_build\":false}", state.hostCalls - callsBefore);
}
