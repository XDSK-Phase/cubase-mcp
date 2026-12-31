// R21 P8. Project identity and two history heads only. The read path does
// not acquire a write grant, traverse undo history or submit a command.
namespace doc16 {
static bool samePath(const Doc& a, const Doc& b) {
    return a.primary == b.primary && a.arrangement == b.arrangement && a.file == b.file &&
           a.ok == b.ok && a.path == b.path && a.fnpath == b.fnpath &&
           (a.ok || (!a.file && a.why && b.why &&
              !strcmp(a.why, "unnamed_project_refused_no_save_dialog") && !strcmp(a.why, b.why)));
}
static int entryState(const Entry& e) {
    if (!e.entry) return -1;
    return e.classOk && (e.stateValue == 1 || e.stateValue == 2) ? static_cast<int>(e.stateValue) : 0;
}
static bool sameHead(const Entry& a, const Entry& b) {
    return a.node == b.node && a.entry == b.entry && a.classOk == b.classOk && a.stateValue == b.stateValue;
}
static bool sameHistoryHeads(const History& a, const History& b) {
    return a.ok && b.ok && a.root == b.root && a.history == b.history && a.impl == b.impl &&
           a.busyCount == b.busyCount && a.group == b.group && a.lastTime == b.lastTime &&
           a.flags == b.flags && a.olderNode == b.olderNode && sameHead(a.top, b.top) && sameHead(a.redo, b.redo);
}
static void finish(FILE* f, uintptr_t root) {
    fprintf(f,",\"active_root\":\"%llx\",\"memory_only\":true,\"host_calls_this_request\":0,"
              "\"read_only\":true,\"host_writes\":0,\"project_touched\":false}", static_cast<unsigned long long>(root));
}
static void read(FILE* f, const char* wire, bool path) {
    tc::Request req{};
    if ((path || wire) && (!wire || !tc::parse(std::string_view(wire), tc::Action::Inspect, req)
                           || req.pid != GetCurrentProcessId()))
        return projectError(f, "document_read_requires_expected_pid_and_expected_root");
    if (const char* refusal = hostCallRefusal()) return projectError(f, refusal);
    gateLogReset();
    static Registry g;
    if (!guardedRegistry(g)) {
        if (g.identityMismatch) latch("4_registry", g.error);
        return projectError(f, g.error ? g.error : "registry_unavailable");
    }
    const uintptr_t root = g.activeRoot;
    if (!root) return projectError(f, "no_current_project");
    if (wire && root != req.root) return projectError(f, "document_active_project_changed");
    const auto epoch = state.scopeEpoch;
    if (path) {
        Doc a, b;
        for (Doc* d : {&a, &b}) {
            if (!guardedDoc(root,*d) && (d->file || !d->why || strcmp(d->why, "unnamed_project_refused_no_save_dialog")))
                return projectError(f, d->why ? d->why : "native_path_unverified");
        }
        if (!samePath(a,b) || !sameRoot(root) || state.scopeEpoch != epoch)
            return projectError(f, "native_path_changed_during_read");
        fprintf(f, "\"ok\":true,\"project_root\":\"%llx\",\"path_state\":\"%s\",\"native_path_verified\":true,\"path\":",
                static_cast<unsigned long long>(root), b.ok ? "saved" : "unsaved");
        if (b.ok) jw(f,b.path.c_str()); else fputs("null",f);
        return finish(f, root);
    }
    static History a, b;
    auto both = [&] {
        NativeRegionCacheScope regions;
        readHistoryOnce(a, root, true);
        if (a.ok) readHistoryOnce(b, root, true);
    };
    if (!H16_GUARD(both, "host16_project_history_heads_read")) return projectError(f, "read_chain_guarded_read_fault");
    if (!a.ok || !b.ok) {
        const auto& fail = a.ok ? b : a;
        if (fail.mismatch) { latch("w1_history",fail.error); wdrop("history_identity_mismatch"); }
        return projectError(f, fail.error ? fail.error : "history_heads_unavailable");
    }
    fold16::HeadOwners owner{};
    auto ownership = [&] { NativeRegionCacheScope regions; owner = fold16::headOwners(b); };
    if (!H16_GUARD(ownership,"host16_document_heads_owner")) return projectError(f,"read_chain_guarded_read_fault");
    if (!sameHistoryHeads(a,b) || !sameRoot(root) || state.scopeEpoch != epoch)
        return projectError(f, "history_changed_during_read");
    fprintf(f, "\"ok\":true,\"root\":\"%llx\",\"undo_entry\":\"%llx\",\"redo_entry\":\"%llx\","
               "\"inhibited_or_active_group\":%s,\"undo_state\":%d,\"redo_state\":%d",
            static_cast<unsigned long long>(root), static_cast<unsigned long long>(b.top.entry),
            static_cast<unsigned long long>(b.redo.entry), jb(b.busy), entryState(b.top), entryState(b.redo));
    // readEntry already decoded both labels for the two stable heads. Never
    // promote a truncated or changing label or turn it into an owner check.
    if (fullLabel(a.top) && fullLabel(b.top) && b.top.label.text[0] && !wcscmp(a.top.label.text,b.top.label.text)) {
        fputs(",\"undo_label\":",f); jw(f,b.top.label.text);
    }
    if (fullLabel(a.redo) && fullLabel(b.redo) && b.redo.label.text[0] && !wcscmp(a.redo.label.text,b.redo.label.text)) {
        fputs(",\"redo_label\":",f); jw(f,b.redo.label.text);
    }
    // Missing means unverified, never claim an unrelated edit did not occur.
    if (owner.undo && owner.undoUse) fprintf(f,",\"undo_registration\":\"%s\"",owner.undoUse);
    if (owner.redo && owner.redoUse) fprintf(f,",\"redo_registration\":\"%s\"",owner.redoUse);
    if (owner.undo) fprintf(f,",\"undo_registered\":true,\"undo_owner_request_id\":\"%llu\"",static_cast<unsigned long long>(owner.undo));
    if (owner.redo) fprintf(f,",\"redo_registered\":true,\"redo_owner_request_id\":\"%llu\"",static_cast<unsigned long long>(owner.redo));
    finish(f, root);
}
} // namespace doc16
