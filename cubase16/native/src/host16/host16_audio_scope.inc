// P9. Included after host16_tracks_write.inc, within wr. No new edit, factory,
// arbitrary dispatch, context-child call, destructive cache refresh or write token.
static const char* audioPageTokens(uintptr_t root, unsigned count, uint64_t tree);   // host16_audio_edit.inc: the state token of every row of a page read (a9::records)
static const char* audioPageToken(unsigned row, const char*& why, bool& linked);
static bool audioEditEnabled();   // a token-read observation may not yet edit
static bool audioEventTokenServed();   // host16_audio_edit.inc: the one-event reads answer with state token and formal seconds now
// What the audio lane asks around its host calls, as 15 does (audio-event-geometry-operation.inc:262-264, audio-musical-state-operation.inc:64-66, 92-95):
// the same active project and an idle history with the same undo and redo top. Mouse, text cursor and transport are not asked.
// While Cubase records, the take holds a history group open. As 15, that group stops no read (bridge-edit-ambient.hpp:293-294) and no event edit
// (:295, audio-event-geometry-operation.inc:264); a WAV import waits for the take (p0_headless_wav_import_native.inc:68-71).
static bool audioTake(uintptr_t root, const History& h) {
    static TransportMemory t;
    return h.busy && guardedTransportMemory(t, root) && t.recording.read && t.recording.value;
}
static const char* audioIdle(uintptr_t root, History& h) {   // nullptr: h holds a complete history, idle or held open by a take
    if (const char* busy = hostBusyReason()) return busy;    // a menu or dialog owns Cubase's message loop
    if (!guardedHistory(h, root)) return h.error ? h.error : "known_idle_project_history_required";
    return (h.busy && !audioTake(root, h)) || !h.countsComplete ? "known_idle_project_history_required" : nullptr;
}
static bool audioSame(const History& old, History& now, bool take = false) {
    if (take) return old.ok && freshProject(old.root, ws.scopeEpoch) && guardedHistory(now, old.root) && now.countsComplete && now.history == old.history &&   // 15 compares the two tops
                     now.top.node == old.top.node && now.top.entry == old.top.entry && now.redo.node == old.redo.node && now.redo.entry == old.redo.entry;
    return old.ok && !old.busy && freshProject(old.root, ws.scopeEpoch) && guardedHistory(now, old.root) && !now.busy && now.countsComplete && now.history == old.history && now.token == old.token;
}
static bool audioHistoryAfter(uintptr_t root, History& now) { rc::resetInPlace(now); return freshProject(root, ws.scopeEpoch) && guardedHistory(now, root); }   // after a submit or undo: read, whatever the user is doing
namespace ae {
struct Pitch407 { double ratio; bool known; bool stored; };
static Pitch407 pitch407(uintptr_t,Pitch407* stretchPage435=nullptr);
namespace fp424 { static void emitRatio435(FILE*, const Pitch407&); }
static void emitPitch407(FILE*,const Pitch407&);
static void sampleVolumeProperties(const host16_audio_scope::Raw&, uintptr_t, bool);
static void emitVolumeProperties(FILE*);
}
namespace a9 {
namespace core=host16_audio_scope;
namespace pins=host16::audio_scope_profile;
// Build-time decisions. E-A1 sandbox review, independently for formal geometry and source stats.
static constexpr bool kFormalProfile=false;
static constexpr bool kClipProfile=false;
static bool formalOpen() { return kFormalProfile || audioEventTokenServed(); }   // the token read uses the same getters: page reads give seconds with it
static bool clipOpen() { return kClipProfile || audioEventTokenServed(); }     // the same for the two clip getters: readClip (host16_audio_edit_frame.inc) calls these rows for every token
static constexpr unsigned kRung=2;
static constexpr unsigned kN=tr::kMaxNodes;
static const GateTable formalTable={pins::kFormal,sizeof(pins::kFormal)/sizeof(pins::kFormal[0]),
                                    pins::kChecks,sizeof(pins::kChecks)/sizeof(pins::kChecks[0])};
static const GateTable clipTable={pins::kClip,sizeof(pins::kClip)/sizeof(pins::kClip[0]),nullptr,0};
static_assert(sizeof(pins::kFormalStages)/sizeof(unsigned)==sizeof(pins::kFormal)/sizeof(pins::kFormal[0]),"formal stages");
static_assert(sizeof(pins::kClipStages)/sizeof(unsigned)==sizeof(pins::kClip)/sizeof(pins::kClip[0]),"clip stages");
static_assert(calls::facts::kFStringVtRva==0x4190c98 && calls::facts::kFStringFlags==0x10 &&
              calls::facts::kFStringBuffer==8 && calls::facts::kFStringLenMask==0x3fffffffu &&
              calls::facts::kFStringWideBit==30,"FString profile mismatch");
static_assert(ttp::kAudioStart==0x60 && ttp::kAudioLength==0x68 && ttp::kAudioOffset==0x70 &&
              ttp::kGeneric==0x20 && ttp::kOwner==0x38 && ttp::kFlags==0x30 && ttp::kMutedBit==2,"audio profile mismatch");
static core::Query<kN> query;
static core::Record records[kN];
static ae::Pitch407 pitchPages407[kN];
static ae::Pitch407 stretchPages435[kN];
static core::Text name,stagingName;
// Only the opt-in clip page retains these fields until serialization, never an address into a Frame.
struct ClipView { wchar_t display[256]; float rate; int64_t frames; const char* units; };
static constexpr unsigned kClipPage=128;
static ClipView clipView[kClipPage];

struct Capture {
    uintptr_t root,lease;
    unsigned long long epoch;
    uint64_t token;
    bool started,active,historyKnown,attemptInFlight,take;   // take: a take held the history group open when the read began
    unsigned attempts,acquireAttempts,releaseAttempts,localTimeChecks;
    unsigned long long callsAtCheck318;
    unsigned walks318,adjacentChecks318;
    History before,after;
    unsigned size() const { return tr::S().count; }
    static const tr::TNode& node(unsigned n) { return tr::nodeAt(tr::S(),n); }
    uintptr_t ref(unsigned n) const { return node(n).obj+ttp::kGeneric; }
    uintptr_t parentRef(unsigned n) const { return ref(tr::parentIndex(node(n))); }
    bool directAudio(unsigned n) const {
        const auto& x=node(n);
        if (x.kind!=tr::Kind::Element || x.cls<0 || x.parent<=0 || tr::parentIndex(x)>=n ||
            ttp::kElementClasses[x.cls].elem!=ttp::Elem::AudioEvent) return false;
        const auto& p=node(tr::parentIndex(x));
        return x.geometry && p.kind==tr::Kind::Track && p.cls>=0 &&
               !strcmp(ttp::kTrackClasses[p.cls].shortName,"MAudioTrackEvent");
    }
    bool pathAt(unsigned i,uint32_t* path,unsigned depth) const {
        if (node(i).depth!=depth) return false;
        for (unsigned j=depth;j>0;--j) {
            const auto& x=node(i);
            if (x.parent<0 || tr::parentIndex(x)>=i) return false;
            path[j-1]=x.index; i=tr::parentIndex(x);
        }
        return i==0;
    }
    const char* ready() {
        if (epoch!=state.scopeEpoch || !freshProject(root,epoch)) return "active_project_changed_during_audio_observation";
        if (!active) return nullptr;
        wcheck();
        if (!granted(kRung) || ws.scopeEpoch!=epoch) return "audio_observation_grant_lost";
        if (const char* why=hostCallRefusal()) return why;
        return hostBusyReason();
    }
    // Adjacent boundary = no message pump, no lease and no intervening
    // host call. The prior full check and this signature belong to this page.
    // The initial observation, each post-tree and post-callback boundary,
    // and the final check still use the ordinary complete history comparison.
    // QPC at phase boundaries only. A failure omits the measurement.
    long long treeTicks318, boundaryTicks318, beginTicks318, preflightDone318, timesDone318, frameDone318;
    unsigned fullChecks318;
    bool clockFault318;
    long long stamp318() {
        LARGE_INTEGER v{};
        if (!QueryPerformanceCounter(&v)) clockFault318=true;
        return v.QuadPart;
    }
    void report318(FILE* f,unsigned rows) const {
        LARGE_INTEGER freq{};
        if (clockFault318 || !QueryPerformanceFrequency(&freq) || freq.QuadPart<=0 ||
            preflightDone318<beginTicks318 || timesDone318<preflightDone318 ||
            frameDone318<timesDone318 || treeTicks318<0 || boundaryTicks318<0) return;
        const auto us=[&](long long ticks) {
            return static_cast<unsigned long long>(static_cast<double>(ticks)*1000000.0/
                   static_cast<double>(freq.QuadPart)+0.5);
        };
        fprintf(f,",\"clip_cost318\":{\"events\":%u,\"walks\":%u,\"full_checks\":%u,\"local_checks\":%u,"
                  "\"preflight_us\":%llu,\"observations_us\":%llu,\"frames_us\":%llu,"
                  "\"within_tree_us\":%llu,\"within_checks_us\":%llu}",rows,walks318,fullChecks318,adjacentChecks318,
                us(preflightDone318-beginTicks318),us(timesDone318-preflightDone318),
                us(frameDone318-timesDone318),us(treeTicks318),us(boundaryTicks318));
    }
    const char* fullBoundary318() {
        if (const char* why=ready()) return why;
        if (!active) return nullptr;
        if (!audioSame(before,after,take)) return "active_project_or_history_changed";
        historyKnown=true; callsAtCheck318=state.hostCalls; return nullptr;
    }
    const char* stable(bool adjacent318=false) {
        if (adjacent318 && !lease && !take && !attemptInFlight &&
            callsAtCheck318==state.hostCalls && currentClip318()) {
            ++adjacentChecks318;
            return nullptr;
        }
        if (!query.clipPage || take) return fullBoundary318();
        const auto t=stamp318();
        const auto* why=fullBoundary318();
        boundaryTicks318+=stamp318()-t;
        ++fullChecks318;
        return why;
    }
    bool refreshTree318(uintptr_t requestedRoot) {
        if (!query.clipPage || !active || !historyKnown || requestedRoot!=root || take)
            return readTree(pNow,requestedRoot);
        const auto t=stamp318();
        const bool ok=readTreePair318(pNow,root,0,nullptr,started && walks318>=2,&walks318);
        treeTicks318+=stamp318()-t;
        return ok;
    }
    const char* begin(core::Options opts) {
        root=query.scope.root; epoch=state.scopeEpoch;
        active=opts.timing || opts.clip;
        if (!root || query.scope.pid!=GetCurrentProcessId() || !freshProject(root,epoch))
            return "current_audio_PID_and_active_root_required";
        if (!active) return nullptr;
        if (const char* why=hostCallRefusal()) return why;
        if (!granted(kRung) || !requestIdNow) return "audio_observation_write_level_2_and_request_required";
        if (!guardedHistory(before,root)) {
            if (before.mismatch) latch("w1_history",before.error);
            return before.error ? before.error : "audio_observation_history_unavailable";
        }
        take=before.busy && audioTake(root,before);   // 15 bridge-edit-ambient.hpp:290-294: that group stops no read
        if ((before.busy && !take) || !before.countsComplete) return "known_idle_history_required";
        if (const char* why=stable()) return why;
        if (opts.timing) {
            if (!formalOpen()) return "formal_audio_context_not_independently_enabled";
            if (const char* why=editGateRefusal()) return why;
            if (!fbodies(formalTable) || !wgate(root,"w.root.context",true))
                return "formal_audio_time_body_or_root_gate_failed";
            bool baseCtor=false;
            for (const auto& b:tap::kArrangeBodies) if (!strcmp(b.id,"a.ctx.baseCtor")) baseCtor=twbody(b).ok;
            if (!baseCtor) return "context_constructor_body_not_qualified";
            for (const auto& x:pins::kFormal) if (!twImageGate(x)) return "formal_audio_image_target_mismatch";
            uint32_t kind=0; double scale=0;
            // 15 secondsDestination. This is the standard destination, not the raw event domain.
            if (!rdv(state.base+0x5513120,kind) || kind!=1 || !rdv(state.base+0x5513128,scale) || scale!=1.0)
                return "formal_audio_seconds_destination_unavailable";
        }
        if (opts.clip) {
            if (!clipOpen()) return "clip_statistics_not_independently_enabled";
            for (const auto& x:pins::kClip) if (!twImageGate(x)) return "audio_clip_image_target_mismatch";
        }
        return nullptr;
    }
    const char* start() {
        if (const char* why=stable(true)) return why;
        if (!refreshTree318(root)) return pNow.error;
        if (started && token!=pNow.token) return "audio_event_tree_changed_between_snapshots";
        token=pNow.token; started=true;
        return stable();
    }
    const char* finish() { return stable(); }
    bool attached(unsigned n,const core::Raw& r) const {
        const auto& x=node(n);
        uintptr_t vt=0,tvt=0,owner=0,list=0; uint32_t flags=0;
        if (!directAudio(n) || r.object!=x.obj || r.event!=ref(n) || !rdv(r.object,vt) ||
            tr::elementClassOf(r.object,vt)!=x.cls || !rdv(r.object+ttp::kOwner,owner) || !owner || owner!=r.owner ||
            !rdv(r.object+ttp::kFlags,flags) || flags!=x.flags) return false;
        const auto& p=node(tr::parentIndex(x));
        if (p.obj!=r.track || !rdv(r.track,tvt) || tr::trackClassOf(r.track,tvt)!=p.cls ||
            !rdv(r.track+ttp::kContainer,list) || list!=owner ||
            !tr::vtIs(list,0,ttp::kListNodeVt,ttp::kListNodeClass,0)) return false;
        unsigned current=tr::parentIndex(x);
        for (unsigned depth=0;current;++depth) {
            const auto& a=node(current);
            if (depth>tr::kMaxDepth || a.kind!=tr::Kind::Track || a.parent<0 || tr::parentIndex(a)>=current ||
                !rdv(a.obj,tvt) || tr::trackClassOf(a.obj,tvt)!=a.cls ||
                !rdv(a.obj+ttp::kOwner,owner) || !owner ||
                !rdv(node(tr::parentIndex(a)).obj+ttp::kContainer,list) || list!=owner ||
                !tr::vtIs(list,0,ttp::kTrackListVt,ttp::kTrackListClass,0)) return false;
            current=tr::parentIndex(a);
        }
        return !tr::identityMismatch && node(0).obj==root-cg::kRootInPrimary;
    }
    const char* read(unsigned i,core::Raw& r,core::Text* text) const {
        if (!directAudio(i)) return "audio_target_unavailable";
        const auto& n=node(i);
        r.object=n.obj; r.event=ref(i); r.track=node(tr::parentIndex(n)).obj;
        if (!rdv(n.obj+ttp::kOwner,r.owner) || !attached(i,r)) return "audio_event_identity_or_owner_changed";
        if (!core::rawFields(r,Reader{})) return "native_audio_fields_unavailable";
        if (n.flags!=r.flags || n.muted!=core::muted(r) || !core::sameBits(n.g[0],r.start) ||
            !core::sameBits(n.g[1],r.length) || !core::sameBits(n.g[2],r.offset)) return "native_audio_fields_changed";
        if (text) {
            rc::resetInPlace(*text);
            const uintptr_t str=n.obj+0xa8;
            if (!gateOk(str,"nameString.FString.slot4(memory)",false) ||
                !gateOk(str,"nameString.FString.text16(memory)",false)) text->reason="event_FString_class_or_layout_unavailable";
            else text->reason=core::ownText(str,state.base+calls::facts::kFStringVtRva,Reader{},*text);
        }
        return nullptr;
    }
    const char* acquire(unsigned i,const core::Raw& r) {
        if (!formalOpen() || lease) return "audio_context_profile_or_owner_unavailable";
        if (const char* why=stable(true)) return why;
        if (!attached(i,r) || !wgate(root,"w.root.context",true)) return "audio_track_left_current_project";
        ++attempts; ++acquireAttempts; attemptInFlight=true;
        // The same parent-track form as W11. Never obtain the event's own child context.
        lease=acquireContext(root,r.track+ttp::kGeneric);
        attemptInFlight=false;
        // The host can re-enter its UI while acquiring a parent. Check at that
        // boundary once. Any early return still releases the acquired lease in inspect().
        if (lease && query.clipPage) return ready();
        return lease ? nullptr : (run.why ? run.why : "audio_track_context_missing");
    }
    const char* drop() {
        if (!lease) return nullptr;
        // Clear before release. A throwing release must not be replayed by cleanup.
        const uintptr_t local=lease; lease=0;
        ++attempts; ++releaseAttempts; attemptInFlight=true;
        releaseCtx(local);
        attemptInFlight=false;
        return nullptr;   // a refused release is counted in the ledger and changes nothing else, as on 15
    }
    static bool descriptor(uintptr_t p,core::Descriptor& out) {
        return rdv(p,out.kind) && rdv(p+8,out.provider) && rdv(p+16,out.payload);
    }
    const char* context(unsigned i,const core::Raw& r,core::Witness& v) {
        if (!formalOpen() || lease<=taf::kCtxIfaceInPrimary) return "audio_context_not_acquired";
        if (!attached(i,r) || !wgate(lease,"w.ctx.release",true)) return "audio_parent_or_lease_changed";
        const uintptr_t p=lease-taf::kCtxIfaceInPrimary;
        if (!fgate(kArrangeTable,p,"a.ctx.owner(memory)",false) ||
            !fgate(formalTable,p,"e.ctx.fnStart",false) || !fgate(formalTable,p,"e.ctx.fnLength",false) ||
            !rdv(p+taf::kCtxEvent,v.event) || !rdv(p+taf::kCtxOwner,v.owner) ||
            !descriptor(p+0x58,v.base) || !rdv(p+0x80,v.origin) || !descriptor(p+0x88,v.originDesc) ||
            !core::validContext(v,r)) return "audio_parent_context_descriptor_or_owner_differs";
        // Compare with 15 secondsContextProbe, not the type of an event's raw coordinate.
        uintptr_t rvt=0,slot=0,track=0;
        unsigned char code[21]{};
        // Same owner path as host16_read_chain.inc::readRollKind0. Reject another
        // project's converter even if its type, vtable and body pins are identical.
        static_assert(kTempoConverterInTrack==0x1a8 && kTempoTrackInRoot==0x60,"tempo owner profile changed");
        if (!rdv(root,rvt) || rvt!=state.base+wf::kRootIfaceVtRva ||
            !rdv(rvt+8ull*13,slot) || slot!=state.base+kRootSlot13Rva ||
            !rd(slot,code,sizeof(code)) || !::compat16::matches(kRootSlot13Bytes, code, sizeof(code)) ||
            !rdv(root+kTempoTrackInRoot,track) || !core::joinsTempoOwner(track,v.base.provider) ||
            !tr::vtIs(track,0,kTempoTrackVtRva,kTempoTrackClass,0))
            return "audio_parent_tempo_provider_not_owned_by_this_project";
        if (!fgate(formalTable,v.base.provider,"e.s.tempo.toSeconds",false))
            return "audio_parent_tempo_provider_unqualified";
        return nullptr;
    }
    // P316/P318. clip_frame is a read-only page (<= 128). A full check
    // after the tree, after callbacks and after token reads. Local checks only
    // between adjacent boundaries. No message pump or asynchronous yield while walking
    // the leased group. Every time getter still samples the live signature,
    // attachment and tempo owner. Never used by property, token or edit requests.
    bool currentClip318() const {
        if (query.clipPage && active && historyKnown && root &&
            root==scopeRoot() && epoch==state.scopeEpoch && granted(kRung) &&
            state.report.passed && state.exactIdentity && !state.shuttingDown &&
            state.sigTicks>=2 && sameSignature(state.sigPrevious,state.sigLast) &&
            GetCurrentThreadId()==state.initThread && state.drops==ws.readDropsAtRaise) {
            const auto now=nowMs();
            const auto s=readSignature();
            if (s.manager==state.scopeManager && s.active==state.scopeObject &&
                sameSignature(state.sigLast,s) && now-ws.lastUseMs<=kIdleMs &&
                (!ws.raisedAtMs || now-ws.raisedAtMs<=kRaiseLifetimeMs)) {
                return true;
            }
        }
        return false;
    }
    const char* timeReady316() {
        if (started && lease && currentClip318()) {
            ++localTimeChecks;
            return nullptr;
        }
        return ready();
    }
    const char* times(unsigned i,const core::Raw& r,const core::Witness& witness,core::Timing& out) {
        auto get=[&](const char* id,double& value)->const char* {
            if (!formalOpen()) return "audio_time_getters_profile_disabled";
            if (const char* why=timeReady316()) return why;
            core::Witness current{};
            if (const char* why=context(i,r,current)) return why;
            if (!core::sameContext(current,witness)) return "audio_context_changed_between_time_getters";
            const uintptr_t method=ftarget(formalTable,r.event,id);
            if (!method) return "formal_audio_getter_gate_refused";
            ++attempts; attemptInFlight=true; wcall(); ++run.calls;
            value=reinterpret_cast<GetTimeFn>(callAddress(method))(reinterpret_cast<void*>(r.event),reinterpret_cast<void*>(lease));
            attemptInFlight=false;
            return isfinite(value)?nullptr:"nonfinite_formal_audio_time";
        };
        if (const char* why=get("e.ev.startSec",out.start)) return why;
        if (const char* why=get("e.ev.lengthSec",out.length)) return why;
        if (const char* why=get("e.ev.endSec",out.end)) return why;
        core::Witness afterRead{};
        if (const char* why=context(i,r,afterRead)) return why;
        return core::sameContext(witness,afterRead)?nullptr:"audio_context_changed_after_time_getters";
    }
    const char* statistics(unsigned i,const core::Raw& r,core::Clip& out) {
        auto gate=[&](const char* id,uintptr_t& method)->const char* {
            if (!clipOpen()) return "clip_statistics_not_independently_enabled";
            if (const char* why=ready()) return why;
            uintptr_t clip=0;
            if (!attached(i,r) || !rdv(r.object+0x48,clip) || !clip || clip!=r.clip)
                return "audio_clip_owner_or_event_changed";
            method=ftarget(clipTable,clip,id);
            return method?nullptr:"PAudioClip_statistics_gate_refused";
        };
        uintptr_t method=0;
        if (const char* why=gate("e.clip.frames",method)) return why;
        using FrameCount=int64_t(*)(void*);
        ++attempts; attemptInFlight=true; wcall(); ++run.calls;
        out.frames=reinterpret_cast<FrameCount>(callAddress(method))(reinterpret_cast<void*>(r.clip));
        attemptInFlight=false;
        if (const char* why=gate("e.clip.rate",method)) return why;
        using Rate=float(*)(void*);
        ++attempts; attemptInFlight=true; wcall(); ++run.calls;
        out.rate=reinterpret_cast<Rate>(callAddress(method))(reinterpret_cast<void*>(r.clip));
        attemptInFlight=false;
        return nullptr;
    }
};
static Capture& audioCapture() { static Capture value; return value; }
static void quotedRef(FILE* f,uintptr_t p) {
    if (p) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(p)); else fputs("null",f);
}
static void emitText(FILE* f,const core::Text& t) {
    if (t.reason) { fputs("null",f); return; }
    fputc('"',f);
    for (uint32_t i=0;i<t.count;++i) {
        const unsigned ch=t.units[i];
        if (ch>=32 && ch<127 && ch!='"' && ch!='\\') fputc(static_cast<int>(ch),f);
        else fprintf(f,"\\u%04x",ch);
    }
    fputc('"',f);
}
static void emitPropertyFields(FILE* f,const core::Raw& r) {
    fputs("\"gain_db\":",f);
    if (r.gain>0) fprintf(f,"%.9g",core::gainDb(r)); else fputs("null",f);
    fprintf(f,",\"gain_native_linear\":%.9g,\"gain_silent\":%s,\"muted\":%s,"
              "\"muted_scope\":\"audio_event_only\",\"locked\":%s",
              static_cast<double>(r.gain),jb(r.gain==0),jb(core::muted(r)),jb((r.flags&0x4000u)!=0));
}
static void emitIdentity(FILE* f,const core::Raw& r,const char* token=nullptr) {
    fputs("\"event_ref\":",f); quotedRef(f,r.event);
    fputs(",\"parent_event_ref\":",f); quotedRef(f,r.track+ttp::kGeneric);
    if (token) fprintf(f,",\"state_token\":\"%s\",\"write_eligible\":%s,\"complete_known_payload\":true",token,jb(audioEditEnabled()));
    else fputs(",\"state_token\":null,\"write_eligible\":false,\"complete_known_payload\":false",f);
}
static void emitGeometry(FILE* f,unsigned i,core::Options options,bool tokens=false) {
    const auto& v=records[i];const auto& r=v.raw;
    fputs("{\"event_id\":",f); quotedRef(f,r.event);
    fputs(",\"event_path\":",f); tr::emitPath(f,Capture::node(query.matched[i]));
    const char* noToken=nullptr; bool linked=false; const char* token=tokens?audioPageToken(i,noToken,linked):nullptr;
    fputc(',',f); emitIdentity(f,r,query.clipPage ? nullptr : token);
    if (tokens && !token) { fputs(",\"state_token_unavailable\":",f); js(f,noToken); }
    // Let _links reuse this event's verified frame, even in a dense overlap.
    if (token && *token && !query.clipPage && query.scope.mode==core::Mode::Bounds)
        fprintf(f,",\"crossfade_linked\":%s",jb(linked));
    fputc(',',f); emitPropertyFields(f,r); ae::emitPitch407(f,pitchPages407[i]); ae::fp424::emitRatio435(f,stretchPages435[i]);
    fprintf(f,",\"geometry_read_eligible\":%s,\"project_start_seconds\":",jb(options.timing));
    if (options.timing) fprintf(f,"%.17g,\"project_end_seconds\":%.17g,\"formal_length_seconds\":%.17g",
        v.seconds.start,v.seconds.end,v.seconds.length);
    else fputs("null,\"project_end_seconds\":null,\"formal_length_seconds\":null",f);
    if (query.clipPage) {
        fprintf(f,",\"native_start_parent_domain\":%.17g,\"native_length_raw\":%.17g,\"native_offset_raw\":%.17g,"
                  "\"snap_raw\":%.17g,\"source_clip\":\"%llx\",\"auxiliary_model\":\"%llx\",\"clip_frame_verified\":%s",
                r.start,r.length,r.offset,r.snap,static_cast<unsigned long long>(r.clip),static_cast<unsigned long long>(r.model),jb(token!=nullptr));
        if (token && i<kClipPage) {
            const auto& view=clipView[i];
            fputs(",\"name\":",f); jw(f,view.display);
            fprintf(f,",\"source_sample_rate\":%.9g,\"source_clip_frames\":%lld,\"native_length_offset_unit\":\"%s\"",
                    static_cast<double>(view.rate),static_cast<long long>(view.frames),view.units);
        }
    }
    if (query.scope.mode!=core::Mode::Bounds) {
        fputs(",\"source_clip\":",f); quotedRef(f,r.clip);
        fputs(",\"auxiliary_model\":",f); quotedRef(f,r.model);
        fprintf(f,",\"native_start_parent_domain\":%.17g,\"native_length_raw\":%.17g,"
                  "\"native_offset_raw\":%.17g,\"native_snap_raw\":%.17g,\"native_length_sample_domain\":null,"
                  "\"native_offset_sample_domain\":null,\"Move_source_units_eligible\":false,"
                  "\"Trim_source_units_eligible\":false,\"source_sample_rate\":",r.start,r.length,r.offset,r.snap);
        if (options.clip) fprintf(f,"%.9g,\"source_clip_frames\":%lld",static_cast<double>(v.clip.rate),static_cast<long long>(v.clip.frames));
        else fputs("null,\"source_clip_frames\":null",f);
    }
    if (query.scope.mode==core::Mode::Single) {
        fputs(",\"event_own_text\":",f); emitText(f,name);
        fputs(",\"name\":",f);
        if (!name.reason && name.count) emitText(f,name); else fputs("null",f);
        fputs(",\"name_source\":",f); js(f,!name.reason && name.count ? "embedded_event_FString" : nullptr);
        fputs(",\"name_unavailable\":",f); js(f,name.reason ? name.reason : !name.count ? "clip_fallback_name_not_qualified" : nullptr);
        fprintf(f,",\"name_display_confirmed\":false,\"native_priority_start\":%u,\"native_priority_end\":%u,"
                  "\"audio_flags\":%u,\"fade_in_reference_present\":%s,\"fade_out_reference_present\":%s",
                  r.priorityStart,r.priorityEnd,static_cast<unsigned>(r.audioFlags),jb(r.fadeIn!=0),jb(r.fadeOut!=0));
    }
    fputc('}',f);
}

static void badScope(FILE* f,const char* why) {
    fputs("\"ok\":false,\"read_only\":true,\"submitted\":false,\"error\":",f); js(f,why);
    fputs(",\"host_calls_this_request\":0,\"state_token\":null,\"native_mutation_calls\":0}",f);
}
static void inspect(FILE* f,const char* op,bool properties) {
    if (!query.parse(argsOf(op),properties) || (query.clipPage && query.scope.count>kClipPage) || query.scope.pid!=GetCurrentProcessId())
        return badScope(f,properties?"explicit_current_audio_properties_pid_root_and_event_required":
            "expected_current_project_and_unique_Audio_paths_track_ids_and_event_ids");
    // The registered switch gates ONLY the methods it reviewed. A properties request never
    // borrows an edit context even when an independent formal-time profile has been enabled.
    const bool permitted=granted(kRung);
    const bool withSource=!properties && query.scope.mode!=core::Mode::Bounds;
    const core::Options opts{!properties && formalOpen() && permitted && !editGateRefusal(),
                             withSource && clipOpen() && permitted};
    const bool calling=opts.timing || opts.clip;
    const auto callsBefore=state.hostCalls;
    gateLogReset(); rc::resetInPlace(audioCapture()); tr::identityMismatch=false; tr::identityWhy=nullptr;
    if (calling) rc::resetInPlace(run);
    const char* why=nullptr;
    unsigned index=0,pass=0;
    auto read=[&] {
        if (query.clipPage) {
            audioCapture().beginTicks318=audioCapture().stamp318();
            NativeRegionCacheScope preflight318;
            if ((why=audioCapture().begin(opts))!=nullptr) return;
        } else if ((why=audioCapture().begin(opts))!=nullptr) return;
        if (query.clipPage) audioCapture().preflightDone318=audioCapture().stamp318();
        for (pass=1;pass<=2;++pass) {
            // Local region cache, like the existing W11 tree read. Always rebuild on the second pass.
            NativeRegionCacheScope regions;
            index=0;
            if ((why=core::pass(query,records,name,stagingName,audioCapture(),opts,pass==2,index))!=nullptr) return;
            for (unsigned p407=0; p407<((query.scope.mode==core::Mode::Bounds || query.scope.mode==core::Mode::Placement)?query.scope.count:1u); ++p407) {
                ae::Pitch407 observed435{};
                const auto observed407=ae::pitch407(records[p407].raw.attributes,&observed435);
                auto& saved435=stretchPages435[p407];
                if (pass==1) saved435=observed435;
                else if (observed435.ratio!=saved435.ratio || observed435.known!=saved435.known ||
                         observed435.stored!=saved435.stored) saved435={};
                auto& saved407=pitchPages407[p407];
                if (pass==1) saved407=observed407;
                else if (observed407.ratio!=saved407.ratio || observed407.known!=saved407.known ||
                         observed407.stored!=saved407.stored) saved407={};
            }
            if (properties) ae::sampleVolumeProperties(records[0].raw,query.scope.root,pass==2);
        }
    };
    const bool finished=H16_GUARD(read,"p9_audio_geometry_scope");
    bool releaseOk=true;
    if (audioCapture().lease) {
        const char* error=nullptr;
        auto cleanup=[&] { error=audioCapture().drop(); };
        releaseOk=H16_GUARD(cleanup,"p9_audio_geometry_release") && !error;
    }
    const bool balanced=!calling || (releaseOk && !audioCapture().lease && !audioCapture().attemptInFlight);   // false only after a fault in one of our calls
    if (!finished || !balanced || tr::identityMismatch) {
        why=!finished ? "audio_scoped_read_fault" : !balanced ? "audio_context_disposition_unconfirmed" :
            "audio_tree_runtime_identity_mismatch";
        if (!finished || !balanced) state.hostFault=true;
        latch("p9_audio_scope",why); wdrop(why);
    }
    if (calling && state.hostCalls!=callsBefore) wuse();
    const auto mode=query.scope.mode;
    const bool page=mode==core::Mode::Bounds || mode==core::Mode::Placement;
    // 15 gives the token in the placement form only; the bounds form gets it as an extra member
    const bool tokens=!why && page && opts.timing && audioEventTokenServed();
    const auto tokenCallsBefore=state.hostCalls;
    if (query.clipPage) audioCapture().timesDone318=audioCapture().stamp318();
    if (tokens) { why=audioPageTokens(query.scope.root,query.scope.count,audioCapture().token); if (!why) why=audioCapture().stable(); }
    if (query.clipPage) audioCapture().frameDone318=audioCapture().stamp318();
    const char* timingWhy=properties || opts.timing ? nullptr :
        !formalOpen() ? "formal_audio_context_not_independently_enabled" : !permitted ?
        "formal_audio_getters_require_write_level_2" : "edit_object_acquisition_unconfirmed";
    const char* clipWhy=!withSource || opts.clip ? nullptr :
        !clipOpen() ? "clip_statistics_not_independently_enabled" : "clip_statistics_require_write_level_2";
    const bool success=!why && (!page || opts.timing);
    fprintf(f,"\"ok\":%s,\"status\":\"%s\",\"read_only\":true,\"active_root\":",jb(success),
        why ? "incomplete" : !properties && (!opts.timing || (withSource && !opts.clip)) ? "partial" : "observed");
    if (!why) quotedRef(f,query.scope.root); else fputs("null",f);
    fprintf(f,",\"two_scoped_snapshots_stable\":%s,\"two_complete_snapshots_stable\":false,"
        "\"serialization_called\":false,\"native_mutation_calls\":0,\"host_calls_this_request\":%llu,"
        "\"host_method_attempts\":%llu,\"token_host_calls\":%llu,\"context_attempts\":%u,\"context_release_attempts\":%u,"
        "\"contexts_obtained\":%u,\"contexts_released\":%u,\"references_balanced\":%s,"
        "\"history_unchanged\":%s,\"state_token\":null,\"write_eligible\":false,"
        "\"time_verified_by_scoped_parent_getters\":%s,\"host_verified_on_build\":false,\"error\":",
        jb(!why),state.hostCalls-callsBefore,audioCapture().attempts+(state.hostCalls-tokenCallsBefore),state.hostCalls-tokenCallsBefore,audioCapture().acquireAttempts,audioCapture().releaseAttempts,
        calling?run.ledger.ctxObtained:0u,calling?run.ledger.ctxReleased:0u,jb(balanced && (!calling || run.ledger.balanced())),
        audioCapture().historyKnown && !why ? "true":"null",jb(!why && opts.timing));
    js(f,why ? why : !success ? timingWhy : nullptr);
    fputs(",\"formal_time_unavailable\":",f); js(f,why?why:timingWhy);
    fputs(",\"clip_statistics_unavailable\":",f); js(f,why?why:clipWhy);
    if (why) {
        fprintf(f,",\"failed_pass\":%u,\"failed_tree_order_index\":%u,\"automatic_retry\":false}",pass,index);
        return;
    }
    if (properties) {
        fputs(",\"supported_properties\":[\"gain_db\",\"muted\"],\"properties\":{",f);
        emitIdentity(f,records[0].raw); fputc(',',f); emitPropertyFields(f,records[0].raw); ae::emitVolumeProperties(f); ae::emitPitch407(f,pitchPages407[0]); ae::fp424::emitRatio435(f,stretchPages435[0]); fputc('}',f);
    } else if (page) {
        if (query.clipPage) fprintf(f,",\"clip_frame_local_checks\":%u",audioCapture().localTimeChecks);
        if (query.clipPage && tokens && audioCapture().walks318) audioCapture().report318(f,query.scope.count);
        if (query.clipPage && tokens && audioCapture().historyKnown)
            fprintf(f,",\"clip_frame_history\":\"%llx\",\"clip_frame_tree\":\"%llx\"",static_cast<unsigned long long>(audioCapture().before.token),static_cast<unsigned long long>(audioCapture().token));
        fprintf(f,",\"projection\":\"%s\",\"observed_Audio_events\":%u,\"requested_events\":[",
            mode==core::Mode::Placement ? "placement" : "bounds",query.scope.count);
        for (unsigned i=0;i<query.scope.count;++i) { if (i) fputc(',',f); emitGeometry(f,i,opts,tokens); }
        fputc(']',f);
    } else {
        fprintf(f,",\"event_source_files_read_level_held\":%s",jb(permitted));
        fputs(",\"scope\":\"explicit_direct_event_only\",\"target_path_relocated_by_identity\":false,"
              "\"observed_Audio_events\":1,\"event\":",f);
        emitGeometry(f,0,opts);
    }
    fputc('}',f);
}
static bool owns(const char* op,size_t n) {
    return (n==sizeof("inspect_audio_event_geometry")-1 && !memcmp(op,"inspect_audio_event_geometry",n)) ||
           (n==sizeof("inspect_audio_event_properties")-1 && !memcmp(op,"inspect_audio_event_properties",n));
}
static void features(FILE* f) {
    const bool childEdits465=audioEditEnabled() && audioEventTokenServed();
    fprintf(f,",\"audio_event_features\":{\"typed_properties\":true,\"geometry_read\":true,\"fade_properties_v1\":true,"
        "\"event_own_text\":true,\"formal_seconds\":%s,\"clip_statistics\":%s,\"write_token\":%s,"
        "\"formal_read_level\":2,\"host_verified_on_build\":false,\"clip_frame_v1\":%s,\"bounds_write_token\":%s,\"part_child_properties\":%s,\"part_child_replace_clip\":%s,\"direct_property_page\":%u}",jb(formalOpen() && audioEventTokenServed()),jb(formalOpen()),jb(clipOpen()),jb(audioEventTokenServed()),jb(formalOpen() && audioEventTokenServed()),jb(childEdits465),jb(childEdits465),
        childEdits465 ? host16_audio_edit::kDirectProperties : 0u);
}
static void report(FILE* f,bool* stageOk) {
    const bool timeOk=freport(f,"audio_parent_time",formalTable,pins::kFormalStages);
    const bool clipOk=freport(f,"audio_source_statistics",clipTable,pins::kClipStages);
    if ((formalOpen() && !timeOk) || (clipOpen() && !clipOk)) stageOk[kRung]=false;
    fprintf(f,",\"audio_profiles\":{\"formal_enabled\":%s,\"clip_enabled\":%s,\"observations_only\":true}",
        jb(formalOpen()),jb(clipOpen()));
}
} // namespace a9
