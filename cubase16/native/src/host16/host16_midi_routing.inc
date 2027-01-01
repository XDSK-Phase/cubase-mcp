// R20-H §§3–4. All references below originate from the active root and linked
// lists. track_ref is a comparison key, never an address supplied to a read.
// Output port follows PMidiChannel +0x3120. +0x2550 belongs to 15 only.
namespace p4 {
struct MidiPeer {
    uintptr_t ref = 0, vt = 0, owner = 0, instrument = 0, slot = 0;
    uint32_t flags = 0;
    int32_t counter = 0, bus = -1, channels = 0, insert = -1;   // insert: the insert slot of an effect that takes MIDI
    unsigned serial = 0;
    bool named = false, hasCounter = false, external = false;
    Label name, mixerName;
    std::string insertName;
    uintptr_t insertController = 0;
    // Presentation only. Neither of these members is an address, a token or a write precondition.
    std::string modLabel482;
    char modClass482[33]{};
    bool mod461 = false; // same local slot number, distinct folder
    // The optional join names only a positively identified project instrument.
    // A missing or ambiguous registration leaves the original port intact.
    uintptr_t formalTrack = 0, formalData = 0;
    std::wstring formalName;
    bool operator==(const MidiPeer& b) const {
        return ref == b.ref && vt == b.vt && owner == b.owner && instrument == b.instrument && slot == b.slot &&
            flags == b.flags && counter == b.counter && insert == b.insert && bus == b.bus && channels == b.channels && serial == b.serial &&
            mod461 == b.mod461 && insertController == b.insertController && insertName == b.insertName &&
            formalTrack == b.formalTrack && formalData == b.formalData && formalName == b.formalName &&
            named == b.named && hasCounter == b.hasCounter && external == b.external && name == b.name && mixerName == b.mixerName;
    }
};
struct MidiPort {
    MidiPeer self;
    std::vector<MidiPeer> peers;
    bool operator==(const MidiPort& b) const { return self == b.self && peers == b.peers; }
};
enum class MidiView { IO, Connections, MME, Instruments, BoundInstruments };
// Where the walk to the current output stopped, and what was there. 15 names every link and serves the rest of the reply
// (midi-track-routing-read-core.hpp, capture and port); the reasons below are its own texts.
struct MidiLink {
    const char* why = nullptr; const char* step = nullptr;
    uintptr_t at = 0, object = 0, vt = 0, expected = 0;   // at: the field that holds the pointer
    char cls[96] = {};
    bool operator==(const MidiLink& b) const {
        auto same = [](const char* a, const char* z){ return a == z || (a && z && !strcmp(a, z)); };
        return same(why, b.why) && same(step, b.step) && at == b.at && object == b.object && vt == b.vt && expected == b.expected && !strcmp(cls, b.cls);
    }
};
struct MidiFrame {
    uintptr_t primary = 0, data = 0, playback = 0, holder = 0, mixer = 0, deviceRoot = 0;
    int32_t channel = -2;
    MidiPort input, output;
    std::vector<MidiPeer> sources, dest;
    std::vector<uintptr_t> topology;
    std::vector<std::pair<uintptr_t,const char*>> audioCandidates;
    std::vector<uintptr_t> registeredCandidates;   // same walk, nested tracks included
    const char* sourcesError = nullptr;
    const char* destError = nullptr;
    MidiLink outputLink;   // why == nullptr: the output was read completely
    unsigned instrumentChannels = 0, emptySlots = 0, skippedSlots = 0;
    bool insertsKnown = false, modWalk461 = false;
    unsigned modSeen461 = 0, modGaps461 = 0;
    // A positively contested port is different from an ordinary external connection.
    std::vector<uintptr_t> modConflict461;
    bool conflicts461(uintptr_t ref) const {
        return std::find(modConflict461.begin(),modConflict461.end(),ref)!=modConflict461.end();
    }
    bool operator==(const MidiFrame& b) const {
        auto same = [](const char* a, const char* z){ return a == z || (a && z && !strcmp(a, z)); };
        return primary == b.primary && data == b.data && playback == b.playback && holder == b.holder && mixer == b.mixer &&
            deviceRoot == b.deviceRoot && channel == b.channel && input == b.input && output == b.output &&
            outputLink == b.outputLink && sources == b.sources && dest == b.dest && topology == b.topology && same(sourcesError, b.sourcesError) &&
            modConflict461 == b.modConflict461 && modWalk461 == b.modWalk461 && modSeen461 == b.modSeen461 && modGaps461 == b.modGaps461 &&
            same(destError, b.destError) && insertsKnown == b.insertsKnown && instrumentChannels == b.instrumentChannels && emptySlots == b.emptySlots && skippedSlots == b.skippedSlots;
    }
};
// The same class, RTTI and list-owner checks as tr::walk. Skip element lists so
// that a track's I/O is independent of the event count in a large project.
static const char* findMidiTrack(const Request& q, MidiFrame& frame, bool withInstruments = false) {
    namespace tp = tr::tp;
    tr::verdictCount = 0; tr::identityMismatch = false; tr::identityWhy = nullptr;
    if (!tr::pinsOk()) { mx::setMismatch(tr::pinFailure); return tr::pinFailure; }
    if (q.root < cg::kRootInPrimary) return "invalid_project_root";
    const auto primary = q.root - cg::kRootInPrimary;
    if (!object(primary) || !tr::vtIs(primary, 0, 0x4471c40, ".?AVMRoot@Steinberg@@", 0)) return "root_primary_not_a_validated_MRoot";
    uintptr_t rootList = 0;
    if (!rdv(primary + tp::kContainer, rootList)) return "track_list_unreadable";
    struct Queue { uintptr_t list; unsigned depth; };
    std::vector<Queue> pending{{rootList, 0}};
    unsigned count = 0;
    memset(tr::visited, 0, sizeof(tr::visited));
    while (!pending.empty()) {
        const auto job = pending.back(); pending.pop_back();
        const auto list = job.list;
        if (!object(list) || !tr::vtIs(list, 0, tp::kTrackListVt, tp::kTrackListClass, 0) ||
            !tr::visit(list) || job.depth > tr::kMaxDepth) return "invalid_or_repeated_track_list";
        uintptr_t node = 0, last = 0, prev = 0;
        if (!rdv(list + tp::kListFirst, node) || !rdv(list + tp::kListLast, last) || !node != !last) return "track_list_links_invalid";
        frame.topology.push_back(list);
        unsigned inList = 0;
        while (node) {
            if (++inList > tr::kMaxPerList || ++count >= tr::kMaxNodes || !object(node) || !tr::visit(node))
                return "track_tree_exceeds_bound_or_repeated_identity";
            tr::LinkHead link{};
            if (!rd(node, &link, sizeof(link)) || link.owner != list || link.prev != prev ||
                ((node == last) != !link.next)) return "track_list_owner_or_links_changed";
            const int cls = tr::trackClassOf(node, link.vt);
            if (cls == -2 || tr::identityMismatch) return "track_type_unverified";
            frame.topology.push_back(node); frame.topology.push_back(link.vt);
            if (withInstruments && cls >= 0 && !strcmp(tp::kTrackClasses[cls].rtti, ".?AVMInstrumentTrackEvent@Steinberg@@"))
                frame.registeredCandidates.push_back(node);
            else if (withInstruments && cls >= 0) {
                const auto* eventName=tp::kTrackClasses[cls].rtti;
                if (!strcmp(eventName,".?AVMAudioTrackEvent@Steinberg@@") || !strcmp(eventName,".?AVMDeviceTrackEvent@Steinberg@@"))
                    frame.audioCandidates.emplace_back(node,eventName);
            }
            if (node + tp::kGeneric == q.track) {
                if (frame.primary || cls < 0 || link.vt != state.base + 0x425d0b8) return "ordinary_MIDI_track_required";
                frame.primary = node;
            }
            if (cls >= 0 && tp::kTrackClasses[cls].kids == tp::Kids::TrackList) {
                uintptr_t nested = 0;
                if (!rdv(node + tp::kContainer, nested) || !nested) return "folder_track_list_unavailable";
                pending.push_back({nested, job.depth + 1});
            }
            prev = node; node = link.next;
        }
    }
    return frame.primary ? nullptr : "track_ref_not_in_active_project_tree";
}
static bool collection(uintptr_t at, unsigned bound, std::vector<uintptr_t>& refs,
                       std::vector<uintptr_t>* conflicts461=nullptr) {
    int32_t count = 0, capacity = 0; uintptr_t items = 0;
    if (!vtIs(at, 0x4825ab8) || !rdv(at + 0x10, capacity) || !rdv(at + 0x1c, count) || count < 0 ||
        capacity < count || static_cast<unsigned>(count) > bound || !rdv(at + 0x20, items) ||
        (count && (!object(items) || items > UINTPTR_MAX - 8ull * bound))) return false;
    refs.resize(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        uintptr_t ref = 0;
        if (!rdv(items + 8ull * i, ref) || !object(ref)) return false;
        refs[i] = ref;
    }
    auto sorted = refs;
    std::sort(sorted.begin(), sorted.end());
    int32_t countNow = 0; uintptr_t itemsNow = 0;
    if (!rdv(at + 0x1c, countNow) || count!=countNow || !rdv(at + 0x20, itemsNow) || items!=itemsNow) return false;
    const auto dup=std::adjacent_find(sorted.begin(),sorted.end());
    if (dup==sorted.end()) return true;
    if (conflicts461)
        for (size_t i=1; i<sorted.size(); ++i)
            if (sorted[i-1]==sorted[i]) conflicts461->push_back(sorted[i]);
    return false;
}
static const char* midiClass(uintptr_t vt) {
    switch (vt - state.base) {
    case 0x43e47a0: return "PMidiInput";
    case 0x43832d0: return "PMidiOutput";
    case 0x43fb4f8: return "PCollectPort";
    case 0x45d1520: return "PMmeMidiOutSocket";
    case 0x4375cc8: return "VstMidiInput";
    default: return nullptr;
    }
}
static bool peer(uintptr_t ref, MidiPeer& destData) {
    destData.ref = ref;
    if (!object(ref) || !rdv(ref, destData.vt) || !vtableAddressOk(destData.vt)) return false;
    // Unmapped connections retain their reference and class diagnostics only.
    // The generic port header is admitted only with the common array profile.
    const auto v = destData.vt - state.base;
    const bool shared = slotIs(v, 44, 0x29aee90) && slotIs(v, 45, 0x29af2b0);
    if (!shared && !midiClass(destData.vt)) return true;
    if (!rdv(ref + 0x18, destData.owner) || !rdv(ref + 0x48, destData.flags)) return false;
    if (slotIs(v, 31, 0x1dc84c0)) destData.named = labelAt(ref + 0x50, destData.name);
    if (v == 0x45d1520) destData.hasCounter = rdv(ref + 0x160, destData.counter);
    if (v == 0x4375cc8 && (!rdv(ref + 0x1c8, destData.bus) || !rdv(ref + 0x1cc, destData.channels) ||
                           destData.bus < 0 || destData.channels < 0)) return false;
    return true;
}
static const char* port(uintptr_t ref, MidiPort& result) {   // 15: any port class with the two connection accessors
    uintptr_t vt = 0;
    if (!object(ref) || !rdv(ref, vt) || !vtableAddressOk(vt)) return "port_header_unreadable";
    const uintptr_t kind = vt - state.base;
    if (!slotIs(kind, 44, 0x29aee90) || !slotIs(kind, 45, 0x29af2b0)) return "PPortValue_connection_graph_profile_unknown";
    if (!peer(ref, result.self)) return "port_header_unreadable";
    std::vector<uintptr_t> peers;
    if (!collection(ref + 0x20, 64, peers)) return "native_connection_array_unavailable_or_bounded64_exceeded";
    for (const auto id : peers) {
        MidiPeer p;
        if (!peer(id, p)) return "connected_port_header_unavailable";
        result.peers.push_back(std::move(p));
    }
    return nullptr;
}
static void outputChain(MidiFrame& m) {
    MidiLink& l = m.outputLink; l = {};
    auto follow = [&](const char* step, uintptr_t at, uintptr_t expected, uintptr_t& to) {   // false: unreadable or no object there
        l.step = step; l.at = at; l.expected = expected; l.object = l.vt = 0; l.cls[0] = 0;
        if (!rdv(at, to)) return false;
        l.object = to;
        if (!object(to) || !rdv(to, l.vt)) return false;
        if (vtableAddressOk(l.vt)) { const auto id = rc::rttiOfVtable(state.report.image, l.vt, Reader{}); if (id.ok) snprintf(l.cls, sizeof(l.cls), "%s", id.name); }
        return true;
    };
    uintptr_t output = 0;
    if (!follow("playback", m.data + 0xc8, 0x4276f70, m.playback) || l.vt != state.base + l.expected) { l.why = "PMidiChannel_playback_role_unavailable_not_Mixer"; return; }
    if (!follow("output_binding", m.playback + 0x3120, 0, m.holder)) { l.why = "MIDI_output_playback_binding_not_initialized"; return; }
    if (!follow("output_port", m.holder + 0xa8, 0x43fb4f8, output)) { l.why = "formal_MIDI_output_route_port_not_initialized"; return; }
    if ((l.why = port(output, m.output)) != nullptr) { m.output = {}; return; }
    l = {};
}
static const char* deviceRows(MidiFrame& frame, bool outputs) {
    uintptr_t children = 0; std::vector<uintptr_t> devices;
    if (!rdv(frame.mixer + 0x30, frame.deviceRoot) || !vtIs(frame.deviceRoot, 0x41acfd8) ||
        !rdv(frame.deviceRoot + 0x38, children) || (children && !collection(children, 4096, devices))) return "MIDI_device_directory_unavailable";
    auto& catalog = outputs ? frame.dest : frame.sources;
    unsigned windows = 0;
    for (const auto device : devices) {
        uintptr_t vt = 0, parent = 0;
        if (!rdv(device, vt) || !rdv(device + 0x30, parent) || parent != frame.deviceRoot) return "MIDI_device_directory_owner_changed";
        if (vt != state.base + 0x45d0c28 && (outputs || (vt != state.base + 0x4424348 && vt != state.base + 0x423f098))) continue;
        if (outputs) ++windows;
        std::vector<uintptr_t> ids;
        if (!collection(device + (outputs ? 0x270 : 0x298), 1024, ids)) return "MIDI_port_directory_incomplete";
        for (const auto ref : ids) {
            MidiPeer p;
            if (catalog.size() >= 1024 || !peer(ref, p) || p.owner != device ||
                (outputs && p.vt != state.base + 0x45d1520)) return "MIDI_catalog_port_identity_unavailable";
            for (const auto& prior : catalog) if (prior.ref == p.ref) return "duplicate_MIDI_port_reference";
            catalog.push_back(std::move(p));
        }
    }
    if (outputs && windows != 1) return windows ? "multiple_MME_device_owners" : "MME_device_unavailable";
    return nullptr;
}
// First prove the unique track->channel registration, including the existing
// lane-owner check. Name decoding is optional, never an identity test. Only
// the already attached instrument slots and their live MIDI input peers are used.
struct RegisteredInstrument {
    uintptr_t channel, node, data; bool usable;
    const char* eventName = ".?AVMInstrumentTrackEvent@Steinberg@@";
};
static void attachInstruments(MidiFrame& frame, std::vector<RegisteredInstrument>& seen);
static void bindInstruments(MidiFrame& frame, const mx::MixRoot& root, uintptr_t primary) {
    if (frame.dest.empty()) return;
    std::vector<uintptr_t> fxChannels;
    for (const auto& port:frame.dest) if (port.insert>=0) fxChannels.push_back(port.instrument);
    if ((frame.registeredCandidates.empty() && (fxChannels.empty() || frame.audioCandidates.empty())) || mx::ownerPins()) return;
    static mx::OwnerIndex table;
    table.prepare(root);
    std::vector<RegisteredInstrument> seen;
    seen.reserve(frame.registeredCandidates.size());
    for (const auto track : frame.registeredCandidates) {
        mx::MixJoin j{};
        const bool registered = mx::observedOwner(track,root,j,&table);
        if (!j.primary) continue;
        // Keep even a contested claim in the reverse index; never let a
        // conflicting second owner turn the first one into a unique match.
        const bool ok = registered && !j.error && j.provenField && j.matches == 1 && !strcmp(j.kind,"Synth") &&
            !mx::ownerResult(mx::ownerCheck(j,root,primary,false,&table));
        if (mx::mismatch) return;
        seen.push_back({j.primary, track, j.data, ok});
    }
    // Reuse both the track walk and the owner index. Only actual holders of
    // a MIDI-capable insert need their registered lane owner checked.
    if (!fxChannels.empty()) {
        std::sort(fxChannels.begin(),fxChannels.end());
        for (const auto& row:frame.audioCandidates) {
            mx::MixJoin j{};
            const bool registered=mx::observedOwner(row.first,root,j,&table);
            if (!j.primary || !std::binary_search(fxChannels.begin(),fxChannels.end(),j.primary)) continue;
            const bool ok=registered && !j.error && j.provenField && j.matches==1 &&
                !mx::ownerResult(mx::ownerCheck(j,root,primary,false,&table));
            if (mx::mismatch) return;
            seen.push_back({j.primary,row.first,j.data,ok,row.second});
        }
    }
    attachInstruments(frame, seen);
}
static void attachInstruments(MidiFrame& frame, std::vector<RegisteredInstrument>& seen) {
    std::sort(seen.begin(),seen.end(),[](const RegisteredInstrument& a,const RegisteredInstrument& b){return a.channel<b.channel;});
    for (auto& peer : frame.dest) {
        const auto it = std::lower_bound(seen.begin(),seen.end(),peer.instrument,
            [](const RegisteredInstrument& a,uintptr_t ch){return a.channel<ch;});
        if (it==seen.end() || it->channel!=peer.instrument || !it->usable || !it->node || !it->data ||
            (it+1!=seen.end() && (it+1)->channel==peer.instrument)) continue;
        peer.formalTrack=it->node+tr::tp::kGeneric;
        peer.formalData=it->data;
        NameRead name;
        if (readTrackName(it->node,it->eventName,name) && !name.truncated &&
            (!name.wide || std::char_traits<wchar_t>::length(name.text)==name.length)) peer.formalName=name.text;
        if (name.identity) { mx::setMismatch(name.why); return; }
    }
}
static const char* instruments(MidiFrame& frame, const mx::MixRoot*& observed) {
    static mx::MixRoot root;
    if (const char* e = mixerRoot(root)) return e;
    if (frame.mixer != root.mixer || !slotIs(0x42776a0, 158, 0x1a45d20) || !slotIs(0x41b1758, 117, 0x16319e0))
        return "instrument_channel_and_slot_profile_unavailable";
    for (unsigned i = 0; i < root.ch.count; ++i) {
        const auto ch = mx::childAt(root.ch, i);
        if (!ch) return "instrument_channel_list_changed";
        if (!vtIs(ch, 0x42776a0)) continue;
        ++frame.instrumentChannels;
        uintptr_t slot = 0, device = 0;
        unsigned char dying = 0;
        if (mx::classOf(ch) < 0 || channelClassOf(ch) < 0 || !rdv(ch + mf::kChannelDying, dying) ||
            (dying & mf::kChannelDyingBit) || !rdv(ch + 0x1708, slot) || !vtIs(slot, 0x41b1758) || !rdv(slot + 0x260, device)) {
            ++frame.skippedSlots; continue;
        }
        frame.topology.push_back(ch); frame.topology.push_back(slot); frame.topology.push_back(device);
        if (!device) { ++frame.emptySlots; continue; }
        if (!vtIs(device, mf::kInternalEffectVt0) || mx::classOf(device) < 0) { ++frame.skippedSlots; continue; }
        std::vector<uintptr_t> refs;
        if (!collection(device + 0x270, 1024, refs)) { ++frame.skippedSlots; continue; }
        const auto serial = mx::serialFor(ch);
        for (const auto ref : refs) {
            MidiPeer p;
            if (!serial || frame.dest.size() >= 1024 || !vtIs(ref, 0x4375cc8) || !peer(ref, p) || p.owner != device) {
                ++frame.skippedSlots; continue;
            }
            for (const auto& prior : frame.dest) if (prior.ref == p.ref) return "duplicate_instrument_MIDI_port";
            p.serial = serial; p.instrument = ch; p.slot = slot;
            labelAt(ch + mx::hm::kName, p.mixerName);
            frame.dest.push_back(std::move(p));
        }
    }
    observed=&root;
    return frame.skippedSlots ? "instrument_slot_or_input_unverified" : nullptr;
}
// The MIDI inputs of insert effects. Other slot, device and port classes are passed over, an unreadable one leaves the group out (15: vst-insert-event-inputs.hpp:18-55).
// The same VstMidiInput collection and owner test as insertInputs. Only the folder and slot role differ.
// Keep ordinary insert and instrument catalogs usable when a modulator is absent or unreadable.
using ModFolders461 = std::vector<std::pair<uintptr_t,uintptr_t>>;
static void modulatorInputs461(MidiFrame& frame, const ModFolders461& folders, bool labels) {
    frame.modWalk461=true;
    std::vector<uintptr_t> disputed;
    for (const auto& entry:folders) {
        const auto ch=entry.first,folder=entry.second;
        const auto slots=mx::kids(folder);
        if (!slots.ok) { ++frame.modGaps461; continue; }
        for (unsigned k=0; k<slots.count; ++k) {
            if (k>=static_cast<unsigned>(::host16_slot_kind::kModulatorSlots)) { ++frame.modGaps461; break; }
            const auto slot=mx::childAt(slots,k);
            uintptr_t device=0;
            uint32_t mode=0, category=0;
            if (!slot || !vtIs(slot,mf::kPluginSlotVt0) || !rdv(slot+mf::kSlotMode,mode) ||
                !rdv(slot+::host16_slot_kind::kCategoryInSlot,category) ||
                !::host16_slot_kind::modulator(mode,category) || !rdv(slot+mf::kSlotEffect,device)) {
                ++frame.modGaps461; continue;
            }
            if (!device) continue;
            const auto children=mx::kids(slot);
            if (!children.ok || children.count!=1 || mx::childAt(children,0)!=device) {
                ++frame.modGaps461; continue;
            }
            ++frame.modSeen461;
            std::vector<uintptr_t> refs;
            if (!vtIs(device,mf::kInternalEffectVt0) || !collection(device+0x270,1024,refs,&frame.modConflict461)) {
                ++frame.modGaps461; continue;
            }
            if (refs.empty()) continue;
            Target t{}; t.channel=ch; t.slotNode=slot; t.effect=device;
            SlotIdentity identity{};
            if (readSlotIdentity(t,false,identity) || identity.channel!=ch || identity.slot!=slot ||
                identity.node!=device || identity.hardware || !identity.controller || !identity.cid.present()) {
                ++frame.modGaps461; continue;
            }
            const auto serial=mx::serialFor(ch);
            std::string display482;
            if (labels && serial) md::modulatorLabel482(device,display482);
            for (const auto ref:refs) {
                MidiPeer p;
                if (!vtIs(ref,0x4375cc8)) continue; // same exclusion as insertInputs
                if (!serial || !peer(ref,p) || p.owner!=device) {
                    if (p.owner && p.owner!=device) frame.modConflict461.push_back(ref);
                    disputed.push_back(device);
                    ++frame.modGaps461; continue;
                }
                // Neither a duplicate port nor a device reached via two slots authorizes an assignment.
                bool duplicate=false;
                for (const auto& prev:frame.dest) {
                    if (prev.ref==ref || (prev.owner==device &&
                         (!prev.mod461 || prev.instrument!=ch || prev.slot!=slot || prev.insert!=static_cast<int32_t>(k)))) {
                        frame.modConflict461.push_back(ref);
                        frame.modConflict461.push_back(prev.ref);
                        if (prev.owner==device && (!prev.mod461 || prev.instrument!=ch ||
                                prev.slot!=slot || prev.insert!=static_cast<int32_t>(k))) {
                            for (const auto& link:frame.output.peers)
                                if (link.owner==device) frame.modConflict461.push_back(link.ref);
                        }
                        disputed.push_back(prev.owner);
                        duplicate=true;
                        break;
                    }
                }
                if (duplicate || frame.dest.size()>=1024) {
                    disputed.push_back(device);
                    ++frame.modGaps461; continue;
                }
                p.mod461=true; p.serial=serial; p.instrument=ch; p.slot=slot;
                p.insert=static_cast<int32_t>(k); p.insertController=identity.controller;
                if (labels) { identity.cid.print(p.modClass482); p.modLabel482=display482; }
                labelAt(ch+mx::hm::kName,p.mixerName);
                frame.dest.push_back(std::move(p));
            }
        }
    }
    if (!disputed.empty() || !frame.modConflict461.empty()) {
        frame.dest.erase(std::remove_if(frame.dest.begin(),frame.dest.end(),[&](const MidiPeer& p) {
            return frame.conflicts461(p.ref) || std::find(disputed.begin(),disputed.end(),p.owner)!=disputed.end();
        }),frame.dest.end());
    }
    for (const auto& p:frame.dest) if (p.mod461) frame.topology.push_back(p.owner);
}

static bool insertInputs(MidiFrame& frame,bool labels) {
    ModFolders461 folders;
    static mx::MixRoot root;
    if (mixerRoot(root) || frame.mixer != root.mixer) return false;
    const size_t before = frame.dest.size(), links = frame.topology.size();
    auto drop = [&] { frame.dest.resize(before); frame.topology.resize(links); return false; };
    for (unsigned i = 0; i < root.ch.count; ++i) {
        const auto ch = mx::childAt(root.ch, i);
        if (!ch) return drop();
        if (mx::classOf(ch) < 0) continue;
        const auto rows = mx::kids(ch); uintptr_t folder = 0;
        if (!rows.ok) return drop();
        uintptr_t modFolder=0;
        bool complete=true;
        for (unsigned k=0;k<rows.count;++k) {
            const auto x=mx::childAt(rows,k);
            if (!x) { complete=false; continue; }
            if (mx::classOf(x)<0) continue;
            static mx::MixName name;
            if (!mx::readName(x,name)) { ++frame.modGaps461; continue; }
            if (!folder && !strcmp(name.text,"Inserts")) folder=x;
            if (!strcmp(name.text,"Modulators")) {
                if (modFolder) complete=false;
                modFolder=x;
            }
        }
        if (!complete) ++frame.modGaps461;
        else if (modFolder) folders.emplace_back(ch,modFolder);
        if (!folder) continue;
        const auto slots = mx::kids(folder);
        if (!slots.ok) return drop();
        for (unsigned k = 0; k < slots.count; ++k) {
            const auto slot = mx::childAt(slots, k); uintptr_t device = 0; std::vector<uintptr_t> refs;
            if (!slot) return drop();
            if (!vtIs(slot, mf::kPluginSlotVt0)) continue;
            if (!rdv(slot + mf::kSlotEffect, device)) return drop();
            if (!device || !vtIs(device, mf::kInternalEffectVt0)) continue;
            if (!collection(device + 0x270, 1024, refs)) return drop();
            const auto serial = refs.empty() ? 0 : mx::serialFor(ch);
            // Same device getter, CID and memory-only controller observation
            // as inspect_insert_slot_controls. Never call a plug-in for names.
            Label label;
            uintptr_t ctrl=0;
            if (labels && serial && !refs.empty()) {
                Target t{}; t.channel=ch; t.slotNode=slot; t.effect=device;
                SlotIdentity id{};
                if (!readSlotIdentity(t,false,id) && id.node==device && id.slot==slot && id.channel==ch &&
                    !id.hardware && id.controller && id.cid.present()) ctrl=id.controller;
                labelAt(device+mx::hm::kName,label);
            }
            for (const auto ref : refs) {
                MidiPeer p;
                if (!vtIs(ref, 0x4375cc8)) continue;
                if (!serial || !peer(ref, p) || p.owner != device) return drop();
                for (const auto& prior : frame.dest) if (prior.ref == p.ref) return drop();
                p.serial = serial; p.instrument = ch; p.slot = slot; p.insert = static_cast<int32_t>(k);
                labelAt(ch + mx::hm::kName, p.mixerName);
                if (label.ok) p.insertName=label.text;
                p.insertController=ctrl;
                frame.topology.push_back(device); frame.dest.push_back(std::move(p));
            }
        }
    }
    modulatorInputs461(frame,folders,labels);
    return true;
}
static const char* captureMidi(const Request& q, MidiView view, MidiFrame& m) {
    const bool bind = view == MidiView::BoundInstruments;
    const char* why = findMidiTrack(q, m, bind);
    if (tr::identityMismatch) { mx::setMismatch(tr::identityWhy); return "MIDI_track_class_changed"; }
    if (why) return why;
    uintptr_t input = 0;
    if (!rdv(m.primary + tr::tp::kData, m.data) || !vtIs(m.data, 0x43dcb38) ||
        !rdv(m.data + 0x43c, m.channel) || m.channel < -1 || m.channel > 15) return "MIDI_track_data_or_output_channel_unavailable";
    if (!rdv(m.data + 0x280, input) || !vtIs(input, 0x43e47a0) || !slotIs(0x43e47a0, 31, 0x1dc84c0) || port(input, m.input)) return "MIDI_input_graph_unavailable";
    outputChain(m);   // reported in the reply; the input, the channel and the port lists do not depend on it
    if (view == MidiView::Connections) return nullptr;
    if (!rdv(state.base + 0x5943ad0, m.mixer) || !vtIs(m.mixer, 0x456dcd0)) {
        m.sourcesError = m.destError = "MIDI_device_mixer_unavailable";
    } else {
        m.sourcesError = deviceRows(m, false);
        if (view == MidiView::MME) m.destError = deviceRows(m, true);
        if (view == MidiView::Instruments || bind) {
            const mx::MixRoot* observed=nullptr;
            m.destError=instruments(m,observed);
            if (bind && mx::mismatch) return "instrument_registration_identity_changed";
            m.insertsKnown=insertInputs(m,bind);
            if (bind && observed) bindInstruments(m,*observed,q.root-cg::kRootInPrimary);
            if (bind && mx::mismatch) return "instrument_registration_identity_changed";
        }
    }
    for (const auto& c : m.input.peers) {
        if (std::none_of(m.sources.begin(), m.sources.end(), [&](const MidiPeer& p){ return p.ref == c.ref; })) {
            m.sources.push_back(c); m.sources.back().external = true;
        }
    }
    return nullptr;
}
static void emitPeer(FILE* f, const MidiPeer& p) {
    fprintf(f, "{\"port_ref\":\"%llx\",\"native_vtable_rva\":\"%llx\",\"owner_ref\":",
        static_cast<unsigned long long>(p.ref), static_cast<unsigned long long>(p.vt - state.base));
    if (p.owner) fprintf(f, "\"%llx\",\"flags_hex\":\"%08x\"", static_cast<unsigned long long>(p.owner), p.flags);
    else fputs("null,\"flags_hex\":null", f);
    fputs(",\"source_proven_class\":", f); js(f, midiClass(p.vt));
    fprintf(f, ",\"native_stored_name\":{\"storage_complete\":%s,\"label_decoded\":%s,\"wide_code_units\":%s,"
        "\"native_string_flags_hex\":\"%08x\",\"raw_code_units_hex\":\"", jb(p.name.stored), jb(p.name.ok),
        jb((p.name.header & 0x40000000u) != 0), p.name.header);
    for (unsigned char b : p.name.raw) fprintf(f, "%02x", static_cast<unsigned>(b));
    fputs("\",\"label\":", f); jsonName(f, p.name.text, p.name.ok);
    fputs(",\"error\":", f); js(f, p.name.ok ? nullptr : "native_port_name_unavailable_or_encoding_unknown");
    fputs("},\"native_cached_MME_enumeration_counter\":", f);
    if (p.hasCounter) fprintf(f, "%d", p.counter); else fputs("null", f);
    fprintf(f, ",\"counter_is_current_WinMM_ordinal_or_persistent_identity\":false,\"connected_outside_directory\":%s", jb(p.external));
    if (p.bus >= 0) fprintf(f, ",\"native_input_bus_index\":%d,\"native_input_channel_count\":%d", p.bus, p.channels);
    fputc('}', f);
}
static void emitPort(FILE* f, const MidiPort& p) {
    fprintf(f, "{\"complete\":true,\"connection_count\":%zu,\"port\":", p.peers.size()); emitPeer(f, p.self);
    fputs(",\"connections\":[", f);
    size_t i = 0;
    for (const auto& dest : p.peers) { if (i++) fputc(',', f); emitPeer(f, dest); }
    fputs("],\"error\":null}", f);
}
static void emitOutput(FILE* f, const MidiFrame& m) {
    const MidiLink& l = m.outputLink;
    if (!l.why) return emitPort(f, m.output);
    auto token = [&](const char* name, uintptr_t v) {
        if (v) fprintf(f, ",\"%s\":\"%llx\"", name, static_cast<unsigned long long>(v)); else fprintf(f, ",\"%s\":null", name);
    };
    fputs("{\"complete\":false,\"connection_count\":null,\"port\":null,\"connections\":null,\"error\":", f); js(f, l.why);
    fputs(",\"stopped_at\":{\"step\":", f); js(f, l.step);
    token("pointer_field", l.at); token("object", l.object);
    token("vtable_rva", l.vt >= state.base ? l.vt - state.base : 0); fputs(",\"class\":", f); js(f, l.cls[0] ? l.cls : nullptr);
    token("expected_vtable_rva", l.expected); fputs("}}", f);
}
static uint64_t catalogDigest(const Request& q, MidiView view, const MidiFrame& m) {
    // This is an observation digest, not one of the 15 retained instance tokens.
    Hash h; h.add(q.root); h.add(q.track); h.add(view); h.add(m.data); h.add(m.playback); h.add(m.channel);
    auto hashPeer = [&](const MidiPeer& p) {
        h.add(p.ref); h.add(p.vt); h.add(p.owner); h.add(p.flags); h.add(p.bus); h.add(p.channels); h.add(p.instrument);
        if (p.mod461) { h.add(p.mod461); h.add(p.insert); h.add(p.insertController); }
        if (view == MidiView::BoundInstruments) {
            if (p.insert>=0) { h.add(p.insertController); h.str(p.insertName); }
            h.add(p.formalTrack); h.add(p.formalData); h.add(p.formalName.size());
            h.bytes(p.formalName.data(),p.formalName.size()*sizeof(wchar_t));
        }
        h.add(p.slot); h.add(p.serial); h.add(p.external); h.add(p.counter); h.add(p.name.header); h.add(p.name.stored); h.str(p.name.raw); h.str(p.mixerName.raw);
    };
    hashPeer(m.input.self); hashPeer(m.output.self);
    if (m.outputLink.why) { h.str(m.outputLink.why); h.add(m.outputLink.object); h.add(m.outputLink.vt); }
    h.add(m.input.peers.size()); h.add(m.output.peers.size()); h.add(m.sources.size()); h.add(m.dest.size());
    h.add(m.deviceRoot); h.add(m.mixer); h.add(m.instrumentChannels); h.add(m.emptySlots); h.add(m.skippedSlots);
    h.add(m.destError != nullptr); h.add(m.sourcesError != nullptr);
    if (view == MidiView::BoundInstruments) h.add(m.insertsKnown);
    for (const auto& p : m.input.peers) hashPeer(p);
    for (const auto& p : m.output.peers) hashPeer(p);
    for (const auto& p : m.sources) hashPeer(p);
    for (const auto& p : m.dest) hashPeer(p);
    for (const auto ref : m.topology) h.add(ref);
    return h.h;
}
// Output routing has a human-sized gap between discovery and setter. Keep
// the catalog digest as the correlation key, not a lock on all tracks.
// No retained pointers or extra lookups. The old complete digest stays in
// use when the caller does not opt in, including legacy clients.
static uint64_t outputIdentity(const Request&,const MidiFrame&,bool input314=false);
static uint64_t sourceScope314(const Request& q,MidiView view,const MidiFrame& m,uint64_t observation) {
    Hash h; h.add(observation); h.add(q.pid); h.add(q.root); h.add(q.track); h.add(view);
    h.add(m.primary); h.add(m.data); h.add(m.playback); h.add(m.holder);
    h.add(m.output.self.ref); h.add(m.output.self.vt); h.add(m.output.self.owner);
    return h.h;
}
static uint64_t destinationScope314(uint64_t source,const MidiPeer& p) {
    Hash h; h.add(source); h.add(p.ref); h.add(p.vt); h.add(p.owner);
    h.add(p.instrument); h.add(p.slot); h.add(p.insert); h.add(p.bus); h.add(p.channels);
    h.add(p.formalTrack); h.add(p.formalData);
    if (p.mod461) h.add(p.mod461);
    if (p.insert>=0) h.add(p.insertController);
    // A Windows port is identified by its actual device, not by a project track.
    if (p.hasCounter) { h.add(p.counter); h.str(p.name.raw); }
    return h.h;
}
static void emitOutputScope314(FILE* f,const Request& q,MidiView view,const MidiFrame& m,uint64_t digest) {
    const auto source=sourceScope314(q,view,m,digest);
    fprintf(f,",\"input_before_v1\":\"%llx\"",static_cast<unsigned long long>(outputIdentity(q,m,true)));
    fprintf(f,",\"output_source_v1\":\"%llx\",\"output_before_v1\":\"%llx\",\"destination_scopes_v1\":{",
            static_cast<unsigned long long>(source),static_cast<unsigned long long>(outputIdentity(q,m)));
    bool comma=false;
    for (const auto& p:m.dest) {
        fprintf(f,"%s\"%llx\":\"%llx\"",comma?",":"",static_cast<unsigned long long>(p.ref),
                static_cast<unsigned long long>(destinationScope314(source,p)));
        comma=true;
    }
    fputc('}',f);
}
static void emitCatalog(FILE* f, const Request& q, MidiView view, const MidiFrame& m, bool forSetter314=false) {
    const uint64_t digest = catalogDigest(q, view, m);
    if (forSetter314 && !m.outputLink.why) emitOutputScope314(f,q,view,m,digest);
    fputs(",\"current_output_routing\":", f); emitOutput(f, m);
    fputs(",\"destinations\":[", f);
    const bool bound = view == MidiView::BoundInstruments;
    unsigned count = 0, nonMme = 0, instrumentPorts = 0, joined = 0;
    for (const auto& p : m.output.peers) if (p.vt != state.base + 0x45d1520) ++nonMme;
    for (const auto& p : m.dest) {
        if (count++) fputc(',', f);
        if (view == MidiView::MME) { emitPeer(f, p); continue; }
        if (p.insert >= 0) {
            fputs("{\"port\":", f); emitPeer(f, p);
            fprintf(f, ",\"port_ref\":\"%llx\",\"plugin_instance_ref\":\"%llx\",\"channel_device_ref\":\"%llx\",\"mixer_channel_id\":\"%llx-%u\",\"%s_slot_index\":%d,"
                "\"native_input_bus_index\":%d,\"native_input_channel_count\":%d,\"mixer_node_name\":",
                static_cast<unsigned long long>(p.ref), static_cast<unsigned long long>(p.owner), static_cast<unsigned long long>(p.instrument),
                static_cast<unsigned long long>(p.instrument), p.serial, p.mod461?"modulator":"insert", p.insert, p.bus, p.channels);
            jsonName(f, p.mixerName.text, p.mixerName.ok);
            if (bound && p.serial && mx::handlesRoot==q.root && mx::epoch) {
                fprintf(f,",\"%s_label_v1\":{\"channel\":\"%llx-%u\",\"slot\":\"%llx\",\"controller\":",
                    p.mod461?"modulator":"insert",static_cast<unsigned long long>(mx::epoch),p.serial,static_cast<unsigned long long>(p.slot));
                if (p.insertController) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(p.insertController));
                else fputs("null",f);
                const auto& name482=p.mod461?p.modLabel482:p.insertName;
                fputs(",\"name\":",f); jsonName(f,name482,!name482.empty());
                if (p.mod461 && p.modClass482[0]) {
                    fputs(",\"class_id\":",f); js(f,p.modClass482);
                }
                fputs(",\"track_ref\":",f);
                if (p.formalTrack) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(p.formalTrack));
                else fputs("null",f);
                fputs(",\"track_name\":",f);
                if (p.formalTrack && !p.formalName.empty()) jw(f,p.formalName.c_str()); else fputs("null",f);
                fputc('}',f);
            }
            fputs(p.mod461?",\"destination_kind\":\"modulator_midi_input\"}":",\"destination_kind\":\"insert_effect_midi_input\"}", f);
            continue;
        }
        fputs("{\"port\":", f); emitPeer(f, p);
        ++instrumentPorts;
        const bool linked = bound && p.formalTrack != 0;
        fprintf(f, ",\"port_ref\":\"%llx\",\"instrument_track_ref\":", static_cast<unsigned long long>(p.ref));
        if (linked) { ++joined; fprintf(f,"\"%llx\"",static_cast<unsigned long long>(p.formalTrack)); }
        else fputs("null",f);
        fputs(",\"instrument_track_name\":",f);
        if (linked && !p.formalName.empty()) jw(f,p.formalName.c_str()); else fputs("null",f);
        fprintf(f, ",\"instrument_channel_ref\":\"%llx\",\"instrument_channel_id\":\"%llx-%u\",\"loaded_device_ref\":\"%llx\","
            "\"native_input_bus_index\":%d,\"native_input_channel_count\":%d,\"mixer_node_name\":",
            static_cast<unsigned long long>(p.instrument), mx::epoch,
            p.serial, static_cast<unsigned long long>(p.owner), p.bus, p.channels);
        jsonName(f, p.mixerName.text, p.mixerName.ok);
        fprintf(f, ",\"destination_kind\":\"instrument_slot_midi_input\",\"instrument_track_join_verified\":%s}",jb(linked));
    }
    if (bound) fprintf(f, "],\"instrument_binding_source\":\"registered_channel_and_slot_v1\","
            "\"instrument_ports_seen\":%u,\"instrument_ports_joined\":%u",instrumentPorts,joined);
    else fputc(']',f);
    const bool mme = view == MidiView::MME;
    if (!mme) fprintf(f,",\"modulator_inputs_v1\":{\"walked\":%s,\"occupied_seen\":%u,\"unverified\":%u}",
                      jb(m.modWalk461),m.modSeen461,m.modGaps461);
    fprintf(f, ",\"snapshot_token\":\"%016llx\",\"snapshot_kind\":\"read_only_observation_digest\",\"snapshot_retained\":false,"
        "\"catalog_complete\":%s,\"catalog_source\":\"%s\",\"directory_walk_complete\":%s,\"catalog_issue\":",
        static_cast<unsigned long long>(digest), jb(mme && !m.destError),
        mme ? "MME_device_destination_inputs" : "instrument_mixer_slots_memory_audit_F2", jb(!m.destError));
    js(f, m.destError ? m.destError : mme ? nullptr : !bound ? "F2_slot_audit_only_no_formal_track_join_or_insert_effect_catalog" :
        !m.insertsKnown ? "insert_effect_catalog_unverified" : joined != instrumentPorts ? "instrument_track_join_partial" :
        "mixer_slot_catalog_only_full_rack_inventory_unverified");
    if (mme) fprintf(f, ",\"MME_owner_source\":\"mixer_device_directory\",\"non_MME_current_output_count\":%u", nonMme);
    else fprintf(f, ",\"insert_effect_catalog_qualified\":%s,\"instrument_channels\":%u,\"empty_slots\":%u,"
        "\"unverified_slots\":%u,\"F2_live_confirmed\":false", jb(m.insertsKnown), m.instrumentChannels, m.emptySlots, m.skippedSlots);
}
namespace map386 {
struct Frame {
    bool instrument = false;
    uintptr_t data = 0, device = 0, map = 0, pool = 0, list = 0;
    int32_t count = -1;
    std::vector<uintptr_t> references;
    Label name;
    std::string link, project;
    bool operator==(const Frame& b) const {
        return instrument == b.instrument && data == b.data && device == b.device && map == b.map &&
               pool == b.pool && list == b.list && count == b.count && references == b.references &&
               name == b.name && link == b.link && project == b.project;
    }
};

static bool role(uintptr_t obj, unsigned off, uintptr_t vt, const char* type) {
    const char* why = nullptr;
    return object(obj) && vtIs(obj+off,vt) &&
        rc::rttiIs(state.report.image,state.base+vt,type,off,Reader{},&why);
}

static const char* poolOf(uintptr_t rootPrimary, Frame& snapshot386) {
    namespace feat = ::host16::midifeat;
    mr::FeatMem mem{}; mem.base = state.base;
    feat::Attr a;
    if (feat::findAttr(mem,rootPrimary,0x494D706Cu,a)) return "attribute_list_unverified";
    if (!a.found) return "pool_attribute_not_observed";
    if (!(a.flags & feat::kAttrIsObject) || (a.flags & (0x100u | feat::kAttrIsDouble)))
        return "pool_attribute_not_a_direct_object";
    snapshot386.pool = static_cast<uintptr_t>(a.value);
    if (!role(snapshot386.pool,0,0x427c538,".?AVExpressionMapPool@Steinberg@@")) return "pool_role_unverified";
    if (!rdv(snapshot386.pool+44,snapshot386.count) || snapshot386.count<0 || snapshot386.count>4096 ||
        !rdv(snapshot386.pool+48,snapshot386.list)) return "pool_bounds_unverified";
    if (!snapshot386.count) return "empty_pool_observed";
    if (!object(snapshot386.list)) return "pool_list_unverified";
    snapshot386.references.resize(static_cast<size_t>(snapshot386.count));
    if (!rd(snapshot386.list,snapshot386.references.data(),snapshot386.references.size()*sizeof(uintptr_t)))
        return "pool_items_unreadable";
    // Compare only. Never follow another map from a project pool.
    unsigned hits = 0;
    for (auto x : snapshot386.references) {
        if (!object(x)) return "pool_item_unverified";
        if (snapshot386.map && x==snapshot386.map) ++hits;
    }
    if (snapshot386.link!="typed_track_map_name" && snapshot386.link!="map_name_unverified") return "no_verified_map_to_compare";
    return hits==1 ? "same_object_once" : hits ? "repeated_object" : "track_map_not_found";
}

static const char* readLink(Frame& snapshot386) {
    if (!rdv(snapshot386.data+1184,snapshot386.device)) return "device_link_unreadable";
    if (!snapshot386.device) return "device_link_null_unverified";
    constexpr const char* type = ".?AVPExpressionMapDevice@Steinberg@@";
    if (!role(snapshot386.device,0,0x427d940,type) || !role(snapshot386.device,16,0x427daf8,type) ||
        !role(snapshot386.device,128,0x427db70,type)) return "device_role_unverified";
    if (!rdv(snapshot386.device+304,snapshot386.map)) return "map_link_unreadable";
    if (!snapshot386.map) return "map_link_null_unverified";
    if (!role(snapshot386.map,0,0x4279208,".?AVExpressionMap@Steinberg@@")) return "map_role_unverified";
    if (!labelAt(snapshot386.map+16,snapshot386.name) || snapshot386.name.text.empty()) return "map_name_unverified";
    return "typed_track_map_name";
}

static const char* snapshot(TrackMixScope& path, Frame& snapshot386) {
    namespace tp = tr::tp;
    tr::verdictCount = 0; tr::identityMismatch = false; tr::identityWhy = nullptr;
    if (!tr::pinsOk() || !path.depth || path.root<=cg::kRootInPrimary) return "expression_map_track_profile_unavailable";
    const uintptr_t root = path.root-cg::kRootInPrimary;
    if (!role(root,0,0x4471c40,".?AVMRoot@Steinberg@@")) return "expression_map_root_changed";
    for (unsigned k=0;k<path.depth;++k)
        if (!path.locate(k,k?path.nodes[k-1]:root) || tr::identityMismatch)
            return "expression_map_track_path_changed";
    const auto event = path.nodes[path.depth-1];
    uintptr_t eventVt = 0;
    if (!rdv(event,eventVt)) return "expression_map_track_event_unreadable";
    const int cls = tr::trackClassOf(event,eventVt);
    if (cls<0 || tr::identityMismatch) return "expression_map_track_event_class_unknown";
    const char* type = tp::kTrackClasses[cls].rtti;
    snapshot386.instrument = !strcmp(type,".?AVMInstrumentTrackEvent@Steinberg@@");
    if (!snapshot386.instrument && strcmp(type,".?AVMMidiTrackEvent@Steinberg@@"))
        return "expression_map_requires_midi_or_instrument_track";
    if (!rdv(event+tp::kData,snapshot386.data) ||
        !role(snapshot386.data,0,snapshot386.instrument?0x4272ae8:0x43dcb38,snapshot386.instrument?
              ".?AVMInstrumentTrack@Steinberg@@":".?AVMMidiTrack@Steinberg@@"))
        return "expression_map_track_data_unverified";
    snapshot386.link = readLink(snapshot386);
    snapshot386.project = poolOf(root,snapshot386);
    return nullptr;
}

// Internal 16-only extension. Match the complete map object to an entry of
// this project's pool before projecting any score labels. No calls or writes.
struct Art391 {
    uintptr_t visual = 0;
    Label title, abbreviation;
    int16_t group = -1;
    uint16_t kind = 0xffff;
    bool typed430=false, kindRead430=false, groupRead430=false;
    std::string shortSource430, titleSource430;
    bool operator==(const Art391& other) const {
        return visual==other.visual && title==other.title && abbreviation==other.abbreviation &&
               group==other.group && kind==other.kind && typed430==other.typed430 &&
               kindRead430==other.kindRead430 && groupRead430==other.groupRead430 &&
               shortSource430==other.shortSource430 && titleSource430==other.titleSource430;
    }
};

// Imported inside p4::map386. The original MIDI port decoder remains unchanged.
// The scoped copy uses exactly the string table selected here, not a guessed layout.
static bool decodeText430(uintptr_t at, Label& destData, uintptr_t expected430) {
    uintptr_t data = 0, check = 0;
    uint32_t header = 0;
    if (!vtIs(at, expected430) || !rdv(at + 8, data) || !rdv(at + 16, destData.header)) return false;
    const bool wide = (destData.header & 0x40000000u) != 0;
    const uint32_t n = destData.header & 0x3fffffffu;
    if (n > 512 || (n && (!data || data > UINTPTR_MAX - 1024))) return false;
    std::string raw(n * (wide ? 2u : 1u), '\0');
    if (n && !rd(data, raw.data(), raw.size())) return false;
    if (!vtIs(at, expected430) || !rdv(at + 8, check) || data != check || !rdv(at + 16, header) || header != destData.header) return false;
    destData.raw = std::move(raw); destData.stored = true;
    if (!wide) {
        for (const unsigned char c : destData.raw) if (!c || c > 127) return false;
        destData.text = destData.raw;
    } else if (n) {
        // Use a real aligned UTF-16 allocation. Embedded NULs cannot be passed to js.
        std::wstring w(n, L'\0');
        memcpy(w.data(), destData.raw.data(), destData.raw.size());
        if (w.find(L'\0') != std::wstring::npos) return false;
        destData.text.resize(n * 3u);
        const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), static_cast<int>(n),
            destData.text.data(), static_cast<int>(destData.text.size()), nullptr, nullptr);
        if (bytes <= 0) { destData.text.clear(); return false; }
        destData.text.resize(static_cast<size_t>(bytes));
    }
    destData.ok = true;
    return true;
}

static const char* visualLabel430(uintptr_t at, Label& out) {
    // All three R12 classes have ConstString at offset zero. Empty text is valid.
    // The input-strip reader also uses the exact String table and +8/+16 header.
    struct TextRole430 { uintptr_t vt; const char* type; const char* label; };
    static constexpr TextRole430 kinds[]={
        {mf::kFStringVt,".?AVFString@Steinberg@@","FString"},
        {0x41c5b78,".?AVString@Steinberg@@","String"},
        {0x4190800,".?AVConstString@Steinberg@@","ConstString"}
    };
    for (const auto& k:kinds) {
        if (!role(at,0,k.vt,k.type)) continue;
        if (!decodeText430(at,out,k.vt)) return "unreadable";
        return k.label;
    }
    // The two text fields sit 16 bytes into their respective embedded
    // objects. A secondary String view does not have the primary String vtable.
    struct Embedded432 { uintptr_t top, stringView; const char* type; const char* label; };
    static constexpr Embedded432 nested[]={
        {0x419f210,0x419f2e0,".?AVCmString@Steinberg@@","CmString"},
        {0x41fd4b0,0x41fd528,".?AVStringObject@Steinberg@@","StringObject"}
    };
    if (at>16) for (const auto& k:nested) {
        if (!role(at-16,0,k.top,k.type) || !role(at-16,16,k.stringView,k.type)) continue;
        if (!decodeText430(at,out,k.stringView)) return "unreadable";
        return k.label;
    }
    return "unrecognized_storage";
}

static void emitVisual430(FILE* f, const Art391& a, unsigned ordinal) {
    fprintf(f,"{\"map_ordinal\":%u",ordinal);
    if (!a.typed430) {
        fputs(",\"name\":null,\"short\":null,\"label_state\":\"unavailable\","
              "\"articulation_issue\":\"visual_role_unverified\"}",f);
        return;
    }
    fputs(",\"group_raw\":",f);
    if (a.groupRead430) fprintf(f,"%d",int(a.group)); else fputs("null",f);
    fputs(",\"kind_raw\":",f);
    if (a.kindRead430) fprintf(f,"%u",unsigned(a.kind)); else fputs("null",f);
    fputs(",\"candidate_group\":",f);
    if (a.groupRead430 && a.group>=0) fprintf(f,"%d",int(a.group)+1); else fputs("null",f);
    fputs(",\"candidate_kind\":",f);
    if (a.kindRead430 && a.kind<=1) js(f,a.kind?"direction":"attribute"); else fputs("null",f);
    const bool full=a.title.ok && !a.title.text.empty();
    const bool abbr=a.abbreviation.ok && !a.abbreviation.text.empty();
    const char* source=full?"title":abbr?"short":
        (a.title.ok && a.abbreviation.ok)?"empty":"unavailable";
    fputs(",\"name\":",f);
    jsonName(f,full?a.title.text:a.abbreviation.text,full || abbr);
    fputs(",\"title\":",f); jsonName(f,a.title.text,a.title.ok);
    fputs(",\"short\":",f); jsonName(f,a.abbreviation.text,a.abbreviation.ok);
    fputs(",\"label_state\":",f); js(f,source);
    fputs(",\"title_storage\":",f); js(f,a.titleSource430.c_str());
    fputs(",\"short_storage\":",f); js(f,a.shortSource430.c_str());
    if (!full && !abbr && (!a.title.ok || !a.abbreviation.ok))
        fputs(",\"articulation_issue\":\"articulation_label_unverified\"",f);
    fputc('}',f);
}

struct Detail391 {
    std::vector<Label> names;
    std::vector<Art391> articulations;
    std::string poolIssue, artIssue;
    uintptr_t items = 0;
    int32_t count = -1;
    size_t ordinal = 0;
    bool operator==(const Detail391& other) const {
        return names==other.names && articulations==other.articulations &&
            poolIssue==other.poolIssue && artIssue==other.artIssue && items==other.items &&
            count==other.count && ordinal==other.ordinal;
    }
};

static const char* pool391(const Frame& frame391, Detail391& detail391) {
    // copy only the complete, type-checked project list (no partial names)
    if (frame391.project=="empty_pool_observed") return "";
    if (frame391.project!="no_verified_map_to_compare" && frame391.project!="same_object_once" &&
        frame391.project!="repeated_object" && frame391.project!="track_map_not_found") return "pool_unverified";
    if (frame391.count<=0 || size_t(frame391.count)!=frame391.references.size())
        return "pool_count_unverified";
    // Other members may have an unavailable name. The track's identity is independent.
    if (frame391.project=="same_object_once" && frame391.link=="typed_track_map_name")
        for (size_t index=0; index<frame391.references.size(); ++index)
            if (frame391.references[index]==frame391.map) detail391.ordinal=index+1;
    detail391.names.resize(frame391.references.size());
    for (size_t index=0; index<frame391.references.size(); ++index) {
        const auto item391 = frame391.references[index];
        if (detail391.ordinal==index+1) {
            detail391.names[index]=frame391.name;
            continue;
        }
        if (!role(item391,0,0x4279208,".?AVExpressionMap@Steinberg@@")) return "member_role_unverified";
        if (!labelAt(item391+16,detail391.names[index]) || detail391.names[index].text.empty())
            return "member_name_unverified";
    }
    return "";
}

static const char* articulations391(const Frame& frame391, Detail391& detail391) {
    namespace mf391 = ::host16::midifeat;
    if (!detail391.ordinal) return "no_unique_typed_binding";
    const auto arr391 = frame391.map+48;
    if (!role(arr391,0,mf391::kArrayVt,".?AVCmArray@Steinberg@@")) return "map_array_role_unverified";
    if (!rdv(arr391+mf391::kArrCount,detail391.count) || detail391.count<0 || detail391.count>4096 ||
        !rdv(arr391+mf391::kArrItems,detail391.items)) return "map_array_bounds_unverified";
    if (!detail391.count) return "";
    if (!object(detail391.items)) return "map_array_unverified";
    std::vector<uintptr_t> visuals(size_t(detail391.count));
    if (!rd(detail391.items,visuals.data(),visuals.size()*sizeof(uintptr_t))) return "map_visuals_unreadable";
    for (auto visual391 : visuals) {
        Art391 art;
        art.visual=visual391;
        art.typed430=role(visual391,0,0x428a8c0,".?AVUSlotVisuals@Steinberg@@");
        if (art.typed430) {
            art.kindRead430=rdv(visual391+18,art.kind);
            art.groupRead430=rdv(visual391+144,art.group);
            art.shortSource430=visualLabel430(visual391+40,art.abbreviation);
            art.titleSource430=visualLabel430(visual391+104,art.title);
        }
        detail391.articulations.push_back(std::move(art));
    }
    return "";
}

static void read391(const Frame& frame391, Detail391& detail391) {
    detail391.poolIssue=pool391(frame391,detail391);
    detail391.artIssue=articulations391(frame391,detail391);
}

static void emit391(FILE* f,const Detail391& detail391) {
    fputs(",\"map_catalog_observation_only\":true,\"articulation_layout_validated_on_build\":false,\"project_maps\":",f);
    if (!detail391.poolIssue.empty()) {
        fputs("null,\"pool_issue\":",f); js(f,detail391.poolIssue.c_str());
    } else {
        fputc('[',f);
        for(size_t index=0;index<detail391.names.size();++index) {
            if (index) fputc(',',f);
            fprintf(f,"{\"pool_ordinal\":%u,\"name\":",unsigned(index+1));
            js(f,detail391.names[index].text.c_str());
            fputc('}',f);
        }
        fputc(']',f);
    }
    if (!detail391.ordinal) fputs(",\"pool_ordinal\":null",f);
    else fprintf(f,",\"pool_ordinal\":%u",unsigned(detail391.ordinal));
    fputs(",\"articulations\":",f);
    if (!detail391.artIssue.empty()) {
        fputs("null,\"articulation_issue\":",f); js(f,detail391.artIssue.c_str());
    } else {
        fputc('[',f);
        for(size_t index=0;index<detail391.articulations.size();++index) {
            if (index) fputc(',',f);
            emitVisual430(f,detail391.articulations[index],unsigned(index+1));
        }
        fputc(']',f);
    }
}

static void inspect(FILE* f, const char* op, const Request& q, Text suffix, bool detail=false) {
    TrackMixScope path{}; path.root=q.root;
    if (!suffix.empty()) {
        if (!take(suffix,":parents=")) return refusal(f,"expression_map_parent_path_invalid");
        do {
            if (path.depth+1>=tr::kMaxDepth || !digits(suffix,path.refs[path.depth],16))
                return refusal(f,"expression_map_parent_path_invalid");
            for (unsigned k=0;k<path.depth;++k)
                if (path.refs[k]==path.refs[path.depth]) return refusal(f,"expression_map_parent_path_invalid");
            if (q.track==path.refs[path.depth]) return refusal(f,"expression_map_parent_path_invalid");
            ++path.depth;
        } while (take(suffix,"."));
        if (!suffix.empty()) return refusal(f,"expression_map_parent_path_invalid");
    }
    path.refs[path.depth++]=q.track;
    Frame a, b;
    Detail391 initial391, final391;
    auto read = [&]() -> const char* {
        if (const auto why=snapshot(path,a)) return why;
        if (detail) read391(a,initial391);
        if (const auto why=snapshot(path,b)) return why;
        if (detail) read391(b,final391);
        return a==b && (!detail || initial391==final391) ? nullptr : "expression_map_changed_during_read";
    };
    if (!observe(f,q,read)) return;
    header(f,q,op);
    fprintf(f,",\"track_ref\":\"%llx\",\"track_kind\":\"%s\",\"expression_map\":{"
              "\"two_snapshots_equal\":true,\"binding_confirmed\":false,\"file_path\":null,"
              "\"project_pool_relation\":",static_cast<unsigned long long>(q.track),b.instrument?"instrument":"midi");
    js(f,b.project.c_str());
    fputs(",\"link\":",f); js(f,b.link.c_str());
    fputs(",\"observed_name\":",f);
    if (b.link=="typed_track_map_name") js(f,b.name.text.c_str()); else fputs("null",f);
    if (detail) emit391(f,final391);
    fputs("}}",f);
}
// P424. Observe the current root's existing pool, even without a track or device.
// Neither instantiate a pool nor infer that any entry is assigned to a track.
static const char* catalogue424(const Request& q,unsigned want,Frame& frame424,Detail391& detail424) {
    if (q.root<=cg::kRootInPrimary) return "expression_map_root_changed";
    const auto root424=q.root-cg::kRootInPrimary;
    if (!role(root424,0,0x4471c40,".?AVMRoot@Steinberg@@")) return "expression_map_root_changed";
    frame424.project=poolOf(root424,frame424);
    detail424.poolIssue=pool391(frame424,detail424);
    if (!want) detail424.artIssue="not_requested";
    else if (!detail424.poolIssue.empty()) detail424.artIssue="pool_unavailable";
    else if (want>detail424.names.size()) detail424.artIssue="no_such_pool_ordinal";
    else {
        // pool391 has individually classified and named each member before this branch.
        if (frame424.references.size()!=detail424.names.size()) return "expression_map_pool_changed";
        frame424.map=frame424.references[want-1];
        detail424.ordinal=want;
        detail424.artIssue=articulations391(frame424,detail424);
    }
    return nullptr;
}
static void project424(FILE* f,const char* op,const Request& q,Text suffix) {
    unsigned want=0;
    if (!suffix.empty() && (!take(suffix,":ordinal=") || !digits(suffix,want) || !suffix.empty()))
        return refusal(f,"expression_map_pool_ordinal_required");
    Frame a,b;
    Detail391 one,two;
    auto read = [&]() -> const char* {
        if (const auto why=catalogue424(q,want,a,one)) return why;
        if (const auto why=catalogue424(q,want,b,two)) return why;
        return a==b && one==two ? nullptr : "expression_map_pool_changed_during_read";
    };
    if (!observe(f,q,read)) return;
    header(f,q,op);
    fputs(",\"map_pool\":{\"two_snapshots_equal\":true,\"pool_state\":",f);
    js(f,b.project=="no_verified_map_to_compare" ? "pool_observed" : b.project.c_str());
    emit391(f,two);
    fputs("}}",f);
}

} // namespace map386

static void midi(FILE* f, const char* op, Text wire, MidiView view) {
    Request q;
    if (!scope(wire, q))
        return refusal(f, "MIDI_routing_read_only_expected_pid_root_track_ref_no_snapshot_or_destinations");
    if (view==MidiView::Connections && take(wire,":map_pool=1"))
        return map386::project424(f,op,q,wire);
    if (!take(wire, ":track_ref=") || !digits(wire, q.track, 16))
        return refusal(f, "MIDI_routing_read_only_expected_pid_root_track_ref_no_snapshot_or_destinations");
    if (view == MidiView::Connections && take(wire,":expression_map=2"))
        return map386::inspect(f,op,q,wire,true);
    if (view == MidiView::Instruments && take(wire,":track_bindings=1")) view = MidiView::BoundInstruments;
    const bool forSetter314 = (view==MidiView::Instruments || view==MidiView::BoundInstruments || view==MidiView::MME)
        && take(wire,":output_scope=1");
    if (!wire.empty()) return refusal(f, "MIDI_routing_read_only_expected_pid_root_track_ref_no_snapshot_or_destinations");
    MidiFrame a, b;
    auto read = [&]() -> const char* {
        if (const char* e = captureMidi(q, view, a)) return e;
#ifdef HOST16_READ_CHAIN_TEST_STEP
        HOST16_READ_CHAIN_TEST_STEP("midi_routing_between_snapshots");   // offline harness: the route changes during the read
#endif
        if (const char* e = captureMidi(q, view, b)) return e;
        return a == b ? nullptr : "MIDI_routing_changed_during_read";
    };
    if (!observe(f, q, read)) return;
    header(f, q, op);
    fprintf(f, ",\"track_ref\":\"%llx\",\"track_primary_ref\":\"%llx\",\"two_current_routing_snapshots_equal\":true,"
        "\"two_full_snapshots_equal\":true,\"active_root_unchanged\":true,\"history_unchanged\":null,"
        "\"current_route_graphs_complete\":%s,\"snapshot_is_write_authorization\":false,\"port_connect_disconnect_calls\":0,"
        "\"MIDI_event_setter_calls\":0,\"assignment_available\":false,\"output_channel\":",
        static_cast<unsigned long long>(q.track), static_cast<unsigned long long>(b.primary), jb(!b.outputLink.why));
    if (b.channel == -1) fputs("\"any\"", f); else fprintf(f, "%d", b.channel + 1);
    fputs(",\"MIDI_input_routing\":", f); emitPort(f, b.input);
    fputs(",\"MIDI_output_routing\":", f); emitOutput(f, b);
    if (view != MidiView::Connections) {
        fputs(",\"available_input_ports\":[", f);
        size_t i = 0;
        for (const auto& p : b.sources) { if (i++) fputc(',', f); emitPeer(f, p); }
        fprintf(f, "],\"input_catalog_complete\":%s,\"input_catalog_issue\":", jb(!b.sourcesError));
        js(f, b.sourcesError);
    }
    if (view == MidiView::MME || view == MidiView::Instruments || view == MidiView::BoundInstruments) emitCatalog(f, q, view, b, forSetter314);
    fputc('}', f);
}
} // namespace p4
