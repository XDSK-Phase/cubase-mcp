#include "bridge-edit-ambient.hpp"
#include "p0_audio_event_properties_core.hpp"
#include "p0_audio_event_volume_model.hpp"
#include "p0_audio_event_properties_profiles.hpp"

namespace p0_audio_event_properties {

using audio_event_geometry::Audio;
using audio_event_geometry::Graph;
using audio_event_geometry::ReceiptKind;
using audio_event_geometry::captureGraph;
using p0_audio_event::pointer;
using p0_audio_event::read;
using p0_audio_event::truth;

using Entry = void* (*)(void*);
using Flag = bool (*)(void*);

struct ProjectFrame {
    NativeProjectActivationRuntime runtime;
    project_activation_candidate::Snapshot registry;
    MidiDynamicRef project{nullptr};
    void* history = nullptr;
    void* top = nullptr;
    void* redo = nullptr;
    uintptr_t root = 0;
    const char* error = nullptr;
    bool takeOk = false;   // build 43: opt-in -- a History grouped only because a take records does not block
    bool take = false;     // build 43: opened during a recording take (no own History entry possible)

    const unsigned char* host() const { return reinterpret_cast<const unsigned char*>(runtime.image); }

    bool open(const Scope& scope) {
        root = scope.root;
        registry = runtime.snapshot();
        if (!registry.available || registry.busy || registry.blocked || registry.activeRoot != root ||
            runtime.brokerRoot() != root || !runtime.brokerAvailable()) {
            error = "fresh_audio_properties_project_identity_required";
            return false;
        }
        project.value = currentProjectOwned();
        if (!project.value || reinterpret_cast<uintptr_t>(project.value) != root) {
            error = "expected_audio_properties_project_changed";
            return false;
        }
        history = checkedProjectHistory(project.value, &error);
        if (!history || !partLengthHistoryTransitionBinary(history) || grouped()) {
            error = "idle_native_project_history_required";
            return false;
        }
        take = takeOk && bridge_edit::recordingWrite() && bridge_edit::historyBusy(slot<Flag>(history,14)(history));
        top = bridge_edit::top<Entry>(history);
        redo = bridge_edit::redo<Entry>(history);
        return true;
    }

    bool stillActive() {
        return nativeActivationSameRegistry(registry, runtime.snapshot()) && runtime.brokerRoot() == root &&
            runtime.brokerAvailable() && checkedProjectHistory(project.value, &error) == history && !grouped();
    }
    bool grouped() { return takeOk ? bridge_edit::groupedBlocks(bridge_edit::historyBusy(slot<Flag>(history,14)(history))) : bridge_edit::historyBusy(slot<Flag>(history,14)(history)); }

    bool unchangedHistory() {
        return stillActive() && bridge_edit::top<Entry>(history) == top && bridge_edit::redo<Entry>(history) == redo;
    }
};

static bool snapshotTwice(ProjectFrame& project, Graph& first) {
    Graph second;
    return captureGraph(project.project.value, project.host(), first) &&
        captureGraph(project.project.value, project.host(), second) &&
        audio_event_geometry::same(first, second) && project.unchangedHistory();
}

// Deploy 22: read-only inspects capture lite graphs (target Audio event in full, other Audio events and MIDI Parts
// by identity only). Same two-capture agreement and history checks; writes keep snapshotTwice.
static bool snapshotTwiceLite(ProjectFrame& project, Graph& first, Graph& second, uintptr_t target, bool parts=false,
                              const std::unordered_map<uintptr_t, size_t>* audioTargets=nullptr) {
    const auto scan = [&](Graph& frame, const Graph* capacity) {
        audio_event_geometry::PartContentsScope hydrate(parts);
        return audio_event_geometry::captureGraphLite(project.project.value, project.host(), frame, target, capacity, audioTargets);
    };
    return scan(first, nullptr) && scan(second, &first) &&
        audio_event_geometry::same(first, second) && project.unchangedHistory();
}

// Single-event detail only, never part of the hot whole-project scan. This
// describes the source model check, not permission to split or duplicate.
static void emitVolumeModel(FILE*f,const Audio&audio,const ProjectFrame&project){
    const auto&p=audio.payload;
    if(!p.auxiliaryModel){
        fputs(",\"volume_curve\":{\"status\":\"absent\",\"point_count\":null,\"source_model_qualified\":true}",f);
        return;
    }
    struct Readback {
        p0_audio_volume_model::Observation observed;
        p0_audio_volume_model::Detail detail;
        note_native_attributes::Snapshot attributes;
        const char* check=nullptr;
        uint32_t flags=0;
        bool qualified=false;
    };
    const auto image=project.runtime.image;
    auto reader=nativeWindowContextRead;
    auto observe=[&]{
        Readback view;
        p0_audio_volume_model::Scope scope{image,project.registry.activeObject,audio.durationDescriptor.payload8};
        view.qualified=p0_audio_volume_model::qualifiedSource(reader,scope,p.primary,p.sourceClip,p.auxiliaryModel,
                                                             &view.check,&view.flags,&view.observed);
        if(view.observed.headerRead&&view.observed.attributes)
            view.attributes=note_native_attributes::capture(audio_event_geometry::read,nullptr,view.observed.attributes,image);
        if(view.observed.listKnown&&view.observed.count){
            if(!scope.expected.rows.empty()||scope.expected.issue)view.detail=std::move(scope.expected);
            else view.detail=p0_audio_volume_model::readPoints(reader,image,view.observed);
        }
        return view;
    };
    Readback a,b;
    bool stable=false;
    {
        NativeRegionCacheScope regions;
        if(p0_audio_volume_model::profile(image,reader)){
            a=observe();b=observe();
            stable=a.qualified==b.qualified&&a.flags==b.flags&&
                   a.observed==b.observed&&a.detail==b.detail&&
                   note_native_attributes::same(a.attributes,b.attributes)&&
                   (!a.qualified||(a.observed.listKnown&&a.detail.rows.size()==a.observed.count))&&
                   !strcmp(a.check?a.check:"",b.check?b.check:"");
        }
    }
    if(!stable){
        fputs(",\"volume_curve\":{\"status\":\"unknown\",\"point_count\":null,\"source_model_qualified\":null,"
              "\"check\":\"unverified_profile_or_unstable_model\"}",f);
        return;
    }
    fputs(",\"volume_curve\":{\"status\":",f);
    const auto& list=a.observed;
    const auto& detail=a.detail;
    const bool inconsistent=detail.issue&&!strcmp(detail.issue,"point_links_or_count");
    const bool countKnown=list.listKnown&&!inconsistent;
    jsonString(f,countKnown?(list.count?"points_present":"empty_list"):"unknown");
    fputs(",\"point_count\":",f);
    if(countKnown)fprintf(f,"%u",list.count);else fputs("null",f);
    if(list.headerRead&&!countKnown)fprintf(f,",\"observed_header_count\":%u",list.count);
    if(list.headerRead&&!list.listKnown)fputs(",\"point_issue\":\"point_header_inconsistent\"",f);
    if(list.listKnown&&list.count){
        const bool complete=!detail.issue&&detail.rows.size()==list.count;
        fprintf(f,",\"point_values_verified\":%s",truth(complete));
        if(detail.issue){
            fputs(",\"point_issue\":",f);jsonString(f,detail.issue);
            fprintf(f,",\"point_issue_index\":%zu",detail.rows.size());
            if(detail.classRva)fprintf(f,",\"point_class_rva\":\"%llx\"",(unsigned long long)detail.classRva);
        }else if(complete&&detail.classRva==p0_audio_volume_model::volumePointClass){
            double scale=0;
            memcpy(&scale,&audio.durationDescriptor.payload8,sizeof(scale));
            const bool seconds=std::isfinite(scale)&&scale>0;
            fprintf(f,",\"point_class_rva\":\"%llx\"",(unsigned long long)detail.classRva);
            fputs(",\"position_unit\":\"clip_samples\",\"value_unit\":\"linear_amplitude\",\"points\":[",f);
            bool comma=false;
            for(const auto& point:detail.rows){
                fprintf(f,"%s{\"native_position\":%.17g,\"native_value\":%.17g",
                        comma?",":"",point.position,point.amplitude);
                if(seconds&&std::isfinite(point.position*scale))
                    fprintf(f,",\"clip_seconds\":%.17g",point.position*scale);
                if(point.amplitude>0)fprintf(f,",\"gain_db\":%.17g",20.0*std::log10(point.amplitude));
                else fputs(",\"gain_db\":null",f);
                fprintf(f,",\"silent\":%s,\"shape\":",truth(point.amplitude==0));
                if(!point.shapeKnown){
                    fputs("{\"type\":\"unverified\"",f);
                    if(point.shapeVt>image&&point.shapeVt-image<p0_native_pin_verify::imageSize)
                        fprintf(f,",\"class_rva\":\"%llx\"",(unsigned long long)(point.shapeVt-image));
                    fputc('}',f);
                }else if(!point.shapeId)fputs("null",f);
                else if(point.bezier)fprintf(f,"{\"type\":\"MParamEventCurveRationalBezier\","
                                            "\"x\":%.9g,\"y\":%.9g,\"w\":%.9g}",
                                            (double)point.x,(double)point.y,(double)point.w);
                else fputs("{\"type\":\"MEventCurveSimple\"}",f);
                fputc('}',f);
                comma=true;
            }
            fputc(']',f);
        }else if(complete){
            fputs(",\"position_unit\":\"native_model\",\"value_unit\":\"native_float\",\"points\":[",f);
            bool comma=false;
            for(const auto& point:detail.rows){
                fprintf(f,"%s{\"native_position\":%.17g,\"native_value\":%.9g,\"shape\":",comma?",":"",
                        point.position,(double)point.value);
                if(!point.shapeId)fputs("null",f);
                else if(point.bezier)fprintf(f,"{\"type\":\"MParamEventCurveRationalBezier\","
                                                "\"x\":%.9g,\"y\":%.9g,\"w\":%.9g}",
                                             (double)point.x,(double)point.y,(double)point.w);
                else fputs("{\"type\":\"MEventCurveSimple\"}",f);
                fputc('}',f);comma=true;
            }
            fputc(']',f);
        }
    }
    fprintf(f,",\"source_model_qualified\":%s",truth(a.qualified));
    if(a.check){fputs(",\"check\":",f);jsonString(f,a.check);}
    if(a.observed.flagsKnown)fprintf(f,",\"flags\":\"%x\"",a.flags);
    const auto emitClass=[&](uintptr_t vt){
        if(vt>image&&vt-image<p0_native_pin_verify::imageSize)
            fprintf(f,",\"class_rva\":\"%llx\"",(unsigned long long)(vt-image));
    };
    if(list.modelRead)emitClass(list.modelClass);
    if(list.attributesRead){
        fprintf(f,",\"base_attributes\":{\"present\":%s",truth(list.attributes!=0));
        const auto& attrs=a.attributes;
        if(attrs.owner){
            emitClass(attrs.vt);
            if(attrs.enumerated){
                fprintf(f,",\"count\":%d,\"items\":[",attrs.count);
                bool comma=false;
                for(const auto&item:attrs.items){
                    fprintf(f,"%s{\"key_hex\":\"%08x\",\"type_hex\":\"%x\"}",comma?",":"",item.key,(unsigned)item.type);
                    comma=true;
                }
                fputc(']',f);
            }else if(attrs.error){fputs(",\"issue\":",f);jsonString(f,attrs.error);}
        }
        fputc('}',f);
    }
    fputc('}',f);
}

// No geometry action can take a PartChild. This projection exists only for
// the two property commands and references the independently captured graph.
struct PropertyView {
    Audio* direct = nullptr;
    audio_event_geometry::Opaque* part = nullptr;
    audio_event_geometry::PartChild* child = nullptr;
    const char* bind(Graph& frame, const Scope& scope) {
        if (!scope.part) {
            for (auto& a : frame.audio) if (a.id == scope.event) { direct = &a; return nullptr; }
            return "audio_properties_event_or_native_gain_invalid";
        }
        for (auto& p : frame.opaque) {
            if (p.id != scope.part || strcmp(p.kind, "audio_part")) continue;
            if (!p.childrenKnown) return p.childrenIssue ? p.childrenIssue : "part_contents_unverified";
            if (p.editIssue) return p.editIssue;
            for (auto& row : p.children) {
                if (row.id != scope.event) continue;
                if (row.editIssue) return row.editIssue;
                if (!p.content || !row.detail || row.detail->id != scope.event ||
                    row.detail->parent != p.id || !row.detail->payload.complete) return "part_child_identity_unverified";
                part = &p;
                child = &row;
                return nullptr;
            }
        }
        return "explicit_event_not_found_in_given_audio_part";
    }
    uintptr_t id() const { return direct ? direct->id : child->id; }
    audio_event_payload::Snapshot& snapshot() const { return direct ? direct->payload : child->detail->payload; }
    std::string token() const {
        if (direct) return audio_event_geometry::token(*direct);
        // Use the existing complete payload digest, including fades, link attributes
        // and clip identity. A private value carrier never joins the timeline graph.
        Audio carrier{};
        carrier.id = child->id;
        carrier.payload = snapshot();
        std::string bytes = "Audio-part-child-properties-v1";
        bytes += audio_event_geometry::token(carrier);
        const auto append = [&](const auto& v) { bytes.append((const char*)&v, sizeof(v)); };
        append(part->id); append(part->parent); append(part->content); append(part->vt); append(part->parentFlags);
        append(part->start); append(part->length); append(part->seconds); append(part->children.size());
        append(child->start); append(child->length); append(part->name.size());
        bytes.append((const char*)part->name.data(), part->name.size()*sizeof(wchar_t));
        bytes.append((const char*)child->name.data(), child->name.size()*sizeof(wchar_t));
        return piano_time::digest(bytes);
    }
};

static void emitProperties(FILE* f, const PropertyView& audio, const ProjectFrame* detail = nullptr) {
    const auto& payload = audio.snapshot();
    const float gain = linearGain(payload.gainBits);
    fprintf(f, "{\"event_ref\":\"%llx\",\"state_token\":\"%s\",\"gain_db\":",
        static_cast<unsigned long long>(audio.id()), audio.token().c_str());
    if (gain > 0) fprintf(f, "%.9g", toDb(gain)); else fputs("null", f);
    fprintf(f, ",\"gain_native_linear\":%.9g,\"gain_silent\":%s,\"muted\":%s,"
        "\"editable_gain_min_db\":%.0f,\"editable_gain_max_db\":%.0f",
        gain, truth(gain == 0), truth(isMuted(payload.flags)), minimumGainDb, maximumGainDb);
    if (audio.part) {
        fprintf(f,",\"part_ref\":\"%llx\",\"track_ref\":\"%llx\",\"parent_content_verified\":true,"
                  "\"verified_part_children\":%zu", (unsigned long long)audio.part->id,
                  (unsigned long long)audio.part->parent, audio.part->children.size());
    } else if (detail) emitVolumeModel(f,*audio.direct,*detail);
    fputc('}',f);
}

// Keep the caller's order. Do not scan the full project once per target.
static const char* bindGroup(Graph& frame, const PropertyGroup& group, std::vector<PropertyView>& views) {
    views.resize(group.items.size());
    if (views.size() == 1) return views.front().bind(frame, group.items.front().scope);
    size_t found = 0;
    for (auto& event : frame.audio) {
        auto it = group.positions.find(event.id);
        if (it == group.positions.end()) continue;
        views[it->second].direct = &event;
        ++found;
    }
    return found == views.size() ? nullptr : "audio_properties_event_or_native_gain_invalid";
}

static void emitGroup(FILE* f, const std::vector<PropertyView>& views, const std::vector<uint8_t>* changed=nullptr) {
    fputs(",\"events\":[", f);
    for (size_t i = 0; i < views.size(); ++i) {
        if (i) fputc(',', f);
        emitProperties(f, views[i]);
    }
    fputc(']', f);
    if (changed) {
        fputs(",\"changes\":[", f);
        for (size_t i = 0; i < changed->size(); ++i) {
            if (i) fputc(',', f);
            fputs(truth((*changed)[i] != 0), f);
        }
        fputc(']', f);
    }
}

static void inspect(FILE* f, const char* wire) {
    PropertyGroup group;
    if (!wire || !group.decode(wire, false) || group.items.front().scope.pid != GetCurrentProcessId() ||
        !liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || p0_audio_event::deletionInFlight) {
        controlError(f, "explicit_current_audio_properties_pid_root_and_event_required");
        return;
    }
    const Scope& scope = group.items.front().scope;
    ProjectFrame project;
    if (!profile(project.runtime.image) || !audioGeometryBinary(project.host()) || !project.open(scope)) {
        controlError(f, project.error ? project.error : "exact_native_audio_properties_profile_required");
        return;
    }
    Graph frame, second;
    if (!snapshotTwiceLite(project, frame, second, scope.event, scope.part != 0, &group.positions)) {
        controlError(f, frame.error ? frame.error : "stable_typed_audio_properties_snapshots_required");
        return;
    }
    std::vector<PropertyView> views;
    if (const auto issue = bindGroup(frame, group, views)) { controlError(f,issue); return; }
    for (const auto& audio : views) {
        if (linearGain(audio.snapshot().gainBits) < 0) {
            controlError(f, "audio_properties_event_or_native_gain_invalid");
            return;
        }
    }
    fputs("\"ok\":true,\"read_only\":true,\"supported_properties\":[\"gain_db\",\"muted\"]", f);
    if (views.size() > 1) {
        emitGroup(f, views);
    } else {
        fputs(",\"properties\":", f);
        emitProperties(f, views.front(), &project);
    }
    fputc(',', f);
    audio_event_geometry::emitCaptureDiagnostics(f, frame, second);
    fputc('}', f);
}

enum class Kind { Gain, Mute };
struct Command {
    Kind kind;
    uintptr_t event;
    uintptr_t owner;
    uint32_t value;
};

static bool commandMatches(uintptr_t image, uintptr_t native, const Command& expected) {
    const bool gain = expected.kind == Kind::Gain;
    const uintptr_t vtable = gain ? 0x5f9afa0 : 0x61d2b90;
    uint16_t flags = 0;
    if (!pointer(native, image + vtable) || !pointer(native + 0x10, image + vtable + 0x108) ||
        !read(native + 0x20, flags) || flags != 1 || !pointer(native + 0x28, expected.event) ||
        !pointer(native + 0x30, expected.owner)) {
        return false;
    }
    if (gain) {
        uint32_t value = 0;
        return read(native + 0x38, value) && value == expected.value;
    }
    uint8_t value = 0;
    return read(native + 0x38, value) && value == expected.value;
}

static bool queue(BridgeUnknown* edit, uintptr_t image, const Command& expected) {
    using Allocate = void* (*)(size_t);
    using Queue = void (*)(void*, void*);
    using Gain = void* (*)(void*, void*, void*, float);
    using Mute = void* (*)(void*, void*, void*, bool);
    const auto native = reinterpret_cast<Allocate>(image + 0x4ccb324)(0x40);
    if (!native) return false;
    const auto event = reinterpret_cast<void*>(expected.event);
    const auto owner = reinterpret_cast<void*>(expected.owner);
    auto command = expected.kind == Kind::Gain
        ? reinterpret_cast<Gain>(image + 0x1e42710)(native, event, owner, linearGain(expected.value))
        : reinterpret_cast<Mute>(image + 0x31737a0)(native, event, owner, expected.value != 0);
    if (command != native || !commandMatches(image, reinterpret_cast<uintptr_t>(native), expected)) {
        reinterpret_cast<BridgeUnknown*>(native)->release();
        return false;
    }
    auto aggregate = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(edit) - 0x10);
    reinterpret_cast<Queue>(image + 0x3183740)(aggregate, command);
    return true;
}

static bool queued(BridgeUnknown* edit, uintptr_t image, const std::vector<Command>& expected) {
    const auto primary = reinterpret_cast<uintptr_t>(edit) - 0x10;
    uintptr_t macro = 0, node = 0, tail = 0;
    int count = 0;
    if (!audio_event_geometry::privateAggregate(edit, reinterpret_cast<const unsigned char*>(image), false) ||
        !read(primary + 0x28, macro) || !pointer(macro, image + 0x5ee1460) ||
        !pointer(macro + 0x10, image + 0x5ee1568) || !pointer(macro + 0x30, image + 0x5f36738) ||
        !read(macro + 0x40, count) || count != static_cast<int>(expected.size()) ||
        !read(macro + 0x48, node) || !read(macro + 0x50, tail)) {
        return false;
    }
    uintptr_t previous = 0;
    for (const auto& item : expected) {
        uintptr_t native = 0, next = 0;
        if (!node || !pointer(node + 0x10, previous) || !read(node + 8, native) ||
            !commandMatches(image, native, item) || !read(node, next)) {
            return false;
        }
        previous = node;
        node = next;
    }
    return !node && previous == tail;
}

static void editProperties(FILE* f, unsigned long long requestId, const char* wire) {
    PropertyGroup group;
    const auto fail = [&](const char* error) {
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"effect_verified\":false,"
            "\"receipt_preserved\":false,\"automatic_retry\":false,\"error\":", f);
        jsonString(f, error);
        fputc('}', f);
    };
    if (!wire || !group.decode(wire, true) || group.items.front().scope.pid != GetCurrentProcessId() || !requestId) {
        fail("explicit_audio_properties_target_state_token_and_gain_or_mute_required");
        return;
    }
    if (!liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || p0_audio_event::deletionInFlight) {
        fail("native_audio_properties_host_thread_unavailable");
        return;
    }
    const p0_audio_event::DeleteCall synchronizesAudioEdits;
    const Request& request = group.items.front();
    audio_event_geometry::CaptureCacheScope captureReuse(request.scope.event);
    for (const auto& e : group.positions) audio_event_geometry::captureCache().freshCopies.insert(e.first);
    audio_event_geometry::PartContentsScope hydrate(request.scope.part != 0);
    ProjectFrame project;
    project.takeOk = true;   // build 46: written during a take (content read-back, take keys; owner: recording never blocks)
    const auto image = project.runtime.image;
    const auto host = project.host();
    if (!profile(image) || !audioGeometryBinary(host) ||
        !audio_history_write_profile::submitBinary(nativeWindowContextRead, image) || !project.open(request.scope)) {
        fail(project.error ? project.error : "exact_native_audio_properties_profile_required");
        return;
    }
    const auto stable = [&]() { return project.unchangedHistory() && !project.runtime.pending().any(); };
    auto before = std::make_shared<Graph>();
    // D149. Keep the independently captured second graph as the expected
    // snapshot, instead of destroying it and cloning the full first graph.
    // The before receipt remains untouched, with all native pins retained.
    Graph expected;
    audio_event_geometry::captureCache().propertySource = before;
    if (!stable() || !captureGraph(project.project.value, host, *before) ||
        !captureGraph(project.project.value, host, expected, {}, false, before.get()) ||
        !audio_event_geometry::same(*before, expected) || !project.unchangedHistory()) {
        fail(before->error ? before->error : "fresh_audio_properties_graph_and_no_pending_receipts_required");
        return;
    }
    std::vector<PropertyView> current, wanted;
    if (const auto issue = bindGroup(*before, group, current)) { fail(issue); return; }
    if (const auto issue = bindGroup(expected, group, wanted)) { fail(issue); return; }
    constexpr uint32_t stockMuteLockMask = 1u << 14;
    // Hold every original event and owner until Submit has returned. These
    // native leases are never copied or moved as the command array grows.
    std::vector<audio_context_probe::Target> leases(group.items.size());
    std::vector<Command> commands;
    std::vector<uint8_t> changed(group.items.size());
    const p0_audio_event::Request scope{request.scope.pid, request.scope.root, {}};
    for (size_t i = 0; i < group.items.size(); ++i) {
        const auto& item = group.items[i];
        const auto& audio = current[i];
        const auto& payload = audio.snapshot();
        if (audio.token() != item.stateToken || linearGain(payload.gainBits) < 0) {
            fail("stale_or_unqualified_audio_properties_target");
            return;
        }
        const auto goal = desired(item, payload.gainBits, payload.flags);
        if (!goal.gainChange && !goal.muteChange) continue;
        changed[i] = 1;
        p0_audio_event::RemoveCommand roles;
        if ((payload.flags & stockMuteLockMask) || (audio.direct &&
            !p0_audio_event::resolve(project.project.value, *before, *audio.direct, scope, host, leases[i], roles))) {
            fail("editable_exact_audio_event_parent_content_and_clip_required");
            return;
        }
        if (audio.part) roles = {payload.primary, audio.part->content};
        auto& next = wanted[i].snapshot();
        if (&next == &payload) {
            fail("expected_audio_properties_readback_frame_unavailable");
            return;
        }
        next.gainBits = goal.gain;
        next.flags = goal.flags;
        if (goal.gainChange) commands.push_back({Kind::Gain, roles.event, payload.sourceClip, goal.gain});
        if (goal.muteChange) commands.push_back({Kind::Mute, roles.event, roles.owner, goal.flags & mutedFlag ? 1u : 0u});
    }
    if (commands.empty()) {
        if (!stable()) {
            fail("audio_properties_project_or_history_changed_before_noop_readback");
            return;
        }
        fputs("\"ok\":true,\"submitted\":false,\"submit_count\":0,\"effect_verified\":true,\"changed\":false,"
              "\"receipt_preserved\":false,\"automatic_retry\":false,\"after\":", f);
        emitProperties(f, current.front());
        if (current.size() > 1) emitGroup(f, current, &changed);
        fputc('}', f);
        return;
    }

    const auto own = [](BridgeUnknown* p) {
        return std::shared_ptr<BridgeUnknown>(p, [](BridgeUnknown* entry) { if (entry) entry->release(); });
    };
    const auto historyPin = own(nlPinHistory(project.history, host));
    const auto entryBeforePin = own(project.top ? partLengthRetainHistoryEntry(project.top) : nullptr);
    if (!historyPin || (project.top && !entryBeforePin)) {
        fail("exact_audio_properties_history_references_required");
        return;
    }
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    MidiDynamicRef edit(nullptr);
    if (!stable() || slot<Lookup>(liveBroker, 3)(liveBroker, editAggregateID, reinterpret_cast<void**>(&edit.value)) != OK ||
        !edit.value || !pointer(reinterpret_cast<uintptr_t>(edit.value), image + 0x61d3c30) ||
        slot<Result (*)(void*, int)>(edit.value, 3)(edit.value, 0) != OK ||
        !audio_event_geometry::privateAggregate(edit.value, host, true)) {
        fail("private_empty_mode_zero_audio_edit_required");
        return;
    }
    for (const auto& command : commands) {
        if (!queue(edit.value, image, command)) {
            fail("original_native_audio_property_command_queue_failed");
            return;
        }
    }
    auto after = std::make_shared<Graph>();
    Graph check;
    if (!queued(edit.value, image, commands) || !captureGraph(project.project.value, host, check, {}, false, before.get()) ||
        !audio_event_geometry::same(*before, check) || !stable()) {
        fail("audio_properties_queue_or_project_changed_before_submit");
        return;
    }

    auto& receipt = audio_event_geometry::receipt;
    wchar_t label[256]{};
    swprintf_s(label, L"Codex Audio Event properties %lu %llu", GetCurrentProcessId(), requestId);
    audio_event_geometry::clear();
    audio_event_geometry::receiptRequest = requestId;
    receipt.kind = ReceiptKind::Properties;
    receipt.root = request.scope.root;
    receipt.target = request.scope.event;
    receipt.history = reinterpret_cast<uintptr_t>(project.history);
    receipt.previous = reinterpret_cast<uintptr_t>(project.top);
    receipt.depthBefore = audio_event_geometry::historyDepth(receipt.history);   // R59 (build 47)
    receipt.projectPin = audio_event_geometry::pin(project.project.value);
    receipt.historyPin = historyPin;
    receipt.previousPin = entryBeforePin;
    receipt.before = before;
    receipt.unowned = true;
    wcscpy_s(receipt.label, label);
    { audio_event_geometry::CaptureCacheSubmitPause submitPause; bridge_edit::submit(edit.value, project.project.value, label); }   // build 54.1: cache off during Submit

    const auto top = project.stillActive() ? bridge_edit::top<Entry>(project.history) : nullptr;
    receipt.entry = reinterpret_cast<uintptr_t>(top);
    receipt.depthAfter = audio_event_geometry::historyDepth(receipt.history);
    if (top && top != project.top && supportedHistoryEntry(top) && partLengthHistoryEntryState(top, 1) &&
        ownedHistoryLabel(top, label)) {
        receipt.entryPin = own(partLengthRetainHistoryEntry(top));
    }
    audio_event_geometry::captureCache().propertySource = after;
    const bool complete = captureGraph(project.project.value, host, *after, {}, false, before.get()) &&
        captureGraph(project.project.value, host, check, {}, false, after.get()) &&
        audio_event_geometry::same(*after, check) &&
        project.stillActive() && bridge_edit::top<Entry>(project.history) == top;
    if (complete) receipt.after = after;
    receipt.applied = receipt.entryPin != nullptr;
    receipt.unowned = !receipt.applied;
    std::vector<PropertyView> observed;
    const bool effect = complete && audio_event_geometry::same(expected, *after) && !bindGroup(*after, group, observed);
    const bool owned = audio_event_geometry::owned(project.project.value, project.history, true);
    receipt.verified = effect && owned;
    const auto settled = audio_event_geometry::settleByContent(effect, owned, complete, before.get(), complete ? after.get() : nullptr);   // build 46a

    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":%zu,"
        "\"effect_verified\":%s,\"native_history_owned\":%s,\"complete_and_stable_after\":%s,"
        "\"receipt_preserved\":%s,\"automatic_retry\":false,\"owned_entry\":\"%llx\","
        "\"audio_properties_request_id\":%llu,\"after\":", truth(audio_event_geometry::settledOk(settled)), commands.size(),
        truth(effect), truth(owned), truth(complete), truth(audio_event_geometry::settledKeepsReceipt(settled)), static_cast<unsigned long long>(receipt.entry), requestId);
    if (effect) {
        emitProperties(f, observed.front());
        if (observed.size() > 1) emitGroup(f, observed, &changed);
    } else fputs("null", f);
    fputs(",\"error\":", f);
    audio_event_geometry::emitSettledError(f, settled, "submitted_audio_properties_effect_or_history_unverified");
    audio_event_geometry::emitSettled(f, settled);
    audio_event_geometry::emitCaptureSteps(f);
    fputc('}', f);
    audio_event_geometry::finishSettled(settled);
}

static void control(FILE* f, const char* wire, const char* operation) {
    audio_geometry_owned_retain::Request request;
    const auto& receipt = audio_event_geometry::receipt;
    const bool parsed = audio_geometry_owned_retain::parse(wire, request)
        || (!strcmp(operation, "inspect") && !receipt.entry && p0_audio_event::inspectUnknown(wire, request));
    if (!parsed || request.pid != GetCurrentProcessId() || p0_audio_event::deletionInFlight ||
        !bridgeThread || GetCurrentThreadId() != bridgeThread || receipt.kind != ReceiptKind::Properties ||
        request.root != receipt.root || request.entry != receipt.entry ||
        request.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_audio_properties_receipt_identity_required_no_control");
        return;
    }
    if (!strcmp(operation, "retain") && receipt.verified) {
        p0_audio_event::releaseDeleteReceipt();
        fputs("\"ok\":true,\"receipt_released\":true,\"effect_verified\":true,"
            "\"history_command_called\":false,\"saved\":false}", f);
        return;
    }
    // Recovery must compare the same hydrated Part graph as the submitted command.
    const bool child = receipt.before && receipt.before->seen.count(receipt.target) == 0;
    audio_event_geometry::PartContentsScope hydrate(child);
    audio_event_geometry::control(f, operation, request.root, request.entry, request.request, ReceiptKind::Properties);
}

static void acknowledge(FILE* f, const char* wire) {
    p0_audio_event::Acknowledgment acknowledgment;
    const auto& receipt = audio_event_geometry::receipt;
    if (!wire || !p0_audio_event::parseAcknowledgment(wire, acknowledgment) ||
        acknowledgment.pid != GetCurrentProcessId() || !bridgeThread || GetCurrentThreadId() != bridgeThread ||
        p0_audio_event::deletionInFlight || receipt.kind != ReceiptKind::Properties || receipt.verified ||
        acknowledgment.root != receipt.root || acknowledgment.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_unverified_audio_properties_receipt_required_no_release");
        return;
    }
    const bool knownEntry = receipt.applied;
    p0_audio_event::releaseDeleteReceipt();
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"effect_verified\":false,"
        "\"had_owned_history_entry\":%s,\"result_still_unverified\":true,"
        "\"history_command_called\":false,\"saved\":false,\"automatic_retry\":false}", truth(knownEntry));
}

}  // namespace p0_audio_event_properties
