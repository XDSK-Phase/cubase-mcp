// P222. Emit the established 15 activation fields from the in-request evidence.
// The notification counter is not the number of reference or context calls.
namespace switch222 {
struct Disposition {
    bool released=false,clean=false,observed=false;
    const char* outcome="unknown";
};
static Disposition disposition(const Trace& s,const Result& r) {
    Disposition d;
    d.released=!s.kept && !s.retainedServices && !s.unknownAcquisition && s.released==s.acquired;
    d.clean=d.released && (!s.hasMessage || s.destroyed) && !s.uncertain;
    d.observed=r.after.available && s.registryChecked && !s.uncertain;
    if (r.ok && d.clean && d.observed) d.outcome=s.issued?"applied":"no_change";
    else if (!s.issued) d.outcome="not_submitted";
    return d;
}
static void emitSnapshot(FILE* f,const Snapshot& view) {
    fprintf(f,"{\"available\":%s,\"busy\":%s,\"blocked\":%s,\"manager\":\"%llx\","
        "\"active_project_root\":\"%llx\",\"error\":",jb(view.available),jb(view.busy),jb(view.blocked),
        (unsigned long long)view.manager,(unsigned long long)view.activeRoot);
    js(f,view.error);
    fputs(",\"open_projects\":[",f);
    if (view.available) for (int i=0;i<view.count && i<lc::maxProjects;++i) {
        const auto& row=view.rows[i];
        fprintf(f,"%s{\"project_root_token\":\"%llx\",\"project_object_token\":\"%llx\",\"active\":%s}",
          i?",":"",(unsigned long long)row.root,(unsigned long long)row.object,jb(row.active));
    }
    fputs("]}",f);
}
static void emit(FILE* f,const Trace& s,const Request& q,const Result& r) {
    const auto d=disposition(s,r);
    const bool ok=r.ok && d.clean && d.observed;
    fprintf(f,"\"ok\":%s,\"activation_called\":%s,\"native_returned\":%s,\"native_call_count\":%u,"
        "\"identity_effect_verified\":%s,\"effect_verified\":%s,\"changed\":%s,"
        "\"transition_pending\":%s,\"open_project_set_preserved\":%s,\"activation_outcome\":\"%s\","
        "\"target_project_root\":\"%llx\",\"expected_active_project_root\":\"%llx\","
        "\"pending_receipt_count\":%u,\"pending_receipts\":[",
        jb(ok),jb(s.issued),s.back?jb(r.nativeReturned):"null",s.issued?1u:0u,
        jb(r.identityEffectVerified && d.observed),jb(ok),!s.issued?"false":d.observed?jb(r.changed):"null",
        jb(r.transitionPending),jb(r.openProjectSetPreserved),d.outcome,
        (unsigned long long)q.targetRoot,(unsigned long long)q.expectedActiveRoot,r.pending.count);
    for (unsigned i=0;i<r.pending.count && i<64;++i) {
        fputs(i?",{\"kind\":" : "{\"kind\":",f);
        js(f,r.pending.names[i]);
        fprintf(f,",\"receipt_id\":%llu}",(unsigned long long)r.pending.receiptIds[i]);
    }
    fprintf(f,"],\"pending_inventory_overflow\":%s,\"owner_return_allowed\":%s,"
        "\"pending_receipts_preserved\":%s,\"notification_returned\":%s,\"notification_result\":",
        jb(r.pending.overflow),jb(s.uniqueOwner),s.uniqueOwner?jb(s.ownersPreserved):"null",jb(s.back));
    if (s.back) fprintf(f,"%d",int(s.answer)); else fputs("null",f);
    fprintf(f,",\"references_acquired\":%u,\"reference_release_count\":%u,\"references_released\":%s,"
        "\"held_reference_count\":%u,\"message_destroyed\":%s,\"cleanup_complete\":%s,"
        "\"final_registry_checked\":%s,\"error\":",
        s.acquired,s.released,jb(d.released),s.kept+s.retainedServices,s.hasMessage?jb(s.destroyed):"null",jb(d.clean),jb(s.registryChecked));
    js(f,r.error?r.error:ok?nullptr:"activation_unverified_after_cleanup");
    fputs(",\"reason\":",f);js(f,s.detail);
    fputs(",\"before\":",f);emitSnapshot(f,r.before);
    fputs(",\"after\":",f);emitSnapshot(f,r.after);
    fputs(",\"receipts_cleared\":false,\"automatic_retry\":false,\"automatic_rollback\":false,"
          "\"window_focus_required\":false,\"window_focus_requested\":false,\"window_focus_observed\":false,\"window_focus_changed\":null,\"save_called\":false,"
          "\"close_called\":false,\"undo_called\":false,\"history_command_submitted\":false}",f);
}
} // switch222
