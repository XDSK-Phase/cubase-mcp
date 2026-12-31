#pragma once
// Included after pl::instrumentBinding. Only failed sound or WAV cleanup reaches this
// branch. No additional host calls or parameter/plug-in queries. Use the track
// snapshot the normal removal route already read twice, including after staging.
namespace wr {
// Only record values already confirmed by the ordinary mixer reader. The observation
// is not a write grant. Both current channel ownership and contents are checked again
// by temporaryLive/temporaryBound before the usual removal can reach Submit.
namespace audio_mix236 {
struct SwitchRow {unsigned index; const char* why;};
static constexpr SwitchRow kSwitches[]={
    {mx::hv::cmMute,"temporary_audio_mute_state_changed"},
    {mx::hv::cmSolo,"temporary_audio_solo_state_changed"},
    {mx::hv::cmRead,"temporary_audio_automation_read_changed"},
    {mx::hv::cmWrite,"temporary_audio_automation_write_changed"},
    {mx::hv::cmRecord,"temporary_audio_record_enable_changed"},
    {mx::hv::cmMonitor,"temporary_audio_monitor_changed"},
    {mx::hv::cmSoloDefeat,"temporary_audio_solo_defeat_changed"},
};
static_assert(mx::hv::cmCount<=32,"temporary switch indices");
struct Route {int32_t id; bool seen;};
// H1 readMenu / expectedRole + the existing send CAS checks. Read just the typed
// current ID, even without an options cache. No new contact with a provider.
static Route destination(uintptr_t ch,uintptr_t holder,const char* route) {
    namespace h1=mw::p4;
    namespace facts=mw::mf;
    h1::Request q{};
    q.route=route;
    const auto field=q.route=="send" ? facts::kBusSend : q.route=="input" ? facts::kBusInput : facts::kBusOutput;
    const uintptr_t base=holder+field;
    uintptr_t vt=0,owner=0;
    int32_t current=0,role=0;
    if (!rdv(ch,vt) || !h1::vtIs(base,facts::kBusVt0) || !h1::vtIs(base+facts::kIface,facts::kBusVt16) ||
        !rdv(base+facts::kBusOwner,owner) || !owner || (owner!=ch && owner!=holder) ||
        !rdv(base+facts::kBusRole,role) || !role || role!=h1::expectedRole(q,vt) ||
        !rdv(base+facts::kBusCurrent,current)) return {};
    return {current,true}; // neither -1 nor 0 is a missing-value sentinel
}
struct Sample {
    unsigned long long request;
    uint64_t identity;
    float volume, pan;
    uint32_t seen, switches;
    Route input, output, destinations[mx::kMaxSendSlots];
    float pre[mx::kMaxSendSlots], level[mx::kMaxSendSlots], on[mx::kMaxSendSlots];
};
static Sample recent[kMaxOwned];  // same retention budget as native edit ownership, no host pointer
static unsigned next;
static uint64_t identity(uintptr_t root, uintptr_t ref, uintptr_t channel) {
    wc::Fnv token;
    token.add(root); token.add(state.scopeEpoch); token.add(ref); token.add(channel);
    return token.h;
}
// Resolve just the verified new MAudioTrackEvent, as in mx::join. Do not walk the
// project again or enumerate the MixConsole. Membership is required on removal.
static uintptr_t channelOf(uintptr_t ref) {
    uintptr_t data=0, vt=0, iface=0;
    if (ref<=ttp::kGeneric || !rdv(ref-ttp::kGeneric+mx::hm::kTrackData,data) ||
        !mx::heapObject(data) || !rdv(data,vt) || vt!=state.base+mx::hm::kAudioTrackVt ||
        !rdv(data+mx::hm::kAudioTrackChannel,iface) || !mx::heapObject(iface) ||
        !rdv(iface,vt) || !vtableAddressOk(vt)) return 0;
    const auto type=rc::rttiOfVtable(state.report.image,vt,Reader{});
    if (!type.ok || type.thisOffset>iface || strcmp(type.name,".?AVVSTAudioChannel@Steinberg@@")) return 0;
    const uintptr_t ch=iface-type.thisOffset;
    const int cls=mx::classOf(ch);
    return cls>=0 && !strcmp(mx::hm::kNodeClasses[cls].rtti,type.name) ? ch : 0;
}
namespace hv236 = mx::hv;
static float known(const mx::VRead& v) {
    return v.rawKnown && !v.reason && v.raw>=0.0 && v.raw<=1.0 ? static_cast<float>(v.raw) : -1.0f;
}
static float member(uintptr_t base, const hv236::Member& field, bool allowUnbound) {
    mx::VRead v{};
    mx::readMember(base,field,allowUnbound,false,v);
    return known(v);
}
static bool sample(uintptr_t ch, Sample& out, const char** editing=nullptr) {
    // Never infer a gesture from an unbound value or failure to read. After the
    // regular confirmed cell read, only a positive depth on the exact live Value
    // is a second reason to leave a matching temporary track. No host call.
    auto held=[&](uintptr_t holder,const char* key,const char* why) {
        if (!editing || *editing) return;
        const auto* def=mw::fieldNamed(key);
        if (!def || def->owner!=(holder==ch ? mw::mp::Owner::Channel : mw::mp::Owner::Send)) return;
        auto positive=[](uintptr_t value) {
            int32_t depth=0;
            return value && rdv(value+mw::mf::kEditDepth,depth) && depth>0;
        };
        if (def->hop) {
            uintptr_t target=0;
            if (!rdv(holder+def->hop,target) || !target ||
                !mx::vtIs(target,0,def->hopVt0) || mx::classOf(target)<0) return;
            holder=target;
        } else if (!positive(holder+def->offset)) return; // idle direct values need no extra RTTI walk
        mw::Target proved{};
        proved.channel=ch;
        if (mw::bindMember(proved,holder,def,1u<<def->valueClass) && positive(proved.value))
            *editing=why;
    };
    bool unreadable=false;
    mx::valuesBeginRequest();
    if (!ch || !mx::valuesProfileOk()) return false;
    const auto* cc=mx::valuesClassOf(ch);
    if (!cc || mx::dying(ch,unreadable)) return false;
    const auto confirmed=mx::valuesConfirm();
    out.volume=confirmed.volume ? member(ch,hv236::kChannelMembers[hv236::cmVolume],confirmed.unboundOwnerAccepted) : -1.0f;
    mx::VRead pan{};
    if (confirmed.pan) mx::readPan(ch,confirmed.unboundOwnerAccepted,pan);
    out.pan=known(pan);
    if (editing && out.volume>=0) held(ch,"volume_raw","temporary_audio_volume_edit_in_progress");
    if (editing && out.pan>=0) held(ch,"pan","temporary_audio_pan_edit_in_progress");
    // The visible bits can follow other controls. Compare state, never infer who moved it.
    out.seen=out.switches=0;
    for (const auto& row:kSwitches) {
        const auto& field=hv236::kChannelMembers[row.index];
        if (!mx::memberConfirmed(confirmed,row.index) || (field.absentBit & cc->absent)) continue;
        const float v=member(ch,field,confirmed.unboundOwnerAccepted);
        if (v<0) continue;
        if (editing) held(ch,field.key,"temporary_audio_switch_edit_in_progress");
        out.seen|=1u<<row.index;
        if (v==1) out.switches|=1u<<row.index;
    }
    out.input=(hv236::kChannelMembers[hv236::cmInputBus].absentBit & cc->absent)
        ? Route{} : destination(ch,ch,"input");
    out.output=(hv236::kChannelMembers[hv236::cmOutputBus].absentBit & cc->absent)
        ? Route{} : destination(ch,ch,"output");
    for (unsigned i=0;i<mx::kMaxSendSlots;++i) {
        out.on[i]=out.level[i]=out.pre[i]=-1.0f;
        out.destinations[i]={};
    }
    unsigned matches=0;
    const uintptr_t sends=mx::sendsFolder(ch,matches);
    if (sends && matches==1) {
        const auto slots=mx::kids(sends);
        if (slots.ok && slots.count<=mx::kMaxSendSlots) for (unsigned i=0;i<slots.count;++i) {
            const uintptr_t send=mx::childAt(slots,i);
            uint32_t flags=0;
            if (!send || !mx::vtIs(send,0,hv236::kVtSendSlot0) || !mx::vtIs(send,0x40,hv236::kVtSendSlot64) ||
                !rdv(send+hv236::off::kSendFlags,flags)) continue;
            if (confirmed.sendOn) out.on[i]=member(send,hv236::kSendMembers[hv236::smOn],false);
            if (flags & hv236::off::kSendHasPrePost)
                out.pre[i]=static_cast<float>(mx::preFader(send));
            // A routed send may be off. H1's current ID is distinct from the unconfirmed
            // raw destination-value column. Do not follow a bus or open a choices menu.
            if (mx::classOf(send)>=0) out.destinations[i]=destination(ch,send,"send");
            if (confirmed.sendLevel && (flags & hv236::off::kSendHasVolume))
                out.level[i]=member(send,hv236::kSendMembers[hv236::smLevel],false);
            if (editing) {
                if (out.on[i]>=0) held(send,"send_on","temporary_audio_send_on_edit_in_progress");
                if (out.pre[i]>=0) held(send,"send_pre","temporary_audio_send_pre_edit_in_progress");
                if (out.level[i]>=0) held(send,"send_volume","temporary_audio_send_volume_edit_in_progress");
            }
        }
    }
    return !mx::mismatch;
}
static bool covers(const Sample& s) {
    if (s.volume>=0 || s.pan>=0 || s.seen || s.input.seen || s.output.seen) return true;
    for (unsigned i=0;i<mx::kMaxSendSlots;++i)
        if (s.on[i]>=0 || s.level[i]>=0 || s.pre[i]>=0 || s.destinations[i].seen) return true;
    return false;
}
static const char* difference(const Sample& a,const Sample& b) {
    // Same single-precision normalized tolerance as mw::closeEnough. No dB conversion.
    auto moved=[](float first,float now) {return first>=0 && now>=0 && std::fabs(first-now)>1e-6f;};
    auto lost=[](float first,float now) {return first>=0 && !(now>=0);};
    if (moved(a.volume,b.volume)) return "temporary_audio_volume_changed";
    if (moved(a.pan,b.pan)) return "temporary_audio_pan_changed";
    const uint32_t changed=a.seen & b.seen & (a.switches ^ b.switches);
    for (const auto& row:kSwitches) if (changed & (1u<<row.index)) return row.why;
    auto routed=[](Route first,Route now) {return first.seen && now.seen && first.id!=now.id;};
    if (routed(a.input,b.input)) return "temporary_audio_input_route_changed";
    if (routed(a.output,b.output)) return "temporary_audio_output_route_changed";
    bool missing=lost(a.volume,b.volume) || lost(a.pan,b.pan) || (a.seen & ~b.seen) ||
        (a.input.seen && !b.input.seen) || (a.output.seen && !b.output.seen);
    for (unsigned i=0;i<mx::kMaxSendSlots;++i) {
        if (moved(a.level[i],b.level[i]) || (a.on[i]>=0 && b.on[i]>=0 && a.on[i]!=b.on[i]))
            return "temporary_audio_send_changed";
        if (a.pre[i]>=0 && b.pre[i]>=0 && a.pre[i]!=b.pre[i]) return "temporary_audio_send_pre_fader_changed";
        if (routed(a.destinations[i],b.destinations[i])) return "temporary_audio_send_route_changed";
        missing=missing || lost(a.level[i],b.level[i]) || lost(a.on[i],b.on[i]) || lost(a.pre[i],b.pre[i]) ||
            (a.destinations[i].seen && !b.destinations[i].seen);
    }
    return missing ? "temporary_audio_mix_unconfirmed" : nullptr;
}
} // namespace audio_mix236

static void noteTemporaryAudioMix236(FILE* f, uintptr_t root, uintptr_t ref) {
    namespace am = audio_mix236;
    am::Sample before{};
    bool ready=false;
    auto read=[&] {
        NativeRegionCacheScope regions;
        mx::resetRequest();
        if (!requestIdNow || !mx::pinsOk()) return;
        const auto ch=am::channelOf(ref);
        if (!ch || !am::sample(ch,before) || !am::covers(before)) return;
        before.request=requestIdNow;
        before.identity=am::identity(root,ref,ch);
        ready=true;
    };
    if (!H16_GUARD(read,"temporary_audio_initial_mix") || !ready) return;
    am::recent[am::next++ % kMaxOwned]=before;
    fprintf(f,",\"cleanup_audio_mix\":{\"request_id\":\"%llu\",\"track_ref\":\"%llx\"",
            before.request,static_cast<unsigned long long>(ref));
    if (before.volume>=0) fprintf(f,",\"volume_raw\":%.9g",static_cast<double>(before.volume));
    if (before.pan>=0) fprintf(f,",\"pan_raw\":%.9g",static_cast<double>(before.pan));
    fputc('}',f);
}
static const char* verifyTemporaryAudioMix236(uintptr_t track, uintptr_t channel,const lc::RemoveRequest& q) {
    if (!q.cleanup.mixRequest) return nullptr; // earlier client/bridge or no supported initial values
    namespace am = audio_mix236;
    const uint64_t id=am::identity(q.root,track+ttp::kGeneric,channel);
    for (const auto& original:am::recent) if (original.request==q.cleanup.mixRequest && original.identity==id) {
        am::Sample now{};
        const char* editing=nullptr;
        if (!am::sample(channel,now,&editing)) return "temporary_audio_mix_unconfirmed";
        if (const char* why=am::difference(original,now)) return why;
        return editing;
    }
    return "temporary_audio_creation_or_channel_changed";
}

static const char* temporaryLanes(const tr::TNode& track, const mx::MixRoot& mixer, uintptr_t channel, uintptr_t root) {
    au::TrackRow row{};
    row.track = track.obj; row.nested = track.depth != 0;
    uintptr_t vt = 0;
    if (!rdv(row.track, vt)) return "temporary_automation_track_unreadable";
    const auto c = au::confirm();
    int index = 0;
    for (const auto& k : au::ap::kTrackNodeClasses) {
        if (vt == state.base + k.vtRva && au::vtIs(row.track, 0, k.vtRva, k.rtti, 0)) {
            row.cls = index; row.delegated = k.delegated; break;
        }
        ++index;
    }
    if (row.cls < 0 || au::trackKind(row, c, false).read ||
        !rdv(row.track + au::aoff::kTrackNode, row.node)) return "temporary_automation_track_unconfirmed";
    if (!row.node) return nullptr;
    uintptr_t actual = 0;
    if (!au::isNode(row.node) || !rdv(row.node + au::aoff::kNodeRoot, actual) ||
        actual != root - cg::kRootInPrimary) return "temporary_automation_node_unconfirmed";

    // List all lanes of just this track, regardless of visibility, parameter
    // support, insert, send number or R/W status. Empty is proved by both list
    // ends. No scan of long point chains and no change to time/value gates.
    auto& s = au::snaps[0];
    s.ok = false; s.trackCount = s.laneCount = s.pointCount = 0;
    s.cycle = s.laneBound = s.pointBound = false;
    au::WalkReq q;
    q.pointsKey = 0x100000000ll;  // no uint32 lane key, only walk lane metadata
    q.pointCap = 0;
    au::walkLanes(s, row, q, c);
    if (row.error || !row.listed || s.laneBound || s.cycle) return "temporary_automation_lanes_incomplete";
    for (unsigned i = 0; i < row.laneCount; ++i) {
        const auto& lane = s.lanes[row.firstLane + i];
        uintptr_t first = 0, last = 0;
        if (!c.pointList || !lane.containerValid || lane.alt || !lane.prevAgrees || !lane.ownerAgrees ||
            !rdv(lane.container + au::aoff::kListHead, first) || !rdv(lane.container + au::aoff::kListTail, last))
            return "temporary_automation_points_unconfirmed";
        if (first || last) return "temporary_track_has_automation";
    }
    const char* why = nullptr;
    const uintptr_t owner = mx::laneChannel(s, row, mixer, &why);
    return why || (owner && owner != channel) ? "temporary_automation_channel_changed" : nullptr;
}

static const char* temporaryRack(uintptr_t channel) {
    // The same single named folder and current slot count as mw::insertSlotOf.
    // A device OR a live child, even an effect we cannot identify, is content.
    // Do not infer emptiness from selector indices or the number shown in the UI.
    const auto k = mx::kids(channel);
    if (!k.ok) return "temporary_insert_folder_unreadable";
    uintptr_t rack = 0;
    for (unsigned i = 0; i < k.count; ++i) {
        const uintptr_t child = mx::childAt(k, i);
        if (!child || mx::classOf(child) < 0) return "temporary_insert_folder_unreadable";
        static mx::MixName role;
        if (!mx::readName(child, role)) return "temporary_insert_folder_unreadable";
        if (strcmp(role.text, "Inserts")) continue;
        if (rack) return "temporary_insert_folder_ambiguous";
        rack = child;
    }
    if (!rack) return "temporary_insert_folder_unconfirmed";
    const auto slots = mx::kids(rack);
    if (!slots.ok) return "temporary_insert_slots_unreadable";
    for (unsigned i = 0; i < slots.count; ++i) {
        uintptr_t vt = 0, effect = 0;
        const uintptr_t slot = mx::childAt(slots, i);
        if (!slot || !rdv(slot, vt) || vt != state.base + pl::mf::kPluginSlotVt0 ||
            mx::classOf(slot) < 0 || !pl::pin(slot, pl::facts::InsertDevice) ||
            !rdv(slot + pl::mf::kSlotEffect, effect)) return "temporary_insert_slot_unconfirmed";
        const auto children = mx::kids(slot);
        if (!children.ok) return "temporary_insert_children_unreadable";
        if (effect || children.count) return "temporary_track_has_insert";
    }
    return nullptr;
}

// The caller has already proved the current track state, mixer membership,
// event type and channel role. Independently bind the pinned handle and slot.
static const char* temporaryBound(const tr::TNode& track, const lc::RemoveRequest& request,
                                  const mx::MixRoot& mixer, uintptr_t channel) {
    const auto& wanted = request.cleanup;
    uintptr_t vt = 0;
    if (wanted.audio) {
        // The same live Audio channel class used for the checked mixer join.
        const int cls = mx::classOf(channel);
        if (cls < 0 || strcmp(mx::hm::kNodeClasses[cls].rtti, ".?AVVSTAudioChannel@Steinberg@@") ||
            !rdv(channel, vt) || wanted.node || wanted.controller)
            return "temporary_audio_channel_unconfirmed";
    } else if (!rdv(channel, vt) || !mx::inst::supported(vt - state.base)) return "temporary_instrument_channel_unconfirmed";
    uint8_t dying = 0;
    if (!rdv(channel + pl::mf::kChannelDying, dying) || (dying & pl::mf::kChannelDyingBit))
        return wanted.audio ? "temporary_audio_channel_detaching" : "temporary_instrument_channel_detaching";
    unsigned matches = 0;
    for (unsigned i = 0; i < mx::handleCount; ++i) {
        const auto& h = mx::handles[i];
        if (h.primary == channel && h.vt0 == vt && h.serial == wanted.serial) ++matches;
    }
    if (matches != 1) return "temporary_track_channel_changed";
    if (const char* why = temporaryLanes(track, mixer, channel, request.root)) return why;
    if (const char* why = temporaryRack(channel)) return why;
    if (wanted.audio) return verifyTemporaryAudioMix236(track.obj, channel, request); // no Synth slot
    pl::lc::Binding live{};
    live.channel = channel;
    if (pl::pinsForChannel(channel, vt - state.base) || pl::instrumentBinding(channel, live))
        return "temporary_instrument_slot_unreadable";
    if (!wanted.node) return live.blank() ? nullptr : "temporary_empty_instrument_now_loaded";
    char cid[33]{};
    live.cid.print(cid);
    return live.occupied() && live.node == wanted.node && live.controller == wanted.controller &&
           !strcmp(cid, wanted.cid) ? nullptr : "temporary_instrument_instance_changed";
}

static const char* temporaryLive(const tr::TNode& track, const lc::RemoveRequest& request) {
    const auto& wanted = request.cleanup;
    if (!wanted.serial || !wanted.epoch || mx::epoch != wanted.epoch || mx::handlesRoot != request.root ||
        (mx::requestRoot && mx::requestRoot != request.root)) return "temporary_channel_epoch_changed";
    if (!mx::pinsOk()) { mx::setMismatch(mx::pinFailure); return "temporary_channel_reader_unavailable"; }
    if (!au::pinsOk()) { au::identityMismatch = true; au::identityWhy = au::pinFailure; return "temporary_automation_reader_unavailable"; }
    mx::MixRoot mixer{};
    mx::findRoot(mixer);
    mx::MixJoin joined{};
    if (mixer.error || mixer.channelsMatches != 1 || !mx::observedOwner(track.obj, mixer, joined) ||
        !joined.provenField || !joined.primary || strcmp(joined.kind, wanted.audio ? "AudioChannel" : "Synth")) return "temporary_track_channel_unconfirmed";
    const uintptr_t channel = joined.primary;
    return temporaryBound(track, request, mixer, channel);
}

static const char* temporaryContents(const Proj& tree, const lc::RemoveRequest& request) {
    if (request.selected.size() != 1 || request.policy != track_remove_any_core::Policy::RefuseContents ||
        !tree.ok || tree.rootObj != request.root - cg::kRootInPrimary || tree.count != tr::snaps[1].count)
        return "temporary_removal_scope_unconfirmed";
    const int at = findNode(tree, request.selected.front() - ttp::kGeneric);
    const bool audio = request.cleanup.audio;
    if (at <= 0) return audio ? "temporary_audio_track_missing" : "temporary_instrument_track_missing";
    const auto& track = tr::nodeAt(tr::snaps[1], static_cast<unsigned>(at));
    if (track.obj != tree.n[at].obj || track.kind != tr::Kind::Track || !track.trackSlot ||
        track.childrenWhy || strcmp(clsName(track.cls), audio ? "MAudioTrackEvent" : "MInstrumentTrackEvent"))
        return audio ? "temporary_audio_track_unconfirmed" : "temporary_instrument_track_unconfirmed";
    if (audio && (!track.nameOk || track.nameTruncated)) return "temporary_audio_name_unconfirmed";
    // Include opaque descendants which do not carry an event kind in the
    // ordinary policy report. An unrelated opaque track does not block us.
    for (unsigned i = 1; i < tree.count; ++i)
        if (tree.n[i].parentObj == track.obj) return "temporary_track_has_children";
    const char* reason = nullptr;
    auto check = [&] {
        NativeRegionCacheScope regions;
        mx::resetRequest();
        au::verdictCount = 0; au::identityMismatch = false; au::identityWhy = nullptr;
        reason = temporaryLive(track, request);
    };
    if (!H16_GUARD(check, "host16_temporary_instrument_check")) return "temporary_track_check_fault";
    if (mx::mismatch || au::identityMismatch) {
        if (mx::mismatch) latch("plugin_param", mx::mismatchWhy ? mx::mismatchWhy : "mixer_read_identity_mismatch");
        if (au::identityMismatch) latch("automation_read", au::identityWhy ? au::identityWhy : "automation_read_identity_mismatch");
        return "temporary_track_evidence_unavailable";
    }
    return reason;
}
}  // namespace wr
