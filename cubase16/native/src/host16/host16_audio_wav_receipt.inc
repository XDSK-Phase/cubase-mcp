// Included in wr::ai. This is a view of our existing receipt, never a control.
// A lookup must not call ai::pending(), inspect/get the project tree, read files,
// refresh a grant or instantiate the engine. Blank and busy are distinct.
static void emitWavLedger(FILE* f, const core::Engine* const e, unsigned pid,
                          unsigned long long epoch, bool poolRecorded, bool attachRecorded) {
    fputs(",\"wav_import_observation\":{\"version\":1,\"state\":", f);
    if (e && e->busy) {
        fputs("\"busy\",\"pending\":null}", f);
        return;
    }
    if (!e || !e->pending()) {
        fputs("\"empty\",\"pending\":null}", f);
        return;
    }
    const core::Receipt& r = e->receipt;
    // These fields are copied into the receipt before *any* possible effect,
    // including a file copy or Pool attachment before the timeline Submit.
    if (!r.pid || r.pid != pid || !r.root || !r.track || !r.history ||
        !r.frame.ok || r.frame.root != r.root || r.frame.history != r.history ||
        r.frame.epoch != r.epoch || !r.frame.poolOk ||
        (r.submit && (!r.poolConfirmed || !r.event)) || (r.owned() && !r.submit) ||
        (r.verified && (!r.submit || !r.owned())) || (r.undoAttempt && !r.verified) ||
        (r.poolCreated && (!r.poolAttempted || !r.poolConfirmed))) {
        fputs("\"inconsistent\",\"pending\":null}", f);
        return;
    }
    // The action and the numeric import ID use a separate namespace from
    // edit_audio_event_geometry. Expose no path, label, stream or file handle.
    fputs("\"pending\",\"pending\":{\"operation\":\"import_wav_to_track_headless\","
          "\"request_id_member\":\"receipt_id\",\"receipt_id\":", f);
    fprintf(f, "%llu,\"pid\":%u,\"project_root\":\"%llx\",\"scope_epoch\":\"%llu\","
            "\"scope_current\":%s,\"history_ref\":\"%llx\",\"track_ref\":\"%llx\","
            "\"owned_entry\":", static_cast<unsigned long long>(r.id), r.pid,
            static_cast<unsigned long long>(r.root), r.epoch, core::tf(r.epoch == epoch),
            static_cast<unsigned long long>(r.history), static_cast<unsigned long long>(r.track));
    auto ref = [&](uintptr_t value) {
        if (value) fprintf(f, "\"%llx\"", static_cast<unsigned long long>(value));
        else fputs("null", f);
    };
    ref(r.entry);
    fputs(",\"event_ref\":", f);
    ref(r.event);
    fprintf(f, ",\"submitted\":%s,\"effect_verified\":%s,\"undo_attempted\":%s,"
            "\"pool_attachment_attempted\":%s,\"pool_clip_confirmed\":%s,\"pool_clip_created\":%s,"
            "\"project_audio_copy_created\":%s,\"pool_read_recorded\":%s,"
            "\"attach_recorded\":%s,\"live_frame_compared\":false,\"automatic_replay\":false}}",
            core::tf(r.submit), core::tf(r.verified), core::tf(r.undoAttempt),
            core::tf(r.poolAttempted), core::tf(r.poolConfirmed), core::tf(r.poolCreated),
            core::tf(r.copyCreated), core::tf(poolRecorded), core::tf(attachRecorded));
}
