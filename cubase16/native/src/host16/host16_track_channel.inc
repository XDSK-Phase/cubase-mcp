// Track -> mixer channel for every track class, proven by the owner of an automation lane the track already has. Memory only.
// Included by host16/host16_mixer_read.inc inside namespace mx, before the track join op. No host call, no name comparison.
// Live owners (R30 reads): plug-in lane = VstCtrlInternalEffect, a device below the channel; volume = VSTVolumeValue, the member the
// mixer value read serves at channel +0x998; pan = the panner [channel +0x1650].

constexpr uint32_t kDeviceName = 0x18;   // the FString the host's identifier parser compares; read by static matching only (live item A2)
static bool deviceName(uintptr_t node, char* out, size_t n, size_t& len) {
    uintptr_t vt = 0, b = 0; uint32_t flags = 0;
    if (!heapObject(node) || !rdv(node + kDeviceName, vt) || vt != state.base + host16::mixer::kFStringVt ||
        !rdv(node + kDeviceName + host16::mixer::kStrBuffer, b) || !rdv(node + kDeviceName + host16::mixer::kStrFlags, flags)) return false;
    len = flags & host16::mixer::kStrLength;
    if ((flags & host16::mixer::kStrWide) || !len || !b || len >= n || !rd(b, out, len)) return false;   // the host's parser takes 8-bit text
    out[len] = 0;
    return strlen(out) == len && !memchr(out, '\\', len) && !memchr(out, 0xa5, len);
}
// Every lane that names a channel must name the same one. 0 = no lane names one, or *why.
static uintptr_t laneChannel(const au::Snapshot& s, const au::TrackRow& t, const MixRoot& r, const char** why, OwnerIndex* table=nullptr,
                             bool requirePanOwner262=false) {
    uintptr_t found = 0; *why = nullptr;
    for (unsigned i = t.firstLane; i < t.firstLane + t.laneCount && i < host16_automation_profile::kMaxLanes; ++i) {
        const au::LaneRow& L = s.lanes[i];
        if (!L.deviceRead || !L.device || L.deviceThisOffset > L.device) continue;
        static OwnerIndex direct;
        if (!table) { direct.prepare(r); table=&direct; }
        const uintptr_t ch=table->owner(L.device-L.deviceThisOffset,why);
        if (*why) return 0;
        // Same-key panners are siblings only with a proved mixer owner.
        // The caller below this pass compares the common owner with the registered channel.
        if (!ch && requirePanOwner262 && L.key == au::aoff::kPluginKeyBias && au::deviceIsPanner(L)) {
            *why = "automation_pan_lane_mixer_owner_unresolved"; return 0;
        }
        if (!ch) continue;
        if (found && found != ch) { *why = "track_lanes_name_two_mixer_channels"; return 0; }
        found = ch;
    }
    return found;
}
// The channel that [track +0x50] names: `itself` = that object is the channel, otherwise its member +0xc8 (the audio track's rule, host16_mixer_read.inc
// joinTrack). Any track class; 0 unless the result is exactly one current mixer channel. vtable = the class the answer belongs to.
static uintptr_t fieldObject(uintptr_t track, bool itself, uintptr_t& vtable) {
    uintptr_t at = 0, vt = 0; vtable = 0;
    if (!rdv(track + hm::kTrackData, at) || !heapObject(at) || !rdv(at, vt) || !vtableAddressOk(vt)) return 0;
    vtable = vt - state.base;
    if (!itself && (!rdv(at + hm::kAudioTrackChannel, at) || !heapObject(at) || !rdv(at, vt) || !vtableAddressOk(vt))) return 0;
    const auto v = rc::rttiOfVtable(state.report.image, vt, Reader{});
    return v.ok && v.thisOffset <= at ? at - v.thisOffset : 0;
}
static uintptr_t fieldChannel(uintptr_t track, const MixRoot& r) {   // for a track without lanes, by the rule a track of the same class showed in this session
    uintptr_t vt = 0; fieldObject(track, true, vt);
    const auto* rule = host16_automation_structure::session().fieldOf(vt);
    const uintptr_t ch = rule ? fieldObject(track, rule->itself, vt) : 0; unsigned hits = 0;
    for (unsigned i = 0; ch && i < r.ch.count; ++i) if (childAt(r.ch, i) == ch && classOf(ch) >= 0) ++hits;
    return hits == 1 ? ch : 0;
}
static bool joinNeedsLane(const char* error) {   // the mixer read's join ends at audio tracks of the project root
    return !strcmp(error, "instrument_track_join_unavailable_on_build") || !strcmp(error, "track_is_not_an_Audio_track") || !strncmp(error, "track_ref_not_in_root_tracks", 28);
}
// The mixer channel of a track: by the owner of a lane it already has; without one by the mixer read's own join (audio tracks at the root), or by the
// track's own field once the owner observation (:lane_owner=1) showed on a track of the same class that it names the channel its lanes name.
static uintptr_t trackChannel(uintptr_t root, uintptr_t ref, const au::Snapshot& s, const au::TrackRow& t, const MixRoot& r, const char** why) {
    const uintptr_t ch = laneChannel(s, t, r, why);
    if (*why) return 0;
    if (ch) {
        MixJoin known{};
        if (observedOwner(t.track,r,known) && known.primary!=ch) {
            *why="lane_and_registered_track_channel_disagree";return 0;
        }
        if (known.error) {*why=known.error;return 0;}
        return ch;
    }
    static MixJoin join; joinTrack(root, ref, r, join);
    if (!join.error) {
        *why=registeredLaneIssue(join,0);
        return *why ? 0 : join.primary;
    }
    if (joinNeedsLane(join.error)) {
        MixJoin known{};
        if (observedOwner(t.track,r,known)) {
            *why=registeredLaneIssue(known,0);
            return *why ? 0 : known.primary;
        }
        if (known.error) {*why=known.error;return 0;}
    }
    const uintptr_t named = joinNeedsLane(join.error) ? fieldChannel(t.track, r) : 0;
    if (!named) *why = "plugin_lane_track_channel_unproven_on_16(no_lane_yet:observe_lane_owner_on_a_track_of_this_kind_that_has_one)";
    return named;
}
// 15 p0_channel_automation_native.inc:81-94: a send lane belongs to the indexed child "Sends[N]" of the channel, never to a bus name or the
// ordinal of an enabled send. Here the same child is read from memory, as the mixer read and the mixer writer do.
static uintptr_t sendSlot(uintptr_t channel, int index, const char** why) {
    unsigned matches = 0; uintptr_t vt = 0; uint32_t flags = 0;
    const uintptr_t folder = sendsFolder(channel, matches);
    if (matches != 1) { *why = matches ? "ambiguous_send_container" : "no_send_container_on_channel_role"; return 0; }
    const MixKids k = kids(folder);
    if (!k.ok) { *why = k.why; return 0; }
    if (index < 0 || static_cast<unsigned>(index) >= k.count) { *why = "send_slot_beyond_live_send_count"; return 0; }
    const uintptr_t slot = childAt(k, static_cast<unsigned>(index));
    if (!slot || !rdv(slot, vt) || vt != state.base + hm::kSendSlotVt0 || classOf(slot) < 0 || !rdv(slot + host16::mixer_values::off::kSendFlags, flags) ||
        !(flags & host16::mixer_values::off::kSendHasVolume)) { *why = "channel_automation_exact_audio_send_slot_required"; return 0; }
    return slot;
}
// 15 p0_channel_automation_native.inc:96-105: the pan lane belongs to the channel's panner object, a device below the channel.
static uintptr_t pannerOf(uintptr_t channel, const char** why) {
    namespace hv = host16::mixer_values;
    uintptr_t p = 0;
    if (!rdv(channel + hv::off::kChannelPanner, p)) { *why = "panner_pointer_unreadable"; return 0; }
    if (!p) { *why = "channel_has_no_panner"; return 0; }
    if (!heapObject(p) || !vtIs(p, 0, hv::kVtPanner0) || !vtIs(p, 0x40, hv::kVtPanner64)) { *why = "panner_class_not_VstCtrlPanner"; return 0; }
    return p;
}
// A lane names its device: the slot itself, or the slot's embedded level value (volume lanes name the channel's one, R30).
static bool ownsSendLane(uintptr_t slot, const au::LaneRow& L) {
    namespace hv = host16::mixer_values;
    if (!slot || !L.deviceRead || !L.device || L.deviceThisOffset > L.device) return false;
    const uintptr_t d = L.device - L.deviceThisOffset;
    return d == slot || d == slot + hv::kSendMembers[hv::smLevel].offset;
}
// The device below the track's channel that owns the lane: send slot `index`, or the panner (index < 0).
static uintptr_t laneDeviceOf(uintptr_t root, uintptr_t ref, const au::Snapshot& s, const au::TrackRow& t, int index, const char** why) {
    uintptr_t slot = 0; *why = nullptr;
    auto body = [&] {
        NativeRegionCacheScope regions; static MixRoot r;
        resetRequest(); if (!pinsOk()) { *why = pinFailure; return; }
        findRoot(r); if (r.error) { *why = r.error; return; }
        if (const uintptr_t ch = trackChannel(root, ref, s, t, r, why)) slot = index < 0 ? pannerOf(ch, why) : sendSlot(ch, index, why);
    };
    if (!H16_GUARD(body, "host16_read_chain_send_slot")) { *why = "read_chain_guarded_read_fault"; return 0; }
    return *why ? 0 : slot;
}
// Observation only, for a later proof on tracks without lanes: does [track +0x50] +0xc8 (an audio track's channel), or [track +0x50]
// itself (a device track's name source, host16_tracks NameRule::ChannelOrChain), name the same channel on this class?
struct TrackField { unsigned nestedIndex = 0; bool walked = false, read = false, matches = false, itself = false; uintptr_t vt = 0; char cls[96] = {}; };
static bool laneJoin(Registry& g, uintptr_t ref, MixRoot& r, MixJoin& j, TrackField& field, const char** why, bool allowField = false) {
    rc::resetInPlace(j); rc::resetInPlace(field);
    au::WalkReq q; q.trackRef = ref; q.pointsKey = 0x100000000LL; q.pointCap = 0;
    q.kinds = q.inFolders = ~0u; q.given = true;   // memory only, any track class and folder: what is compared here is each track's own proof (as the audit of host16_automation_read.inc)
    const au::Frame fr = au::run(g, q, "host16_read_chain_track_lanes");
    if (!fr.guarded || au::identityMismatch || fr.error || !fr.stable) { *why = fr.error ? fr.error : "track_lanes_not_stable"; return false; }
    if (!fr.snap->trackCount) { *why = "track_ref_not_found_in_the_track_tree"; return false; }
    const au::Snapshot& s = *fr.snap; const au::TrackRow& t = s.tracks[0];
    if (t.skipped || t.error) { *why = t.skipped ? t.skipped : t.error; return false; }
    field.walked = true;
    // Only nestedTrack() populated snaps[0] for this request. Root rows have
    // a different index (root list position), never index the old tree by it.
    if (t.nested) field.nestedIndex = t.index;
    auto body = [&] {
        NativeRegionCacheScope regions;
        resetRequest(); findRoot(r);
        if (r.error) { *why = r.error; return; }
        j.primary = laneChannel(s, t, r, why);
        if (allowField && !*why) {
            MixJoin observed{};
            if (observedOwner(t.track,r,observed)) {
                if (const char* issue=registeredLaneIssue(observed,j.primary)) {
                    *why=issue; j.primary=0; return;
                }
                j=observed; return;
            }
            if (observed.error) { *why=observed.error; j.primary=0; return; }
        }
        if (!j.primary) { if (!*why) *why = "track_has_no_lane_that_names_its_mixer_channel"; return; }
        j.node = t.track; j.matches = j.hits = 1;
        static MixName nm; if (!readName(j.primary, nm)) { *why = "channel_kind_unreadable"; j.primary = 0; return; }
        copyName(j.kind, sizeof(j.kind), nm.text);
        uintptr_t data = 0, held = 0, vt = 0;
        if (rdv(t.track + hm::kTrackData, data) && heapObject(data) && rdv(data, vt) && vtableAddressOk(vt)) {
            const auto v = rc::rttiOfVtable(state.report.image, vt, Reader{});
            field.vt = vt - state.base;
            if (v.ok) { copyName(field.cls, sizeof(field.cls), v.name); field.itself = v.thisOffset <= data && data - v.thisOffset == j.primary; }
            uintptr_t hvt = 0;
            if (rdv(data + hm::kAudioTrackChannel, held) && heapObject(held) && rdv(held, hvt) && vtableAddressOk(hvt)) {
                const auto h = rc::rttiOfVtable(state.report.image, hvt, Reader{});
                field.read = h.ok && h.thisOffset <= held; field.matches = field.read && held - h.thisOffset == j.primary;
            }
        }
    };
    if (!H16_GUARD(body, "host16_read_chain_track_channel")) { *why = "read_chain_guarded_read_fault"; j.primary = 0; }
    return j.primary != 0;
}
// The same reads as an observation, served whatever the switches say (request suffix :lane_owner=1): who owns each lane of one track,
// which mixer channel that names, and for a device below the channel the names its identifier would be built from.
constexpr unsigned kOwnerRows = 64;
struct OwnerRow { uintptr_t lane, device, channel; uint32_t key; const char* cls; unsigned depth; bool named, unique; char path[512]; };
static OwnerRow ownerRows[kOwnerRows];
static unsigned laneOwners(const au::Snapshot& s, const au::TrackRow& t, const MixRoot& r) {
    static OwnerIndex diag; diag.prepare(r);
    unsigned n = 0;
    for (unsigned i = t.firstLane; i < t.firstLane + t.laneCount && i < host16_automation_profile::kMaxLanes && n < kOwnerRows; ++i) {
        const au::LaneRow& L = s.lanes[i]; OwnerRow& o = ownerRows[n++];
        rc::resetInPlace(o); o.lane = L.lane; o.key = L.key;
        if (!L.deviceRead || !L.device || L.deviceThisOffset > L.device) continue;
        o.device = L.device - L.deviceThisOffset; o.cls = L.deviceClass; const char* issue=nullptr; o.channel=diag.owner(o.device,&issue);
        if (!o.channel) continue;
        uintptr_t at = o.device; o.named = o.unique = true;
        while (at && at != o.channel && o.depth < kMaxDeviceDepth) {
            char name[256], other[256]; size_t len = 0, otherLen = 0; uintptr_t up = 0;
            if (!deviceName(at, name, sizeof(name), len) || !rdv(at + kDeviceParent, up)) { o.named = false; break; }
            const size_t had = strlen(o.path);
            if (had + len + 2 > sizeof(o.path)) { o.named = false; break; }
            memmove(o.path + len + (had ? 1 : 0), o.path, had + 1); memcpy(o.path, name, len); if (had) o.path[len] = '\\'; else o.path[len] = 0;
            const MixKids k = kids(up); unsigned same = 0; if (!k.ok) o.unique = false;
            for (unsigned c = 0; k.ok && c < k.count; ++c) if (const uintptr_t x = childAt(k, c)) if (deviceName(x, other, sizeof(other), otherLen) && otherLen == len && !memcmp(other, name, len)) ++same;
            if (same != 1) o.unique = false;
            at = up; ++o.depth;
        }
        if (!o.depth) o.named = o.unique = false;   // volume, pan: the channel's own members, not addressed by a path
    }
    return n;
}
