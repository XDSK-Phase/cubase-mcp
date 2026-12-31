// P9 lane b2 (2026-12-23): the 16 bridge's binding of host16_audio_import_core.hpp. Included by host16_write.inc inside
// namespace wr, AFTER host16_project.inc (uses pr::readFilePath / pr::readPathString / pr::fixedCheck / pr::ptarget).
// Every host call goes through the existing gates (cg::check via fgate / twImageGate, host16::fixed::check) and the
// existing protections (hostCallRefusal, granted, editGateRefusal, userBusy, freshProject); nothing here changes a gate,
// a level, or a confirm flag. Memory reads go through rd / rdv inside H16_GUARD windows. NOT host-verified: every reply
// says host_verified_on_build:false. On this build the import and its receipts are refused by name before any host call
// (kPoolReadRecorded false = E-A2 not recorded; W11 needs the edit-acquisition records).
#include "host16_part_duration27.inc"
namespace ai {
namespace core = host16_audio_import;
namespace ip = host16::audio_import_profile;
namespace ix = host16::audio_import_profile::facts;
namespace pf = host16::project_profile::facts;   // FPath / FNPath layout (the project lane's facts)
using Wave = core::Wave;
static const GateTable kTable = {ip::kTargets, sizeof(ip::kTargets) / sizeof(ip::kTargets[0]), nullptr, 0};
static core::Engine* ownerEngine = nullptr;   // no string/vector initialization at DLL load
static Proj ib, ia;   // the import's tree projections: before (kept with the receipt), scratch (static: ~0.6 MB each, never on the stack)
static History hPlan, hSub;   // the history of the plan and after Submit (audioSame / audioHistoryAfter / oneNewStep)
static void dropReceipt() {   // the receipt goes, its extra reference on a reused clip is given back by the next import request (no host call from here). Also for a receipt that a transaction retires
    if (!ownerEngine) return;
    if (ownerEngine->receipt.leased) ownerEngine->parked.push_back(ownerEngine->receipt.clip);
    ownerEngine->receipt = core::Receipt{};
}
// An open import receipt, for the shared rule "one pending edit at a time" (arrangePending). False while the import engine itself is
// running: its own receipt exists from the copy on, and must not make the import (or its retain / undo / reconcile) refuse itself.
static bool pending() {
    if (!ownerEngine) return false;
    auto& engine = *ownerEngine;
    if (engine.busy) return false;
    if (engine.receipt.id && projectClosed(engine.receipt.root)) dropReceipt();
    return engine.receipt.id != 0;
}

#include "host16_audio_observation.inc"

// 15 samePeers (p0_headless_wav_import_native.inc:116-134) as one number over the walk readTree just made: the old rows in order with
// parent, class, type and name. NOT the flags: a selection the user (or the host, while it inserts) moves is no change of the
// project, and comparing it left a receipt that could be neither undone, retained nor reconciled and blocked every further edit.
static uint64_t peersNow(uintptr_t without = 0) {
    const tr::Snapshot& s = tr::snaps[1]; wc::Fnv h; unsigned rows = 0;
    for (unsigned i = 0; i < s.count && i < tr::kMaxNodes; ++i) {
        const tr::TNode& x = tr::nodeAt(s, i);
        if (without && x.obj == without) continue;
        ++rows; h.add(x.obj); h.add(x.parent < 0 ? uintptr_t(0) : tr::nodeAt(s, tr::parentIndex(x)).obj); h.add(x.gvt); h.add(x.kind); h.add(x.cls); h.add(x.iterator); h.add(x.nameOk); h.add(x.nameLen);
        for (uint32_t k = 0; k < x.nameLen; ++k) { const wchar_t c = tr::poolAt(s, x.nameAt + k); h.add(c); }
    }
    h.add(rows); return h.h ? h.h : 1;
}
static bool peersAre(uintptr_t root, uint64_t expected) { return expected && readTree(pNow, root) && peersNow() == expected; }
// Our entry on top, directly above the entry that was on top before the import, with our full label (it holds the process and request
// id). receiptHistoryTop without the scope epoch: as on 15, a receipt survives a switch to another project and back.
static bool ownTop(const core::Receipt& r, const History& h) {
    return h.ok && h.countsComplete && !h.busy && r.root == h.root && r.history && r.history == h.history && h.top.entry && h.top.entry != r.frame.previous &&
           h.olderNode == r.previousNode && fullLabel(h.top) && sameLabel(h.top, r.label);
}

static const host16::fixed::FixedTarget* fixedRow(const char* id) { return host16::fixed::find(ip::kFixed, id); }
static bool fixedOk(const char* id) {
    const auto r = duration27::eq(id, duration27::entry->id) ? duration27::check() :
                   pr::fixedCheck(fixedRow(id), "fixed_function_not_in_the_import_table");
    if (!r.ok && !gateLog.id) { gateLog.id = id; gateLog.why = r.why; }
    return r.ok;
}
static uintptr_t fixedAddress(const char* id) { return fixedOk(id) ? state.base + fixedRow(id)->rva : 0; }
static uintptr_t sharedFixed(const char* id) {   // the shared table's rows (operator new, the FNPath ctor)
    const auto* x = pr::pfixedRow(id);
    return x && pr::fixedCheck(x, "fixed_function_not_in_the_shared_table").ok ? state.base + x->rva : 0;
}
static uintptr_t formatAddress(const char* id) {   // the track-format rows (B-O1)
    const auto* x = host16::fixed::find(ip::kFormat, id);
    return x && pr::fixedCheck(x, "fixed_function_not_in_the_track_format_table").ok ? state.base + x->rva : 0;
}
static bool vtAt(uintptr_t object, uint32_t at, uintptr_t rva) { uintptr_t vt = 0; return object && rdv(object + at, vt) && vt == state.base + rva; }

// The Host of the core. Each method is one gated phase; a guarded fault latches (state.hostFault) and answers false.
struct BridgeHost {
    bool faulted = false;
    Observation* observation=nullptr;   // bound only for Pool and single-event source observations
    const char* observationFailure() const {
        if (!observation) return nullptr;
        return observation->refusal ? observation->refusal : faulted ? "read_chain_guarded_fault_during_host_call" : nullptr;
    }
    const char* observationCheck(uintptr_t root, bool files=false) {
        return observation ? observation->check(root,files,faulted) : nullptr;
    }
    const char* observationAdjacent(uintptr_t root) {   // already inside guarded()
        return observation ? observation->adjacent(root,faulted) : nullptr;
    }
    uintptr_t ctx = 0, agg = 0, tAdd = 0, tSubmit = 0;   // the track context and the aggregate of one import (released on every path)
    core::Staged* stagedNow = nullptr;
    const char* keptWhy = nullptr;
    const char* kept() const { return keptWhy; }
    bool keep(const char* why) { keptWhy = why; ++run.ledger.unreleasable; run.ledger.unreleasableWhy = why; return true; }   // left alive on purpose, reported
    // A clip the Pool lists and nobody else holds stays alive by our reference. Known, counted and reported, so it does not latch the bridge (15 has no such latch).
    bool keepListed(const char* why) { keptWhy = why; return true; }
    template <class F> bool guarded(F&& fn, const char* name) {
        bool ok = false;
        auto body = [&] { NativeRegionCacheScope regions; ok = fn(); };
        if (!H16_GUARD(body, name)) {
            faulted = true; state.hostFault = true; latch("p9_audio_import", "read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
            return false;
        }
        return ok;
    }
    uint32_t pid() const { return GetCurrentProcessId(); }
    uint64_t requestId() const { return requestIdNow; }
    unsigned long long hostCalls() const { return state.hostCalls; }
    bool observeFormat = false;   // this request is the observation B-O1 itself
#ifdef HOST16_AUDIO_IMPORT_TEST_RECORDED   // offline harness only
    static bool poolReadRecorded() { return HOST16_AUDIO_IMPORT_TEST_RECORDED(); }
    static bool formatRecorded() { return HOST16_AUDIO_IMPORT_TEST_FORMAT(); }
#else
    static bool poolReadRecorded() { return ip::kPoolReadRecorded; }
    static bool formatRecorded() { return ip::kTrackFormatRecorded; }
#endif
    // b1's token of one event: outside every guard of this lane (b1 opens its own), read-only, releases what it takes.
    const char* stateToken(uintptr_t root, uintptr_t event, char (&token)[65]) {
        token[0]=0;
        if (const char* why=observationCheck(root,true)) return why;
#ifdef HOST16_IMPORT_HAVE_AUDIO_EVENT_TOKEN
        return audioEventToken(root, event, token);
#else
        (void)root; (void)event; token[0] = 0; return core::kStateTokenHook;
#endif
    }

    // ── 1. source files ──
    const char* sourceRefusal(uintptr_t root) {
        if (const char* prior=observationFailure()) return prior;
        if (const char* code=audioObservationHealth()) return code;
        if (faulted) return "faulted_source_observation";
        if (const char* why = hostCallRefusal()) return why;
        if (!granted(2)) return observation && observation->sdk ? observation->fail("audio_observation_source_scope_lost") :
            core::kSourceLevelRefusal;
        if (observation) {
            observation->pins=false;
            if (const char* why=observationCheck(root,true)) return why;
        } else {
            if (!freshProject(root, state.scopeEpoch)) return "expected_active_root_mismatch";
            if (const char* busy=userBusy()) return busy;
        }
        bool gated = false;
        const bool passed=guarded([&] {
            gated = fixedOk("i.files.getAt") && pr::pbody("p.file.composer").ok;
            for (const auto& e : ip::kTargets) if (gated && (!strcmp(e.id, "i.clip.fileCount") || !strcmp(e.id, "i.file.path(memory)")) && !twImageGate(e)) gated = false;
            return gated;
        }, "p9_import_source_gates");
        if (!passed || !gated || faulted) {
            if (const char* prior=observationFailure()) return prior;
            return observation ? observation->fail("source_pinned_audio_source_file_methods_required") :
                "source_pinned_audio_source_file_methods_required";
        }
        if (observation) observation->pins=true;
        return nullptr;
    }
    bool historyMark(uintptr_t root, core::HistoryMark& m) {
        static Registry g; static History h;
        m = core::HistoryMark{};
        if (observation) {
            if (observationCheck(root,true)) return false;
            h=observation->history;
        } else if (!guardedRegistry(g) || g.activeRoot != root || !guardedHistory(h, root)) return false;
        m.ok = true; m.root = root; m.history = h.history; m.top = h.top.entry; m.redo = h.redo.entry; m.token = h.token; m.busy = (h.busy && !audioTake(root, h)) || !h.countsComplete;   // source reads only: a take stops none (15 bridge-edit-ambient.hpp:290-294)
        return true;
    }
    static bool pathOf(const Proj& p, int i, uint32_t* out, unsigned& depth, core::EventView& v) {
        uint32_t rev[core::kMaxPathDepth + 1] = {}; unsigned k = 0;
        for (int at = i; at > 0; ) {
            if (k >= core::kMaxPathDepth) return false;
            rev[k++] = p.n[at].index;
            const int parent = findNode(p, p.n[at].parentObj);
            if (parent < 0 || parent >= at) return false;
            if (at!=i) {
                const auto& n=p.n[at];
                if (n.kind!=static_cast<uint8_t>(tr::Kind::Track) || n.cls<0) return false;
                v.ancestors.push_back({n.obj,p.n[parent].obj,n.cls});
            }
            at = parent;
        }
        depth = k; for (unsigned j = 0; j < k; ++j) out[j] = rev[k - 1 - j];
        return k > 0;
    }
    static bool audioTrackNode(const PNode& n) { return n.kind == static_cast<uint8_t>(tr::Kind::Track) && n.cls >= 0 && !strcmp(ttp::kTrackClasses[n.cls].shortName, "MAudioTrackEvent"); }
    static bool audioEventNode(const PNode& n) { return n.kind == static_cast<uint8_t>(tr::Kind::Element) && n.cls >= 0 && ttp::kElementClasses[n.cls].elem == ttp::Elem::AudioEvent; }
    const char* resolveEvent(const core::SourceRequest& r, core::EventView& v) {
        v = core::EventView{};
        static Registry g;
        if (!guardedRegistry(g) || g.activeRoot != r.root) return "expected_active_root_mismatch";
        if (!readTree(pNow, r.root)) return pNow.error ? pNow.error : "track_tree_unreadable";
        const uintptr_t obj = r.event - ttp::kGeneric;
        const int i = findNode(pNow, obj);
        if (i <= 0) return "fresh_explicit_typed_Audio_target_required";
        uint32_t path[core::kMaxPathDepth] = {}; unsigned depth = 0;
        if (!pathOf(pNow, i, path, depth, v) || depth != r.depth || memcmp(path, r.path, depth * sizeof(uint32_t))) return "Audio_event_path_points_to_another_event";
        const int t = findNode(pNow, pNow.n[i].parentObj);
        if (!audioEventNode(pNow.n[i]) || t <= 0 || !audioTrackNode(pNow.n[t])) return "Audio_target_is_not_an_Audio_event";
        uintptr_t clip = 0;
        bool ok = guarded([&] { return rdv(obj + ix::kEventClip, clip) && vtAt(clip, 0, ix::kClipVtRva) && vtAt(obj, 0, ix::kEventVt0Rva); }, "p9_import_event_clip");
        if (!ok) return "exact_PAudioClip_source_required";
        wc::Fnv s; s.add(pNow.n[i].obj); s.add(pNow.n[i].parentObj); s.add(pNow.n[i].index); s.add(pNow.n[i].flags); s.add(pNow.n[i].content); s.add(clip);
        v.found = true; v.event = r.event; v.object = obj; v.track = pNow.n[t].obj; v.clip = clip; v.signature = s.h;
        v.depth = depth; memcpy(v.path, path, depth * sizeof(uint32_t));
        v.flags=pNow.n[i].flags; v.trackClass=pNow.n[t].cls;
        if (!guarded([&]{ return rdv(obj+ttp::kOwner,v.owner) && v.owner!=0; },"p9_source_event_owner"))
            return "Audio_target_owner_unavailable";
        return nullptr;
    }
    // 15 capture: count (slot 53) 1..64, the collection, per index getAt -> AudioFile (exact roles) -> [file+0x78] FPath
    // (memory replica of slot 26) -> the composer replica; then the clip's collection and count again.
    static int rawCount(uintptr_t clip, uintptr_t tCount) {
        const auto get=reinterpret_cast<int (*)(void*)>(callAddress(tCount));
        wcall();
        return get(reinterpret_cast<void*>(clip));
    }
    static uintptr_t rawFileAt(uintptr_t collection, uintptr_t tGet, int i) {
        const auto get=reinterpret_cast<void* (*)(void*,int)>(callAddress(tGet));
        wcall();
        return reinterpret_cast<uintptr_t>(get(reinterpret_cast<void*>(collection),i));
    }
    static const char* decodeFile(uintptr_t ptr, core::SourceFile& row) {
        row.file=ptr;
        if (!vtAt(row.file, 0, ix::kAudioFileVtRva) || !vtAt(row.file, 16, ix::kAudioFileVt16Rva)) return "exact_original_indexed_AudioFile_role_required";
        if (!fgate(kTable, row.file, "i.file.path(memory)", false) || !rdv(row.file + ix::kFilePath, row.path) || !row.path)
            return "exact_original_FPath_or_FNPath_main_interface_role_required";
        const char* why = nullptr;
        if (!pr::readFilePath(row.path, row.full, why)) return why ? why : "bounded_complete_FPath_components_required";
        if (row.full.empty() || !core::absoluteLocal(row.full)) return "formal_FPath_local_absolute_path_required_no_URI_guess";
        uintptr_t again = 0;
        if (!rdv(row.file + ix::kFilePath, again) || again != row.path) return "AudioFile_FPath_identity_or_components_changed";
        return nullptr;
    }
    static bool collectionOf(uintptr_t clip, uintptr_t& collection) {
        return vtAt(clip, 0, ix::kClipVtRva) && rdv(clip + ix::kClipFiles, collection) && vtAt(collection, 0, ix::kClusterVtRva) && vtAt(collection, 16, ix::kClusterVt16Rva);
    }
    // the census read: every asked clip's file list in ONE window, 1 + files host calls per clip
    bool clipKeys(const std::vector<uintptr_t>& clips, std::vector<core::ClipKey>& out) {
        out.clear(); out.reserve(clips.size());
        return guarded([&] {
            const uintptr_t tGet = fixedAddress("i.files.getAt");
            if (!tGet) return false;
            for (const uintptr_t clip : clips) {
                core::ClipKey k; k.clip = clip;
                const uintptr_t tCount = collectionOf(clip, k.collection) ? ftarget(kTable, clip, "i.clip.fileCount") : 0;
                if (!tCount) return false;
                const int n=rawCount(clip,tCount);
                if (n < 1 || n > static_cast<int>(core::kMaxFiles)) return false;
                for (int i = 0; i < n; ++i) {
                    core::SourceFile row;
                    if (decodeFile(rawFileAt(k.collection,tGet,i),row)) return false;
                    k.files.push_back({row.file, row.path}); k.paths.push_back(std::move(row.full));
                }
                out.push_back(std::move(k));
            }
            return true;
        }, "p9_import_census_paths");
    }
    bool clipsUnchanged(const std::vector<const core::ClipKey*>& keys, std::vector<char>& same) {   // memory only
        same.assign(keys.size(), 0);
        return guarded([&] {
            for (size_t i = 0; i < keys.size(); ++i) {
                uintptr_t collection = 0, path = 0; bool ok = collectionOf(keys[i]->clip, collection) && collection == keys[i]->collection;
                for (const auto& x : keys[i]->files) ok = ok && vtAt(x.first, 0, ix::kAudioFileVtRva) && rdv(x.first + ix::kFilePath, path) && path == x.second;
                same[i] = ok;
            }
            return true;
        }, "p9_import_census_memory");
    }
    bool releaseRows() {
        return guarded([&] { for (const char* id : {"i.clip.release", "i.ev.release"}) if (!twImageGate(*fentry(kTable, id))) return false; return true; }, "p9_import_release_rows");
    }
    // A direct source read needs the project/clip ownership chain, not a search of every
    // file, Pool folder or channel. A Pool read also binds the explicit row. The detached
    // WAV import path never acts as a fallback for either observation.
    bool projectPool(core::Frame& fr) {
        if (!fr.root || fr.root <= cg::kRootInPrimary || !fr.history) return false;
        auto& p=fr.pool;
        p.project=fr.root-cg::kRootInPrimary;
        uintptr_t history=0, project=0;
        return vtAt(p.project,0,ix::kRootPrimaryVtRva) && rdv(p.project+ix::kRootImpl,p.data) &&
            vtAt(p.data,0,ix::kImplVtRva) && rdv(p.data+ix::kImplHistory,history) && history==fr.history &&
            rdv(p.data+ix::kImplPool,p.pool) && vtAt(p.pool,0,ix::kPoolVtRva) &&
            rdv(p.pool+ix::kPoolProject16,project) && project==p.project;
    }
    static bool attachedPool(const core::PoolState& p,const core::PoolTarget& row) {
        uintptr_t tree=0,top=0,audio=0,owner=0;
        uint32_t category=0;
        if (!rdv(p.pool+ix::kPoolTree,tree) || tree!=p.tree || !vtAt(tree,0,ix::kTreeVtRva) ||
            !rdv(tree+ix::kTreeRootRow,top) || top!=p.rootRow || !vtAt(top,0,ix::kRowVtRva) ||
            !rdv(p.pool+ix::kPoolAudioRow,audio) || audio!=p.audioRow || !vtAt(audio,0,ix::kRowVtRva) ||
            !rdv(audio+ix::kRowCategory,category) || category!=1 || !rdv(audio+ix::kRowParent,owner) || owner!=top)
            return false;
        return core::stillAttached(Reader{},rowLayout(),audio,row);
    }
    static bool attachedTrack(const core::EventView& ev,uintptr_t project) {
        if (ev.ancestors.empty() || ev.ancestors.size()+1!=ev.depth || !project) return false;
        uintptr_t current=ev.track;
        for (const auto& hop:ev.ancestors) {
            uintptr_t vt=0,owner=0,list=0;
            if (current!=hop.track || !current || !hop.parent || !rdv(current,vt) ||
                tr::trackClassOf(current,vt)!=hop.cls || !rdv(current+ttp::kOwner,owner) || !owner ||
                !rdv(hop.parent+ttp::kContainer,list) || list!=owner ||
                !tr::vtIs(list,0,ttp::kTrackListVt,ttp::kTrackListClass,0)) return false;
            current=hop.parent;
        }
        return current==project && !tr::identityMismatch;
    }
    const char* liveFiles(uintptr_t clip, uintptr_t collection, const core::Frame* frame,
                          const core::PoolTarget* target, const core::EventView* ev) {
        if (faulted) return "read_chain_guarded_fault_during_host_call";
        if (!frame) return (observation || target || ev) ? "source_owner_required" : nullptr;
        if (!observation || (!target)==(!ev) || frame->epoch!=state.scopeEpoch) return "source_owner_scope_changed";
        if (const char* why=observationAdjacent(frame->root)) return why;
        core::Frame actual;
        actual.root=frame->root; actual.history=frame->history;
        uintptr_t pool=0, files=0, member=0;
        if (!projectPool(actual) || actual.pool.project!=frame->pool.project || actual.pool.data!=frame->pool.data ||
            actual.pool.pool!=frame->pool.pool || !collectionOf(clip,files) || files!=collection ||
            !rdv(clip+ix::kClipPool,pool) || !pool || pool!=frame->pool.pool) return "source_collection_or_owner_changed";
        if (target) {
            if (!attachedPool(frame->pool,*target)) return "pool_row_detached_or_reparented";
            const core::PoolRow* row=&target->rows[target->at];
            if (!row->audioClip || !row->row || row->clip!=clip || row->clipPool!=pool ||
                !vtAt(row->row,0,ix::kRowVtRva) || !rdv(row->row+ix::kRowClip,member) ||
                member!=clip) return "pool_row_changed_during_file_read";
        } else {
            uintptr_t owner=0,list=0,trackVt=0;
            uint32_t flags=0;
            if (!attachedTrack(*ev,frame->pool.project) || !ev->found || !ev->object || !ev->track || !ev->owner || ev->event!=ev->object+ttp::kGeneric ||
                ev->clip!=clip || !vtAt(ev->object,0,ix::kEventVt0Rva) ||
                !rdv(ev->object+ix::kEventClip,member) || member!=clip ||
                !rdv(ev->object+ttp::kFlags,flags) || flags!=ev->flags ||
                !rdv(ev->object+ttp::kOwner,owner) || owner!=ev->owner ||
                !rdv(ev->track,trackVt) || tr::trackClassOf(ev->track,trackVt)!=ev->trackClass ||
                !rdv(ev->track+ttp::kContainer,list) || owner!=list ||
                !tr::vtIs(list,0,ttp::kListNodeVt,ttp::kListNodeClass,0)) return "Audio_target_membership_or_identity_changed";
        }
        return nullptr;
    }
    void captureSource(const core::HistoryMark& mark, const core::EventView& v, core::SourceFrame& out) {
        out=core::SourceFrame{};
        if (!observation || !mark.ok || mark.busy) { out.error="source_observation_unavailable"; return; }
        if (const char* why=observationCheck(mark.root,true)) { out.error=why; return; }
        core::Frame fr; fr.root=mark.root; fr.history=mark.history; fr.epoch=state.scopeEpoch;
        if (!guarded([&]{ return projectPool(fr); }, "p9_source_owner")) {
            out.error="project_pool_or_history_changed"; return;
        }
        captureFiles(v.clip,out,&fr,nullptr,&v);
        out.projectData=fr.pool.data; out.pool=fr.pool.pool;
    }
    void captureFiles(uintptr_t clip, core::SourceFrame& out, const core::Frame* owner=nullptr,
                      const core::PoolTarget* member=nullptr, const core::EventView* ev=nullptr) {
        out=core::SourceFrame{}; out.source=clip;
        auto fail=[&](const char* why) {
            out.error=observation?observation->fail(why):why;
            return false;
        };
        if (faulted || audioObservationHealth()) { fail("source_observation_unavailable"); return; }
        if (owner) {
            if (const char* why=observationCheck(owner->root,true)) { fail(why); return; }
        } else if (observation || ev || member) { fail("source_owner_required"); return; }
        const bool complete=guarded([&] {
            uintptr_t collection=0;
            if (!collectionOf(clip,collection)) return fail("exact_PAudioClip_file_collection_required");
            out.collection=collection;
            const uintptr_t tCount=ftarget(kTable,clip,"i.clip.fileCount"), tGet=fixedAddress("i.files.getAt");
            if (!tCount || !tGet) return fail("source_pinned_audio_source_file_methods_required");
            auto stable=[&]() {
                if (const char* why=liveFiles(clip,collection,owner,member,ev)) return fail(why);
                if (!owner) {
                    uintptr_t again=0;
                    if (!collectionOf(clip,again) || again!=collection) return fail("PAudioClip_file_collection_changed");
                }
                return true;
            };
            if (!stable()) return false;
            const int n=rawCount(clip,tCount);
            if (!stable()) return false;
            if (n<1 || n>static_cast<int>(core::kMaxFiles)) return fail("complete_PAudioClip_source_file_count_1_to_64_required");
            for (int i=0;i<n;++i) {
                core::SourceFile row;
                if (!stable()) return false;
                const auto ptr=rawFileAt(collection,tGet,i);
                if (!stable()) return false; // no dereference of a returned object before rechecking its owner
                if (const char* why=decodeFile(ptr,row)) return fail(why);
                out.rows.push_back(std::move(row));
            }
            if (!stable()) return false;
            const int n2=rawCount(clip,tCount);
            if (!stable()) return false;
            if (n2!=n) return fail("PAudioClip_file_collection_changed");
            out.complete=true; out.error=nullptr; return true;
        }, "p9_import_source_files");
        if (!complete || faulted) out.complete=false;
        if (!out.complete && !out.error) out.error="read_chain_guarded_fault_during_host_call";
    }
    bool poolFiles(const core::Frame& fr,const core::PoolTarget& target,core::ClipFacts& out) {
        if (target.at>=target.rows.size()) return false;
        core::SourceFrame v;
        captureFiles(target.rows[target.at].clip,v,&fr,&target);
        if (!v.complete || faulted || audioObservationHealth()) return false;
        for (auto& r:v.rows) out.paths.push_back(std::move(r.full));
        out.complete=true;
        return true;
    }

    // ── 2. the project frame and the pool (memory) ──
    const char* frame(uintptr_t root, core::Frame& fr, const core::Receipt* retaining=nullptr, bool* currentTop=nullptr) {
        fr = core::Frame{};
        if (const char* prior=observationFailure()) return prior;
        if (const char* code=audioObservationHealth()) return code;
        if (faulted) return "faulted_pool_observation";
        static Registry g; static History h;
        if (observation) {
            if (const char* why=observationCheck(root)) return why;
            h=observation->history;
        } else {
            if (!guardedRegistry(g)) return g.error ? g.error : "registry_unavailable";
            if (!g.activeRoot || g.activeRoot != root) return "expected_active_root_mismatch";
            if (!guardedHistory(h, root)) return h.error ? h.error : "native_history_required";
            if (h.busy || !h.countsComplete) return "qualified_idle_active_project_history_required";
        }
        fr.ok = true; fr.root = root; fr.history = h.history; fr.previous = h.top.entry; fr.previousNode = h.top.node; fr.previousRedo = h.redo.entry;
        fr.historyToken = h.token; fr.epoch = state.scopeEpoch;
        if (currentTop) *currentTop=retaining && ownTop(*retaining,h) &&
            h.top.node==retaining->node && h.top.entry==retaining->entry;
        core::PoolState& p = fr.pool;
        const char* why = "qualified_project_Pool_and_unity_pull_project_setup_required";
        const bool pooled = guarded([&] {
            float rate = 0; uintptr_t history = 0, parent = 0; uint32_t category = 0;
            p.project = root - cg::kRootInPrimary;
            if (!vtAt(p.project, 0, ix::kRootPrimaryVtRva) || !rdv(p.project + ix::kRootImpl, p.data) || !vtAt(p.data, 0, ix::kImplVtRva) ||
                !rdv(p.data + ix::kImplHistory, history) || history != fr.history) return false;
            if (!rdv(p.project + ix::kRootArrangement, p.arrangement) || !vtAt(p.arrangement, 0, ix::kArrangementVtRva)) return false;
            uintptr_t back = 0;
            if (!rdv(p.arrangement + ix::kArrRoot, back) || back != p.project || !rdv(p.arrangement + ix::kArrSetup, p.setup) || !vtAt(p.setup, 0, ix::kSetupVtRva)) return false;
            if (!rdv(p.setup + ix::kSetupRate, rate) || !(std::isfinite(rate) && rate > 0.0f && rate < 1000000.0f && std::floor(rate) == rate) ||
                !rdv(p.setup + ix::kSetupPull, p.pull) || p.pull != 1.0) return false;
            if (!rdv(p.data + ix::kImplPool, p.pool) || !vtAt(p.pool, 0, ix::kPoolVtRva)) return false;
            uintptr_t project = 0;
            if (!rdv(p.pool + ix::kPoolProject16, project) || project != p.project) { why = "pool_project_backlink_0x138_mismatch"; return false; }
            if (!rdv(p.pool + ix::kPoolTree, p.tree) || !vtAt(p.tree, 0, ix::kTreeVtRva) || !rdv(p.tree + ix::kTreeRootRow, p.rootRow) || !vtAt(p.rootRow, 0, ix::kRowVtRva) ||
                !rdv(p.pool + ix::kPoolAudioRow, p.audioRow) || !vtAt(p.audioRow, 0, ix::kRowVtRva) ||
                !rdv(p.audioRow + ix::kRowCategory, category) || category != 1 || !rdv(p.audioRow + ix::kRowParent, parent) || parent != p.rootRow) return false;
            p.rate = static_cast<uint32_t>(rate);
            return true;
        }, "p9_import_pool_state");
        if (faulted) return "faulted_pool_observation";
        fr.poolOk = pooled; fr.poolWhy = pooled ? nullptr : why;
        return nullptr;
    }
    // Rows of the Audio folder. hostRows: the host's own iterator, exactly the route of 15 scanPool (p0_headless_wav_import_pool.hpp):
    // ctor(buffer, tree, Audio row, 0xc); while !end { step; row }; dtor. Set by dispatch for the import and for ":files=1"; the plain
    // read stays a memory walk with no host call.
    bool hostRows = false, listedByHost = false; const char* memoryWalk = nullptr;
    static core::RowLayout rowLayout() {
        core::RowLayout L; L.rowVt = state.base + ix::kRowVtRva; L.clipVt = state.base + ix::kClipVtRva;
        L.next = ix::kRowNext; L.category = ix::kRowCategory; L.clip = ix::kRowClip; L.child = ix::kRowChild; L.first = ix::kContainerFirst; L.parent = ix::kRowParent; L.clipPool = ix::kClipPool;
        return L;
    }
    void rowRoute(FILE* f) const {
        fprintf(f, "\"rows_source\":\"%s\",\"memory_walk\":", listedByHost ? "host_iterator" : "memory_walk");
        core::jstr(f, listedByHost ? memoryWalk : nullptr); fputc(',', f);
    }
    const char* iterateRows(const core::Frame& fr, std::vector<core::PoolRow>& rows) {
        rows.clear(); rows.reserve(core::kPoolBound);   // no allocation, hence no C++ exception, while the host iterator lives
        const char* why = "pool_row_iterator_not_qualified";
        const auto L = rowLayout();
        const bool ok = guarded([&] {
            using Ctor = void* (*)(void*, void*, void*, unsigned);
            const uintptr_t tCtor = fixedAddress("i.pool.iterCtor"), tEnd = fixedAddress("i.pool.iterEnd"), tStep = fixedAddress("i.pool.iterStep"),
                            tRow = fixedAddress("i.pool.iterRow"), tDtor = fixedAddress("i.pool.iterDtor");
            if (!tCtor || !tEnd || !tStep || !tRow || !tDtor) return false;
            if (const char* changed = observationAdjacent(fr.root)) { why = changed; return false; }
            alignas(16) unsigned char it[ix::kPoolIterBytes + 16] = {};
            reinterpret_cast<Ctor>(callAddress(tCtor))(it, reinterpret_cast<void*>(fr.pool.tree), reinterpret_cast<void*>(fr.pool.audioRow), ix::kPoolIterFlags); wcall();
            why = nullptr;
            while (!why) {
                const bool end = reinterpret_cast<bool (*)(void*)>(callAddress(tEnd))(it); wcall();
                if (end) break;
                if (rows.size() >= core::kPoolBound) { why = "pool_census_bound_exceeded"; break; }
                reinterpret_cast<void (*)(void*)>(callAddress(tStep))(it); wcall();
                core::PoolRow r; r.fromHost = true;
                r.row = reinterpret_cast<uintptr_t>(reinterpret_cast<void* (*)(void*)>(callAddress(tRow))(it)); wcall();
                uintptr_t vt = 0;
                if (!r.row || !vtAt(r.row, 0, ix::kRowVtRva)) why = "pool_row_identity_mismatch";
                else if (!rdv(r.row + ix::kRowClip, r.clip) || !rdv(r.row + ix::kRowParent, r.parent)) why = "pool_row_unreadable";
                else if (r.clip && !rdv(r.clip, vt)) why = "pool_clip_unreadable";
                else {
                    r.audioClip = r.clip && vt == L.clipVt;
                    if (r.audioClip && !rdv(r.clip + ix::kClipPool, r.clipPool)) why = "pool_clip_unreadable";
                    else rows.push_back(r);
                }
            }
            reinterpret_cast<void (*)(void*)>(callAddress(tDtor))(it); wcall();   // every constructed iterator, also after a refusal
            for (size_t i = ix::kPoolIterBytes; i < sizeof(it); ++i) if (it[i]) { why = "pool_row_iterator_wrote_past_its_buffer"; break; }
            if (!why) why = observationAdjacent(fr.root);
            return !why;
        }, "p9_pool_row_iterator");
        if (faulted) return "faulted_pool_observation";
        if (!ok) return why;
        core::placeRows(rows, fr.pool.audioRow);
        listedByHost = true;
        if (observation) {   // report only: does the level 0 walk list the same rows?
            std::vector<core::PoolRow> m; const char* miss = "pool_rows_unreadable";
            guarded([&] { miss = core::walkPool(Reader{}, L, fr.pool.audioRow, m); return true; }, "p9_import_pool_rows");
            if (faulted) return "faulted_pool_observation";
            bool same = !miss && m.size() == rows.size();
            for (size_t i = 0; same && i < m.size(); ++i) same = m[i].row == rows[i].row && m[i].clip == rows[i].clip && m[i].depth == rows[i].depth;
            memoryWalk = miss ? miss : same ? "same_rows" : "other_rows";
        }
        return nullptr;
    }
    const char* poolRows(const core::Frame& fr, std::vector<core::PoolRow>& rows) {
        if (hostRows) {
            if (faulted || audioObservationHealth()) return "faulted_pool_observation";
            const char* why = observation ? sourceRefusal(fr.root) : nullptr;   // the import passed its own protections before its first census
            if (!why) return iterateRows(fr, rows);
            if (listedByHost || strcmp(why, core::kSourceLevelRefusal)) return why;
            hostRows = false;   // below level 2, before any host call: the memory rows, and the paths refused by name as before
        }
        const core::RowLayout L = rowLayout();
        const char* why = "pool_rows_unreadable";
        if (faulted || audioObservationHealth()) return "faulted_pool_observation";
        if (!guarded([&] { why = core::walkPool(Reader{}, L, fr.pool.audioRow, rows); return !why; }, "p9_import_pool_rows") && !why)
            return "faulted_pool_observation";
        return why;
    }
    // Reference counts for the Pool read (memory). The Pool holds every clip it lists; a row whose clip is gone shows as PAudioClip false or null here.
    void references(const core::Frame&, std::vector<core::PoolRow>& rows) { for (auto& r : rows) if (r.audioClip) r.refs = clipRefs(r.clip); }
    // 15 audioFolder: the project folder (an FFile directory, kind word 1) + "\Audio", computed by the bridge (never created).
    bool audioFolder(const core::Frame& fr, std::wstring& path) {
        path.clear();
        if (faulted || audioObservationHealth()) return false;
        return guarded([&] {
            uintptr_t folder = 0; uint16_t kind = 0; const char* why = nullptr;
            if (!rdv(fr.pool.data + ix::kImplFolder, folder) || !folder || !objectAddressOk(folder) || !rdv(folder + pf::kFileKind, kind) || kind != 1) return false;
            if (!pr::readFilePath(folder, path, why) || path.size() > 3600 || !project_path_native::driveAbsolute(path)) { path.clear(); return false; }
            while (!path.empty() && path.back() == L'\\') path.pop_back();
            path += L"\\Audio";
            return true;
        }, "p9_import_audio_folder");
    }
    bool directoryExists(const std::wstring& p) { const DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT); }
    bool clipFacts(uintptr_t clip, core::ClipFacts& out, bool stats) {
        out = core::ClipFacts{};
        core::SourceFrame frame; captureFiles(clip, frame);
        if (!frame.complete) return false;
        for (auto& r : frame.rows) out.paths.push_back(r.full);
        out.complete = true;
        if (!stats) return true;
        if (frame.rows.size() != 1) return true;
        const uintptr_t media = frame.rows[0].file + 16;
        out.statsRead = guarded([&] {
            const uintptr_t tF = ftarget(kTable, clip, "i.clip.frames"), tR = ftarget(kTable, clip, "i.clip.rate");
            const uintptr_t tB = ftarget(kTable, media, "i.file.bits"), tC = ftarget(kTable, media, "i.file.channels");
            if (!tF || !tR || !tB || !tC) return false;
            out.clipFrames = reinterpret_cast<int64_t (*)(void*)>(callAddress(tF))(reinterpret_cast<void*>(clip)); wcall();
            out.rate = reinterpret_cast<float (*)(void*)>(callAddress(tR))(reinterpret_cast<void*>(clip)); wcall();
            out.bits = reinterpret_cast<int (*)(void*)>(callAddress(tB))(reinterpret_cast<void*>(media)); wcall();
            out.channels = reinterpret_cast<int (*)(void*)>(callAddress(tC))(reinterpret_cast<void*>(media)); wcall();
            return true;
        }, "p9_import_clip_stats");
        return true;
    }

    // ── 3. the import ──
    void preflight(FILE* f, const char* arg) {
#if defined(CODEX_BRIDGE_WHOLE) || defined(HOST16_IMPORT_HAVE_15_PREFLIGHT)
        if (!arg) { fputs("\"ok\":false,\"error\":\"literal_profile_WAV_source_required\"}", f); return; }   // 15: the bare name
#if defined(CODEX_BRIDGE_WHOLE)
        std::wstring path;
        // Same bounds and checks as p0_ticket0_wav::inspect. Never place its two large arrays in the caller frame.
        struct PathBuffers { wchar_t profile[4096]; wchar_t finalPath[4608]; };
        std::unique_ptr<PathBuffers> buffers(new (std::nothrow) PathBuffers{});
        if (!buffers) { controlError(f, "wav_path_storage_unavailable"); return; }
        auto& profile = buffers->profile;
        auto profileLen = GetEnvironmentVariableW(L"USERPROFILE", profile, (DWORD)_countof(profile));
        while (profileLen && profileLen < _countof(profile) && profile[profileLen-1] == L'\\')
            profile[--profileLen] = L'\0';
        if (profileLen >= _countof(profile) || !::p0_ticket0_wav::sourcePath(arg, path) || path.size() <= profileLen ||
            !::p0_ticket0_wav::inProfile(path.c_str(), profile, profileLen)) {
            controlError(f, "literal_profile_WAV_source_required");
            return;
        }
        ::p0_ticket0_wav::WavFile file;
        file.handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        LARGE_INTEGER size{};
        FILE_ATTRIBUTE_TAG_INFO attrs{};
        auto& finalPath = buffers->finalPath;
        if (file.handle == INVALID_HANDLE_VALUE || GetFileType(file.handle) != FILE_TYPE_DISK ||
            !GetFileInformationByHandleEx(file.handle, FileAttributeTagInfo, &attrs, sizeof(attrs)) ||
            (attrs.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
            !GetFileSizeEx(file.handle, &size) || size.QuadPart <= 0) {
            controlError(f, "WAV_source_unavailable");
            return;
        }
        const auto finalLen = GetFinalPathNameByHandleW(file.handle, finalPath, (DWORD)_countof(finalPath), FILE_NAME_NORMALIZED);
        if (finalLen <= profileLen + 4 || finalLen >= _countof(finalPath) ||
            wcsncmp(finalPath, L"\\\\?\\", 4) || !::p0_ticket0_wav::inProfile(finalPath + 4, profile, profileLen)) {
            controlError(f, "WAV_source_outside_user_profile");
            return;
        }
        neon_riff::Wave result{};
        const auto read = [&](uint64_t at, void* bytes, size_t count) {
            LARGE_INTEGER offset{};
            offset.QuadPart = (LONGLONG)at;
            DWORD actual = 0;
            return SetFilePointerEx(file.handle, offset, nullptr, FILE_BEGIN) &&
                   ReadFile(file.handle, bytes, (DWORD)count, &actual, nullptr) && actual == count;
        };
        if (!neon_riff::read_pcm((uint64_t)size.QuadPart, read, result)) {
            controlError(f, "ordinary_PCM16_or_PCM24_WAV_required");
            return;
        }
        fprintf(f, "\"ok\":true,\"read_only\":true,\"sample_rate\":%u,\"channels\":%u,\"bits\":%u,"
                   "\"frames\":%llu,\"data_offset\":%llu,\"data_size\":%llu}",
            (unsigned)result.sample_rate, (unsigned)result.channels, (unsigned)result.bits,
            (unsigned long long)result.frames, (unsigned long long)result.data_offset,
            (unsigned long long)result.data_size);
#else
        ::p0_ticket0_wav::inspect(f, arg);
#endif
#else
        (void)arg; fputs("\"ok\":false,\"error\":\"wav_preflight_15_code_not_in_this_translation_unit\"}", f);
#endif
    }
    bool sourcePath(const std::string& hex, std::wstring& out) {
#if defined(CODEX_BRIDGE_WHOLE) || defined(HOST16_IMPORT_HAVE_15_PREFLIGHT)
        const std::string wire = "source_path_utf8_hex=" + hex;
        return ::p0_ticket0_wav::sourcePath(wire.c_str(), out);   // the 15 decoder (literal local absolute .wav, no device names)
#else
        (void)hex; (void)out; return false;
#endif
    }
    bool gatesBeforeAnyCall() {
        return guarded([&] {
            for (const auto& e : ip::kTargets) if (e.callable && e.role == calls::Role::Call && strcmp(e.id, "i.clip.addRef") && !twImageGate(e)) return false;   // addRef: takeRef() checks it, for a reused clip only
            for (const auto& x : ip::kFixed) if (x.callable && !fixedOk(x.id)) return false;
            return sharedFixed("p.alloc.operatorNew") && sharedFixed("p.file.ctor") && pr::pbody("p.file.composer").ok && wbodiesOf(3);
        }, "p9_import_gates");
    }
    bool refuseCommon(FILE* f, bool needPool) {
        if (needPool && !poolReadRecorded()) { refuse15(f, core::kPoolRefusal, core::kPoolResolver); return true; }
        if (!needLevel(f, 11)) return true;   // prints the rung refusal (on this build: edit_object_acquisition_unconfirmed)
        if (const char* gate = editGateRefusal()) { refuse15(f, gate, gateResolver(gate)); return true; }
        if (const char* why = hostCallRefusal()) { refuse15(f, why); return true; }
        gateLogReset();
        if (!gatesBeforeAnyCall()) {
            ++ws.refusals;
            fputs("\"ok\":false,\"submitted\":false,\"error\":\"wav_import_call_targets_or_body_pins_unqualified\",\"gate\":", f); emitGateLog(f, true);
            fputs(",\"executed\":false,\"host_calls_this_request\":0,\"project_touched\":false,\"host_verified_on_build\":false}", f);
            return true;
        }
        rc::resetInPlace(run);
        return false;
    }
    static bool attachVerified() {
#ifdef HOST16_AUDIO_IMPORT_TEST_RECORDED
        return HOST16_AUDIO_IMPORT_TEST_ATTACH();
#else
        return ip::kAttachRecorded;
#endif
    }
    bool importRefused(FILE* f) {
        if (poolReadRecorded() && !attachVerified()) { refuse15(f,core::kAttachRefusal,core::kAttachResolver); return true; }
        return refuseCommon(f,true);
    }
    bool controlRefused(FILE* f, bool) { return refuseCommon(f, true); }
    bool otherPending() { return arrangePending(); }
    const char* userBusy() {
        if (observation) return observationCheck(observation->history.root,true);
        return hostBusyReason();
    }
    void busyReply(FILE* f, const char* why) { busy15(f, why); }
    bool treeBefore(core::Receipt& plan, core::Cost& c) {
        ++c.trees; const auto t0 = std::chrono::steady_clock::now();
        const bool ok = readTree(ib, plan.root) && guardedHistory(hPlan, plan.root) &&
                        hPlan.ok && hPlan.countsComplete && !hPlan.busy && hPlan.token == plan.frame.historyToken;
        c.treeMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        plan.beforePeers = ok ? peersNow() : 0;
        return ok;
    }
    bool track(const core::Receipt&, uintptr_t ref, core::Track& t) {
        t = core::Track{};
        const int i = findNode(ib, ref - ttp::kGeneric);
        if (i <= 0 || !audioTrackNode(ib.n[i])) return false;
        t.ok = true; t.ref = ref; t.object = ref - ttp::kGeneric;
        return true;
    }
    unsigned trackChannels(const core::Track& t, const char*& why) {   // 15 readAudioSpeaker; a reported field, nothing depends on it
        if (!formatRecorded() && !observeFormat) { why = "track_channel_read_not_recorded(B-O1)"; return 0; }
        unsigned count = 0;
        why = "track_channel_read_gate_refused";
        guarded([&] {
            uintptr_t st = 0, channel = 0, st2 = 0, channel2 = 0;
            if (!rdv(t.object + ix::kTrackState, st) || !vtAt(st, 0, ix::kTrackStateVtRva) || !rdv(st + ix::kTrackStateChannel, channel) || !channel) { why = "native_audio_channel_unavailable"; return false; }
            const uintptr_t tCtor = formatAddress("i.speaker.modelCtor"), tRead = formatAddress("i.track.speaker"), tFree = formatAddress("i.free");
            if (!tCtor || !tRead || !tFree) return false;
            // Same storage and ownership as the track layout inspector. This reader has its
            // own checked entries, not a dependency on the last invocation of speakerGates.
            static_assert(sizeof(LocalModel) == ix::kSpeakerModelSize);
            alignas(16) LocalModel model(-1, tCtor);
            wcall();
            const bool read = reinterpret_cast<bool (*)(void*, void*)>(callAddress(tRead))(reinterpret_cast<void*>(t.object), model.data);
            uintptr_t v[3] = {}; memcpy(v, model.data, sizeof(v));
            const bool sane = read && v[0] && v[1] > v[0] && v[2] >= v[1] && (v[1] - v[0]) % 4 == 0 && (v[1] - v[0]) / 4 <= 64;
            const unsigned n = sane ? static_cast<unsigned>((v[1] - v[0]) / 4) : 0;
            model.drop(tFree);
            if (!n) { why = "native_audio_speaker_model_empty_or_invalid"; return false; }
            if (!rdv(t.object + ix::kTrackState, st2) || st2 != st || !rdv(st + ix::kTrackStateChannel, channel2) || channel2 != channel) { why = "native_audio_channel_changed_during_read"; return false; }
            count = n; why = nullptr; return true;
        }, "p9_import_track_format");
        return count;
    }
    bool editable(const core::Track& t) {
        bool rejected = true;
        const bool ok = guarded([&] {
            const uintptr_t target = ftarget(kTable, t.object, "i.track.rejects");
            if (!target) return false;
            rejected = reinterpret_cast<bool (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(t.object)); wcall();
            return true;
        }, "p9_import_track_editable");
        return ok && !rejected;   // true = the stock Insert rejects the track: refused, never a fallback
    }
    bool originalHistory(const core::Receipt& r) {   // 15: the same undo top and redo top; not the counts or the host's add clock
        static History h;
        return guardedHistory(h, r.root) && h.ok && !h.busy && h.countsComplete && h.history == r.frame.history && h.top.entry == r.frame.previous &&
               h.top.node == r.frame.previousNode && h.redo.entry == r.frame.previousRedo;
    }
    bool poolMatches(const core::Receipt& r) { core::Frame now; return !frame(r.root, now) && now.poolOk && now.pool == r.frame.pool; }
    bool fresh(const core::Receipt& plan, const core::Track& t, core::Cost& c) {
        ++c.trees;
        if (!peersAre(plan.root, plan.beforePeers)) return false;
        const int i = findNode(pNow, t.object);
        return i > 0 && audioTrackNode(pNow.n[i]) && editable(t) && poolMatches(plan) && originalHistory(plan) && freshProject(plan.root, plan.epoch);
    }
    // 15 prepare (p0_wav_import_detached): the literal FNPath, the registered WAV type, operator new 0x1d8, the clip ctor and
    // init, then two readbacks. The type registry / extension are memory reads; the file type copy is a fixed function.
    bool prepare(const std::wstring& path, const Wave& wave, core::Prepared& out, const char*& error) {
        out = core::Prepared{};
        error = "exact_detached_PCM_clip_readback_required";
        uintptr_t fileU = 0, tRel = 0;
        using RefFn0 = uint32_t (*)(void*);
        const bool built = guarded([&] {
            using Alloc = void* (*)(size_t);
            using FileCtor = void* (*)(void*, const wchar_t*, int);
            using RefFn = uint32_t (*)(void*);
            using Resolve = void* (*)(const wchar_t*);
            using TypeCopy = void (*)(void*, void*);
            using ClipCtor = void* (*)(void*);
            using ClipInit = void (*)(void*, void*);
            const uintptr_t tAlloc = sharedFixed("p.alloc.operatorNew"), tFile = sharedFixed("p.file.ctor"), tResolve = fixedAddress("i.wav.resolve"),
                            tCopy = fixedAddress("i.wav.typeCopy"), tCtor = fixedAddress("i.wav.clipCtor"), tInit = fixedAddress("i.wav.clipInit");
            if (!tAlloc || !tFile || !tResolve || !tCopy || !tCtor || !tInit) { error = "unsupported_detached_WAV_import_profile"; return false; }
            uintptr_t registry = 0;
            if (!rdv(state.base + 0x59a0630, registry) || registry != state.base + 0x4832e78) { error = "initialized_stock_WAV_type_registry_required"; return false; }
            void* storage = reinterpret_cast<Alloc>(callAddress(tAlloc))(pf::kFileSize); wcall();
            if (!storage) { error = "native_FFile_allocation_failed"; return false; }
            void* file = reinterpret_cast<FileCtor>(callAddress(tFile))(storage, path.c_str(), 0); wcall();
            fileU = reinterpret_cast<uintptr_t>(storage);
            uint16_t kind = 1; int32_t refs = 0;
            const bool role = file == storage && vtAt(fileU, 0x10, pf::kFNPath16VtRva) && rdv(fileU + pf::kFileKind, kind) && kind == 0 && rdv(fileU + pf::kFileRefCount, refs) && refs == 1;
            tRel = role ? pr::ptarget(fileU, "p.file.release[FNPath]") : 0;
            auto releaseFile = [&] { if (tRel) { const auto local = tRel; tRel = 0; reinterpret_cast<RefFn>(callAddress(local))(storage); wcall(); } else { ++run.ledger.unreleasable; run.ledger.unreleasableWhy = "import_FNPath_release_gate_refused"; } };
            std::wstring reread, ext; const char* why = nullptr;
            if (!tRel || !pr::readFilePath(fileU, reread, why) || reread != path) { error = "native_FFile_literal_source_readback_mismatch"; releaseFile(); return false; }
            void* type = reinterpret_cast<Resolve>(callAddress(tResolve))(L"wav"); wcall();
            const uintptr_t typeU = reinterpret_cast<uintptr_t>(type);
            if (!vtAt(typeU, 0, 0x4832a50) || !pr::readPathString(typeU + 0x18, ext, why) || _wcsicmp(ext.c_str(), L"wav")) { error = "registered_stock_WAV_decoder_type_required"; releaseFile(); return false; }
            reinterpret_cast<TypeCopy>(callAddress(tCopy))(storage, type); wcall();
            if (!vtAt(fileU + ix::kFileTypeInFile, 0, 0x4832a50) || !pr::readPathString(fileU + ix::kFileTypeInFile + 0x18, ext, why) || _wcsicmp(ext.c_str(), L"wav") ||
                !pr::readFilePath(fileU, reread, why) || reread != path) { error = "stock_WAV_type_or_literal_path_readback_mismatch"; releaseFile(); return false; }
            void* clipStorage = reinterpret_cast<Alloc>(callAddress(tAlloc))(ix::kClipSize); wcall();
            if (!clipStorage) { error = "native_detached_PAudioClip_allocation_failed"; releaseFile(); return false; }
            void* clip = reinterpret_cast<ClipCtor>(callAddress(tCtor))(clipStorage); wcall();
            const uintptr_t clipU = reinterpret_cast<uintptr_t>(clipStorage);
            if (clip != clipStorage || !clipRole(clipU)) { error = "native_detached_PAudioClip_role_mismatch"; keep("object_of_a_foreign_class_from_the_clip_ctor"); releaseFile(); return false; }
            out.clip = clipU; out.held = true;
            reinterpret_cast<ClipInit>(callAddress(tInit))(clip, storage); wcall();   // an ordinary target; its internal query is not followed
            return true;
        }, "p9_import_prepare");
        const bool back = built && readBack(out.clip, fileU, path, wave) && readBack(out.clip, fileU, path, wave);
        if (tRel) {   // the clip's AudioFile owns its own reference (15): ours is released, in its own window
            const uintptr_t t = tRel;
            guarded([&] { if (pr::ptarget(fileU, "p.file.release[FNPath]") != t) return false; reinterpret_cast<RefFn0>(callAddress(t))(reinterpret_cast<void*>(fileU)); wcall(); return true; }, "p9_import_file_release");
        }
        if (!built) return false;
        if (!back) { error = "native_detached_WAV_path_or_metadata_readback_mismatch"; return false; }
        error = nullptr; return true;
    }
    static bool clipRole(uintptr_t clip) { return vtAt(clip, 0, ix::kClipVtRva) && vtAt(clip, 0x110, ix::kClipVt110Rva) && vtAt(clip, 0x198, ix::kClipVt198Rva); }
    bool readBack(uintptr_t clip, uintptr_t seed, const std::wstring& path, const Wave& wave) {
        uintptr_t owner = 1, pool = 1, collection = 0;
        if (!clipRole(clip) || !rdv(clip + ix::kClipOwner, owner) || owner || !rdv(clip + ix::kClipPool, pool) || pool || !rdv(clip + ix::kClipFiles, collection) ||
            !vtAt(collection, 0, ix::kClusterVtRva) || !vtAt(collection, 16, ix::kClusterVt16Rva)) return false;
        core::SourceFrame frame; captureFiles(clip, frame);
        if (!frame.complete || frame.rows.size() != 1 || frame.rows[0].path != seed || frame.rows[0].full != path) return false;
        uintptr_t decoder = 0;   // 15 asks for the WAV decoder object here, on the new clip, and not of a clip already in the Pool
        if (!rdv(frame.rows[0].file + ix::kFileDecoder, decoder) || !vtAt(decoder, 0, ix::kWaveHandlerVtRva)) return false;
        core::ClipFacts cf;
        return clipFacts(clip, cf, true) && cf.statsRead && cf.rate == float(wave.sample_rate) && cf.clipFrames == int64_t(wave.frames) &&
               cf.bits == int(wave.bits) && cf.channels == int(wave.channels);
    }
    uint32_t clipRefs(uintptr_t clip) { uint32_t refs = 0; return clip && clipRole(clip) && rdv(clip + wf::kRefCountInPrimary, refs) ? refs : 0; }   // memory; 0 = no longer a readable clip
    bool takeRef(uintptr_t clip) {   // 15: plan.clipLease = pin(match.clip) (p0_headless_wav_import_native.inc:314)
        return guarded([&] {
            const uintptr_t target = clipRole(clip) ? ftarget(kTable, clip, "i.clip.addRef") : 0; if (!target) return false;
            reinterpret_cast<uint32_t (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(clip)); wcall(); return true;
        }, "p9_import_clip_reference");
    }
    bool giveBack(uintptr_t clip, core::ClipRefs* done) {   // inside guarded()
        const uintptr_t target = ftarget(kTable, clip, "i.clip.release");
        if (!target) return keep("detached_clip_release_gate_refused");
        const uint32_t left = reinterpret_cast<uint32_t (*)(void*)>(callAddress(target))(reinterpret_cast<void*>(clip)); wcall();
        if (done) { done->released = true; done->left = left; }
        return true;
    }
    // 15 releases its lease with the receipt. Only when the Pool lists the clip and nobody but us holds it is ours kept: giving it back
    // would leave the Pool with a freed clip.
    void releaseClip(uintptr_t clip, core::ClipRefs* done) {
        if (faulted) { keep("clip_reference_kept_after_a_host_fault"); return; }
        guarded([&] {
            uint32_t refs = 0; uintptr_t pool = 0;
            if (!clipRole(clip) || !rdv(clip + wf::kRefCountInPrimary, refs) || !rdv(clip + ix::kClipPool, pool)) return keep("clip_reference_unreadable");
            if (refs < 2 && pool) return keepListed("pool_clip_held_by_nobody_but_our_receipt");
            return giveBack(clip, done);
        }, "p9_import_clip_lease");
    }
    void releaseLease(core::Receipt& r) { r.leased = false; releaseClip(r.clip, &r.refs); }
    void releaseParked(std::vector<uintptr_t>& clips) { while (!clips.empty()) { const uintptr_t clip = clips.back(); clips.pop_back(); releaseClip(clip, nullptr); } }
    static bool variants() {
#ifdef HOST16_AUDIO_IMPORT_TEST_VARIANTS
        return HOST16_AUDIO_IMPORT_TEST_VARIANTS();
#else
        return ip::kImportVariants;
#endif
    }
    static bool bodyOpen() { return fixedOk("i.wav.attachBody"); }
    // A new clip's constructor reference can be returned only before transfer.
    // Acceptance by the host suffices to rule out release, even before a row can be read back.
    void discard(core::Prepared& p, core::ClipRefs* done = nullptr) {
        if (!p.held) return;
        p.held = false;
        if (faulted) { keep("detached_clip_left_alone_after_a_host_fault"); return; }
        if (p.reused) return releaseClip(p.clip, done);
        if (p.listed) { p.withPool = true; return; }
        if (p.attached) { keepListed("accepted_pool_attachment_not_listed"); return; }
        guarded([&] {
            uint32_t refs = 0; uintptr_t pool = 1, owner = 1;
            if (!clipRole(p.clip) || !rdv(p.clip + wf::kRefCountInPrimary, refs) || !rdv(p.clip + ix::kClipPool, pool) || !rdv(p.clip + ix::kClipOwner, owner)) return keep("detached_clip_unreadable");
            if (p.attachTried && (pool || owner)) return keepListed("clip_left_alone_after_an_attach_attempt");
            if (!p.attachTried && (refs != 1 || pool || owner)) return keep("detached_clip_shared_or_linked");
            return giveBack(p.clip, done);
        }, "p9_import_clip_release");
    }
    // MAP §9 step 6: PProjectAccessor@16 slot 20 with an invented zeroed HEAP block (vt16 at +0, the arrangement at +0x28).
    // Evidence that slot 20 reads no other field: its 73-byte body equals the 15 twin 0x25f0660 byte for byte apart from the
    // two rel32 call displacements (FNV recomputed = 0x6dc5a9d5d0dd2219); it reads only [rcx+0x28], then [arrangement+0x108],
    // and passes neither rcx nor the vtable on. Its two callees are NOT proven by that (the attach body 0x27f6700 is below the bar).
    // Choice trial_attach=15: the body itself, as 15 calls it (pool, clip, null folder). 15 asks the folder resolver first; 16 has no such
    // function, the body picks the folder itself (r12-map behavior.md): the Audio row unless bit 0 of clip+0x118 is set.
    bool attach(const core::Frame& fr, core::Prepared& p, const core::Variant& v) {
        bool attached = false;
        guarded([&] {
            uint32_t elsewhere = 1;
            if (v.checks && (!rdv(p.clip + ix::kClipElsewhere, elsewhere) || (elsewhere & 1))) { p.why = "clip_would_not_go_to_the_Audio_folder"; return false; }
            if (v.body) {
                const uintptr_t body = fixedAddress("i.wav.attachBody"); uintptr_t linked = 1;
                if (!body || !clipRole(p.clip) || !rdv(p.clip + ix::kClipPool, linked) || linked) return false;
                p.attachTried = true;
                void* const got = reinterpret_cast<void* (*)(void*, void*, void*)>(callAddress(body))(reinterpret_cast<void*>(fr.pool.pool), reinterpret_cast<void*>(p.clip), nullptr); wcall();
                p.answer = !got ? "null" : got == reinterpret_cast<void*>(p.clip) ? "the_clip" : "another_pointer";
                attached = p.attached = v.checks ? got == reinterpret_cast<void*>(p.clip) : got != nullptr;
                return true;
            }
            const auto* row = fentry(kTable, "i.wav.attach");
            const uintptr_t t = row && twImageGate(*row) ? fixedAddress("i.wav.accessorAttach") : 0;
            uintptr_t slot = 0;
            if (!t || !rdv(state.base + ix::kAccessorVt16Rva + 8 * 20, slot) || slot != t || !clipRole(p.clip)) return false;
            uintptr_t pool = 1;
            if (!rdv(p.clip + ix::kClipPool, pool) || pool) return false;   // 15: the clip must not be pooled yet
            HANDLE heap = GetProcessHeap();
            auto* block = static_cast<uintptr_t*>(HeapAlloc(heap, HEAP_ZERO_MEMORY, ix::kAccessorBlock));
            if (!block) return false;
            p.attachTried = true;
            block[0] = state.base + ix::kAccessorVt16Rva; block[ix::kAccessorArrangement / 8] = fr.pool.arrangement;
            const uint8_t r = reinterpret_cast<uint8_t (*)(void*, void*)>(callAddress(t))(block, reinterpret_cast<void*>(p.clip)); wcall();
            HeapFree(heap, 0, block);
            p.answer = r ? "code_not_0" : "code_0";
            attached = p.attached = r == 0;
            return true;
        }, "p9_import_attach");
        return attached;
    }
    // ticket3 make, in the order the 16 direct-setter guard requires (host16_setter_guard.inc, as the marker create):
    // the track context (MRoot@152 slot 16), the aggregate at mode 0, seconds -> native (round trip <= 0.01 / rate),
    // operator new 0x140, the event ctor (mem, clip), the event claimed as detached (refcount 1, no owner / links, not in
    // the before tree), setStart / setLength only while setter_guard::allowed(fresh event, mode-0 aggregate), then the
    // payload (memory) and the formal seconds. On any refusal everything acquired here is released (releaseAll).
    bool makeEvent(const core::Receipt& r, const core::Track& t, double seconds, const Wave& wave, core::Staged& s) {
        s = core::Staged{};
        core::ClipFacts cf;   // the 15 clip frames / rate check, before the window (its own guarded reads)
        if (!clipFacts(r.clip, cf, true) || !cf.statsRead || cf.clipFrames != int64_t(wave.frames) || cf.rate != float(wave.sample_rate)) return false;
        stagedNow = &s;
        const bool ok = guarded([&] {
            using Map = double (*)(void*, double);
            using Len = double (*)(void*, void*, double);
            using Alloc = void* (*)(size_t);
            using Ctor = void* (*)(void*, void*);
            using Set = void (*)(void*, double);
            using Formal = double (*)(void*, void*);
            if (!std::isfinite(seconds) || seconds < 0 || !wave.frames || wave.frames > (1ull << 52) || wave.sample_rate < 8000 || wave.sample_rate > 384000) return false;
            ctx = acquireContext(r.root, t.object + ttp::kGeneric);
            if (!ctx) return false;
            const uintptr_t time = ctx - 0xe0; uintptr_t track = 0;
            if (!rdv(time + 0x28, track) || track != t.object) return false;
            if (registryCheck(false, false)) return false;
            agg = acquireAggregate();
            if (!agg) return false;
            const uintptr_t tMode = wtarget(agg, "w.agg.setMode"); tAdd = wtarget(agg, "w.agg.add"); tSubmit = wtarget(agg, "w.agg.submit");
            if (!tMode || !tAdd || !tSubmit) return false;
            const int32_t mode = reinterpret_cast<ModeFn>(callAddress(tMode))(reinterpret_cast<void*>(agg), 0); wcall();
            if (mode != 0 || !setter_guard::mode0(agg)) return false;
            const uintptr_t tN = fixedAddress("i.time.toNative"), tS = fixedAddress("i.time.toSeconds"), tL = fixedAddress("i.time.lenFromSeconds"),
                            tA = sharedFixed("p.alloc.operatorNew"), tC = fixedAddress("i.ev.ctor");
            if (!tN || !tS || !tL || !tA || !tC) return false;
            const double native = reinterpret_cast<Map>(callAddress(tN))(reinterpret_cast<void*>(time), seconds); wcall();
            const double canonical = reinterpret_cast<Map>(callAddress(tS))(reinterpret_cast<void*>(time), native); wcall();
            const double duration = double(wave.frames) / double(wave.sample_rate), epsilon = 0.01 / double(wave.sample_rate);
            if (!std::isfinite(native) || !std::isfinite(canonical) || std::fabs(canonical - seconds) > epsilon) return false;
            void* storage = reinterpret_cast<Alloc>(callAddress(tA))(ix::kEventSize); wcall();
            if (!storage) return false;
            void* primary = reinterpret_cast<Ctor>(callAddress(tC))(storage, reinterpret_cast<void*>(r.clip)); wcall();
            const uintptr_t pU = reinterpret_cast<uintptr_t>(storage);
            ++run.ledger.eventsObtained; s.made = true; s.primary = pU; s.event = pU + ttp::kGeneric;
            if (primary != storage || !vtAt(pU, 0, ix::kEventVt0Rva) || !vtAt(pU, 0x20, ix::kEventVt32Rva) || !setter_guard::claimMarker(pU, findNode(ib, pU) >= 0)) return false;
            const setter_guard::Fresh fresh{pU, agg};
            const uintptr_t tSet = ftarget(kTable, pU, "i.ev.setStart"), tLen = ftarget(kTable, pU, "i.ev.setLength");
            const uintptr_t tSt = ftarget(kTable, s.event, "i.ev.startSec"), tDu = ftarget(kTable, s.event, "i.ev.lengthSec");
            if (!tSet || !tLen || !tSt || !tDu || !setter_guard::allowed(pU, 0, 0, fresh)) return false;
            reinterpret_cast<Set>(callAddress(tSet))(storage, native); wcall();
            const double length = reinterpret_cast<Len>(callAddress(tL))(reinterpret_cast<void*>(time), storage, duration); wcall();
            if (!std::isfinite(length) || length <= 0 || !setter_guard::allowed(pU, 0, 0, fresh)) return false;
            reinterpret_cast<Set>(callAddress(tLen))(storage, length); wcall();
            uintptr_t clip = 0; double start = 0, len = 0, offset = 1;
            if (!rdv(pU + ix::kEventClip, clip) || clip != r.clip || !rdv(pU + ttp::kAudioStart, start) || memcmp(&start, &native, 8) ||
                !rdv(pU + ttp::kAudioLength, len) || memcmp(&len, &length, 8) || !rdv(pU + ttp::kAudioOffset, offset) || offset != 0) return false;
            const double fs = reinterpret_cast<Formal>(callAddress(tSt))(reinterpret_cast<void*>(s.event), reinterpret_cast<void*>(ctx)); wcall();
            const double fd = reinterpret_cast<Formal>(callAddress(tDu))(reinterpret_cast<void*>(s.event), reinterpret_cast<void*>(ctx)); wcall();
            if (!std::isfinite(fs) || !std::isfinite(fd) || std::fabs(fs - seconds) > epsilon || std::fabs(fd - duration) > epsilon) return false;
            s.rawStart = native; s.rawLength = length;
            return true;
        }, "p9_import_event");
        if (!ok && !faulted) releaseAll(&s);   // a fault leaves the objects alone (the host state is unknown; latched)
        return ok;
    }
    void releaseAll(core::Staged* s) {
        guarded([&] {
            if (s && s->made && run.ledger.eventsObtained > run.ledger.eventsAdded + run.ledger.eventsReleased) {   // ours: the host did not take it with Add
                const uintptr_t target = vtAt(s->primary, 0, ix::kEventVt0Rva) && setter_guard::detached(s->primary) ? ftarget(kTable, s->primary, "i.ev.release") : 0;
                s->made = false;
                if (target) { reinterpret_cast<ReleaseFn>(callAddress(target))(reinterpret_cast<void*>(s->primary)); wcall(); ++run.ledger.eventsReleased; }
                else keep("detached_audio_event_shared_linked_or_release_gate_refused");
            }
            if (ctx) { const auto local = ctx; ctx = 0; releaseCtx(local); }
            if (agg) { const auto local = agg; agg = 0; releaseAgg(local); }
            return true;
        }, "p9_import_release");
        if (!run.ledger.balanced()) keptObject("p9_audio_import", run.ledger.unreleasableWhy ? run.ledger.unreleasableWhy : "edit_object_ledger_unbalanced");
    }
    const char* stage(const core::Receipt& r, const core::Track&, core::Staged& s) {   // Add only: the aggregate is at mode 0 since makeEvent
        const bool ok = guarded([&] {
            if (!agg || !tAdd || !ctx || !setter_guard::allowed(s.primary, 0, 0, setter_guard::Fresh{s.primary, agg})) return false;
            const int32_t added = reinterpret_cast<AddRemoveFn>(callAddress(tAdd))(reinterpret_cast<void*>(agg), reinterpret_cast<void*>(ctx), reinterpret_cast<void*>(s.primary)); wcall();
            if (added != 0) return false;
            ++run.ledger.eventsAdded;   // the host's insert command owns the reference now (15)
            return modeIsZero(agg) && r.root;
        }, "p9_import_stage");
        if (!ok) { if (!faulted) releaseAll(&s); return "native_explicit_Audio_track_Add_queue_refused"; }
        return nullptr;
    }
    void abandonStage() { releaseAll(stagedNow); }
    bool submit(core::Receipt& r) {   // the marker precommit (tree == before, beforeEditSubmit), then the one Submit
        static History hp;
        const bool precommit = peersAre(r.root, r.beforePeers) && audioSame(hPlan, hp);
        bool called = false;
        guarded([&] {
            if (!precommit || !agg || !tSubmit || !modeIsZero(agg) || !granted(11) || !projectIsActiveRoot(r.root)) return false;
            called = true; ++ws.editsSubmitted; wcall();
            reinterpret_cast<SubmitFn>(callAddress(tSubmit))(reinterpret_cast<void*>(agg), reinterpret_cast<void*>(r.root), r.label);
            return true;
        }, "p9_import_submit");
        if (!faulted) releaseAll(stagedNow);   // Submit does not release the aggregate (R16-S8): released here, as is the context
        wuse();
        return called;   // a fault inside Submit counts as called: the effect is unknown and reconciled by reading
    }
    void adoptTop(core::Receipt& r) {   // one new step with our label on top; also at a reconcile after a project switch, as on 15
        static History h;
        if (guardedHistory(h, r.root) && ownTop(r, h)) { r.entry = h.top.entry; r.node = h.top.node; }
    }
    bool owned(const core::Receipt& r, bool applied) {
        static History h;
        if (!r.entry || !guardedHistory(h, r.root)) return false;
        if (applied) return ownTop(r, h) && h.top.entry == r.entry && h.top.node == r.node;
        return h.ok && !h.busy && h.countsComplete && h.history == r.history && h.top.entry == r.frame.previous && h.top.node == r.frame.previousNode &&
               h.redo.entry == r.entry && sameLabel(h.redo, r.label);
    }
    // the event under its track: tree (memory) = before + this one event; payload (memory); formal seconds (gated getters)
    bool observed(core::Receipt& r, core::Cost& c) {
        ++c.trees;
        if (!readTree(ia, r.root)) return false;
        const uintptr_t obj = r.event - ttp::kGeneric;
        const int i = findNode(ia, obj);
        if (i <= 0 || !audioEventNode(ia.n[i]) || ia.n[i].parentObj != r.track - ttp::kGeneric || peersNow(obj) != r.beforePeers) return false;   // every old row, in order
        const uint64_t peers = peersNow();
        double fs = 0, fe = 0;
        const bool ok = guarded([&] {
            uintptr_t clip = 0; double start = 0, len = 0, offset = 1;
            if (!rdv(obj + ix::kEventClip, clip) || clip != r.clip || !rdv(obj + ttp::kAudioStart, start) || memcmp(&start, &r.rawStart, 8) ||
                !rdv(obj + ttp::kAudioLength, len) || memcmp(&len, &r.rawLength, 8) || !rdv(obj + ttp::kAudioOffset, offset) || offset != 0) return false;
            const uintptr_t cx = acquireContext(r.root, r.track);
            if (!cx) return false;
            const uintptr_t tSt = ftarget(kTable, r.event, "i.ev.startSec"), tEn = ftarget(kTable, r.event, "i.ev.endSec");
            bool got = false;
            if (tSt && tEn) {
                fs = reinterpret_cast<double (*)(void*, void*)>(callAddress(tSt))(reinterpret_cast<void*>(r.event), reinterpret_cast<void*>(cx)); wcall();
                fe = reinterpret_cast<double (*)(void*, void*)>(callAddress(tEn))(reinterpret_cast<void*>(r.event), reinterpret_cast<void*>(cx)); wcall();
                got = true;
            }
            releaseCtx(cx);
            return got;
        }, "p9_import_observe");
        if (!ok || !core::wi::matchesSeconds(fs, r.expectedStart, r.wave.sample_rate) || !core::wi::matchesSeconds(fe, r.expectedStart + r.expectedDuration, r.wave.sample_rate) || !(fe > fs)) return false;
        if (r.afterPeers && r.afterPeers != peers) return false;   // control reads cannot rebase an existing verified tree
        if (!r.afterPeers) {
            auto& ev=r.retainedEvent;
            ev={}; ev.event=r.event; ev.object=obj; ev.track=ia.n[i].parentObj; ev.clip=r.clip;
            ev.found=pathOf(ia,i,ev.path,ev.depth,ev);
        }
        r.observedStart = fs; r.observedEnd = fe; r.afterPeers = peers;
        return true;
    }
    void noteVerified(const core::Receipt& r) { static History h; if (guardedHistory(h, r.root) && ownTop(r, h) && h.top.entry == r.entry) noteOwned(h); }
    // Retain settles only this verified receipt. Use the existing ownership
    // chain, not the rest of the arrangement, Undo position or file directory.
    bool retainTarget314(const core::Receipt& r,bool& top) {
        const auto& ev=r.retainedEvent;
        if (!ev.found || !ev.track || !ev.object || !ev.clip || r.track!=ev.track+ttp::kGeneric ||
            r.event!=ev.event || r.event!=ev.object+ttp::kGeneric || ev.clip!=r.clip ||
            !r.frame.ok || !r.frame.poolOk || r.frame.root!=r.root || !r.history || r.history!=r.frame.history)
            return false;
        core::Frame now;
        if (frame(r.root,now,&r,&top) || !now.ok || !now.poolOk || now.history!=r.history || !(now.pool==r.frame.pool))
            return false;
        return guarded([&] {
            uintptr_t owner=0,list=0,clip=0,pool=0;
            double at=0,len=0,offset=1;
            return attachedTrack(ev,now.pool.project) && vtAt(ev.object,0,ix::kEventVt0Rva) &&
                rdv(ev.track+ttp::kContainer,list) && list && tr::vtIs(list,0,ttp::kListNodeVt,ttp::kListNodeClass,0) &&
                rdv(ev.object+ttp::kOwner,owner) && owner==list &&
                rdv(ev.object+ix::kEventClip,clip) && clip==ev.clip && vtAt(clip,0,ix::kClipVtRva) &&
                rdv(clip+ix::kClipPool,pool) && pool==now.pool.pool &&
                rdv(ev.object+ttp::kAudioStart,at) && !memcmp(&at,&r.rawStart,8) &&
                rdv(ev.object+ttp::kAudioLength,len) && !memcmp(&len,&r.rawLength,8) &&
                rdv(ev.object+ttp::kAudioOffset,offset) && offset==0;
        },"p9_verified_wav_retain");
    }
    bool sameProject(const core::Receipt& r) {
        static Registry g; static History h;
        return guardedRegistry(g) && g.activeRoot == r.root && guardedHistory(h, r.root) && h.history == r.history;
    }
    bool treeIsBefore(const core::Receipt& r, core::Cost& c) { ++c.trees; return peersAre(r.root, r.beforePeers); }
    bool treeIsAfter(const core::Receipt& r, core::Cost& c) { ++c.trees; return peersAre(r.root, r.afterPeers); }
    bool undo(core::Receipt& r, bool& called) {   // Edit|Undo of our own top entry (the S2 route), as the marker / rename undo
        static TransportMemory t; static History h0; static CmdRun run16;
        called = false;
        if (!guardedTransportMemory(t, r.root) || !guardedHistory(h0, r.root) || !ownTop(r, h0) || h0.top.entry != r.entry ||
            hostBusyReason() || h0.busy || !peersAre(r.root, r.afterPeers)) return false;
        bool fault = false;
        undoTop16(run16, fault, h0, t, pNow.token);
        if (fault) faulted = true;
        called = run16.attempted || fault;
        static History h1;
        const bool back = !fault && run16.executed && audioHistoryAfter(r.root, h1) &&
            confirmMove(run16, h0, h1, true, false) && h1.top.entry == r.frame.previous &&
            h1.top.node == r.frame.previousNode && h1.redo.entry == r.entry && sameLabel(h1.redo, r.label);
        if (back) if (Owned* o = ownedEntry(h0, h0.top)) o->undoWitness = h1.token;
        wuse();
        return back;
    }
};

#include "host16_audio_wav_receipt.inc"
static void emitWavObservation(FILE* f) {
    emitWavLedger(f, ownerEngine, GetCurrentProcessId(), state.scopeEpoch,
                  BridgeHost::poolReadRecorded(), BridgeHost::attachVerified());
}

// inspect_audio_pool_state:expected_pid=<dec>:expected_root=<hex>:track_channels=<track_ref hex>   (B-O1, level 2, 3 host calls)
// One Audio track's channel count, read the way the import reports it. Edits nothing, selects nothing, touches no receipt.
static constexpr const char* kTrackChannels = ":track_channels=";
static void trackChannelsRead(FILE* f, const char* op, BridgeHost& host) {
    if (!needLevel(f, 2)) return;
    const char* tail = strstr(op, kTrackChannels); std::string head(wr::argsOf(op), tail);
    uint32_t pid = 0; uintptr_t root = 0; bool files = false; uint64_t ref = 0; static Registry g; static History h;
    if (!core::parsePoolRequest(head.c_str(), pid, root, files) || files || pid != GetCurrentProcessId() || !core::lowerHex(tail + strlen(kTrackChannels), ref) || ref <= ttp::kGeneric)
        return refuse15(f, "explicit_current_PID_root_and_track_ref_required");
    if (const char* why = hostCallRefusal()) return refuse15(f, why);
    if (!guardedRegistry(g) || g.activeRoot != root) return refuse15(f, "expected_active_root_mismatch");
    if (!guardedHistory(h, root)) return refuse15(f, "project_state_unreadable");
    if (const char* busy = hostBusyReason()) return busy15(f, busy);
    const int i = readTree(pNow, root) ? findNode(pNow, static_cast<uintptr_t>(ref) - ttp::kGeneric) : -1;
    if (i <= 0 || !BridgeHost::audioTrackNode(pNow.n[i])) return refuse15(f, "literal_existing_Audio_track_reference_required_no_fallback");
    rc::resetInPlace(run); gateLogReset(); host.observeFormat = true;
    core::Track track; track.ok = true; track.ref = static_cast<uintptr_t>(ref); track.object = track.ref - ttp::kGeneric;
    const char* why = nullptr; const unsigned long long before = state.hostCalls; const unsigned count = host.trackChannels(track, why);
    if (count) wuse();
    fprintf(f, "\"ok\":%s,\"read_only\":true,\"observation\":\"B-O1\",\"track_ref\":\"%llx\",\"track_channels\":", jb(count != 0), static_cast<unsigned long long>(ref));
    if (count) fprintf(f, "%u", count); else fputs("null", f);
    fputs(",\"error\":", f); js(f, why); fputs(",\"gate\":", f); emitGateLog(f, true);
    fputs(",\"objects_left_alive\":", f); js(f, host.kept());
    fprintf(f, ",\"recorded_in_this_build\":%s,\"pass_criteria\":\"equals the channel configuration MixConsole shows for the track\",\"host_calls_this_request\":%llu,"
               "\"native_mutation_calls\":0,\"project_touched\":false,\"host_verified_on_build\":false}", jb(BridgeHost::formatRecorded()), state.hostCalls - before);
}

static bool owns(const char* op, size_t n) { return core::owns(op, n); }
static void dispatch(FILE* f, const char* op, size_t n) {
    static core::Engine engine;   // first dispatch, same lifetime as the receipt
    static BridgeHost host;
    if (engine.busy || host.observation) return refuse15(f, "owning_native_project_thread_required");
    host = BridgeHost{};
    if (core::opIs(op,n,"inspect_audio_pool_state") && strstr(op, kTrackChannels)) return trackChannelsRead(f, op, host);
    if (core::opIs(op,n,"inspect_audio_pool_state") || core::opIs(op,n,"inspect_audio_event_source_files")) {
        static Observation current;
        host.observation=&current;
        struct Unbind {
            BridgeHost& h;
            ~Unbind() { rc::resetInPlace(*h.observation); h.observation=nullptr; }
        } unbind{host};
        const std::string_view request(op);   // the exact argument is parsed by the core; this only picks the row route
        host.hostRows = core::opIs(op,n,"inspect_audio_pool_state") && request.size() > 8 && request.substr(request.size()-8) == ":files=1";
        core::dispatch(f, engine, op, n, host);
        return;
    }
    if (!core::opIs(op,n,"inspect_wav_file_preflight")) {
        ownerEngine = &engine;
        (void)pending();   // the import / explicit receipt-control path keeps its original cleanup
        host.hostRows = true;
    }
    core::dispatch(f, engine, op, n, host);
}
}  // namespace ai
