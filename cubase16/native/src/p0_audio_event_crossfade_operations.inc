#include "bridge-edit-ambient.hpp"
#include "p0_audio_event_crossfade_profiles.hpp"

namespace p0_audio_event_crossfade {

using audio_event_geometry::Audio;
using audio_event_geometry::Graph;
using audio_event_geometry::ReceiptKind;
using audio_event_geometry::captureGraph;
using p0_audio_event::pointer;
using p0_audio_event::read;
using p0_audio_event::truth;
using p0_audio_event_fades::captureLinear;
using p0_audio_event_fades::linked;
using p0_audio_event_fades::matchesShape;
using p0_audio_event_fades::ordinary;
using p0_audio_event_fades::own;
using p0_audio_event_fades::secondsPerNative;
using p0_audio_event_properties::Entry;
using p0_audio_event_properties::ProjectFrame;
using p0_audio_event_properties::Scope;
using p0_audio_event_properties::snapshotTwice;

struct Request {
    Scope scope;
    uintptr_t right = 0;
    std::string leftToken, rightToken;
};

static bool parse(std::string_view wire, Request& request) {
    using p0_audio_event::number;
    using p0_audio_event::take;
    std::string_view field, token;
    if (wire.size() > 320 ||
        !take(wire, "expected_pid=", field) || !number(field, request.scope.pid, 10) ||
        !take(wire, "expected_root=", field) || !number(field, request.scope.root, 16) ||
        !take(wire, "left_event_id=", field) || !number(field, request.scope.event, 16) ||
        !take(wire, "right_event_id=", field) || !number(field, request.right, 16) ||
        request.scope.event == request.right || !take(wire, "left_token=", token) ||
        wire.substr(0, 12) != "right_token=") {
        return false;
    }
    const auto right = wire.substr(12);
    const auto stateToken = [](std::string_view value) {
        return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
    };
    if (!stateToken(token) || !stateToken(right)) return false;
    request.leftToken = token;
    request.rightToken = right;
    return true;
}

struct Prepared {
    std::array<uintptr_t, 2> curves{};
    std::array<double, 2> lengths{};
    double overlap = 0;
};

static bool matchesDuration(double seconds, double expected) {
    return std::isfinite(seconds) && std::abs(seconds - expected) <=
        16 * std::numeric_limits<double>::epsilon() * (std::max)(1.0, std::abs(expected));
}

static bool initialEvent(const Audio& audio, bool out, uintptr_t image) {
    const auto& attributes = audio.payload.attributeFrame;
    const auto& fade = audio.payload.fades[out ? 1 : 0];
    return (audio.payload.flags & 0x4000) == 0 && attributes.enumerated && attributes.valuesComplete &&
        attributes.count == 0 && !fade.id && !linked(audio, image) && secondsPerNative(audio) > 0;
}

static bool preparedCommand(uintptr_t command, uintptr_t image, const Audio& left, const Audio& right,
                            Prepared& prepared) {
    uint16_t flags = 0;
    uintptr_t node = 0, tail = 0, previous = 0;
    int count = 0;
    const auto owner = left.context.parentOwner;
    if (!pointer(command, image + 0x5f99848) || !pointer(command + 0x10, image + 0x5f99950) ||
        !read(command + 0x20, flags) || flags != 1 || !pointer(command + 0x30, image + 0x5f36738) ||
        !pointer(command + 0x58, left.payload.primary) || !pointer(command + 0x60, right.payload.primary) ||
        !pointer(command + 0x68, owner) || !read(command + 0x40, count) || count != 4 ||
        !read(command + 0x48, node) || !read(command + 0x50, tail)) {
        return false;
    }

    // The stock asymmetric command installs the Out curve and length, then the In curve and length.
    constexpr uintptr_t expectedVtables[] = {0x5f99578, 0x5f99410, 0x5f99140, 0x5f98fd8};
    for (size_t i = 0; i < 4; ++i) {
        const bool before = i < 2;
        const auto& input = before ? left : right;
        const auto side = i / 2;
        const auto vtable = image + expectedVtables[i];
        uintptr_t member = 0, next = 0;
        if (!node || !pointer(node + 0x10, previous) || !read(node + 8, member) ||
            !pointer(member, vtable) || !pointer(member + 0x10, vtable + 0x108) ||
            !read(member + 0x20, flags) || flags != 1 ||
            !pointer(member + 0x28, input.payload.primary) || !pointer(member + 0x30, owner) ||
            !read(node, next)) {
            return false;
        }
        if (i % 2 == 0) {
            auto& curve = prepared.curves[side];
            if (!read(member + 0x38, curve) ||
                !matchesShape(captureLinear(audio_event_geometry::read, nullptr, curve, image), before)) return false;
        } else {
            auto& length = prepared.lengths[side];
            if (!read(member + 0x38, length) || !std::isfinite(length) || length <= 0 ||
                length > input.payload.rawLength ||
                !matchesDuration(length * secondsPerNative(input), prepared.overlap)) return false;
        }
        previous = node;
        node = next;
    }
    return !node && previous == tail && prepared.curves[0] != prepared.curves[1];
}

static bool outerQueue(BridgeUnknown* edit, uintptr_t image, uintptr_t command) {
    const auto primary = reinterpret_cast<uintptr_t>(edit) - 0x10;
    uintptr_t macro = 0, node = 0;
    int count = 0;
    return audio_event_geometry::privateAggregate(edit, reinterpret_cast<const unsigned char*>(image), false) &&
        read(primary + 0x28, macro) && pointer(macro, image + 0x5ee1460) &&
        pointer(macro + 0x10, image + 0x5ee1568) && pointer(macro + 0x30, image + 0x5f36738) &&
        read(macro + 0x40, count) && count == 1 && read(macro + 0x48, node) && node &&
        pointer(macro + 0x50, node) && pointer(node, 0) && pointer(node + 0x10, 0) && pointer(node + 8, command);
}

static bool checkedLink(const Audio& audio, const Audio& peer, bool next, uintptr_t image) {
    const auto& attributes = audio.payload.attributeFrame;
    if (!attributes.valuesComplete || !attributes.enumerated || attributes.count != 1 ||
        attributes.items.size() != 1) return false;
    const auto& item = attributes.items[0];
    using Getter = void* (*)(void*);
    const auto getter = reinterpret_cast<Getter>(image + (next ? 0x1e2b1c0 : 0x1e2b1e0));
    return item.complete && item.kind == 3 && item.key == (next ? nextKey : previousKey) &&
        item.type == (next ? nextType : previousType) && item.raw == peer.payload.primary &&
        reinterpret_cast<uintptr_t>(getter(reinterpret_cast<void*>(audio.payload.primary))) == peer.payload.primary;
}

static bool effect(const Graph& before, const Graph& after, uintptr_t image, const Audio& left, const Audio& right,
                   const Prepared& expected) {
    auto projected = after;
    const Audio* sources[] = {&left, &right};
    for (size_t i = 0; i < 2; ++i) {
        const auto source = sources[i];
        const auto peer = sources[1 - i];
        const bool out = i == 0;
        const auto event = std::find_if(projected.audio.begin(), projected.audio.end(),
            [&](const Audio& row) { return row.id == source->id; });
        if (event == projected.audio.end() || !checkedLink(*event, *peer, out, image)) return false;
        auto& fade = event->payload.fades[out ? 1 : 0];
        if (!ordinary(fade, out) || fade.curve[0] != expected.curves[i] ||
            !matchesDuration(fade.linear[0].length * secondsPerNative(*event), expected.overlap) ||
            !matchesDuration(fade.linear[0].length, expected.lengths[i])) return false;
        fade = source->payload.fades[out ? 1 : 0];
        event->payload.attributes = source->payload.attributes;
        event->payload.attributeFrame = source->payload.attributeFrame;
    }
    return audio_event_geometry::same(before, projected);
}

static void create(FILE* f, unsigned long long requestId, const char* wire) {
    Request request;
    const auto fail = [&](const char* error) {
        fputs("\"ok\":false,\"submitted\":false,\"submit_count\":0,\"effect_verified\":false,"
            "\"automatic_retry\":false,\"error\":", f);
        jsonString(f, error);
        fputc('}', f);
    };
    if (!wire || !parse(wire, request) || request.scope.pid != GetCurrentProcessId() || !requestId) {
        fail("explicit_crossfade_pair_project_identity_and_event_state_tokens_required");
        return;
    }
    if (!liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || p0_audio_event::deletionInFlight) {
        fail("native_crossfade_host_thread_unavailable");
        return;
    }
    const p0_audio_event::DeleteCall synchronizesAudioEdits;
    audio_event_geometry::CaptureCacheScope captureReuse(request.scope.event, request.right);
    ProjectFrame project;
    project.takeOk = true;   // build 46: written during a take (content read-back, take keys; owner: recording never blocks)
    const auto image = project.runtime.image;
    const auto host = project.host();
    if (!profile(image) || !audioGeometryBinary(host) ||
        !audio_history_write_profile::submitBinary(nativeWindowContextRead, image) || !project.open(request.scope)) {
        fail(project.error ? project.error : "exact_native_crossfade_profile_required");
        return;
    }
    const auto stable = [&]() { return project.unchangedHistory() && !project.runtime.pending().any(); };
    auto before = std::make_shared<Graph>();
    if (!stable() || !snapshotTwice(project, *before)) {
        fail(before->error ? before->error : "fresh_audio_crossfade_graph_and_no_pending_receipts_required");
        return;
    }
    const auto left = audio_event_geometry::find(*before, request.scope.event);
    const auto right = audio_event_geometry::find(*before, request.right);
    audio_context_probe::Target leftTarget, rightTarget;
    p0_audio_event::RemoveCommand leftRole, rightRole;
    const p0_audio_event::Request scope{request.scope.pid, request.scope.root, {}};
    if (!left || !right || audio_event_geometry::token(*left) != request.leftToken ||
        audio_event_geometry::token(*right) != request.rightToken ||
        !initialEvent(*left, true, image) || !initialEvent(*right, false, image) ||
        !p0_audio_event::resolve(project.project.value, *before, *left, scope, host, leftTarget, leftRole) ||
        !p0_audio_event::resolve(project.project.value, *before, *right, scope, host, rightTarget, rightRole) ||
        leftRole.owner != rightRole.owner || !audio_context_probe::csame(left->context.parent, right->context.parent) ||
        !partialOverlap(left->context.parentStart, left->formalEnd, right->context.parentStart, right->formalEnd)) {
        fail("fresh_unlinked_partially_overlapping_audio_pair_on_same_track_required");
        return;
    }
    MidiDynamicRef context(normalLeftPrimary(leftTarget.parent, host));
    if (!context.value || !audio_context_probe::contextRole(context.value, host)) {
        fail("crossfade_requires_exact_parent_meditcontext");
        return;
    }
    const auto historyPin = own(nlPinHistory(project.history, host));
    const auto previousPin = own(project.top ? partLengthRetainHistoryEntry(project.top) : nullptr);
    if (!historyPin || (project.top && !previousPin)) {
        fail("exact_crossfade_history_references_required");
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

    using Allocate = void* (*)(size_t);
    using Ctor = void* (*)(void*, void*, void*, void*, bool);
    const auto memory = reinterpret_cast<Allocate>(image + 0x4ccb324)(0x70);
    if (!memory) {
        fail("native_crossfade_command_allocation_failed");
        return;
    }
    const auto native = reinterpret_cast<Ctor>(image + 0x1e40750)(memory,
        reinterpret_cast<void*>(leftRole.event), reinterpret_cast<void*>(rightRole.event), context.value, false);
    MidiDynamicRef command(reinterpret_cast<BridgeUnknown*>(memory));
    const auto address = reinterpret_cast<uintptr_t>(memory);
    Prepared prepared;
    prepared.overlap = left->formalEnd - right->context.parentStart;
    if (native != memory || !preparedCommand(address, image, *left, *right, prepared)) {
        fail("stock_nested_crossfade_commands_require_qualified_linear_presets_and_exact_overlap");
        return;
    }
    using Queue = void (*)(void*, void*);
    auto aggregate = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(edit.value) - 0x10);
    reinterpret_cast<Queue>(image + 0x3183740)(aggregate, native);
    command.value = nullptr;
    auto after = std::make_shared<Graph>();
    Graph check;
    if (!outerQueue(edit.value, image, address) || !preparedCommand(address, image, *left, *right, prepared) ||
        !captureGraph(project.project.value, host, check) ||
        !audio_event_geometry::same(*before, check) || !stable()) {
        fail("stock_crossfade_native_queue_or_project_frame_changed_before_submit");
        return;
    }

    auto& receipt = audio_event_geometry::receipt;
    wchar_t label[256]{};
    swprintf_s(label, L"Codex Audio Event crossfade %lu %llu", GetCurrentProcessId(), requestId);
    audio_event_geometry::clear();
    audio_event_geometry::receiptRequest = requestId;
    receipt.kind = ReceiptKind::Crossfade;
    receipt.root = request.scope.root;
    receipt.target = request.scope.event;
    receipt.history = reinterpret_cast<uintptr_t>(project.history);
    receipt.previous = reinterpret_cast<uintptr_t>(project.top);
    receipt.depthBefore = audio_event_geometry::historyDepth(receipt.history);   // R59 (build 47)
    receipt.projectPin = audio_event_geometry::pin(project.project.value);
    receipt.historyPin = historyPin;
    receipt.previousPin = previousPin;
    receipt.before = before;
    receipt.unowned = true;
    wcscpy_s(receipt.label, label);
    { audio_event_geometry::CaptureCacheSubmitPause submitPause; bridge_edit::submit(edit.value, project.project.value, label); }   // build 54.1: cache off during Submit

    const auto top = project.stillActive() ? bridge_edit::top<Entry>(project.history) : nullptr;
    receipt.entry = reinterpret_cast<uintptr_t>(top);
    receipt.depthAfter = audio_event_geometry::historyDepth(receipt.history);
    if (top && top != project.top && supportedHistoryEntry(top) &&
        partLengthHistoryEntryState(top, 1) && ownedHistoryLabel(top, label)) {
        receipt.entryPin = own(partLengthRetainHistoryEntry(top));
    }
    const bool complete = captureGraph(project.project.value, host, *after) &&
        captureGraph(project.project.value, host, check) && audio_event_geometry::same(*after, check) &&
        project.stillActive() && bridge_edit::top<Entry>(project.history) == top;
    if (complete) receipt.after = after;
    receipt.applied = receipt.entryPin != nullptr;
    receipt.unowned = !receipt.applied;
    const bool verified = complete && effect(*before, *after, image, *left, *right, prepared);
    const bool owned = audio_event_geometry::owned(project.project.value, project.history, true);
    receipt.verified = verified && owned;
    const auto settled = audio_event_geometry::settleByContent(verified, owned, complete, before.get(), complete ? after.get() : nullptr);   // build 46a

    fprintf(f, "\"ok\":%s,\"submitted\":true,\"submit_count\":1,\"queued_commands\":1,"
        "\"nested_commands\":4,\"effect_verified\":%s,\"native_history_owned\":%s,"
        "\"complete_and_stable_after\":%s,\"receipt_preserved\":%s,\"automatic_retry\":false,"
        "\"audio_crossfade_request_id\":%llu,\"owned_entry\":\"%llx\","
        "\"left_event_ref\":\"%llx\",\"right_event_ref\":\"%llx\",\"overlap_seconds\":%.17g,\"after\":",
        truth(audio_event_geometry::settledOk(settled)), truth(verified), truth(owned), truth(complete), truth(audio_event_geometry::settledKeepsReceipt(settled)),
        requestId, static_cast<unsigned long long>(receipt.entry), static_cast<unsigned long long>(left->id),
        static_cast<unsigned long long>(right->id), prepared.overlap);
    if (verified) {
        fputs("{\"left\":", f);
        p0_audio_event_fades::emitFades(f, *audio_event_geometry::find(*after, left->id), image);
        fputs(",\"right\":", f);
        p0_audio_event_fades::emitFades(f, *audio_event_geometry::find(*after, right->id), image);
        fputc('}', f);
    } else {
        fputs("null", f);
    }
    fputs(",\"error\":", f);
    audio_event_geometry::emitSettledError(f, settled, "submitted_native_crossfade_effect_or_history_unverified");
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
    if (!parsed || request.pid != GetCurrentProcessId() || !bridgeThread || GetCurrentThreadId() != bridgeThread ||
        p0_audio_event::deletionInFlight || receipt.kind != ReceiptKind::Crossfade ||
        request.root != receipt.root || request.entry != receipt.entry ||
        request.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_audio_crossfade_receipt_identity_required_no_control");
        return;
    }
    if (!strcmp(operation, "retain") && receipt.verified) {
        p0_audio_event::releaseDeleteReceipt();
        fputs("\"ok\":true,\"receipt_released\":true,\"effect_verified\":true,"
            "\"history_command_called\":false,\"saved\":false}", f);
        return;
    }
    audio_event_geometry::control(f, operation, request.root, request.entry, request.request, ReceiptKind::Crossfade);
}

static void acknowledge(FILE* f, const char* wire) {
    p0_audio_event::Acknowledgment acknowledgment;
    const auto& receipt = audio_event_geometry::receipt;
    if (!wire || !p0_audio_event::parseAcknowledgment(wire, acknowledgment) ||
        acknowledgment.pid != GetCurrentProcessId() || !bridgeThread || GetCurrentThreadId() != bridgeThread ||
        p0_audio_event::deletionInFlight || receipt.kind != ReceiptKind::Crossfade || receipt.verified ||
        acknowledgment.root != receipt.root || acknowledgment.request != audio_event_geometry::receiptRequest) {
        controlError(f, "exact_unverified_audio_crossfade_receipt_required_no_release");
        return;
    }
    const bool knownEntry = receipt.applied;
    p0_audio_event::releaseDeleteReceipt();
    fprintf(f, "\"ok\":true,\"receipt_released\":true,\"effect_verified\":false,"
        "\"had_owned_history_entry\":%s,\"result_still_unverified\":true,"
        "\"history_command_called\":false,\"saved\":false,\"automatic_retry\":false}", truth(knownEntry));
}

}  // namespace p0_audio_event_crossfade

// B51. Audio | Remove Fades operates on *all* selected events and both sides.
// The active Project must already own precisely the explicit, isolated pair.
// Run on its UI thread once. Never enqueue it for a later (different) selection.
namespace p0_audio_event_crossfade::unlink_pair {
constexpr const char* category = "Audio";
constexpr const char* command = "Remove Fades";

static bool isolated(const Audio& event, const Audio& peer, bool left, uintptr_t image) {
    const auto& data = event.payload;
    const auto& inner = data.fades[left ? 1 : 0];
    const auto& outer = data.fades[left ? 0 : 1];
    uintptr_t next = 0, prev = 0;
    return event.complete && data.complete && !(data.flags & 0x4000) &&
        outer.complete && !outer.id && inner.complete && inner.id && inner.curve[0] &&
        checkedLink(event, peer, left, image) && linked(event, image, &next, &prev) &&
        (left ? next == peer.payload.primary && !prev : prev == peer.payload.primary && !next);
}

static bool noThirdLink(const Graph& graph, const Audio& left, const Audio& right) {
    for (const auto& a : graph.audio) {
        if (a.id == left.id || a.id == right.id) continue;
        for (const auto& item : a.payload.attributeFrame.items) {
            if ((item.key == nextKey || item.key == previousKey) &&
                (item.raw == left.payload.primary || item.raw == right.payload.primary)) return false;
        }
    }
    // An unqualified direct peer on this track could conceal another link.
    const auto* row = p0_audio_event::nodeById(graph, left.id);
    if (!row) return false;
    for (const auto& other : graph.opaque)
        if (other.parent == row->parent && other.kind && !strcmp(other.kind,"audio_event")) return false;
    return true;
}

// The stock command can move the old curve from [0] to [1] in the inner
// wrapper (Pulse1 split after Remove Fades). Only [0] is the active fade.
// Compare everything else, including both *outer* wrappers and the inventory.
static bool removed(const Graph& before, const Graph& after, const Audio& left, const Audio& right, uintptr_t image) {
    auto projected = after;
    for (const auto* old : {&left, &right}) {
        auto found = std::find_if(projected.audio.begin(), projected.audio.end(),
            [old](const Audio& item) { return item.id == old->id; });
        if (found == projected.audio.end() || found->payload.primary != old->payload.primary ||
            linked(*found, image)) return false;
        auto& data = found->payload;
        const auto& attrs = data.attributeFrame;
        const auto side = old == &left ? 1u : 0u;
        auto& fade = data.fades[side];
        if (!attrs.enumerated || !attrs.valuesComplete || attrs.count || !attrs.items.empty() ||
            !fade.complete || fade.curve[0] ||
            (fade.id && fade.raw != p0_audio_event_fades::idleWrapperCoefficient)) return false;
        fade = old->payload.fades[side];
        data.attributes = old->payload.attributes;
        data.attributeFrame = old->payload.attributeFrame;
    }
    return audio_event_geometry::same(before, projected);
}

struct Receiver : project_part_selection_write::Context {
    ~Receiver() { clear(); }

    bool exact(const Request& req) {
        if (!active() || !bindWindow()) return false;
        // A Project row ownership witness alone is selection-only. Require
        // the formal command route too, as for native Project Glue / Repeat.
        const auto priority = explicit_project_route::match(recipients.ok, recipients.duplicate,
            recipients.windows[0], recipients.windows[1], window);
        if (!priority || (priority == 2 && !explicitProjectSoleRegistry(project))) return false;
        const auto identity = repeat_receiver::inspect(b, reinterpret_cast<uintptr_t>(service), nativeWindowContextRead);
        if (!identity.ok || (receiver.receiver && identity.receiver != receiver.receiver)) return false;
        receiver = identity;
        std::vector<uintptr_t> selected, other;
        return project_part_selection_write::captureSet(*this, selected, error, other) && other.empty() &&
            project_part_selection_write::sameSet(selected, {req.scope.event, req.right});
    }
};

static void run(FILE* f, unsigned long long rid, const char* arg) {
    const auto refuse = [f](const char* why) {
        fputs("\"ok\":false,\"write_attempted\":false,\"submitted\":false,\"submit_count\":0,"
              "\"automatic_retry\":false,\"effect_verified\":false,\"error\":", f);
        jsonString(f,why); fputc('}',f);
    };
    std::string_view wire = arg ? arg : "", hwnd;
    Request req;
    Receiver route;
    route.includeAudio = true;
    if (!rid || !p0_audio_event::take(wire,"hwnd=",hwnd) || !p0_audio_event::number(hwnd,route.hwnd,16) ||
        !parse(wire,req) || req.scope.pid != GetCurrentProcessId()) {
        refuse("explicit_Project_HWND_crossfade_pair_and_event_state_tokens_required"); return;
    }
    if (!liveBroker || !bridgeThread || GetCurrentThreadId() != bridgeThread || p0_audio_event::deletionInFlight ||
        pendingDispatchBusy() || commandIsDenied(category,command)) {
        refuse("Audio_Remove_Fades_command_or_UI_thread_unavailable"); return;
    }
    const p0_audio_event::DeleteCall guard;
    ProjectFrame frame;
    frame.takeOk = true;
    const auto image = frame.runtime.image;
    route.b = image;
    if (!profile(image) || !audioGeometryBinary(frame.host()) || !nativeWindowContextBinary(image) ||
        !project_part_selection_write::profile(image) || !project_part_selection::profile(image,nativeWindowContextRead) ||
        !repeat_receiver::profile(image,nativeWindowContextRead) || !repeat_recipient::profile(image,nativeWindowContextRead) ||
        !frame.open(req.scope)) {
        refuse(frame.error ? frame.error : "Audio_Remove_Fades_selection_or_command_profile_not_verified"); return;
    }
    route.project = currentProjectOwned();
    route.ownerPartIds = {req.scope.event, req.right};
    using Lookup = Result (*)(void*, const unsigned char*, void**);
    using Action = Result (*)(void*, const char*, const char*);
    const auto stable = [&](){return !pendingDispatchBusy() && !frame.runtime.pending().any() && frame.unchangedHistory();};
    if (!route.project || route.project != frame.project.value || !stable() ||
        slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&route.service)) != OK ||
        !route.service || !route.exact(req)) {
        refuse("active_Project_command_window_and_exact_Audio_pair_selection_required"); return;
    }
    auto before = std::make_shared<Graph>();
    {
        audio_event_geometry::CaptureCacheScope reuse(req.scope.event,req.right);
        if (!snapshotTwice(frame,*before)) {refuse("fresh_audio_graph_required_before_Remove_Fades");return;}
    }
    const auto* left = audio_event_geometry::find(*before,req.scope.event);
    const auto* right = audio_event_geometry::find(*before,req.right);
    if (!left || !right || audio_event_geometry::token(*left) != req.leftToken ||
        audio_event_geometry::token(*right) != req.rightToken) {
        refuse("crossfade_events_changed_before_Remove_Fades");return;
    }
    audio_context_probe::Target lt,rt;
    p0_audio_event::RemoveCommand lr,rr;
    const p0_audio_event::Request scope{req.scope.pid,req.scope.root,{}};
    if (!isolated(*left,*right,true,image) || !isolated(*right,*left,false,image) ||
        !partialOverlap(left->context.parentStart,left->formalEnd,right->context.parentStart,right->formalEnd) ||
        !noThirdLink(*before,*left,*right) ||
        !p0_audio_event::resolve(frame.project.value,*before,*left,scope,frame.host(),lt,lr) ||
        !p0_audio_event::resolve(frame.project.value,*before,*right,scope,frame.host(),rt,rr) ||
        lr.owner != rr.owner || !audio_context_probe::csame(left->context.parent,right->context.parent)) {
        refuse("isolated_reciprocal_crossfade_without_outer_fades_on_same_track_required");return;
    }
    // Follow command_dispatch.inc's enabled test, but do not use its deferred
    // thread. Bind and read the actual selected set again immediately before
    // slot 7. No worker queue, input pumping, key activation or selection writes.
    if (!stable() || !route.exact(req) || slot<Action>(route.service,8)(route.service,category,command) != OK) {
        refuse("Audio_Remove_Fades_not_enabled_for_current_Project_selection");return;
    }
    const auto depth = audio_event_geometry::historyDepth(reinterpret_cast<uintptr_t>(frame.history));
    auto after = std::make_shared<Graph>();
    {
        audio_event_geometry::CaptureCacheSubmitPause pause;
        if (!stable() || !route.exact(req)) {
            refuse("Project_selection_window_or_history_changed_before_Remove_Fades");return;
        }
        const int result = int(slot<Action>(route.service,7)(route.service,category,command));
        fprintf(f,"\"write_attempted\":true,\"submitted\":true,\"submit_count\":1,\"native_result\":%d,"
            "\"automatic_retry\":false,\"command\":\"Audio|Remove Fades\",",result);
    }
    const bool active = frame.stillActive();
    void* top = active ? bridge_edit::top<Entry>(frame.history) : nullptr;
    const auto depthAfter = active ? audio_event_geometry::historyDepth(reinterpret_cast<uintptr_t>(frame.history)) : -1;
    bool complete = false;
    if (active) {
        audio_event_geometry::CaptureCacheScope reuse(req.scope.event,req.right);
        Graph check;
        complete = captureGraph(frame.project.value,frame.host(),*after) &&
            captureGraph(frame.project.value,frame.host(),check) && audio_event_geometry::same(*after,check) &&
            frame.stillActive() && bridge_edit::top<Entry>(frame.history) == top;
    }
    const bool effect = complete && removed(*before,*after,*left,*right,image);
    const bool selected = complete && route.exact(req);
    fprintf(f,"\"ok\":%s,\"effect_verified\":%s,\"result_unknown\":%s,\"selection_preserved\":%s,"
              "\"left_event_ref\":\"%llx\",\"right_event_ref\":\"%llx\",\"history_grouped\":%s,"
              "\"history_before\":\"%llx\",\"history_after\":",
              truth(effect && selected),truth(effect),truth(!effect),truth(selected),
              (unsigned long long)left->id,(unsigned long long)right->id,truth(frame.take),(unsigned long long)frame.top);
    if (complete) fprintf(f,"\"%llx\"",(unsigned long long)top); else fputs("null",f);
    if (complete && !frame.take && top && depth >= 0 && depthAfter > depth)
        fprintf(f,",\"history_entries\":%lld",depthAfter-depth);
    if (complete) audio_event_geometry::emitNotCompared(f,after->opaque);
    fputs(",\"after\":",f);
    if (effect) {
        fputs("{\"left\":",f);p0_audio_event_fades::emitFades(f,*audio_event_geometry::find(*after,left->id),image);
        fputs(",\"right\":",f);p0_audio_event_fades::emitFades(f,*audio_event_geometry::find(*after,right->id),image);
        fputc('}',f);
    } else fputs("null",f);
    fputs(",\"error\":",f);
    jsonString(f,!effect ? "Remove_Fades_sent_result_unverified_inspect_before_further_edits" :
                 !selected ? "crossfade_removed_selection_changed_no_replay" : nullptr);
    fputc('}',f);
}
} // namespace p0_audio_event_crossfade::unlink_pair
