#pragma once
// R19-N1 (2026-12-22): Cubase 16 TRACK MODULATORS (new in 16: LFO, envelope follower, envelope shaper, step modulator,
// macro knob, third-party VST3 modulators) on the 16 bridge. Built and offline-tested only; NOT host-verified.
// Included by host16_read_chain.inc inside namespace host16_read_chain AFTER host16/host16_write.inc (it uses the mixer
// group's census, name reader and reply buffer, and is routed through writeOwns / writeDispatch: one line each).
//
// Operations:
//   inspect_track_modulators[:serial=S][:audit=1]      level 0, memory only: per mixer channel, its "Modulators" slot
//       folder (the same node walk as inspect_mixer_scopes), every slot, the plug-in node of an occupied slot
//       (APluginSlot +0x260), its name and runtime device id, and how many routings leave it.
//   inspect_modulation_routings[:audit=1]              level 0, memory only: every modulation routing of the session
//       (source modulator output -> target parameter, depth, polarity, active) from the Modulators Service's published
//       connection record, each device id resolved to channel / section / slot; plus the routings token.
//   inspect_modulation_routings:witness=1:expected_pid=<pid>:expected_root=<hex>   the audit read of one named project, with
//       the MixConsole histories read before and after the store walk and the project history: the evidence of one hand
//       gesture is three of these replies (before, after the gesture, after one Undo), compared offline.
//   inspect_modulation_write_targets                   report-only pass: every write row with its tier, reason and the
//       single live observation that settles it (no call); approves the modulation rung for 43200 s (kApprovalMs).
//   set_modulation_write_level:<0|1>[:pid=<pid>:nonce=<16 hex>]   the modulation rung (MOD1), default OFF.
//   set_modulation_routing | add_modulation_routing | remove_modulation_routing | set_modulation_routing_active
//       :source=<dev>.<tag>:target=<dev>.<tag>:expected_connection=<16 hex|none>:source_at=<16 hex>:target_at=<16 hex|none>[:continue=1][:test_only=1][:depth=<number>][:polarity=bipolar|unipolar][:active=0|1]
//   add_track_modulator | remove_track_modulator | set_modulator_parameter
//       -> grammar-checked, then REFUSED by name: no write row is High on this build (host16_modulators_profile.hpp
//          kWriteRows: tier, reason, the single observation that settles it). There is NO call code for them here.
//
// Rules: the reads make no host call and no host write; the four routing writes call Cubase's modulation service (host16_modulation_calls.hpp). Every read through rd / rdv inside H16_GUARD with a NativeRegionCacheScope;
// code pins + body digests of the functions whose semantics the reads reproduce (generated from the exe file); the
// Service object by its exact vtables @0 / @+0x10 and RTTI; the connection store walked twice (identical token and
// count required) under an unchanged project signature. Values whose layout is static-only are served when their
// confirm flag is true (others -> "awaiting_live_confirmation"); `:audit=1` dumps them raw, labelled
// unconfirmed, so a live window can flip the flags by data (the R16-D2 pattern).
namespace md {
namespace mp = host16::modulators;
namespace mc = host16_modulators_core;

struct Confirm { bool slotPluginNode, pluginName, deviceId, folderMember, connectionStore, polarityEncoding; };
// ordinary193a AX: an LFO and seven free slots. Adding the second
// destination preserved the first, raising the same device's output count
// from one to two. The node name was empty. Polarity uses the native
// enum in both directions: field251a 013/014 (1), mod252c 020/021 (0).
static constexpr Confirm kConfirm = {true, false, true, true, true, true};
static Confirm confirm() {
#ifdef HOST19_MOD_TEST_CONFIRM
    return HOST19_MOD_TEST_CONFIRM();
#else
    return kConfirm;
#endif
}
static const char kAwaiting[] = "awaiting_live_confirmation";
static const char kParamRoute[] = "modulator_parameters_are_its_plugin_parameters(inspect_plugin_parameters and set_plugin_parameter take slot modulator<n>)";
struct ModReader {
    bool read(uint64_t a, void* o, size_t n) const { return rd(static_cast<uintptr_t>(a), o, n); }
    bool heap(uint64_t a) const { return mx::heapObject(static_cast<uintptr_t>(a)); }
};
static constexpr mc::Layout kLayout = {mp::kPublishedIndex, mp::kRecordBase, mp::kRecordStride, mp::kRecordMapHead, mp::kRecordMapSize,
                                       mp::kNodeLeft, mp::kNodeParent, mp::kNodeRight, mp::kNodeIsNil, mp::kNodeKey, mp::kNodeValue,
                                       mp::kKeyDevice, mp::kKeyTag, mp::kSourceInnerHead, mp::kSourceInnerSize, mp::kTargetConfig,
                                       mp::kConfigDepth, mp::kConfigPolarity, mp::kConfigActive};

// ── pins ──
static const char* pinFailure = nullptr; static const char* pinFailedId = nullptr;
static bool stepCodeOk() {   // the open steps only; the other reads do not depend on it
    static unsigned char body[1024];
    for (const auto& p : mp::kStepPins)
        if (p.length > sizeof(body) || rc::imageClass(state.report.image, state.base + p.rva) != rc::AddressClass::ImageCode ||
            !rd(state.base + p.rva, body, p.length) || cg::fnv1a64(body, p.length) != p.fnv) return false;
    return true;
}
static bool pinsOk() {
    pinFailure = pinFailedId = nullptr;
    static unsigned char body[2048];
    for (const auto& p : mp::kPins) {
        unsigned char want[32] = {}, got[32] = {}; size_t n = 0;
        pinFailedId = p.id;
        if (rc::imageClass(state.report.image, state.base + p.rva) != rc::AddressClass::ImageCode || p.length > sizeof(body) ||
            !::compat16::length(p.pinHex, sizeof(want), n) || !n || !rd(state.base + p.rva, got, n) || !::compat16::matches(p.pinHex, got, n)) { pinFailure = "modulators_code_pin_differs"; return false; }
        if (!rd(state.base + p.rva, body, p.length) || cg::fnv1a64(body, p.length) != p.fnv) { pinFailure = "modulators_code_body_digest_differs"; return false; }
    }
    pinFailedId = nullptr;
    const char* why = nullptr;
    if (!rc::rttiIs(state.report.image, state.base + mp::kServiceVt0, mp::kServiceRtti, 0, Reader{}, &why) ||
        !rc::rttiIs(state.report.image, state.base + mp::kIServiceVt, mp::kServiceRtti, mp::kIServiceOffset, Reader{}, &why) ||
        !rc::rttiIs(state.report.image, state.base + mp::kAPluginSlotVt, mp::kAPluginSlotRtti, 0, Reader{}, &why)) { pinFailure = "modulators_vtable_rtti_differs"; return false; }
    uintptr_t t = 0;
    if (!rdv(state.base + mp::kAPluginSlotVt + 8ull * mp::kSlotNodeGetterSlot, t) || t != state.base + mp::kSlotNodeGetter) { pinFailure = "modulators_slot_getter_differs"; return false; }
    return true;
}

// ── the Service singleton (function-local static in .data; its guard says whether it was constructed) ──
static uintptr_t iservice(const char*& why) {
    const uintptr_t s = state.base + mp::kServiceStaticRva;
    int32_t guard = 0; uintptr_t vt0 = 0, vt16 = 0;
    if (rc::imageClass(state.report.image, s) != rc::AddressClass::ImageData || !rdv(state.base + mp::kServiceGuardRva, guard)) { why = "modulators_service_static_unreadable"; return 0; }
    if (guard == 0 || guard == -1) { why = "modulators_service_not_constructed"; return 0; }
    if (!rdv(s, vt0) || !rdv(s + mp::kIServiceOffset, vt16)) { why = "modulators_service_static_unreadable"; return 0; }
    if (vt0 != state.base + mp::kServiceVt0 || vt16 != state.base + mp::kIServiceVt) { why = "modulators_service_vtables_differ"; return 0; }
    return s + mp::kIServiceOffset;
}

// ── device ids and the census of places (channel / modulator slot / insert slot) ──
static bool deviceId(uintptr_t node, int64_t& id) {
    uintptr_t vt = 0, t = 0;
    if (!mx::heapObject(node) || !rdv(node + mp::kDeviceSubobject, vt) || !vtableAddressOk(vt) ||
        !rdv(vt + 8ull * mp::kDeviceIdSlot, t) || t != state.base + mp::kDeviceIdGetter) return false;
    return rdv(node + mp::kDeviceId, id);
}
// Compare the channel's own panner, not a send's panner, a same-tag plug-in or an adjacent device.
static const char* pannerDevice(uintptr_t ch, uintptr_t& p, int64_t& id) {
    namespace hv = host16::mixer_values;
    if (!rdv(ch + hv::off::kChannelPanner,p)) return "panner_pointer_unreadable";
    if (!p) return "channel_has_no_panner";
    if (!mx::heapObject(p) || !mx::vtIs(p,0,hv::kVtPanner0) || !mx::vtIs(p,0x40,hv::kVtPanner64))
        return "panner_class_not_VstCtrlPanner";
    return deviceId(p,id) ? nullptr : "panner_device_id_unconfirmed";
}
struct SlotRole { uint32_t mode=0, category=0; bool known=false; };
static uintptr_t slotNode(uintptr_t slot, bool& isPluginSlot, bool modSlot, bool stripSlot=false, SlotRole* auditRole=nullptr) {
    uintptr_t vt = 0, node = 0;
    isPluginSlot = mx::heapObject(slot) && rdv(slot, vt) && vt == state.base + mp::kAPluginSlotVt;
    if (!isPluginSlot) return 0;
    uint32_t kind = 0, category = 0;
    const bool haveKind = rdv(slot + host16::mixer_write_profile::facts::kSlotMode, kind) &&
        rdv(slot + ::host16_slot_kind::kCategoryInSlot, category);
    if (auditRole) *auditRole = {kind,category,haveKind};
    if (!haveKind || modSlot != ::host16_slot_kind::modulator(kind,category) ||
        stripSlot != ::host16_slot_kind::strip(kind,category)) { isPluginSlot = false; return 0; }
    if (!rdv(slot + mp::kSlotPluginNode, node) || (node && !mx::heapObject(node))) {
        isPluginSlot = false;
        return 0;
    }
    const auto children=mx::kids(slot);
    if (!children.ok || (node ? children.count!=1 || mx::childAt(children,0)!=node : children.count!=0)) {
        isPluginSlot = false;
        return 0;
    }
    return node;
}
static uintptr_t folderNamed(uintptr_t channel, const char* name, unsigned& matches) {
    matches = 0; uintptr_t found = 0;
    const mx::MixKids k = mx::kids(channel);
    if (!k.ok) return 0;
    for (unsigned i = 0; i < k.count; ++i) {
        const uintptr_t x = mx::childAt(k, i);
        if (!x || mx::classOf(x) < 0 || !mx::nameIs(x, name)) continue;
        if (!found) found = x;
        ++matches;
    }
    return found;
}
enum Section : uint8_t { kChannel = 0, kModulator = 1, kInsert = 2, kInstrument = 3, kStrip = 4, kSend = 5, kPanner = 6 };
static const char* kSectionNames[] = {"channel", "modulator", "insert", "instrument", "strip", "send", "panner"};
// Same twice-read effect FUID and COM order as plug-in selection. No SDK, names or registry walk.
struct ModClass {
    bool seen;
    char cid[33];
    void emit(uintptr_t node) {
        if (!seen) {
            seen=true;
            pl::lc::ClassID id;
            if (!pl::lc::readCid(pl::Live{},node,id)) id.print(cid);
        }
        if (*cid) mx::bprintf(",\"class_id\":\"%s\"",cid);
    }
};
// The name Cubase shows and a rename changes. A modulator's internal node name (readName) is empty. Not readable: the internal name, as before.
static bool shownName(uintptr_t node, mx::MixName& n) {
    uintptr_t vt = 0, value = 0;
    if (rdv(node, vt) && mx::slotIs(vt, mp::kDisplayNameSlot, mp::kDisplayNameGetter) && rdv(node + mp::kDisplayNameValue, value) &&
        value == state.base + mp::kStringValueVt && mx::readFStringAt(node + mp::kDisplayNameValue + mp::kStringValueText, n) && n.text[0]) return true;
    return mx::readName(node, n);
}
// Only already confirmed names. Label absence never invalidates a MIDI destination.
static void modulatorLabel482(uintptr_t node, std::string& out) {
    if (!confirm().pluginName) return;
    static mx::MixName label;
    if (shownName(node,label) && label.ok && !label.truncated && label.text[0]) out=label.text;
}
struct Place { int64_t id; unsigned serial; uint8_t section; int slot; uintptr_t node; mutable ModClass mod; };
// The array must not run C++ startup code in other hosts. Reset on *each*
// addPlace, including when the same address gets a different plug-in.
static_assert(std::is_trivial<Place>::value, "trivial device census required");
constexpr unsigned kMaxPlaces = 4096;
static Place places[kMaxPlaces]; static unsigned placeCount = 0; static bool placesOverflow = false;
static void addPlace(int64_t id, unsigned serial, uint8_t section, int slot, uintptr_t node) {
    if (placeCount >= kMaxPlaces) { placesOverflow = true; return; }
    places[placeCount++] = {id, serial, section, slot, node, {}};
}
// Rebuilt for each census. A repeated id cannot identify a place, even when the first device looks right.
static unsigned byDevice[kMaxPlaces];
static const Place* findPlace(int64_t id, bool* ambiguous=nullptr) {
    const auto e = byDevice + placeCount;
    const auto i = std::lower_bound(byDevice,e,id,[](unsigned p,int64_t d) { return places[p].id<d; });
    if (i==e || places[*i].id!=id) return nullptr;
    if (i+1!=e && places[i[1]].id==id) { if (ambiguous) *ambiguous=true; return nullptr; }
    return &places[*i];
}
static void census(const mx::MixRoot& r) {
    placeCount = 0; placesOverflow = false;
    for (unsigned i = 0; i < r.ch.count; ++i) {
        const uintptr_t ch = mx::childAt(r.ch, i);
        if (!ch || mx::classOf(ch) < 0) continue;
        const unsigned serial = mx::serialFor(ch);
        int64_t id = 0;
        if (deviceId(ch, id)) addPlace(id, serial, kChannel, -1, ch);
        // the instrument is no child folder: the one slot member of an instrument channel, as every instrument read finds it
        mx::inst::Link link; mx::inst::inspect(ch, link);
        if (link.occupied && link.effect && deviceId(link.effect, id)) addPlace(id, serial, kInstrument, 0, link.effect);
        uintptr_t panner = 0;
        if (!pannerDevice(ch, panner, id)) addPlace(id, serial, kPanner, -1, panner);
        for (uint8_t sec : {kModulator, kInsert, kStrip, kSend}) {
            unsigned matches = 0;
            const uintptr_t folder = folderNamed(ch, sec == kModulator ? mp::kFolderName : sec == kInsert ? "Inserts" : sec == kStrip ? "Strips" : "Sends", matches);
            if (matches != 1) continue;
            const mx::MixKids sk = mx::kids(folder);
            for (unsigned s = 0; sk.ok && s < sk.count && s < 64; ++s) {
                bool ps = false;
                const uintptr_t node = sec == kSend ? mx::childAt(sk, s) : slotNode(mx::childAt(sk, s), ps, sec == kModulator, sec == kStrip);   // a send slot is the device itself
                if (node && deviceId(node, id)) addPlace(id, serial, sec, static_cast<int>(s), node);
            }
        }
    }
    for (unsigned i=0;i<placeCount;++i) byDevice[i]=i;
    std::sort(byDevice,byDevice+placeCount,[](unsigned a,unsigned b) {return places[a].id<places[b].id;});
}

// ── the connection store ──
static mc::Routing routings[mc::kMaxRoutings], routings2[mc::kMaxRoutings];
static mc::SourceRow outputs[mc::kMaxSources];
constexpr uint32_t kKeyBias = host16::automation_write_profile::facts::kFirstPluginKey;   // native key of a plug-in parameter = ParamID + this
// That is settled by the sealed map (modulation-r1 Q1, PROVEN) for sources and targets. Smaller tags are values of the slot itself (on, bypass).
static bool ownValue(uint32_t tag) { return tag < kKeyBias; }
struct StoreRead { bool ok = false; const char* why = nullptr; mc::WalkResult a, b; uint64_t token = 0; bool identical = false; };
static void readStore(StoreRead& s) {
    s = StoreRead{};
    const uintptr_t is = iservice(s.why);
    if (!is) return;
    const ModReader r;
    s.a = mc::walkRoutings(r, kLayout, is + mp::kLfdFromIService, routings, mc::kMaxRoutings, outputs, mc::kMaxSources);
    if (!s.a.ok) { s.why = s.a.why; return; }
    s.b = mc::walkRoutings(r, kLayout, is + mp::kLfdFromIService, routings2, mc::kMaxRoutings);
    if (!s.b.ok) { s.why = s.b.why; return; }
    const unsigned n = static_cast<unsigned>(s.a.routings);
    s.token = mc::routingsToken(routings, n, s.a.publishedIndex);
    s.identical = s.a.routings == s.b.routings && s.token == mc::routingsToken(routings2, static_cast<unsigned>(s.b.routings), s.b.publishedIndex);
    if (!s.identical) { s.why = "modulation_store_changed_between_walks"; return; }
    s.ok = true;
}
static StoreRead store;   // the last read of this request
static unsigned outgoing(int64_t device) {
    unsigned n = 0;
    if (!store.ok) return 0;
    for (unsigned i = 0; i < store.a.routings && i < mc::kMaxRoutings; ++i) if (routings[i].source.device == device) ++n;
    return n;
}

// The two instance tokens every plug-in tool uses as the plug-in's address (host16_instrument_slot.inc reads the same three links).
static bool instance(uintptr_t node, uintptr_t& controller, bool strip=false) {
    namespace fi = host16::mixer_write_profile::facts;
    uintptr_t vt = 0, wrapper = 0; controller = 0;
    if (!rdv(node,vt)) return false;
    const bool eq = strip && vt == state.base + host16::strip::kEqVt0;
    if (eq) {
        const char* why = nullptr;
        if (!rc::rttiIs(state.report.image, vt, host16::strip::kEqClass, 0, Reader{}, &why)) return false;
    } else if (vt != state.base + fi::kInternalEffectVt0) return false;
    return rdv(node + fi::kNodeAccess, vt) && vt == state.base + (eq ? host16::strip::kEqAccessVt : fi::kAccessVt) &&
           rdv(node + fi::kNodeAccess + fi::kAccessWrapper, wrapper) && mx::heapObject(wrapper) && rdv(wrapper, vt) && vt == state.base + fi::kWrapperVt &&
           rdv(wrapper + fi::kWrapperController, controller) && controller && objectAddressOk(controller);
}
// Which parameter each plug-in target is: one walk of a plug-in's own parameter objects (the automation lane lookup) answers up to 128 targets of it.
static mc::TagWitness witnesses[mc::kMaxRoutings]; static const char* witnessWhy[mc::kMaxRoutings]; static mc::TagReading observed = mc::TagReading::Unknown;
static bool pluginPlace(const Place* p) { return p && p->section != kChannel && p->section != kSend && p->section != kPanner; }
static void resolveTargets() {
    static au::ParamPage page; static au::LaneRow lane; static bool done[mc::kMaxRoutings];
    const unsigned n = static_cast<unsigned>(store.a.routings);
    for (unsigned i = 0; i < n; ++i) { witnesses[i] = {}; witnessWhy[i] = nullptr; done[i] = !pluginPlace(findPlace(routings[i].target.device)) || ownValue(static_cast<uint32_t>(routings[i].target.tag)); }
    for (unsigned i = 0; i < n; ++i) {
        if (done[i]) continue;
        const int64_t device = routings[i].target.device;
        rc::resetInPlace(page); rc::resetInPlace(lane); lane.device = findPlace(device)->node; lane.deviceRead = true; lane.key = kKeyBias;
        int used = 0; static int16_t at[mc::kMaxRoutings][2];
        auto want = [&](uint32_t id) { uint32_t key = id + kKeyBias;
            for (int k = 0; k < used; ++k) if (page.entries[k].key == key) return k;
            page.request(used, id, 1); return used++; };
        for (unsigned j = i; j < n; ++j) {
            if (done[j] || routings[j].target.device != device || used > 254) continue;
            const uint32_t tag = static_cast<uint32_t>(routings[j].target.tag);
            at[j][0] = static_cast<int16_t>(want(tag - kKeyBias));
            at[j][1] = static_cast<int16_t>(tag <= UINT32_MAX - kKeyBias ? want(tag) : -1);
        }
        const int asked = used;
        au::findParam(lane, &page);
        for (unsigned j = i; j < n; ++j) {
            if (done[j] || routings[j].target.device != device) continue;
            const uint32_t tag = static_cast<uint32_t>(routings[j].target.tag);
            auto listed = [&](int k, uint32_t key) { return k >= 0 && k < asked && page.entries[k].key == key; };
            const bool a = listed(at[j][0], tag), b = listed(at[j][1], tag + kKeyBias);
            if (!a && !b) continue;   // not asked in this walk (more than 128 targets on one plug-in): the next walk
            done[j] = true;
            auto found = [&](int k) { return page.entries[k].count == 1 && !page.entries[k].why; };
            witnessWhy[j] = lane.paramWhy;
            witnesses[j] = {!lane.paramWhy, a && found(at[j][0]), b && found(at[j][1])};
        }
    }
    observed = mc::tagReading(witnesses, n);   // reported for the first live read; it decides nothing
}
static void bparameter(unsigned i) {   // of a plug-in target: the VST3 parameter ID the plug-in tools use, or why it is not known
    const mc::TagWitness& w = witnesses[i]; const uint32_t tag = static_cast<uint32_t>(routings[i].target.tag);
    if (ownValue(tag)) mx::bput(",\"parameter_id\":null,\"parameter_id_why\":\"the_plugin_slots_own_value\"");
    else if (w.asKey) mx::bprintf(",\"parameter_id\":%u", tag - kKeyBias);
    else { mx::bput(",\"parameter_id\":null,\"parameter_id_why\":"); mx::bjs(!w.known ? (witnessWhy[i] ? witnessWhy[i] : "plugin_parameters_not_walked") : "parameter_not_found_in_the_plugin"); }
}
// Which object a device ID stands for right now. The routings token cannot say it: two projects without routings have the same one.
static unsigned long long placeToken(const Place& p, uintptr_t* observedController=nullptr) {
    uintptr_t controller = 0; if (pluginPlace(&p) && !instance(p.node, controller, p.section==kStrip)) controller = 0;
    if (observedController) *observedController=controller;
    const unsigned long long words[] = {static_cast<unsigned long long>(mx::handlesRoot), static_cast<unsigned long long>(mx::epoch), static_cast<unsigned long long>(p.id), p.serial, p.section,
                                        static_cast<unsigned long long>(static_cast<long long>(p.slot)), static_cast<unsigned long long>(p.node), static_cast<unsigned long long>(controller)};
    uint64_t h = 0xcbf29ce484222325ull; mc::fnvAdd(h, words, sizeof(words)); return h ? h : 1;
}
static const char* placesChanged(const mc::WriteRequest& q) {   // memory only, in the tick of the call
    static mx::MixRoot r; mx::findRoot(r); if (r.error) return r.error;
    census(r); if (placesOverflow) return "too_many_mixer_places";
    bool ambiguous=false;
    const Place* s = findPlace(q.source.device); const Place* t = findPlace(q.target.device,&ambiguous);
    if (ambiguous) return "modulation_target_device_ambiguous";
    if (!s || placeToken(*s) != q.sourceAt) return "modulator_was_replaced_or_the_project_changed_since_the_read";
    return (t ? placeToken(*t) : 0) != q.targetAt ? "target_was_replaced_since_the_read" : nullptr;
}
static void bplace(int64_t id) {
    const Place* p = findPlace(id); uintptr_t controller = 0;
    if (!p) { mx::bput("null"); return; }
    mx::bprintf("{\"track_id\":\"%llx-%u\",\"serial\":%u,\"at\":\"%016llx\",\"section\":\"%s\"", mx::epoch, p->serial, p->serial, placeToken(*p,&controller), kSectionNames[p->section]);
    if (p->slot >= 0) mx::bprintf(",\"slot\":%d", p->slot);
    static mx::MixName pn;
    if (pluginPlace(p)) {
        if (p->section==kModulator) p->mod.emit(p->node);
        if (p->section == kModulator ? shownName(p->node, pn) : mx::readName(p->node, pn)) { mx::bput(",\"plugin_name\":"); mx::bjs(pn.text); }
        if (controller) mx::bprintf(",\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\"", static_cast<unsigned long long>(p->node), static_cast<unsigned long long>(controller));
    }
    mx::bput("}");
}
static void confirmMember(FILE* f, const Confirm& c) {
    fprintf(f, ",\"field_confirmations\":{\"slot_plugin_node\":%s,\"plugin_name\":%s,\"device_id\":%s,\"folder_member\":%s,\"connection_store\":%s,\"polarity_encoding\":%s}",
            jb(c.slotPluginNode), jb(c.pluginName), jb(c.deviceId), jb(c.folderMember), jb(c.connectionStore), jb(c.polarityEncoding));
}
static bool argFlag(const char* rest, const char* key) { return strstr(rest, key) != nullptr; }
static bool argsOnly(const char* rest, const char* const* allowed, size_t n) {   // ":k=v" pairs with known keys only
    const char* p = rest;
    while (*p) {
        if (*p != ':') return false;
        ++p; const char* eq = strchr(p, '='); const char* end = strchr(p, ':'); if (!end) end = p + strlen(p);
        if (!eq || eq > end || eq == p || eq + 1 == end) return false;
        bool ok = false;
        for (size_t i = 0; i < n; ++i) if (strlen(allowed[i]) == static_cast<size_t>(eq - p) && !memcmp(allowed[i], p, eq - p)) ok = true;
        if (!ok) return false;
        p = end;
    }
    return true;
}

// ── inspect_track_modulators ──
static void opTrackModulators(FILE* f, const char* op) {
    const char* rest = op + host_profile::operationNameLength(op);
    static const char* const allowed[] = {"serial", "audit"};
    if (!argsOnly(rest, allowed, 2) || (argFlag(rest, ":audit=") && !argFlag(rest, ":audit=1"))) { fputs("\"ok\":false,\"error\":\"arguments_are_serial_and_audit=1\",\"executed\":false}", f); return; }
    const bool audit = argFlag(rest, ":audit=1");
    unsigned want = 0; if (const char* s = strstr(rest, ":serial=")) want = static_cast<unsigned>(strtoul(s + 8, nullptr, 10));
    const Confirm c = confirm();
    static Registry g; RegistrySignature sig;
    if (!mx::begin(f, g, sig)) return;
    const char* error = nullptr; static mx::MixRoot r; unsigned reported = 0, total = 0;
    auto body = [&] {
        NativeRegionCacheScope regions;
        mx::resetRequest(); mx::bReset();
        if (!mx::pinsOk()) { error = mx::pinFailure; mx::setMismatch(mx::pinFailure); return; }
        if (!pinsOk()) { error = pinFailure; mx::setMismatch(pinFailure); return; }
        mx::findRoot(r); if (r.error) { error = r.error; return; }
#ifdef HOST19_MOD_TEST_STEP
        HOST19_MOD_TEST_STEP("modulators_channel_list_read");
#endif
        // No full census here. Outgoing counts come directly from the routing store;
        // the slot read below only touches the requested channel(s). Routing queries
        // and all target writes still perform their own current device census.
        readStore(store);   // for the outgoing counts; a store refusal is reported, the slots are still listed
        total = r.ch.count;
        for (unsigned i = 0; i < r.ch.count; ++i) {
            const uintptr_t ch = mx::childAt(r.ch, i);
            if (!ch || mx::classOf(ch) < 0) continue;
            const unsigned serial = mx::serialFor(ch);
            if (want && serial != want) continue;
            if (reported++) mx::bput(",");
            static mx::MixName kn;
            mx::bprintf("{\"track_id\":\"%llx-%u\",\"serial\":%u,\"kind\":", mx::epoch, serial, serial);
            if (mx::readName(ch, kn)) mx::bjs(kn.text); else mx::bput("null");
            if (audit) {
                uintptr_t p=0; int64_t id=0;
                const char* why=pannerDevice(ch,p,id);
                mx::bput(",\"panner_observation\":{\"device_id\":");
                if (why) { mx::bput("null,\"unavailable_reason\":"); mx::bjs(why); }
                else mx::bprintf("\"%lld\"",static_cast<long long>(id));
                mx::bput("}");
            }
            unsigned matches = 0;
            const uintptr_t folder = folderNamed(ch, mp::kFolderName, matches);
            if (matches != 1) {
                mx::bprintf(",\"modulators\":{\"available\":false,\"error\":\"%s\",\"slots\":[]}}", matches ? "ambiguous_modulators_folder" : "no_modulators_folder_on_channel_role");
                continue;
            }
            const mx::MixKids sk = mx::kids(folder);
            if (!sk.ok || sk.count > 64) { mx::bput(",\"modulators\":{\"available\":true,\"complete\":false,\"error\":"); mx::bjs(sk.ok ? "slot_count_above_bound" : sk.why); mx::bput(",\"slots\":[]}}"); continue; }
            uintptr_t member = 0; const bool memberRead = rdv(ch + mp::kChannelModulatorsFolder, member);
            // Read each slot once, so a transient unreadable binding stays unknown in both views.
            uintptr_t observedNodes[64] = {}; SlotRole observedRoles[64]{};
            bool readable[64] = {}, allRead = true;
            {
                for (unsigned pos=0; pos<sk.count; ++pos) {
                    observedNodes[pos] = slotNode(mx::childAt(sk, pos),readable[pos],true,false,audit?&observedRoles[pos]:nullptr);
                    if (!readable[pos]) allRead=false;
                }
            }
            mx::bprintf(",\"modulators\":{\"available\":true,\"complete\":%s,\"slot_count\":%u,\"slot_count_source\":\"live_Modulators_folder_child_count\",\"folder_member_matches\":", allRead?"true":"false", sk.count);
            if (c.folderMember || audit) mx::bput(memberRead ? (member == folder ? "true" : "false") : "null"); else mx::bput("null");
            if(audit && sk.count>0) {
                namespace im483=host16_insert_move;
                uintptr_t vt483=0,other483=0,message483=0;
                unsigned ni483=0;const uintptr_t inserts483=folderNamed(ch,"Inserts",ni483);
                const bool known483=rdv(folder,vt483) && vt483 && ni483==1 && inserts483 && rdv(inserts483,other483);
                const bool same483=known483 && vt483==other483;
                const bool receives483=known483 && rdv(vt483+8ull*im483::kFolderMessageSlot,message483)
                                    && message483==state.base+im483::kFolderMessageRva;
                bool owned483=true,ordinal483=true,restricted483=false;
                for(unsigned i=0;i<sk.count;++i) {
                    uintptr_t parent=0;uint32_t index=~0u,flags=0;
                    const auto unit=mx::childAt(sk,i);
                    if(!readable[i] || !rdv(unit+im483::kFolderInSlot,parent) || parent!=folder) owned483=false;
                    if(!readable[i] || !rdv(unit+im483::kOrdinalInSlot,index) || index!=i) ordinal483=false;
                    if(!readable[i] || !rdv(unit+im483::kFlagsInSlot,flags) || (flags&im483::kRestricted)) restricted483=true;
                }
                mx::bprintf(",\"order_checks\":{\"same_class\":%s,\"same_handler\":%s,\"owner\":%s,\"ordinal\":%s,\"restricted\":%s}",
                            jb(same483),jb(receives483),jb(owned483),jb(ordinal483),jb(restricted483));
            }
            mx::bput(",\"slots\":[");
            for (unsigned s = 0; s < sk.count; ++s) {
                const bool ps = readable[s]; const uintptr_t node = observedNodes[s];
                if (s) mx::bput(",");
                mx::bprintf("{\"slot\":%u,\"slot_class\":%s", s, ps ? "\"APluginSlot\"" : "null");
                if (audit && observedRoles[s].known) mx::bprintf(",\"slot_mode\":%u,\"slot_category\":%u",observedRoles[s].mode,observedRoles[s].category);
                if (!(c.slotPluginNode || audit)) { mx::bput(",\"occupied\":null,\"plugin_name\":null,\"device_id\":null,\"routings_out\":null,\"unavailable_reason\":\"awaiting_live_confirmation(slot_plugin_node)\"}"); continue; }
                if (!ps) mx::bput(",\"unavailable_reason\":\"slot_binding_unreadable\"");
                mx::bprintf(",\"occupied\":%s", ps ? (node ? "true" : "false") : "null");
                if (node) { ModClass mod{}; mod.emit(node); }
                static mx::MixName pn;
                mx::bput(",\"plugin_name\":");
                if (node && (c.pluginName || audit) && shownName(node, pn)) mx::bjs(pn.text); else mx::bput("null");
                int64_t id = 0;
                const bool hasId = node && (c.deviceId || audit) && deviceId(node, id);
                if (hasId) mx::bprintf(",\"device_id\":\"%lld\"", static_cast<long long>(id)); else mx::bput(",\"device_id\":null");
                if (hasId && store.ok && (c.connectionStore || audit)) mx::bprintf(",\"routings_out\":%u", outgoing(id)); else mx::bput(",\"routings_out\":null");
                uintptr_t controller = 0;
                if (node && instance(node, controller)) mx::bprintf(",\"node_identity_token\":\"%llx\",\"controller_identity_token\":\"%llx\"", static_cast<unsigned long long>(node), static_cast<unsigned long long>(controller));
                mx::bput("}");
            }
            mx::bput("]}}");
        }
    };
    const bool guarded = H16_GUARD(body, "host16_read_chain_modulators");
    if (!mx::finish(f, guarded, error, sig, "project_list_changed_during_modulator_read")) return;
    fprintf(f, "\"ok\":true,\"read_only\":true,\"build_id\":\"%s\",\"active_root\":\"%llx\",\"source\":\"memory_node_tree_16+modulators_service\",\"audit\":%s,\"channels\":[",
            HOST16_MIXER_BUILD_ID, static_cast<unsigned long long>(g.activeRoot), jb(audit));
    fwrite(mx::bufData, 1, mx::bufLen, f);
    fprintf(f, "],\"channels_reported\":%u,\"channels_total\":%u,\"places_overflow\":false,\"places_scanned\":false,\"routing_store_ok\":%s,\"routing_store_error\":", reported, total, jb(store.ok));
    js(f, store.ok ? nullptr : store.why);
    const bool read213 = host16_live::modulator_parameters_read || host16_live::modulator_parameters;
    fprintf(f, ",\"parameters\":{\"available\":%s,\"readable\":%s,\"writable\":%s,\"route\":",
            jb(read213), jb(read213), jb(host16_live::modulator_parameters));
    if (host16_live::modulator_parameters) js(f, kParamRoute);
    else if (read213) js(f, "inspect_plugin_parameters and inspect_plugin_parameter_values on Modulators take slot modulator<n>");
    else fputs("null", f);
    fputc('}', f);
    confirmMember(f, c);
    fputs(",\"memory_only\":true,\"host_calls_this_request\":0,\"host_writes\":0,\"writes_performed\":0,\"host_verified_on_build\":false}", f);
}

// ── inspect_modulation_routings ──
static bool parseWitness(const char* rest, uint32_t& pid, uintptr_t& root) {
    static const char head[] = ":witness=1:expected_pid=", mid[] = ":expected_root=";
    if (strncmp(rest, head, sizeof(head) - 1)) return false;
    const char* p = rest + sizeof(head) - 1; const char* e = strstr(p, mid);
    return e && wr::pr::lw::parsePid(std::string_view(p, static_cast<size_t>(e - p)), pid) && wr::pr::lw::parseRoot(e + sizeof(mid) - 1, root);
}
static mw::MixHists mixBefore, mixAfter; static wr::History mixRows[mw::kMaxMixHistories], mixRowsAfter[mw::kMaxMixHistories];
static bool mixBusy(const mw::MixHists& m, const wr::History* h) { for (unsigned i = 0; i < m.count; ++i) if (h[i].busy) return true; return false; }
static void opRoutings(FILE* f, const char* op) {
    const char* rest = op + host_profile::operationNameLength(op);
    uint32_t pid = 0; uintptr_t root = 0;
    const bool witness = !strncmp(rest, ":witness=", 9);
    if (witness ? !parseWitness(rest, pid, root) : *rest && strcmp(rest, ":audit=1") && strcmp(rest, ":places=1")) { fputs(witness ? "\"ok\":false,\"error\":\"witness_needs_expected_pid_and_expected_root\",\"executed\":false}" : "\"ok\":false,\"error\":\"only_argument_is_audit=1\",\"executed\":false}", f); return; }
    if (witness && pid != GetCurrentProcessId()) { fputs("\"ok\":false,\"error\":\"witness_pid_mismatch\",\"executed\":false}", f); return; }
    const bool listed = !strcmp(rest, ":places=1"), audit = *rest != 0 && !listed;
    const Confirm c = confirm();
    static Registry g; RegistrySignature sig;
    if (!mx::begin(f, g, sig)) return;
    if (witness && g.activeRoot != root) { fputs("\"ok\":false,\"error\":\"witness_project_is_not_the_active_project\",\"executed\":false}", f); return; }
    const bool mixOk = witness && mw::guardedMixHists(mixBefore, mixRows);
    const char* error = nullptr; static mx::MixRoot r;
    auto body = [&] {
        NativeRegionCacheScope regions;
        mx::resetRequest(); mx::bReset();
        if (!mx::pinsOk()) { error = mx::pinFailure; mx::setMismatch(mx::pinFailure); return; }
        if (!pinsOk()) { error = pinFailure; mx::setMismatch(pinFailure); return; }
        readStore(store);
        if (!store.ok) { error = store.why; return; }
        mx::findRoot(r);
#ifdef HOST19_MOD_TEST_STEP
        HOST19_MOD_TEST_STEP("modulators_channel_list_read");
#endif
        if (!r.error) census(r); else { placeCount = 0; placesOverflow = false; }
        if (!(c.connectionStore || audit)) return;
        resolveTargets();
        for (unsigned i = 0; i < store.a.routings && i < mc::kMaxRoutings; ++i) {
            const mc::Routing& x = routings[i];
            if (i) mx::bput(",");
            mx::bprintf("{\"source\":{\"device_id\":\"%lld\",\"param_tag\":%u,\"place\":", static_cast<long long>(x.source.device), static_cast<uint32_t>(x.source.tag));
            bplace(x.source.device);
            mx::bprintf("},\"target\":{\"device_id\":\"%lld\",\"param_tag\":%u,\"place\":", static_cast<long long>(x.target.device), static_cast<uint32_t>(x.target.tag));
            bplace(x.target.device);
            if (pluginPlace(findPlace(x.target.device))) bparameter(i);
            mx::bput("}");
            if (x.configRead) {
                mx::bprintf(",\"depth\":%.17g,\"polarity_raw\":%d,\"polarity\":", x.depth, x.polarity);
                if ((c.polarityEncoding || audit) && mc::polarityName(x.polarity)) mx::bjs(mc::polarityName(x.polarity)); else mx::bput("null");
                mx::bprintf(",\"active\":%s", x.active ? "true" : "false");
            } else mx::bput(",\"depth\":null,\"polarity_raw\":null,\"polarity\":null,\"active\":null,\"config_reason\":\"connected_target_null\"");
            mx::bprintf(",\"connection\":\"%016llx\"}", static_cast<unsigned long long>(mc::connectionToken(&x)));
        }
        mx::bput("],\"outputs\":[");   // every registered output, connected or not: the source address of a new routing
        for (unsigned i = 0; i < store.a.sources && i < mc::kMaxSources; ++i) {
            if (i) mx::bput(",");
            mx::bprintf("{\"device_id\":\"%lld\",\"param_tag\":%u,\"targets\":%u,\"place\":", static_cast<long long>(outputs[i].key.device), static_cast<uint32_t>(outputs[i].key.tag), outputs[i].targets);
            bplace(outputs[i].key.device); mx::bput("}");
        }
        if (!listed) return;
        mx::bput("],\"places\":[");
        for (unsigned i = 0; i < placeCount; ++i) {
            mx::bprintf("%s{\"device_id\":\"%lld\",\"place\":", i ? "," : "", static_cast<long long>(md::places[i].id)); bplace(md::places[i].id); mx::bput("}");
        }
    };
    const bool guarded = H16_GUARD(body, "host16_read_chain_modulation_routings");
    const bool mixAgain = mixOk && mw::guardedMixHists(mixAfter, mixRowsAfter);
    static wr::History project; const bool projectOk = witness && wr::guardedHistory(project, root) && project.countsComplete && !project.busy;
    if (!mx::finish(f, guarded, error, sig, "project_list_changed_during_modulation_read")) return;
    const bool served = c.connectionStore || audit;
    fprintf(f, "\"ok\":true,\"read_only\":true,\"build_id\":\"%s\",\"active_root\":\"%llx\",\"source\":\"memory_modulators_service_published_record\",\"audit\":%s",
            HOST16_MIXER_BUILD_ID, static_cast<unsigned long long>(g.activeRoot), jb(audit));
    if (served) {
        fprintf(f, ",\"published_index\":%d,\"sources\":%llu,\"routing_count\":%llu,\"routings_token\":\"%016llx\",\"two_walks_identical\":%s,\"routings\":[",
                store.a.publishedIndex, store.a.sources, store.a.routings, store.token, jb(store.identical));
        fwrite(mx::bufData, 1, mx::bufLen, f);
        fprintf(f, "],\"target_tag_reading\":\"native_key\",\"target_tag_basis\":\"code_reading\",\"target_tag_observed\":\"%s\",\"places_overflow\":%s,\"mixer_census_error\":",
                observed == mc::TagReading::NativeKey ? "native_key" : observed == mc::TagReading::ParameterId ? "parameter_id" : "unknown", jb(placesOverflow)); js(f, r.error);
    } else {
        fputs(",\"routings\":null,\"routing_count\":null,\"routings_token\":null,\"unavailable_reason\":\"awaiting_live_confirmation(connection_store)\"", f);
    }
    if (witness) {
        const bool known = mixAgain && mixBefore.complete && mixAfter.complete && mixBefore.count && mixAfter.count;   // no history found is "not known", never "nothing changed"
        const bool same = known && mixBefore.token == mixAfter.token && !mixBusy(mixAfter, mixRowsAfter);
        fprintf(f, ",\"witness\":{\"usable\":%s,\"mixconsole_history_same_around_the_walk\":%s,\"project_history\":", jb(same && projectOk), known ? jb(same) : "null");
        if (projectOk) fprintf(f, "{\"token\":\"%016llx\",\"undo_count\":%u,\"redo_count\":%u}", static_cast<unsigned long long>(project.token), project.undoCount, project.redoCount); else fputs("null", f);
        fputs(",\"mixconsole_history\":", f); mw::emitMixHists(f, mixOk ? mixAfter : mixBefore, mixRowsAfter); fputc('}', f);
    }
    fputs(",\"session_scope\":\"all_routings_of_the_host_session(Service singleton)\"", f);
    confirmMember(f, c);
    fputs(",\"memory_only\":true,\"host_calls_this_request\":0,\"host_writes\":0,\"writes_performed\":0,\"host_verified_on_build\":false}", f);
}

// ── the modulation write rung and the refused writes ──
static mc::Rung rung;
// R19-I: evidence class "16-only": the modulation service has no 15 counterpart, so no static tier enables a row; only a
// recorded live observation does (host16_live_records.hpp). The call route itself is written after that observation.
static bool liveSeen(const char* op) {
#ifdef HOST16_MODULATION_TEST_CLOSED
    if (HOST16_MODULATION_TEST_CLOSED(op)) return false;
#endif
#ifdef HOST16_MODULATION_TEST_WRITE
    if (HOST16_MODULATION_TEST_WRITE()) return true;
#endif
    return !strcmp(op, "set_modulation_routing") ? host16_live::modulation_set : !strcmp(op, "add_modulation_routing") ? host16_live::modulation_add :
           !strcmp(op, "remove_modulation_routing") ? host16_live::modulation_remove : !strcmp(op, "set_modulation_routing_active") ? host16_live::modulation_active : false;
}
static bool slotRouteOpen() {
#ifdef HOST16_MODULATOR_SLOTS_TEST_OPEN
    if (HOST16_MODULATOR_SLOTS_TEST_OPEN()) return true;
#endif
    return host16_live::modulator_slots;
}
static bool readServed() { const Confirm c = confirm(); return c.slotPluginNode && c.deviceId && c.connectionStore; }
// Called only after a sampled channel fader actually moved. Reuse the
// published two-walk read, the existing channel / slot ownership and source
// instance checks. Changes to unrelated destinations do not invalidate this one.
bool FaderMotion279::current(const mx::MixRoot& live, uintptr_t channel, uint32_t tag) {
    int64_t wanted=0;
    if (!readServed() || !pinsOk() || !deviceId(channel,wanted) || !wanted ||
        (active && (wanted!=device || static_cast<int32_t>(tag)!=parameter))) return false;
    readStore(store);
    if (!store.ok) return false;
    bool listed=false;
    for (unsigned i=0; i<store.a.routings; ++i) {
        const mc::Routing& link=routings[i];
        if (link.target.device!=wanted || link.target.tag!=static_cast<int32_t>(tag) ||
            !link.configRead || link.active!=1 || !std::isfinite(link.depth) || link.depth==0) continue;
        if (active && (source!=link.source.device || key!=link.source.tag ||
                       link.depth!=depth || link.polarity!=polarity)) continue;
        if (!listed) {
            census(live);
            const Place* dest=findPlace(wanted);
            if (placesOverflow || mx::mismatch || !dest || dest->node!=channel || dest->section!=kChannel) return false;
            listed=true;
        }
        const Place* src=findPlace(link.source.device);
        if (!src || src->section!=kModulator || src->slot<0) continue;
        const auto held=placeToken(*src);
        if (!held || mx::mismatch || (active && held!=origin)) continue;
        origin=held; source=src->id; key=link.source.tag; device=wanted; parameter=link.target.tag;
        depth=link.depth; polarity=link.polarity; active=true;
        return true;
    }
    return false;
}
static bool writeServed() { return liveSeen("add_modulation_routing") && liveSeen("set_modulation_routing") && liveSeen("remove_modulation_routing"); }
static unsigned highTargets() { unsigned n = 0; for (const auto& w : mp::kWriteRows) if (liveSeen(w.op)) ++n; return n; }
static const mp::ModWriteRow* row(const char* op, size_t n) { for (const auto& w : mp::kWriteRows) if (strlen(w.op) == n && !memcmp(w.op, op, n)) return &w; return nullptr; }
static int openScopes(int64_t& channel);
static bool slotOfIService(uintptr_t rva, int& slot) {
    for (int i = 0; i < 57; ++i) { uintptr_t t = 0; if (rdv(state.base + mp::kIServiceVt + 8ull * i, t) && t == state.base + rva) { slot = i; return true; } }
    return false;
}
static void opWriteTargets(FILE* f, const char* op) {
    if (op[host_profile::operationNameLength(op)]) { fputs("\"ok\":false,\"error\":\"operation_takes_no_arguments\",\"executed\":false}", f); return; }
    if (state.latched || state.processLatched || state.hostFault) { fputs("\"ok\":false,\"error\":\"modulation_targets_refused_after_latch_or_fault\",\"executed\":false,\"host_calls_this_request\":0}", f); return; }
    bool pins = false; const char* pinWhy = nullptr; int slots[16] = {}; bool slotOk[16] = {};
    auto body = [&] {
        NativeRegionCacheScope regions;
        pins = pinsOk(); pinWhy = pinFailure;
        unsigned i = 0;
        for (const auto& w : mp::kWriteRows) { if (i < 16) slotOk[i] = slotOfIService(w.rva, slots[i]); ++i; }
    };
    if (!H16_GUARD(body, "host16_read_chain_modulation_targets")) { fputs("\"ok\":false,\"error\":\"read_chain_guarded_read_fault\",\"executed\":false}", f); return; }
    fputs("\"ok\":true,\"report_only\":true,\"rows\":[", f);
    unsigned i = 0;
    for (const auto& w : mp::kWriteRows) {
        if (i) fputc(',', f);
        fputs("{\"op\":", f); js(f, w.op); fputs(",\"route\":", f); js(f, w.route); fputs(",\"tier\":", f); js(f, w.tier);
        fprintf(f, ",\"callable\":%s,\"reason\":", jb(liveSeen(w.op))); js(f, w.reason); fputs(",\"settling_observation\":", f); js(f, w.observation);
        if (i < 16 && slotOk[i]) fprintf(f, ",\"iservice_slot_live\":%d}", slots[i]); else fputs(",\"iservice_slot_live\":null}", f);
        ++i;
    }
    fprintf(f, "],\"pins_ok\":%s,\"pin_failure\":", jb(pins)); js(f, pinWhy);
    const char* why = nullptr; const uintptr_t is = pins ? iservice(why) : 0;   // the live service object against the sealed rows; nothing is called
    fputs(",\"service_calls\":[", f); bool comma = false;
    for (const auto& t : host16_modulation_calls::kTargets) {
        const char* bad = is ? nullptr : why ? why : "modulators_pins_differ";
        auto one = [&] { NativeRegionCacheScope regions; const auto g = cg::check(state.report.image, state.base, is, &t, true, Reader{}); bad = g.ok ? nullptr : g.why; };
        if (is && !H16_GUARD(one, "host16_modulation_call_check")) bad = "read_chain_guarded_read_fault";
        fprintf(f, "%s{\"id\":\"%s\",\"slot\":%u,\"ok\":%s,\"why\":", comma ? "," : "", t.id, static_cast<unsigned>(t.slot), jb(!bad)); js(f, bad); fputc('}', f); comma = true;
    }
    int64_t channel = 0; int open = -1; auto steps = [&] { open = openScopes(channel); };
    if (!H16_GUARD(steps, "host16_modulation_step_look")) open = -1;
    fprintf(f, "],\"open_modulation_steps\":%d", open);
    fprintf(f, ",\"high_targets\":%u,\"rung_raisable\":%s", highTargets(), jb(highTargets() != 0 && pins));
    if (pins && highTargets()) mc::rungApprove(rung, nowMs());
    fprintf(f, ",\"approval_granted\":%s,\"approval_seconds\":%llu", jb(pins && highTargets() != 0), mc::kApprovalMs / 1000);   // R19-I: no approval for a level that cannot be raised
    fputs(",\"undo_when_wired\":\"send the opposite change; Cubase itself keeps one MixConsole step per target channel and closes it about 2 s after the last change (code reading)\"", f);
    fputs(",\"host_calls_this_request\":0,\"writes_performed\":0,", f); issueNonce(f); fputc('}', f);
}
static void opWriteLevel(FILE* f, const char* op) {
    const char* rest = op + host_profile::operationNameLength(op);
    mc::rungIdle(rung, nowMs());
    if (!strcmp(rest, ":0")) { mc::rungLower(rung); fputs("\"ok\":true,\"modulation_write_level\":0,\"writes_performed\":0}", f); return; }
    unsigned long pid = 0; char nonce[17] = {};
    if (strncmp(rest, ":1:pid=", 7)) { fputs("\"ok\":false,\"error\":\"grammar_is_:0_or_:1:pid=<pid>:nonce=<16 hex>\",\"executed\":false}", f); return; }
    char* e = nullptr; pid = strtoul(rest + 7, &e, 10);
    if (!e || strncmp(e, ":nonce=", 7) || strlen(e + 7) != 16) { fputs("\"ok\":false,\"error\":\"grammar_is_:0_or_:1:pid=<pid>:nonce=<16 hex>\",\"executed\":false}", f); return; }
    memcpy(nonce, e + 7, 16);
    if (state.latched || state.processLatched || state.hostFault) { fputs("\"ok\":false,\"executed\":false,\"modulation_write_level\":0,\"error\":\"read_chain_latched_or_faulted\",\"writes_performed\":0}", f); return; }
    // Do not consume another client's current observation on a stale request.
    char issued245[17] = {};
    snprintf(issued245, sizeof(issued245), "%016llx", static_cast<unsigned long long>(state.nonce));
    const bool current245 = pid == GetCurrentProcessId() && state.nonceOutstanding && !strcmp(nonce, issued245);
    if (current245) state.nonceOutstanding = false;   // used here: the next report gives another one
    const char* invalid245 = pid != GetCurrentProcessId() ? "pid_mismatch" : !current245
        ? "modulation_raise_nonce_stale_or_replayed"
        : nowMs() - state.nonceIssuedMs > kNonceLifetimeMs ? "modulation_raise_nonce_expired" : nullptr;
    if (invalid245) {
        ++rung.raiseRefusals;
        fprintf(f, "\"ok\":false,\"executed\":false,\"submitted\":false,\"modulation_write_level\":%d,\"error\":\"%s\",\"host_calls_this_request\":0,\"writes_performed\":0}", rung.level ? 1 : 0, invalid245);
        return;
    }
    const char* why = mc::rungRaise(rung, nowMs(), pid, GetCurrentProcessId(), nonce, highTargets());
    if (why) { fputs("\"ok\":false,\"executed\":false,\"modulation_write_level\":0,\"error\":", f); js(f, why); fprintf(f, ",\"high_targets\":%u,\"writes_performed\":0}", highTargets()); return; }
    fputs("\"ok\":true,\"modulation_write_level\":1,\"writes_performed\":0}", f);
}
static bool sameKey(const mc::DeviceParam& a, const mc::DeviceParam& b) { return a.device == b.device && a.tag == b.tag; }
static bool keyBefore(const mc::DeviceParam& a, const mc::DeviceParam& b) { return a.device != b.device ? a.device < b.device : a.tag < b.tag; }
static mc::Routing wanted[mc::kMaxRoutings];
// The store as the request wants it. Returns the refusal, or null; `change` false: it is so already.
static const char* plan(const char* op, const mc::WriteRequest& q, unsigned& n, bool& change) {
    n = static_cast<unsigned>(store.a.routings); unsigned at = n; change = true;
    for (unsigned i = 0; i < n; ++i) { wanted[i] = routings[i]; if (sameKey(routings[i].source, q.source) && sameKey(routings[i].target, q.target)) at = i; }
    if (!strcmp(op, "add_modulation_routing")) {
        bool listed = false;   // the address check of this bridge, in the tick of the call; Cubase was not asked
        for (unsigned i = 0; i < store.a.sources && i < mc::kMaxSources; ++i) listed = listed || sameKey(outputs[i].key, q.source);
        if (!listed) return "source_is_not_a_registered_modulator_output(address check of this bridge)";
        if (at != n) return nullptr;   // Cubase's own check of the connection answers this
        if (n >= mc::kMaxRoutings) return "routing_count_above_bound";
        for (at = 0; at < n && (sameKey(wanted[at].source, q.source) ? keyBefore(wanted[at].target, q.target) : keyBefore(wanted[at].source, q.source)); ) ++at;
        for (unsigned i = n; i > at; --i) wanted[i] = wanted[i - 1];
        mc::Routing& x = wanted[at]; x = mc::Routing{}; x.source = q.source; x.target = q.target; x.configRead = true; x.depth = q.depth; x.polarity = q.hasPolarity ? q.polarity : 0; x.active = q.hasActive ? q.active : 1; ++n;
        return nullptr;
    }
    if (at == n) return "routing_not_found";
    if (!strcmp(op, "remove_modulation_routing")) { for (unsigned i = at; i + 1 < n; ++i) wanted[i] = wanted[i + 1]; --n; return nullptr; }
    mc::Routing& x = wanted[at];
    if (!x.configRead) return "routing_config_unavailable";
    if (q.finishAdd) x.active = q.hasActive ? q.active : 1;  // same on-by-default Add, even for a disabled seed
    if (!strcmp(op, "set_modulation_routing_active")) x.active = q.active; else { if (q.hasDepth) x.depth = q.depth; if (q.hasPolarity) x.polarity = q.polarity; }
    change = x.active != routings[at].active || x.depth != routings[at].depth || x.polarity != routings[at].polarity; return nullptr;
}
// The calls. Cubase opens and closes the history step inside each of them (one scope per target channel, reused while open, closed by its idle
// about 2 s after the last modulation edit), so nothing is opened, closed or waited for here. Returns why nothing was changed, or null.
namespace mcalls = host16_modulation_calls;
static int hostResult = -1;   // Cubase's own answer to an add
static uintptr_t serviceCall(mcalls::Index i, uintptr_t service, const char*& why) {
    { NativeRegionCacheScope regions; const auto g = cg::check(state.report.image, state.base, service, &mcalls::kTargets[i], true, Reader{}); if (!g.ok) why = g.why; }   // no region cache spans a host call
    if (why) return 0;
    ++state.hostCalls; return callAddress(state.base + mcalls::kTargets[i].targetRva);
}
// How many modulation steps Cubase holds open, and the channel of the only one (0: that one could not be read). -1: the number is unknown:
// a routing write and a modulator load or removal are refused then (this bridge's own reading failed); nothing waits for an unknown number.
struct ScopeRow { int64_t channel; uintptr_t node; };   // one open step: another step is another node
static ScopeRow scopeRows[32]; static unsigned scopeRowCount = 0;
static uintptr_t scopeNode = 0;   // of the only open step
static void listScopes(uintptr_t root, uint64_t n) {   // the map from target channel to step, at most 32 of them; one that is not listed is not known to be ours
    uintptr_t todo[64]; unsigned left = 0, looked = 0; todo[left++] = root;
    while (left && looked++ < 96 && scopeRowCount < 32 && scopeRowCount < n) {
        const uintptr_t x = todo[--left]; uint8_t nil = 1; int64_t channel = 0; uintptr_t a = 0, b = 0;
        if (!x || !rdv(x + 0x19, nil) || nil || !rdv(x + 0x20, channel)) continue;
        scopeRows[scopeRowCount++] = {channel, x};
        if (rdv(x, a) && left < 64) todo[left++] = a;
        if (rdv(x + 0x10, b) && left < 64) todo[left++] = b;
    }
}
static int openScopes(int64_t& channel) {
    scopeRowCount = 0;
    const char* why = nullptr; const uintptr_t is = iservice(why); uint64_t n = 0; uintptr_t head = 0, node = 0; uint8_t nil = 1;
    channel = 0; scopeNode = 0;
    if (!is || !stepCodeOk() || !rdv(is + mcalls::kScopeCount, n) || n > 4096) return -1;
    if (n == 1 && (rdv(is + mcalls::kScopeMap, head) && head && rdv(head + 8, node) && node && rdv(node + 0x19, nil) && !nil && rdv(node + 0x20, channel))) scopeNode = node; else channel = 0;
    if (n && rdv(is + mcalls::kScopeMap, head) && head && rdv(head + 8, node)) listScopes(node, n);
    return static_cast<int>(n);
}
static const mc::Routing* storedRouting(const mc::WriteRequest& q) {
    for (unsigned i = 0; i < store.a.routings; ++i) if (sameKey(routings[i].source, q.source) && sameKey(routings[i].target, q.target)) return &routings[i];
    return nullptr;
}
// `x` = the routing as the request wants it (null for a removal). A changed config is written whole: what was not asked for comes from the store read in this tick.
// Querying a connection and actually adding it can both re-enter Cubase.
// Retain neither the callable address nor a snapshot of the old store. A
// successful Add is supposed to change this ONE connection.
static struct { int64_t channel = 0, devices[256] = {}; unsigned n = 0; uintptr_t node = 0; } ownStep;   // the channel of our last edit and its devices
static bool isOwnTarget(int64_t device);
// Only consider delayed Add completion with an unchanged, completely known set
// of unrelated channels AND one new step for the original target channel.
// Input is the existing census + openScopes for this walk, never an extra host call.
struct Parallel461 {
    struct Peer { int64_t channel; uintptr_t node; unsigned serial; };
    Peer peers[32]{};
    unsigned count = 0, targetSerial = 0;
    int64_t channel = 0;
    uint64_t epoch = 0;
    bool verified = false;

    static bool complete(int open) {
        if (open <= 0 || open > 32 || scopeRowCount != static_cast<unsigned>(open)
            || placesOverflow || mx::mismatch) return false;
        for (unsigned i=0; i<scopeRowCount; ++i) {
            const auto& row=scopeRows[i];
            const auto* place=findPlace(row.channel);
            if (!row.channel || !row.node || !place || place->section!=kChannel || !place->serial) return false;
            for (unsigned j=0; j<i; ++j)
                if (scopeRows[j].node==row.node || scopeRows[j].channel==row.channel) return false;
        }
        return true;
    }
    void capture(const mc::WriteRequest& q, int open) {
        if (open>=32 || !q.targetAt || !complete(open)) return;
        const auto* target=findPlace(q.target.device);
        if (!target || !target->serial) return;
        targetSerial=target->serial;
        for (unsigned i=0; i<placeCount; ++i) {
            const auto& p=places[i];
            if (p.serial!=targetSerial || p.section!=kChannel) continue;
            if (channel || !p.id || findPlace(p.id)!=&p) return;
            channel=p.id;
        }
        if (!channel) return;
        for (unsigned i=0; i<scopeRowCount; ++i) {
            const auto& row=scopeRows[i];
            const auto* peer=findPlace(row.channel);
            if (!peer || peer->serial==targetSerial || row.channel==channel) return;
            peers[i]={row.channel,row.node,peer->serial};
        }
        epoch=state.scopeEpoch;
        count=scopeRowCount;
    }
    bool matches(const mc::WriteRequest& q, int open, bool after) const {
        if (!count || epoch!=state.scopeEpoch || !complete(open) || scopeRowCount!=count+(after?1u:0u)) return false;
        const auto* target=findPlace(q.target.device);
        const auto* ch=findPlace(channel);
        if (!target || !ch || ch->section!=kChannel || ch->serial!=targetSerial || target->serial!=targetSerial) return false;
        for (unsigned i=0; i<count; ++i) {
            const auto& peer=peers[i];
            const auto* p=findPlace(peer.channel);
            if (!p || p->serial!=peer.serial) return false;
            bool found=false;
            for (unsigned j=0; j<scopeRowCount; ++j)
                if (scopeRows[j].channel==peer.channel && scopeRows[j].node==peer.node) found=true;
            if (!found) return false;
        }
        return !after || (ownStep.channel==channel && ownStep.node && isOwnTarget(q.target.device));
    }
};
struct AddCheck206 {
    const RegistrySignature sig;
    int atConnect = -1;
    Parallel461* unrelated461 = nullptr;
    uintptr_t joinedNode = 0;
    int64_t joinedChannel = 0;
    const char* issue = nullptr;
    bool pending = false;
    uint64_t createdToken = 0, connectedTable = 0;
    bool submitted = false, busy = false;   // busy: the issue is Cubase's state of the moment, the request may be sent again
    int openBefore = 0;                     // modulation steps open before Cubase was asked
    int update = 0;                         // the values of the new connection: 0 not needed, 1 needed and not sent, 2 the call was begun, 3 it returned
    const char* updateWhy = nullptr;
    const char* verify(uintptr_t expected, const mc::WriteRequest& q) {
        NativeRegionCacheScope regions;
        if (!rung.level || state.latched || state.processLatched || state.hostFault)
            return "modulation_permission_changed_during_add";
        if (const char* e = hostCallRefusal()) return e;
        if (!sameSignature(sig, readSignature())) return "project_changed_during_modulation_add";
        if (!submitted) if (const char* why = state.sigTicks >= 2 ? hostBusyReason() : hostUiBusyReason()) { busy = true; return why; }   // a dialog that opened meanwhile; the ticks as mx::begin: at read level 0 there are none
        if (!submitted) {
            int64_t channel = 0;
            atConnect = openScopes(channel);
            if (!q.joins && atConnect < 0) return kStepsUnread;
            if (!q.joins && atConnect > openBefore) { busy = true; return "modulation_step_opened_during_the_check"; }
            if (atConnect > 0 && q.joins && isOwnTarget(q.target.device)) {
                joinedNode = ownStep.node;
                joinedChannel = ownStep.channel;
            }
        }
        const char* why = nullptr;
        if (iservice(why) != expected) return why ? why : "modulation_service_changed_during_add";
        mx::resetRequest();
        readStore(store);
        if (!store.ok) return store.why ? store.why : "routing_store_unreadable_during_add";
        const mc::Routing* link = storedRouting(q);
        if (!submitted) {
            if (mc::connectionToken(link) != q.token) return "connection_changed_since_the_read";
            bool listed = false;
            for (unsigned i = 0; i < store.a.sources && i < mc::kMaxSources; ++i)
                if (sameKey(outputs[i].key, q.source)) { listed = true; break; }
            if (!listed) return "source_is_not_a_registered_modulator_output(address check of this bridge)";
        } else if (!link && !q.token && hostResult == mcalls::kAllowed) {
            pending = true; // finish the ordinary endpoint, mismatch and document checks below
        } else if (!link || !link->configRead) {
            return "new_modulation_connection_not_observed";
        }
        if (const char* changed = placesChanged(q)) return changed;
        if (mx::mismatch) return mx::mismatchWhy ? mx::mismatchWhy : "modulation_endpoint_identity_changed";
        if (!submitted && unrelated461) {
            unrelated461->verified=unrelated461->matches(q,atConnect,false);
            if (!unrelated461->verified && atConnect>0) {
                // A peer may have closed during the check. Use the current channel list
                // to tell that case from an intervening edit on this very destination.
                Parallel461 current{};
                current.capture(q,atConnect);
                if (!current.count) { busy=true; return "modulation_step_opened_during_the_check"; }
                *unrelated461=current;
                unrelated461->verified=true;
            }
        }
        return sameSignature(sig, readSignature()) ? nullptr : "project_changed_during_modulation_add";
    }
};
static const char* invoke(const char* op, const mc::WriteRequest& q, const mc::Routing* x, AddCheck206& checkAdd) {
#ifdef HOST19_MOD_TEST_CALL
    if (HOST19_MOD_TEST_OWN()) return HOST19_MOD_TEST_CALL(op, q);
#endif
    const char* why = nullptr; const uintptr_t is = iservice(why);
    if (!is) return why;
    void* const service = reinterpret_cast<void*>(is);
    const mcalls::Pair pair{{q.source.device, q.source.tag, 0}, {q.target.device, q.target.tag, 0}};
    if (!strcmp(op, "remove_modulation_routing")) { if (const auto fn = serviceCall(mcalls::Remove, is, why)) reinterpret_cast<mcalls::RemoveFn>(fn)(service, &pair); return why; }
    if (!strcmp(op, "set_modulation_routing_active")) { if (const auto fn = serviceCall(mcalls::Activate, is, why)) reinterpret_cast<mcalls::ActivateFn>(fn)(service, &pair, q.active != 0); return why; }
    double depth = x ? x->depth : 0; int32_t polarity = x ? x->polarity : 0; uint8_t active = x ? x->active : 1;
    if (!strcmp(op, "add_modulation_routing")) {
        const auto fn = serviceCall(mcalls::Add, is, why); if (!fn) return why;
        hostResult = reinterpret_cast<mcalls::AddFn>(fn)(service, &pair, true);
        if (hostResult != mcalls::kAllowed) return "cubase_does_not_allow_this_connection";
        if (q.testOnly) return nullptr;
        checkAdd.issue = checkAdd.verify(is, q);
        if (checkAdd.issue) return nullptr;
        const auto again = serviceCall(mcalls::Add, is, why);
        if (!again) { checkAdd.issue = why ? why : "modulation_add_no_longer_callable"; return nullptr; }
        checkAdd.submitted = true;
        hostResult = reinterpret_cast<mcalls::AddFn>(again)(service, &pair, false);
        if (hostResult != mcalls::kAllowed) return nullptr;   // it was submitted: the store read after it decides
        checkAdd.issue = checkAdd.verify(is, q);   // reads the new connection; its old token is obsolete
        if (checkAdd.issue) return nullptr;
        const mc::Routing* made = store.ok ? storedRouting(q) : nullptr;
        if (!made || !made->configRead) return nullptr;       // not visible: unconfirmed, nothing more is sent
        if (!q.hasPolarity) polarity = made->polarity;
        if (made->depth == depth && made->polarity == polarity && made->active == active) return nullptr;
        checkAdd.createdToken = mc::connectionToken(made);
        checkAdd.connectedTable = store.token;
        checkAdd.update = 1;
        if (!liveSeen("set_modulation_routing")) { checkAdd.updateWhy = "modulation_set_is_closed"; return nullptr; }   // the store read after it says what Cubase made
    }
    mcalls::Connection config{pair, depth, polarity, active, {}, 0, {}, nullptr};   // Cubase releases `reference`: none is passed
    const auto fn = serviceCall(mcalls::Update, is, why);
    if (!fn && checkAdd.update) checkAdd.updateWhy = why;
    if (fn && checkAdd.update) checkAdd.update = 2;
    if (fn) reinterpret_cast<mcalls::UpdateFn>(fn)(service, &config);
    if (checkAdd.update == 2) checkAdd.update = 3;
    return hostResult < 0 ? why : nullptr;   // after an add something was changed already: the store decides
}
// ── the wait for Cubase's own open modulation step ──
// While a step is open (until about 2 s after the last modulation edit), a tracked mixer call gets no step of its own (static lane, modulation-r1 Q3).
// So such a request is not accepted yet: its file stays, the next tick looks again, and Cubase's own loop runs in between. Never a refusal.
// At most kStepWaitMs per request, because every other request of this lane is behind it (a person who goes on turning a knob keeps the step open):
// then it runs as if there were no wait, and its reply says so.
// An edit marked :continue=1 (the same tool call, the same target channel) goes into the step its predecessor opened and does not wait; other requests on that channel do,
// also on the same channel: one request, one step. A hand edit on that channel while the step is open joins it; Cubase offers no way to prevent that.
// An unknown number of open steps makes nothing wait; the reply says that it is unknown. A request that this build refuses anyway is not held.
static constexpr unsigned long long kStepWaitMs = 2500;   // Cubase closes a step about 2 s after its last change
static struct { unsigned long long id = 0, since = 0, seen = 0; } held;
static struct { unsigned long long id = 0, ms = 0; int open = 0; } waited;   // for the reply. open: 1 a step was open when the request ran, 0 none (the count was read), -1 not known
static int lookOpen = -2;   // the count of the last look; -1 it could not be read, -2 it was not looked at
static unsigned long long waitOffUntil = 0;   // trial builds only: set_modulation_step_wait:0, for one live comparison
static int rememberScope(int64_t target) {
    int64_t channel = 0; const int n = openScopes(channel); ownStep.n = 0;
    if (n < 1) return n;
    static mx::MixRoot r; mx::findRoot(r); if (r.error) return n;
    census(r); const Place* p = findPlace(target); if (!p) return n;
    const ScopeRow* own = nullptr;   // the step of our own channel, also when other channels have one open
    for (unsigned i = 0; i < placeCount; ++i) if (places[i].serial == p->serial && ownStep.n < 256) {
        ownStep.devices[ownStep.n++] = places[i].id;
        for (unsigned k = 0; k < scopeRowCount; ++k) if (scopeRows[k].channel == places[i].id) own = &scopeRows[k];
    }
    if (own) { ownStep.channel = own->channel; ownStep.node = own->node; } else ownStep.n = 0;   // the open steps belong to other channels
    return n;
}
// The existing Cubase mixer writers use the host's history. No extra wait
// for a manual modulation gesture on a fader, insert, routing or other unrelated write.
// No additional host calls or history. Preserve an ID and plain values only.
static bool isOwnTarget(int64_t device) {
    for (unsigned k = 0; k < scopeRowCount; ++k)
        if (scopeRows[k].channel == ownStep.channel && scopeRows[k].node == ownStep.node)
            for (unsigned i = 0; i < ownStep.n; ++i) if (ownStep.devices[i] == device) return true;
    return false;
}
struct PendingAdd250 {
    uint64_t id = 0, root = 0;
    mc::WriteRequest ask{};
    uint64_t projectEpoch=0, issued=0, busyToken=0;
    unsigned grant=0;
    int64_t channel=0;
    uintptr_t step=0;
    bool same461(const mc::WriteRequest& q, uint64_t active) const {
        return id && q.finishAdd==id && active==root && projectEpoch==state.scopeEpoch &&
            grant==rung.usedCount && rung.level && channel && step &&
            channel==ownStep.channel && step==ownStep.node && isOwnTarget(q.target.device) &&
            q.joins && q.hasDepth && q.token && q.hasSourceAt && q.hasTargetAt &&
            sameKey(ask.source,q.source) && sameKey(ask.target,q.target) &&
            ask.sourceAt==q.sourceAt && ask.targetAt==q.targetAt &&
            ask.depth==q.depth && ask.hasPolarity==q.hasPolarity && ask.polarity==q.polarity &&
            ask.hasActive==q.hasActive && ask.active==q.active;
    }
    bool permits(const mc::WriteRequest& q, uint64_t active, const mc::Routing* base) const {
        // The raw connection token was just re-read and compared in this tick.
        // A deferred ticket also pins the first request's exact token. Busy never renews its clock.
        return same461(q,active) && base && base->configRead &&
            (!busyToken || (q.token==busyToken && nowMs()-issued<=kStepWaitMs));
    }
    bool defer461(const mc::WriteRequest& q, const char* busy) const {
        // No grants for project transitions, shutdown, unavailable GUI state or unknown results.
        if (!busy || (strcmp(busy,"host_in_menu_mode") && strcmp(busy,"host_in_popup_menu") &&
            strcmp(busy,"host_in_system_menu") && strcmp(busy,"host_in_move_size_loop") &&
            strcmp(busy,"host_modal_state_disabled_window") && strcmp(busy,"serving_inside_a_sent_message"))) return false;
        return !state.shuttingDown && !state.hostFault && !state.latched && !state.processLatched &&
            same461(q,mx::handlesRoot) && (!busyToken || q.token==busyToken) && nowMs()-issued<=kStepWaitMs;
    }
};
static PendingAdd250 pendingAdd250;
static bool stepWaits(const char* op);
static bool batchWaits(const char* text, const char* key) {   // transaction:items=<hex op>,... and apply_to_set:...template=<hex op>: it waits when one of its operations would
    const char* p = strstr(text, key); if (!p) return false;
    auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    for (p = strchr(p, '=') + 1;; ++p) {
        std::string one;
        for (; digit(p[0]) >= 0 && digit(p[1]) >= 0; p += 2) one.push_back(static_cast<char>(digit(p[0]) << 4 | digit(p[1])));
        if (strncmp(one.c_str(), "transaction:", 12) && strncmp(one.c_str(), "apply_to_set:", 13) && !one.empty() && stepWaits(one.c_str())) return true;   // a nested batch is refused anyway
        if (*p != ',') return false;
    }
}
static bool stepWaits(const char* op) {   // would this request open a MixConsole step of its own while one is open?
    if (!strncmp(op, "transaction:", 12)) return batchWaits(op, ":items=");
    if (!strncmp(op, "apply_to_set:", 13)) return batchWaits(op, ":template=");
    const size_t n = host_profile::operationNameLength(op); const char* rest = op + n; bool routing = false, other = false;
    for (const char* x : {"set_modulation_routing", "add_modulation_routing", "remove_modulation_routing", "set_modulation_routing_active"}) routing = routing || (strlen(x) == n && !memcmp(x, op, n) && liveSeen(x));
    if (!routing && (*op == 'u' || *op == 'r')) {
        for (const char* x : {"undo_mixconsole_step", "redo_mixconsole_step"})
            if (strlen(x) == n && !memcmp(x,op,n)) { other = highTargets() != 0; break; }
    }
    other = other || (slotRouteOpen() && strncmp(op, "inspect_", 8) && strstr(rest, ":section=Modulators:slot="));   // a modulator loaded or removed
    if (!routing && !other) return false;
    if (routing && !rung.level) return false;
    int64_t channel = 0; const int open = openScopes(channel); lookOpen = open;
    if (open == 0) ownStep.n = 0;   // ours is closed: a later one is somebody else's
    if (open <= 0) return false;
    if (!routing) return true;
    const mc::WriteRequest q = mc::parseWrite(rest);
    if (q.error || q.testOnly) return false;
    if (q.finishAdd || (q.joins && isOwnTarget(q.target.device))) return false;  // finishAdd checks ownership again before Update
    // Scheduling only. On another channel Cubase can keep a separate modulation step open.
    // Compare IDs from the existing inventory, never use cached nodes for a call. The normal
    // request still resolves both endpoints and their tokens and checks pending Add publication.
    if (!q.token && q.targetAt && ownStep.n && !isOwnTarget(q.target.device) &&
            n == sizeof("add_modulation_routing")-1 && !memcmp(op,"add_modulation_routing",n) &&
            isOwnTarget(ownStep.channel)) {
        Parallel461 separate{};
        separate.capture(q,open);
        if (separate.count) return false;
    }
    return true;
}
static bool holds(unsigned long long id, const char* op) {   // called once per tick before a request is accepted
    bool wait = false; lookOpen = -2;
    if (op && *op && !state.latched && !state.hostFault && !state.processLatched) {
        auto look = [&] { NativeRegionCacheScope regions; wait = stepWaits(op); };
        if (!H16_GUARD(look, "host16_modulation_step_look")) { wait = false; lookOpen = -1; }
    }
    const unsigned long long now = nowMs(); const int open = lookOpen > 0 ? 1 : lookOpen == 0 ? 0 : -1;
    if (wait && now < waitOffUntil) { waited = {id, held.id == id ? now - held.since : 0, open}; held = {}; return false; }   // the switch for one live comparison: it runs at once and says so
    if (wait && held.id != id) held = {id, now, 0};
    if (wait && now - held.since < kStepWaitMs) { held.seen = now; return true; }
    if (held.id == id) waited = {id, now - held.since, open};
    else if (lookOpen == -1) waited = {id, 0, -1};
    held = {}; return false;
}
static void waitReport(FILE* f, unsigned long long id) {   // in the header of the reply, whatever the operation answers
    if (waited.id == id && id) fprintf(f, "\"modulation_step_wait_ms\":%llu,\"modulation_step_still_open\":%s,", waited.ms, waited.open < 0 ? "null" : jb(waited.open != 0));
}
static void opStepWait(FILE* f, const char* op) {   // set_modulation_step_wait:<0|1>; 0 lasts 60 s
    const char* rest = op + host_profile::operationNameLength(op);
#ifdef HOST19_MOD_TEST_CALL
    const char* why = strcmp(rest, ":0") && strcmp(rest, ":1") ? "grammar_is_:0_or_:1" : nullptr;
    if (!why) waitOffUntil = rest[1] == '0' ? nowMs() + 60000 : 0;
#else
    (void)rest;
    const char* why = "modulation_wait_comparison_requires_fixture";
#endif
    fprintf(f, "\"ok\":%s,\"error\":", jb(!why)); js(f, why);
    fprintf(f, ",\"modulation_step_wait\":%s,\"host_calls_this_request\":0,\"writes_performed\":0}", jb(nowMs() >= waitOffUntil));
}
static unsigned long long heldRequest() { return held.id && nowMs() - held.seen < 1000 ? held.id : 0; }   // a withdrawn request is no longer seen
// Cubase is busy: before the write, and for an add once more after Cubase's own test. The same reply, as the other writes of 16 give it.
static void writeBusy(FILE* f, const char* why, unsigned long long calls) {
    state.lastBusy = why; ++state.busyDeferrals;
    fputs("\"ok\":false,\"error\":\"host_busy\",\"busy_reason\":", f); js(f, why);
    fputs(",\"counted_as_failure\":false,\"retry\":\"later\",\"yielded_to_user\":true,\"executed\":false,\"submitted\":false,\"outcome\":\"not_submitted\"", f);
    emitModalWindows(f);
    fprintf(f, ",\"submit_count\":0,\"host_calls_this_request\":%llu,\"writes_performed\":0,\"automatic_retry\":false}", calls);
}
// One request = one connection. The caller's token is compared in the same tick as the call.
static void opRoutingWrite(FILE* f, const char* op, const mc::WriteRequest& q) {
    const PendingAdd250 claim = pendingAdd250;
    if (q.finishAdd && q.finishAdd == claim.id) pendingAdd250.id = 0;
    // Keep the old consume-first ordering. Only restore on known pre-call UI busy.
    auto deferred461 = [&](const char* busy) {
        if (!q.finishAdd || pendingAdd250.id || !claim.defer461(q,busy)) return false;
        pendingAdd250=claim;
        pendingAdd250.busyToken=q.token;
        return true;
    };
    auto refuse = [&](const char* why) { fputs("\"ok\":false,\"executed\":false,\"submitted\":false,\"error\":", f); js(f, why); fprintf(f, ",\"modulation_write_level\":%d,\"submit_count\":0,\"host_calls_this_request\":0,\"writes_performed\":0}", rung.level ? 1 : 0); };
    mc::rungIdle(rung, nowMs());
    if (!rung.level) return refuse("modulation_write_level_1_required(inspect_modulation_write_targets, then set_modulation_write_level)");
    if (const char* why = hostCallRefusal()) return refuse(why);
    if (!strcmp(op, "add_modulation_routing") && !q.testOnly && !liveSeen("set_modulation_routing") && ((q.hasDepth && q.depth != 0.25) || q.hasPolarity || (q.hasActive && !q.active)))
        return refuse("modulation_set_is_closed(until it is open a new connection takes only depth 0.25, switched on, without a polarity)");
    if (!q.hasSourceAt || !q.hasTargetAt) return refuse("source_at_and_target_at_required(the \"at\" of both places in inspect_modulation_routings:places=1)");
    static Registry g; RegistrySignature sig;
    if (const char* busy = state.sigTicks >= 2 ? hostBusyReason() : hostUiBusyReason()) {
        if (q.finishAdd) fprintf(f,"\"finish_add_preserved\":%s,",jb(deferred461(busy)));
        return writeBusy(f,busy,0);
    }
    // mx::begin has its own immediate GUI check. Its ordinary read refusal, registry
    // error and identity mismatch must never restore a ticket.
    const auto deferrals461=state.busyDeferrals;
    if (!mx::begin(f,g,sig)) {
        if (state.busyDeferrals!=deferrals461) deferred461(state.lastBusy);
        return;
    }
    Parallel461 parallel461{};
    const char* error = nullptr; unsigned n = 0; bool change = false; int openBefore = 0;
    bool joined = false;
    auto body = [&] {
        NativeRegionCacheScope regions; mx::resetRequest(); mx::bReset();
        if (!pinsOk()) { error = pinFailure; mx::setMismatch(pinFailure); return; }
        readStore(store);
        error = !store.ok ? store.why : mc::connectionToken(storedRouting(q)) != q.token ? "connection_changed_since_the_read" : placesChanged(q);
        if (!error) error = plan(op, q, n, change);
        int64_t channel = 0; if (!error && (change || q.finishAdd) && !q.testOnly && (openBefore = openScopes(channel)) < 0) error = kStepsUnread;
        if (!error && (change || q.finishAdd) && !q.testOnly) {
            joined = q.joins && openBefore > 0 && isOwnTarget(q.target.device);
            if (openBefore>0 && !joined && !q.token && !strcmp(op,"add_modulation_routing"))
                parallel461.capture(q,openBefore);
            if (q.finishAdd && (!joined || !claim.permits(q, g.activeRoot, storedRouting(q))))
                error = "new_modulation_connection_or_open_step_changed";
        }   // the guard on this bridge's own addresses
    };
    const bool guarded = H16_GUARD(body, "host16_read_chain_modulation_before_write");
    if (guarded && error && !mx::mismatch && sameSignature(sig, readSignature())) return refuse(error);   // mx::finish words it for a read, without "submitted"
    if (!mx::finish(f, guarded, error, sig, "project_list_changed_during_modulation_read")) return;
    const uint64_t before = store.token; uint64_t goal = mc::routingsToken(wanted, n, 0), goal2 = goal;
    if (!strcmp(op, "add_modulation_routing") && !q.hasPolarity) {   // not asked for: either polarity Cubase gives is the requested result
        for (unsigned i = 0; i < n; ++i) if (sameKey(wanted[i].source, q.source) && sameKey(wanted[i].target, q.target)) { wanted[i].polarity = 1; goal2 = mc::routingsToken(wanted, n, 0); }
    }
    if (!change) { fprintf(f, "\"ok\":true,\"executed\":false,\"submitted\":false,\"outcome\":\"no_change\",\"routings_token\":\"%016llx\",\"connection_after\":\"%016llx\",\"host_calls_this_request\":0,\"writes_performed\":0}", before, static_cast<unsigned long long>(q.token)); return; }
    // An open MixConsole group is no reason to wait: Cubase keeps its own modulation step open for about 2 s and puts the next change into it.
    const unsigned long long calls = state.hostCalls; const char* notCalled = nullptr;
    mc::Routing* x = nullptr; hostResult = -1;
    const mc::Routing* const old = storedRouting(q); const bool had = old != nullptr; const double was = old ? old->depth : 0;
    for (unsigned i = 0; i < n; ++i) if (sameKey(wanted[i].source, q.source) && sameKey(wanted[i].target, q.target)) x = &wanted[i];
    if (x && !q.hasPolarity && !strcmp(op, "add_modulation_routing")) x->polarity = 0;
    AddCheck206 checkAdd{sig}; checkAdd.openBefore = openBefore;
    if (parallel461.count) checkAdd.unrelated461=&parallel461;
    if (!q.testOnly && !q.finishAdd) pendingAdd250.id = 0; // no replay even if Update is interrupted
    auto call = [&] { notCalled = invoke(op, q, x, checkAdd); };
    const bool returned = H16_GUARD(call, "host16_modulation_write_call");
    if (returned && checkAdd.issue && !checkAdd.submitted) {
        if (checkAdd.busy) return writeBusy(f, checkAdd.issue, state.hostCalls - calls);
        fputs("\"ok\":false,\"executed\":false,\"submitted\":false,\"outcome\":\"not_submitted\",\"error\":", f);
        js(f, checkAdd.issue);
        fprintf(f,",\"submit_count\":0,\"host_calls_this_request\":%llu,\"writes_performed\":0,\"automatic_retry\":false}", state.hostCalls - calls);
        return;
    }
    if (returned && hostResult >= 0 && (notCalled || q.testOnly)) {   // Cubase's own check answered; nothing was changed
        fprintf(f, "\"ok\":%s,\"executed\":false,\"submitted\":false,\"outcome\":\"%s\",\"submit_count\":0,\"error\":", jb(!notCalled), notCalled ? "refused_by_cubase" : "allowed_by_cubase"); js(f, notCalled);
        fprintf(f, ",\"host_result\":%d,\"host_result_meaning\":\"%s\",\"routings_token\":\"%016llx\",\"modulation_write_level\":1,\"host_calls_this_request\":%llu,\"writes_performed\":0}",
                hostResult, mcalls::resultMeaning(hostResult), before, state.hostCalls - calls);
        return;
    }
    if (returned && notCalled) {   // no change was submitted; the count is the real one: Cubase may have been asked and have answered outside its list
        fputs("\"ok\":false,\"executed\":false,\"submitted\":false,\"error\":", f); js(f, notCalled);
        fprintf(f, ",\"modulation_write_level\":%d,\"submit_count\":0,\"host_calls_this_request\":%llu,\"writes_performed\":0}", rung.level ? 1 : 0, state.hostCalls - calls);
        return;
    }
    rung.lastUseMs = nowMs();
    if (!returned) { state.hostFault = true; latch("modulation_write", "read_chain_guarded_fault_during_host_call"); mc::rungLower(rung); }
    if (!returned && !checkAdd.submitted && !strcmp(op, "add_modulation_routing")) {   // it faulted in the question; the connecting call was never made
        fprintf(f, "\"ok\":false,\"executed\":false,\"submitted\":false,\"outcome\":\"not_submitted\",\"error\":\"read_chain_guarded_fault_during_host_check\",\"submit_count\":0,\"host_calls_this_request\":%llu,\"writes_performed\":0,\"automatic_retry\":false}", state.hostCalls - calls);
        return;
    }
    int open = -1;
    // verify already walked the publication twice on a missing link.
    // Keep precisely that snapshot, and remember the open step also in this case.
    bool freshStep461=false, immediateStep485=false;
    auto after = [&] {
        NativeRegionCacheScope regions;
        if (!checkAdd.pending) readStore(store);
        open=rememberScope(q.target.device);
        if (checkAdd.pending && parallel461.verified)
            freshStep461=parallel461.matches(q,open,true);
        else if (!checkAdd.pending && parallel461.verified)
            immediateStep485=parallel461.matches(q,open,true);
    };
    const bool read = returned && !checkAdd.issue && H16_GUARD(after, "host16_read_chain_modulation_after_write") && store.ok;
    // What Cubase stores is the result: another depth than the one sent is reported, not called a failure. The old depth means that nothing happened.
    const bool unsent = returned && checkAdd.update == 1;   // connected, and the requested values were not sent: what Cubase made is the result, all three values
    const mc::Routing* kept = read && (q.hasDepth || unsent) ? storedRouting(q) : nullptr; if (kept && !kept->configRead) kept = nullptr;
    if (kept && x && unsent) {
        x->depth = kept->depth; x->polarity = kept->polarity; x->active = kept->active;
        goal = goal2 = mc::routingsToken(wanted, n, 0);
    }
    const bool showsSeed = read && checkAdd.update == 3 && checkAdd.createdToken &&
        mc::connectionToken(storedRouting(q)) == checkAdd.createdToken;
    if (kept && x && !showsSeed && kept->depth != q.depth && !(had && kept->depth == was)) {
        x->depth = kept->depth; if (!strcmp(op, "add_modulation_routing") && !q.hasPolarity) x->polarity = kept->polarity;
        goal = goal2 = mc::routingsToken(wanted, n, 0);
    }
    const bool sameProject = read && sameSignature(sig, readSignature());
    // Every comparison is scoped to both endpoints. An unrelated change is
    // evidence about the rest of the session, not a reason to undo or replay.
    const uint64_t oneGoal = mc::connectionToken(x);
    uint64_t altGoal = oneGoal;
    if (x && checkAdd.submitted && !q.hasPolarity) {
        auto other = *x; other.polarity = other.polarity ? 0 : 1; altGoal = mc::connectionToken(&other);
    }
    const uint64_t observedLink = read ? mc::connectionToken(storedRouting(q)) : 0;
    const bool applied = sameProject && !checkAdd.pending && !showsSeed && (store.token == goal || store.token == goal2);
    freshStep461=freshStep461 && sameProject && checkAdd.pending && !had && checkAdd.submitted &&
        hostResult==mcalls::kAllowed && !checkAdd.update && x && before==store.token;
    if (checkAdd.submitted) {
        joined = joined && checkAdd.joinedNode && ownStep.n && ownStep.node == checkAdd.joinedNode &&
            ownStep.channel == checkAdd.joinedChannel && isOwnTarget(q.target.device);
        // Keep the new channel step only for an observed, completed Add. This
        // neither marks the first Add joined nor issues a delayed completion ticket.
        const bool confirmed485 = immediateStep485 && applied && !had && kept && x &&
            hostResult == mcalls::kAllowed && (checkAdd.update == 0 || checkAdd.update == 3) &&
            observedLink && (observedLink == oneGoal || observedLink == altGoal);
        if (checkAdd.atConnect != 0 && !joined && !freshStep461 && !confirmed485) ownStep.n = 0;
    }
    const bool newPending = sameProject && checkAdd.pending && !had && checkAdd.submitted &&
        hostResult == mcalls::kAllowed && !checkAdd.update && x && before == store.token;
    fprintf(f, "\"ok\":%s,\"executed\":%s,\"submitted\":true,\"outcome\":\"%s\",\"error\":", jb(applied), returned ? "true" : "null", applied ? "applied" : "submitted_result_unconfirmed");
    js(f, applied ? nullptr : !returned ? "read_chain_guarded_fault_during_host_call" : checkAdd.issue ? checkAdd.issue : !read ? (store.why ? store.why : "routing_store_unreadable_after_the_call") : newPending ? "new_modulation_connection_not_observed" : "routings_after_the_call_are_not_the_requested_ones");
    fputs(",\"receipt\":{\"operation\":", f); js(f, op); fprintf(f, ",\"routings_token_before\":\"%016llx\",\"routings_token_after\":", before);
    if (read) fprintf(f, "\"%016llx\"", store.token); else fputs("null", f);
    if (read && !applied) {
        const char* publicationKind = !sameProject ? "project_changed" : store.token == before ? "before" : "other";
        fprintf(f,",\"immediate_store\":\"%s\"", publicationKind);
        // Only a completely read, unchanged publication in this project can be settled later.
        if (sameProject && store.token == before && !unsent) {
            fprintf(f,",\"root_before\":\"%llx\",\"routings_expected\":\"%016llx\",\"routings_alternate\":\"%016llx\"",
                    static_cast<unsigned long long>(g.activeRoot),goal,goal2);
        }
    }
    if (read) { const uint64_t now = mc::connectionToken(storedRouting(q)); if (now) fprintf(f, ",\"connection_after\":\"%016llx\"", static_cast<unsigned long long>(now)); else fputs(",\"connection_after\":\"none\"", f); }
    if (sameProject && !applied && !unsent && !checkAdd.issue) {
        if (showsSeed) fprintf(f,",\"visible_seed\":\"%016llx\",\"table_at_seed\":\"%016llx\"",
            static_cast<unsigned long long>(checkAdd.createdToken), static_cast<unsigned long long>(checkAdd.connectedTable));
        // Keep the full table witness. This compact witness is used only when
        // another row changed. The reader still checks both native places.
        if (!checkAdd.submitted || (!had && hostResult == mcalls::kAllowed)) {
            fprintf(f,",\"scope_root\":\"%llx\",\"scope_prior\":\"%016llx\",\"scope_expected\":\"%016llx\",\"scope_alternate\":\"%016llx\"",
                static_cast<unsigned long long>(g.activeRoot), static_cast<unsigned long long>(showsSeed ? checkAdd.createdToken : q.token),
                static_cast<unsigned long long>(oneGoal), static_cast<unsigned long long>(altGoal));
            if (observedLink == (showsSeed ? checkAdd.createdToken : q.token)) fputs(",\"target_still_prior\":true", f);
            else if (observedLink == oneGoal || observedLink == altGoal) fputs(",\"target_already_expected\":true", f);
        }
    }
    if (newPending) {
        fputs(",\"connection_absent_before\":true,\"awaiting_publication\":true", f);
        // Never borrow an existing manual step. The original tick, current
        // binding, connection token and open step must agree before Update.
        if (wr::requestIdNow && open > 0 && (checkAdd.atConnect == 0 || joined || freshStep461) && isOwnTarget(q.target.device) && liveSeen("set_modulation_routing")) {
            pendingAdd250 = {wr::requestIdNow, g.activeRoot, q};
            pendingAdd250.projectEpoch=state.scopeEpoch;
            pendingAdd250.grant=rung.usedCount;
            pendingAdd250.issued=nowMs();
            pendingAdd250.channel=ownStep.channel;
            pendingAdd250.step=ownStep.node;
            if (freshStep461) fputs(",\"new_target_step_with_stable_peers\":true",f);
            fprintf(f, ",\"finish_add\":\"%016llx\"", wr::requestIdNow);
        }
    }
    if (q.joins) fprintf(f, ",\"joined_open_step\":%s", jb(joined));
    if (q.finishAdd) fprintf(f, ",\"finishes_add\":\"%016llx\"", static_cast<unsigned long long>(q.finishAdd));
    if (kept) fprintf(f, ",\"depth_kept\":%.17g", kept->depth);
    if (!strcmp(op, "add_modulation_routing") && checkAdd.submitted && (checkAdd.update || !applied)) {   // which of the two calls was made; not needed: neither word on a confirmed add
        fprintf(f, ",\"connection_submitted\":true,\"update_sent\":%s", checkAdd.update == 2 && !returned ? "null" : jb(checkAdd.update >= 2));
        if (checkAdd.update < 2) { fputs(",\"update_not_sent_because\":", f); js(f, checkAdd.updateWhy ? checkAdd.updateWhy : checkAdd.issue ? checkAdd.issue : !returned ? "read_chain_guarded_fault_during_host_call" : "new_modulation_connection_not_observed"); }
    }
    if (hostResult >= 0) fprintf(f, ",\"host_result\":%d,\"host_result_meaning\":\"%s\"", hostResult, mcalls::resultMeaning(hostResult));
    // Cubase lists the step on its idle tick, after this reply: a step seen here would belong to an earlier edit
    fprintf(f, ",\"mixconsole_step\":\"%s\",\"open_modulation_steps\":%d", open > 0 ? "pending_until_cubase_closes_it" : "not_observed", open);
    fprintf(f, ",\"mixconsole_steps_added\":null,\"undo_with\":null},\"automatic_retry\":false,\"modulation_write_level\":%d,\"host_calls_this_request\":%llu,\"writes_performed\":1,\"project_touched\":true,\"host_verified_on_build\":false}",
            rung.level ? 1 : 0, state.hostCalls - calls);
}
static void opRefusedWrite(FILE* f, const char* op, size_t n) {
    char name[48] = {}; memcpy(name, op, n < 47 ? n : 47);
    const char* rest = op + n;
    if (!strcmp(name, "set_modulator_parameter")) {
        fputs("\"ok\":false,\"executed\":false,\"error\":\"route_is_the_plugin_parameter_rung\",\"route\":", f); js(f, kParamRoute);
        fputs(",\"submitted\":false,\"submit_count\":0,\"host_calls_this_request\":0,\"writes_performed\":0}", f);
        return;
    }
    const mp::ModWriteRow* w = row(op, n);
    const bool routing = strstr(name, "routing") != nullptr;
    if (routing) {
        const mc::WriteRequest q = mc::parseWrite(rest);
        if (const char* why = mc::requireWrite(name, q)) { fputs("\"ok\":false,\"executed\":false,\"submitted\":false,\"error\":", f); js(f, why); fputs(",\"submit_count\":0,\"host_calls_this_request\":0,\"writes_performed\":0}", f); return; }
        if (w && liveSeen(w->op)) return opRoutingWrite(f, w->op, q);
    }
    // R19-I: only a record makes a routing row callable. A modulator is loaded and removed by insert_plugin_suppress_editor_window and
    // clear_scoped_plugin_slot with section=Modulators; these two older names stay refused.
    fputs("\"ok\":false,\"executed\":false,\"error\":", f);
    js(f, !routing ? "modulator_load_route_not_available_on_16" : "modulation_write_needs_a_recorded_live_observation");
    fprintf(f, ",\"call_code_written\":%s,\"op\":", jb(routing)); js(f, name);
    if (w) {
        fputs(",\"route\":", f); js(f, w->route); fputs(",\"tier\":", f); js(f, w->tier); fputs(",\"reason\":", f); js(f, w->reason);
        fputs(",\"settling_observation\":", f); js(f, w->observation);
    }
    fprintf(f, ",\"submitted\":false,\"submit_count\":0,\"modulation_write_level\":%d,\"host_calls_this_request\":0,\"writes_performed\":0}", rung.level ? 1 : 0);
}

static constexpr const char* kModOps[] = {"inspect_track_modulators", "inspect_modulation_routings", "inspect_modulation_write_targets",
                                          "set_modulation_write_level", "set_modulation_routing", "add_modulation_routing",
                                          "remove_modulation_routing", "set_modulation_routing_active", "add_track_modulator",
                                          "remove_track_modulator", "set_modulator_parameter", "set_modulation_step_wait"};
}  // namespace md

static bool modOwns(const char* op, size_t n) {
    for (const char* name : md::kModOps) if (strlen(name) == n && !memcmp(name, op, n)) return true;
    return false;
}
static void modDispatch(FILE* f, const char* op, size_t n) {
    using namespace md;
    auto is = [&](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    if (is("inspect_track_modulators")) return opTrackModulators(f, op);
    if (is("inspect_modulation_routings")) return opRoutings(f, op);
    if (is("inspect_modulation_write_targets")) return opWriteTargets(f, op);
    if (is("set_modulation_write_level")) return opWriteLevel(f, op);
    if (is("set_modulation_step_wait")) return opStepWait(f, op);
    return opRefusedWrite(f, op, n);
}
