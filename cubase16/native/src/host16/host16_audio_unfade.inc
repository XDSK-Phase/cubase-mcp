#pragma once
// Dedicated counterpart to p0_audio_event_crossfade::unlink_pair. cluster199a 044-047, scoped Project command.
// Included inside wr after audio edit, project lifecycle, timecmd and select16.
// Not a generic command exception: no caller-supplied name and no timer.
// 16 has no qualified Project HWND getter/receiver. Bind the single named,
// current Arrange unit, store, Win32 Project window and focus, with no UI changes.
namespace ae {
namespace unfade {
struct Window {
    uintptr_t native = 0, editor = 0, unit = 0, model = 0, store = 0, view = 0;
    HWND hwnd = nullptr, focus = nullptr;
    bool same(const Window& other) const {
        return native && native == other.native && editor == other.editor && unit == other.unit &&
               model == other.model && store == other.store && view == other.view &&
               hwnd && hwnd == other.hwnd && focus && focus == other.focus;
    }
};
static bool focused(const Window& w) {
    GUITHREADINFO ui{}; ui.cbSize = sizeof(ui);
    return w.hwnd && w.focus && GetGUIThreadInfo(GetCurrentThreadId(), &ui) &&
           ui.hwndActive == w.hwnd && ui.hwndFocus == w.focus && GetAncestor(w.focus, GA_ROOT) == w.hwnd &&
           !ui.hwndCapture && !ui.hwndCaret && !ui.hwndMenuOwner && !ui.hwndMoveSize && !pr::life16::uiIdle();
}
static const char* bind(uintptr_t root, Window& out) {
    static Registry registry;
    static host16_lifecycle::Scan windows;
    static pr::Doc doc;
    static pr::cls::Census ui;
    if (!guardedRegistry(registry) || registry.count != 1 || registry.activeRoot != root ||
        !pr::guardedDoc(root, doc) || !doc.ok || !pr::life16::snapshot(registry, windows) || windows.mapped != 1)
        return "remove_crossfade_needs_one_named_active_Project";
    const host16_lifecycle::Window* hit = nullptr;
    for (int i = 0; i < windows.count; ++i) if (windows.windows[i].root == root) {
        if (hit) return "remove_crossfade_ambiguous_Project_window";
        hit = &windows.windows[i];
    }
    if (!hit || !hit->unit || hit->unit != hit->current || hit->arrangement != doc.arrangement ||
        hit->primary != doc.primary || !hit->stateBack || hit->problem)
        return "remove_crossfade_current_Project_arrange_unit_required";
    select16::Store store;
    if (const char* why = select16::findStore(root, store)) return why;
    if (store.unit != hit->unit) return "remove_crossfade_selection_store_changed";
    const char* why = nullptr;
    pr::cls::take(ui);
    const auto* w = pr::cls::onlyProjectWindow(ui, pr::cls::stemOf(doc.path), why);
    if (!w || !w->enabled || ui.disabled || pr::cls::anyQuestion(ui))
        return why ? why : "remove_crossfade_enabled_Project_window_required";
    out = {hit->window, hit->editor, hit->unit, store.model, store.store, store.view, w->h, GetFocus()};
    return focused(out) ? nullptr : "remove_crossfade_Project_window_focus_required";
}
static bool two(const uintptr_t* selected, unsigned count, uintptr_t left, uintptr_t right) {
    return count == 2 && left && right && left != right &&
        ((selected[0] == left && selected[1] == right) || (selected[0] == right && selected[1] == left));
}
static bool exact(uintptr_t left, uintptr_t right) {
    static uintptr_t selected[tr::kMaxNodes];
    return select16::censusComplete() && two(selected, select16::selection(selected), left, right);
}
static bool isolated(const ac::Frame& l, const ac::Frame& r) {
    return l.complete && r.complete && l.raw.track && l.raw.track == r.raw.track &&
        l.raw.owner && l.raw.owner == r.raw.owner && !(ac::kLocked & (l.raw.flags | r.raw.flags)) &&
        aj::partialOverlap(l, r) && !crossAttrs453(l,true,r.raw.object,true) && !crossAttrs453(r,false,l.raw.object,true) &&
        !ac::hasFade(l, aj::kIn) && !ac::hasFade(r, aj::kOut) &&
        l.fade[aj::kOut].object && l.fade[aj::kOut].curve[0].object &&
        r.fade[aj::kIn].object && r.fade[aj::kIn].curve[0].object;
}
static bool removed(const ac::Frame& old, const ac::Frame& now, bool left) {
    const auto& inner = now.fade[left ? aj::kOut : aj::kIn];
    // The command may save the old active curve in slot [1]. It is not a live fade.
    return !ac::linked(now) && !inner.curve[0].object && (!inner.object || inner.raw == ac::kEmptyFadeRaw) &&
        !unchangedExcept(old, now, (left ? ac::kFadeOut : ac::kFadeIn) | ac::kLinks);
}
struct Context {
    uintptr_t root = 0, left = 0, right = 0;
    unsigned long long epoch = 0, request = 0;
    uint64_t tree = 0;
    PairWatch pair{};
    Window window{};
    Cmd service{};
    mutable const char* refusal = nullptr;
};
static bool ready(const Context& x) {
    return granted(11) && freshProject(x.root, x.epoch) && x.request == requestIdNow &&
           job.root == x.root && job.targets == 2 && job.target[0].id == x.left && job.target[1].id == x.right &&
           !arrangePending() && !tcmd::job.armed && !tcmd::job.inFlight && !hostBusyReason();
}
static const char* stable(const Context& x, bool reread) {
    if (!ready(x)) return "crossfade_scope_or_pending_command_changed";
    if (reread) {
        Window now;
        if (const char* why = bind(x.root, now)) return why;
        if (!x.window.same(now)) return "Project_window_or_selection_store_changed_before_Remove_Fades";
    }
    if (!readTree(pNow, x.root) || nodesNow() != x.tree || !exact(x.left,x.right))
        return "exact_Project_selection_of_only_the_two_Audio_events_required";
    if (reread) {
        static ac::Frame frame;
        for (unsigned i = 0; i < 2; ++i) {
            const Target& t = job.target[i];
            if (!unlocked(t) || !readFrame(frame, trackOf(t), t.id) || strcmp(frame.token,t.token) ||
                ac::difference(t.before,frame,ac::kNothing)) return "crossfade_events_changed_before_Remove_Fades";
        }
        // isEnabled and formal getters can pump messages. Finish with a fresh
        // memory-only inventory, including every selected element and other links.
        if (!readTree(pNow,x.root) || nodesNow() != x.tree || !exact(x.left,x.right))
            return "Project_selection_or_events_changed_before_Remove_Fades";
        if (!readOthers(othersNow,&x.pair)) return failure();
        if (const char* why = othersDiffer(othersBefore,othersNow,false)) return why;
    } else if (!readOthers(othersBefore,&x.pair)) return failure();
    if (!beforeEditSubmit(11, transport, h0, hNow) || !ready(x) || !focused(x.window))
        return "Project_window_transport_or_history_changed_before_Remove_Fades";
    return nullptr;
}
static bool accept(const TransportMemory& current, const void* context) {
    const auto& x = *static_cast<const Context*>(context);
    x.refusal = live_ui::stopped(current) ? stable(x,true) : "stopped_transport_required_for_remove_crossfade";
    // The lock and frame getters above are formal host calls. Repeat the
    // command service identity gate after them, before the single execute.
    Cmd now;
    if (!x.refusal && (!commandService(now) || now.primary != x.service.primary ||
        now.iface != x.service.iface || state.hostFault || state.latched || state.processLatched))
        x.refusal = "command_service_changed_before_Remove_Fades";
    return !x.refusal;
}
static const char* before(Context& x) {
    if (!ready(x)) return "crossfade_scope_or_pending_command_changed";
    if (!guardedTransportMemory(transport,x.root) || !live_ui::stopped(transport))
        return "stopped_transport_required_for_remove_crossfade";
    if (!guardedHistory(h0,x.root) || h0.busy || !h0.countsComplete)
        return "known_idle_project_history_required";
    if (const char* why = bind(x.root, x.window)) return why;
    if (!readTree(pNow,x.root) || !exact(x.left,x.right))
        return "exact_Project_selection_of_only_the_two_Audio_events_required";
    if (const char* why = resolve()) return why;
    if (job.tracks != 1) return "isolated_reciprocal_crossfade_on_one_audio_track_required";
    mBefore = pNow; x.tree = nodesNow(); memcpy(keyBefore,keyNow,pNow.count * sizeof(keyBefore[0]));
    if (!gatesOk() || !acquireTracks() || !framesBefore()) return failure();
    for (unsigned i = 0; i < 2; ++i) {
        const Target& t = job.target[i];
        if (strcmp(t.before.token,t.token)) return "crossfade_events_changed_before_Remove_Fades";
        if (!unlocked(t)) return failure();
    }
    const auto& l = job.target[0].before;
    const auto& r = job.target[1].before;
    if (const char* why=crossAttrs453(l,true,r.raw.object,true)) return why;
    if (const char* why=crossAttrs453(r,false,l.raw.object,true)) return why;
    if (ac::hasFade(l,aj::kIn)) return "Remove_Fades_would_affect_left_in_fade";
    if (ac::hasFade(r,aj::kOut)) return "Remove_Fades_would_affect_right_out_fade";
    if (!isolated(l,r)) return "isolated_reciprocal_crossfade_without_outer_fades_on_same_track_required";
    x.pair = {l.raw.object,r.raw.object,l.raw.track};
    return stable(x,false);
}
static const char* after(const Context& x, bool& selected, bool& history) {
    if (!freshProject(x.root,x.epoch) || !guardedHistory(h1,x.root) || h1.busy || !h1.countsComplete ||
        !readTree(pNow,x.root)) return "Remove_Fades_after_project_or_history_unavailable";
    const uint64_t afterTree = nodesNow();
    if (const char* why = treeEffect(mBefore,pNow)) return why;
    for (unsigned i = 0; i < 2; ++i) {
        auto& t = job.target[i];
        if (!readTwice(t.after,trackOf(t),t.id) || !removed(t.before,t.after,i == 0))
            return "Remove_Fades_sent_result_unverified_inspect_before_further_edits";
    }
    Window w;
    const bool receiver = !bind(x.root,w) && x.window.same(w);
    if (!freshProject(x.root,x.epoch) || !readTree(pNow,x.root) || nodesNow() != afterTree ||
        !readOthers(othersAfter,&x.pair) || othersDiffer(othersBefore,othersAfter,false) ||
        !guardedHistory(hNow,x.root) || hNow.token != h1.token || hNow.busy || !freshProject(x.root,x.epoch))
        return "Remove_Fades_after_graph_or_history_changed";
    history = true;
    selected = receiver && exact(x.left,x.right) && focused(w);
    return nullptr;
}
static void decline(FILE* f, const char* why) {
    ++ws.refusals;
    fputs("\"ok\":false,\"write_attempted\":false,\"submitted\":false,\"submit_count\":0,"
          "\"effect_verified\":false,\"result_unknown\":false,\"automatic_retry\":false,\"error\":",f);
    js(f,why); fputc('}',f);
}
} // namespace unfade
static void opUnfade(FILE* f, const char* args) {
    if (!requestIdNow || !args || strncmp(args,"hwnd=0:",7) ||
        !fillJoin(ac::Kind::Crossfade,aj::parseCrossfade(args+7,join)) || job.targets != 2)
        return unfade::decline(f,"explicit_Project_and_distinct_event_ids_and_state_tokens_required");
    static Registry g;
    if (!partScope(f,join.scope.pid,join.scope.root,g,"expected_active_root_mismatch","pending_receipt_before_remove_crossfade")) return;
    if (const char* gate = editGateRefusal()) return unfade::decline(f,gate);
    if (!profileEnabled()) return unfade::decline(f,kProfileOff);
    rc::resetInPlace(flow); rc::resetInPlace(run); gateLogReset();
    failed = nullptr; besideError = nullptr; othersLast = nullptr;
    unfade::Context x;
    x.root = job.root = join.scope.root; x.epoch = ws.scopeEpoch; x.request = requestIdNow;
    x.left = job.target[0].id; x.right = job.target[1].id;
    Cmd& c = x.service; CmdRun sent;
    const char* why = nullptr;
    bool effect = false, selected = false, history = false;
    const auto start = state.hostCalls;
    auto work = [&] {
        NativeRegionCacheScope regions;
        why = unfade::before(x);
        if (why) return;
        if (!commandService(c)) { why = c.why ? c.why : "command_service_unavailable"; return; }
        const CommandCommit gate{unfade::accept,&x,"selection_or_crossfade_changed_before_Remove_Fades"};
        runCommand(c,"Audio","Remove Fades",sent,x.root,&h0,&transport,nullptr,nullptr,&gate);
        if (!sent.executed) { why = x.refusal ? x.refusal : sent.why; return; }
        why = unfade::after(x,selected,history);
        effect = !why;
    };
    if (!H16_GUARD(work,"host16_remove_crossfade")) {
        fault16("remove_crossfade"); why = "fault_during_remove_crossfade_no_retry";
    } else {
        auto done = [&] { NativeRegionCacheScope regions; releaseAll(); };
        if (!H16_GUARD(done,"host16_remove_crossfade_release")) {
            fault16("remove_crossfade_release"); why = "fault_releasing_crossfade_context_no_retry";
            effect = false;
        }
        balance();
    }
    wuse();
    fputs("\"trial\":false,",f); // Preserve the established non-trial audio receipt.
    fprintf(f,"\"command\":\"Audio|Remove Fades\",\"receiver_binding\":\"current_unit_store_and_Project_window\","
              "\"formal_command_receiver_verified\":false,\"host_calls_this_request\":%llu,", state.hostCalls-start);
    if (!sent.attempted) return unfade::decline(f,why ? why : "command_not_submitted");
    fprintf(f,"\"ok\":%s,\"write_attempted\":true,\"submitted\":true,\"submit_count\":1,\"native_result\":",
            jb(effect && selected));
    if (sent.executed) fprintf(f,"%d",sent.result); else fputs("null",f);
    fprintf(f,",\"effect_verified\":%s,\"result_unknown\":%s,\"automatic_retry\":false,\"selection_preserved\":%s,"
              "\"history_grouped\":false,\"history_before\":\"%llx\",\"history_after\":",
            jb(effect),jb(!effect),jb(selected),static_cast<unsigned long long>(h0.top.entry));
    if (history) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(h1.top.entry)); else fputs("null",f);
    if (history && h1.top.entry && h1.undoCount > h0.undoCount)
        fprintf(f,",\"history_entries\":%u",h1.undoCount-h0.undoCount);
    fputs(",\"left_event_ref\":",f); emitRef(f,x.left);
    fputs(",\"right_event_ref\":",f); emitRef(f,x.right); emitUnread(f);
    fputs(",\"after\":",f);
    if (effect) {
        fputs("{\"left\":",f); emitFades(f,job.target[0].after);
        fputs(",\"right\":",f); emitFades(f,job.target[1].after); fputc('}',f);
    } else fputs("null",f);
    fputs(",\"error\":",f);
    js(f,why ? why : !effect ? "Remove_Fades_sent_outcome_unknown_no_retry" :
         !selected ? "crossfade_removed_selection_changed_no_replay" : nullptr);
    fputc('}',f);
}
}  // namespace ae

// check295c/012..015: one selected track-level Audio Event -> a new Sampler Track.
// Same scoped command service as Remove Fades. No generic command exception,
// keyboard input, UI manipulation, sample substitution, implicit Undo or retry.
namespace ae {
namespace sample296 {
struct Source {
    ac::Scope scope{};
    uintptr_t event=0, track=0;
    char token[65]{};
};
static bool parse(const char* args, Source& s) {
    if (!args) return false;
    ac::Text text{args,strlen(args)};
    return ac::head(text,s.scope) &&
           ac::take(text,"track_id=") && ac::reference(ac::until(text,':'),s.track) &&
           ac::take(text,"event_id=") && ac::reference(ac::until(text,':'),s.event) &&
           s.track>ttp::kGeneric && s.event>ttp::kGeneric && s.track!=s.event &&
           ac::take(text,"token=") && ac::token(text,s.token);
}
static bool sampler(const PNode& node) {
    return static_cast<tr::Kind>(node.kind)==tr::Kind::Track && node.cls>=0 &&
           !strcmp(ttp::kTrackClasses[node.cls].shortName,"MSamplerTrackEvent");
}
static int sourceIndex(const Proj& now,const Source& s) {
    const int event=findNode(now,s.event-ttp::kGeneric);
    if (event<=0) return -1;
    const auto& row=now.n[event];
    return static_cast<tr::Kind>(row.kind)==tr::Kind::Element && row.cls>=0 &&
           ttp::kElementClasses[row.cls].elem==ttp::Elem::AudioEvent &&
           row.parentObj==s.track-ttp::kGeneric ? event : -1;
}
static bool exact(const Proj& now,const Source& s) {
    // As for select16, count selected objects, not selected tracks.
    if (sourceIndex(now,s)<0) return false;
    unsigned count=0;
    for (unsigned i=1;i<now.count;++i) {
        const auto& row=now.n[i];
        if (static_cast<tr::Kind>(row.kind)!=tr::Kind::Element || !(row.flags&ttp::kSelectedBit)) continue;
        if (row.obj!=s.event-ttp::kGeneric) return false;
        ++count;
    }
    return count==1;
}
struct Delta {
    uintptr_t added=0;
    unsigned count=0;
    bool sourcePresent=false, sourceSelected=false, trackSelected=false;
};
static Delta difference(const Proj& before,const Proj& after,const Source& s) {
    Delta d;
    const int at=sourceIndex(after,s);
    d.sourcePresent=at>0;
    if (at>0) d.sourceSelected=(after.n[at].flags&ttp::kSelectedBit)!=0;
    nodeAt.clear();
    for (unsigned i=1;i<before.count;++i) nodeAt.put(before.n[i].obj,i);
    for (unsigned i=1;i<after.count;++i) {
        const auto& row=after.n[i];
        if (!sampler(row) || nodeAt.at(row.obj)>=0) continue;
        ++d.count;
        d.added=row.obj+ttp::kGeneric;
        d.trackSelected=(row.flags&ttp::kSelectedBit)!=0;
    }
    if (d.count!=1) { d.added=0; d.trackSelected=false; }
    return d;
}
struct Context {
    Source s;
    unsigned long long epoch=0, request=0;
    select16::Store store{};
    HWND active=nullptr, focus=nullptr, projectWindow=nullptr;
    Cmd service{};
    mutable const char* refusal=nullptr;
    mutable bool beforeHistory=false;
    bool afterHistory=false, observed=false;
    Delta delta{};
};
static bool ready(const Context& x) {
    return granted(11) && x.request==requestIdNow && job.targets==1 &&
           job.root==x.s.scope.root && job.target[0].id==x.s.event &&
           freshProject(job.root,x.epoch) && !hostBusyReason();
}
// The native Store proves the current Arrange unit. Also exclude a command
// aimed at a different Cubase window. Never require desktop foreground.
static bool ownsFocus(HWND project,HWND active,HWND focus,HWND focusRoot) {
    return (!active || active==project) && (!focus || (focusRoot && focusRoot==project));
}
// The project-close matcher also accepts a suffix ("Old - Song" ends in
// " - Song"). Where Cubase exposes the actual separator, compare the full name.
static bool projectTitle296(const wchar_t* title,const wchar_t* stem,const pr::cls::Names& names) {
    if (!pr::cls::hasPrefix(title,names.app)) return false;
    const auto* middle=names.middle;
    const auto* start=wcsstr(title,middle);
    const auto* english=wcsstr(title,L" Project - ");
    if (english && (!start || english<start)) { start=english; middle=L" Project - "; }
    if (!start) return stem!=nullptr; // named windows still require projectWindow
    if (stem && wcslen(title)>=wcslen(stem) && start>=title+(wcslen(title)-wcslen(stem)))
        return true; // the marker belongs to the filename in a legacy or localized window title
    start+=wcslen(middle);
    return *start && (!stem || !wcscmp(start,stem));
}
static const char* receiver(uintptr_t root,HWND active,HWND focus,HWND& project) {
    static Registry g;
    static pr::cls::Census ui;
    static pr::Doc doc;
    if (!guardedRegistry(g) || g.activeRoot!=root || !g.count)
        return "sampler_project_changed";
    pr::cls::take(ui);
    if (!ui.complete || pr::cls::anyQuestion(ui)) return "sampler_project_window_unavailable";
    const bool background=!active && !focus;
    if (background && g.count!=1) return "ambiguous_background_sampler_recipient";
    // With all host windows hidden, the unique native Project window and
    // current Arrange Store supplied by findStore are the only recipients.
    if (!ui.count && background) { project=nullptr; return nullptr; }
    const bool named=pr::guardedDoc(root,doc) && doc.ok && !doc.path.empty();
    const bool unnamed=!named && g.count==1 && doc.path.empty() && doc.why &&
                       !strcmp(doc.why,"unnamed_project_refused_no_save_dialog");
    if (!named && !unnamed) return "sampler_project_document_unavailable";
    const auto stem=named ? pr::cls::stemOf(doc.path) : std::wstring();
    HWND hit=nullptr;
    for (unsigned i=0;i<ui.count;++i) {
        const auto& w=ui.w[i];
        if (w.thread!=GetCurrentThreadId() || !pr::cls::steinberg(w)) continue;
        const bool match=!w.owner && (!named || pr::cls::projectWindow(w,stem)) &&
            projectTitle296(w.title,named ? stem.c_str() : nullptr,pr::cls::names());
        if (match) {
            if (hit || !w.enabled) return "sampler_project_window_ambiguous_or_disabled";
            hit=w.h;
        } else if (background && !w.owner && w.enabled && w.title[0] &&
                   !(GetWindowLongPtrW(w.h,GWL_EXSTYLE)&(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW)))
            return "ambiguous_background_sampler_recipient";
    }
    if (!hit || !ownsFocus(hit,active,focus,focus?GetAncestor(focus,GA_ROOT):nullptr))
        return "sampler_command_receiver_is_not_the_active_project";
    if (active!=GetActiveWindow() || focus!=GetFocus()) return "sampler_command_focus_changed";
    project=hit;
    return nullptr;
}
static const char* selected(const Context& x) {
    if (!readTree(pNow,x.s.scope.root) || pNow.count!=tr::snaps[1].count || !select16::censusComplete())
        return "project_clip_selection_unavailable";
    if (!exact(pNow,x.s)) return "exact_single_project_audio_event_selection_required";
    return nullptr;
}
static const char* before(Context& x) {
    if (!ready(x)) return "sampler_source_project_changed";
    if (const char* why=selected(x)) return why;
    if (const char* why=resolve()) return why;
    if (job.tracks!=1 || job.track[0].object+ttp::kGeneric!=x.s.track)
        return "source_audio_track_changed";
    if (const char* why=select16::findStore(job.root,x.store,true)) return why;
    x.active=GetActiveWindow(); x.focus=GetFocus();
    if (const char* why=receiver(job.root,x.active,x.focus,x.projectWindow)) return why;
    if (!gatesOk() || !acquireTracks() || !framesBefore()) return failure();
    if (strcmp(x.s.token,job.target[0].before.token)) return "source_audio_event_changed";
    return nullptr;
}
static const char* lastLook(const Context& x) {
    if (!ready(x)) return "sampler_source_project_changed";
    if (const char* why=selected(x)) return why;
    const auto& t=job.target[0];
    static ac::Frame frame;
    if (!readFrame(frame,trackOf(t),t.id) || strcmp(x.s.token,frame.token) ||
            ac::difference(t.before,frame,ac::kNothing)) return "source_audio_event_changed";
    // Selection is a command input. A change to a sibling's mix or payload is not.
    // Rebind following isEnabled and all formal getters. No reselect, refocus or replay.
    select16::Store store;
    if (const char* why=select16::findStore(job.root,store,true,x.store.front)) return why;
    if (!x.store.matches(store)) return "sampler_project_selection_store_changed";
    HWND hit=nullptr;
    if (const char* why=receiver(job.root,GetActiveWindow(),GetFocus(),hit)) return why;
    if (hit!=x.projectWindow) return "sampler_project_window_changed";
    if (const char* why=selected(x)) return why;
    Cmd now;
    if (!commandService(now) || now.primary!=x.service.primary || now.iface!=x.service.iface ||
            !ready(x) || state.hostFault || state.latched || state.processLatched)
        return "sampler_command_service_changed";
    if (GetActiveWindow()!=x.active || GetFocus()!=x.focus) return "sampler_command_focus_changed";
    // Record history immediately before dispatch. No inferred owner, Undo or hold on unrelated changes.
    x.beforeHistory=guardedHistory(h0,job.root) && !h0.busy && h0.countsComplete;
    mBefore=pNow;
    return nullptr;
}
static bool accept(const TransportMemory&,const void* opaque) {
    const auto& x=*static_cast<const Context*>(opaque);
    x.refusal=lastLook(x);
    return !x.refusal;
}
static const char* after(Context& x) {
    if (!freshProject(job.root,x.epoch)) return "active_project_changed_after_sampler_command";
    x.afterHistory=guardedHistory(h1,job.root) && !h1.busy && h1.countsComplete;
    if (!readTree(pNow,job.root) || pNow.count!=tr::snaps[1].count ||
            !freshProject(job.root,x.epoch)) return "sampler_track_result_unreadable";
    x.delta=difference(mBefore,pNow,x.s);
    x.observed=true;
    if (!x.delta.sourcePresent) return "source_event_not_observed_after_sampler_command";
    if (!x.delta.added) return x.delta.count ? "multiple_new_sampler_tracks_observed" : "new_sampler_track_not_observed";
    return nullptr;
}
static void emit(FILE* f,const Context& x,const CmdRun& r,const char* why,unsigned long long start) {
    fputs("\"command\":\"Audio|Create Sampler Track\",\"source_event_ref\":",f); emitRef(f,x.s.event);
    fputs(",\"source_track_ref\":",f); emitRef(f,x.s.track);
    fprintf(f,",\"host_calls_this_request\":%llu,\"formal_command_receiver_verified\":false,"
              "\"sample_loaded\":null,\"sample_status\":\"unobserved\",",state.hostCalls-start);
    if (!r.attempted) return unfade::decline(f,why ? why : "sampler_command_not_submitted");
    const bool effect=r.executed && !why && x.observed && x.delta.sourcePresent && x.delta.added;
    fprintf(f,"\"ok\":%s,\"write_attempted\":true,\"submitted\":true,\"submit_count\":1,"
              "\"effect_verified\":%s,\"result_unknown\":%s,\"automatic_retry\":false,\"native_result\":",
            jb(effect),jb(effect),jb(!effect));
    if (r.executed) fprintf(f,"%d",r.result); else fputs("null",f);
    fputs(",\"history_before\":",f);
    if (x.beforeHistory) emitRef(f,h0.top.entry); else fputs("null",f);
    fputs(",\"history_after\":",f);
    if (x.afterHistory) emitRef(f,h1.top.entry); else fputs("null",f);
    if (x.beforeHistory && x.afterHistory && h1.undoCount>h0.undoCount)
        fprintf(f,",\"history_entries\":%u",h1.undoCount-h0.undoCount);
    fputs(",\"created_track_ref\":",f);
    if (x.observed && x.delta.added) emitRef(f,x.delta.added); else fputs("null",f);
    if (x.observed) {
        fprintf(f,",\"new_sampler_count\":%u,\"source_event_present\":%s,\"source_event_selected\":%s,"
                  "\"new_sampler_selected\":%s,\"selected_track_refs\":[",
                x.delta.count,jb(x.delta.sourcePresent),jb(x.delta.sourceSelected),
                x.delta.added ? jb(x.delta.trackSelected) : "null");
        // Same evidence policy as tr::emitRowScope. Missing track selection
        // observations must never block a sampler command or imply deselection.
        bool comma=false,complete=true;
        auto known=[](const PNode& row) {
            return static_cast<tr::Kind>(row.kind)==tr::Kind::Track && row.cls>=0 &&
                   ttp::kTrackClasses[row.cls].selection;
        };
        for (unsigned i=1;i<pNow.count;++i) {
            const auto& row=pNow.n[i];
            if (!known(row) || !(row.flags&ttp::kSelectedBit)) continue;
            if (comma) fputc(',',f);
            emitRef(f,row.obj+ttp::kGeneric); comma=true;
        }
        fputs("],\"unknown_selection_track_refs\":[",f);
        comma=false;
        for (unsigned i=1;i<pNow.count;++i) {
            const auto& row=pNow.n[i];
            const auto kind=static_cast<tr::Kind>(row.kind);
            if (known(row) || (kind!=tr::Kind::Track && !(kind==tr::Kind::Opaque && row.trackSlot))) continue;
            if (comma) fputc(',',f);
            emitRef(f,row.obj+ttp::kGeneric); comma=true; complete=false;
        }
        fprintf(f,"],\"selected_set_complete\":%s",jb(complete));
    }
    fputs(",\"error\":",f);
    js(f,why ? why : effect ? nullptr : "sampler_command_result_unknown_no_retry"); fputc('}',f);
}
} // sample296
static void opSampler296(FILE* f,const char* args) {
    sample296::Context x;
    if (!requestIdNow || !sample296::parse(args,x.s))
        return unfade::decline(f,"explicit_project_audio_track_event_and_token_required");
    static Registry registry;
    if (!partScope(f,x.s.scope.pid,x.s.scope.root,registry,"expected_active_root_mismatch","pending_arrangement_receipt")) return;
    if (const char* gate=editGateRefusal()) return unfade::decline(f,gate);
    if (!profileEnabled()) return unfade::decline(f,kProfileOff);
    open(ac::Kind::None);
    if (!job.addTarget(x.s.event,ac::Path{},x.s.token)) return unfade::decline(f,"invalid_source_audio_event");
    rc::resetInPlace(flow); rc::resetInPlace(run); gateLogReset();
    failed=nullptr; besideError=nullptr; othersLast=nullptr;
    job.root=x.s.scope.root; x.epoch=ws.scopeEpoch; x.request=requestIdNow;
    CmdRun sent;
    const char* why=nullptr;
    const auto start=state.hostCalls;
    auto work=[&] {
        NativeRegionCacheScope regions;
        why=sample296::before(x);
        if (why) return;
        if (!commandService(x.service)) { why=x.service.why ? x.service.why : "command_service_unavailable"; return; }
        const CommandCommit commit{sample296::accept,&x,"sampler_selection_changed_before_execute"};
        runCommand(x.service,"Audio","Create Sampler Track",sent,job.root,nullptr,nullptr,nullptr,nullptr,&commit);
        if (!sent.executed) { why=x.refusal ? x.refusal : sent.why; return; }
        why=sample296::after(x);
    };
    if (!H16_GUARD(work,"host16_create_sampler_from_audio")) {
        fault16("create_sampler_from_audio"); why="sampler_native_fault_do_not_replay";
    } else {
        auto release=[&] { NativeRegionCacheScope regions; releaseAll(); };
        if (!H16_GUARD(release,"host16_sampler_source_release")) {
            fault16("sampler_source_release"); why="sampler_source_release_fault_do_not_replay";
        }
        balance();
    }
    wuse();
    sample296::emit(f,x,sent,why,start);
}
} // ae
