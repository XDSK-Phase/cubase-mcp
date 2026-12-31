#pragma once
// P9: every audio edit operation id and its handler. Inside wr::ae. Another operation family includes its file above and adds lines.
// Direct calls, no function-pointer table: the build's stack-frame gate follows direct calls, and only the 16 slots behind a table address.
static void opUnfade(FILE*, const char*);
static void opSampler296(FILE*, const char*);
static bool dispatch(FILE* f, const char* op, size_t n) {
    const auto is = [op, n](const char* name) { return strlen(name) == n && !memcmp(name, op, n); };
    const char* a = argsOf(op);
    // edits: level 11
    if (is("edit_audio_event_geometry")) { if (needLevel(f, 11)) opGeometry(f, a); return true; }
    if (is("edit_audio_event_properties")) { if (needLevel(f, 11)) opProperties(f, a); return true; }
    if (is("delete_audio_events")) { if (needLevel(f, 11)) opDelete(f, a); return true; }
    if (is("duplicate_audio_event")) { if (needLevel(f, 11)) opDuplicate(f, a); return true; }
    if (is("edit_audio_event_fades")) { if (needLevel(f, 11)) opFades(f, a); return true; }
    if (is("create_crossfade")) { if (needLevel(f, 11)) opCrossfade(f, a); return true; }
    if (is("create_sampler_track_from_audio_event")) { if (needLevel(f, 11)) opSampler296(f, a); return true; }
    if (is("remove_crossfade")) {
        if (needLevel(f, 11)) opUnfade(f, a);
        return true;
    }
    if (is("split_audio_event")) { if (needLevel(f, 11)) opSplit(f, a); return true; }
    // read: level 2, as every formal audio read
    if (is("inspect_audio_event_fades")) { if (needLevel(f, 2)) inspectFades(f, a); return true; }
    // Receipt identity is memory-only at any level. Live getters require an independent read grant.
    if (is("inspect_audio_event_geometry_receipt")) { inspectReceipt(f, a, ac::Kind::Geometry); return true; }
    if (is("inspect_audio_event_properties_receipt")) { inspectReceipt(f, a, ac::Kind::Properties); return true; }
    if (is("inspect_deleted_audio_events_receipt")) { inspectReceipt(f, a, ac::Kind::Delete); return true; }
    if (is("inspect_duplicate_audio_event_receipt")) { inspectReceipt(f, a, ac::Kind::Duplicate); return true; }
    if (is("inspect_audio_event_fades_receipt")) { inspectReceipt(f, a, ac::Kind::Fades); return true; }
    if (is("inspect_crossfade_receipt")) { inspectReceipt(f, a, ac::Kind::Crossfade); return true; }
    if (is("inspect_split_audio_event_receipt")) { inspectReceipt(f, a, ac::Kind::Split); return true; }
    // receipts: retain and acknowledge make no host call (any level), undo runs the host's Undo (level 11)
    const auto receipts = [&](const char* retain, const char* undo, const char* acknowledge, ac::Kind kind) {
        if (is(retain)) { control(f, a, kind, Control::Retain); return true; }
        if (is(undo)) { if (needLevel(f, 11)) control(f, a, kind, Control::Undo); return true; }
        if (is(acknowledge)) { control(f, a, kind, Control::Acknowledge); return true; }
        return false;
    };
    return receipts("retain_audio_event_geometry", "undo_audio_event_geometry", "acknowledge_unverified_audio_event_geometry", ac::Kind::Geometry) ||
           receipts("retain_audio_event_geometry_owned", "", "", ac::Kind::Geometry) ||
           receipts("retain_audio_event_properties", "undo_audio_event_properties", "acknowledge_unverified_audio_event_properties", ac::Kind::Properties) ||
           receipts("retain_deleted_audio_events", "undo_deleted_audio_events", "acknowledge_unverified_audio_event_delete", ac::Kind::Delete) ||
           receipts("retain_duplicate_audio_event", "undo_duplicate_audio_event", "acknowledge_unverified_audio_event_duplicate", ac::Kind::Duplicate) ||
           receipts("retain_audio_event_fades", "undo_audio_event_fades", "acknowledge_unverified_audio_event_fades", ac::Kind::Fades) ||
           receipts("retain_crossfade", "undo_crossfade", "acknowledge_unverified_crossfade", ac::Kind::Crossfade) ||
           receipts("retain_split_audio_event", "undo_split_audio_event", "acknowledge_unverified_audio_event_split", ac::Kind::Split);
}
