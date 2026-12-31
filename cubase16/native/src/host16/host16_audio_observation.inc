// E-A2 read-only guard. Included in wr::ai. No getter, receipt release,
// grant refresh, or contact with an editor window takes place here.
static bool observationPending() {
    // Neither arrangePending(), ae::pending() nor ai::pending() is a query:
    // they may retire closed-project receipts and ae also retires undone ones.
    // moves11::peerPending covers rename, move, automation (point and lane),
    // render-in-place and phrase. Last verified ordinary MIDI/track Undo is
    // history, not an unsettled edit.
    return mrc.request || drc.serial || grc.serial || ae::held.request ||
           (ownerEngine && (ownerEngine->busy || ownerEngine->receipt.id)) ||
           moves11::peerPending();
}
// An edit whose outcome is still open. Settled: undone, or verified as this bridge's own step and still standing. Neither is released here.
// Asked by the transaction lane; the audio reads do not ask, as 15.
static bool readPending() {
    const bool edit = ae::held.request && !ae::held.undone && !(ae::held.owned && ae::held.verified && !ae::held.undoAttempted);
    const bool import = ownerEngine && (ownerEngine->busy || (ownerEngine->receipt.id &&
        !(ownerEngine->receipt.owned() && ownerEngine->receipt.verified && !ownerEngine->receipt.undoAttempt)));
    return mrc.request || drc.serial || grc.serial || edit || import || moves11::peerPending();
}

// As 15 (audio-musical-state-operation.inc:60-95): the same active project, an idle history, the same undo and redo top. The level and the
// latch are our own side. Not asked: receipts, mouse, focus, transport, the saved mark, the Pool's modified bit.
struct Observation {
    History history;
    uintptr_t activeNode=0;
    unsigned long long epoch=0;
    bool sdk=false, pins=false;
    const char* refusal=nullptr;

    const char* fail(const char* why) {
        if (!refusal) refusal=why;
        return refusal;
    }
    const char* preflight(uintptr_t root, bool files, bool faulted) {
        if (refusal) return refusal;
        if (faulted) return fail("faulted_audio_observation");
        if (const char* why=audioObservationHealth()) return fail(why);
        if (!root || (history.ok && (root!=history.root || state.scopeEpoch!=epoch || scopeRoot()!=root || state.scopeNode!=activeNode)))
            return fail("active_project_or_history_changed");
        if (files || sdk) {
            if (const char* why=hostCallRefusal()) return fail(why);
            if (!granted(2)) return fail("audio_observation_source_scope_lost");
        }
        if (const char* why=hostBusyReason()) return fail(why);
        return nullptr;
    }
    const char* check(uintptr_t root, bool files, bool faulted) {
        if (const char* why=preflight(root,files,faulted)) return why;
        static Registry g;
        static History h;
        if (!guardedRegistry(g) || !g.activeRoot || g.activeRoot!=root || !state.scopeNode) return fail("expected_active_root_mismatch");
        if (history.ok && (state.scopeEpoch!=epoch || state.scopeNode!=activeNode)) return fail("active_project_or_history_changed");
        if (!guardedHistory(h,root) || (h.busy && !audioTake(root,h)) || !h.countsComplete) return fail(h.error?h.error:"known_idle_history_required");
        if (history.ok && (history.history!=h.history || history.token!=h.token)) return fail("active_project_or_history_changed");
        if (files) sdk=true;
        if (!history.ok) { history=h; epoch=state.scopeEpoch; activeNode=state.scopeNode; }
        return nullptr;
    }
    // Around each host call, inside guarded(): memory only, no full walk.
    const char* adjacent(uintptr_t root, bool faulted) {
        if (!history.ok || !sdk || !pins) return fail("audio_observation_source_not_qualified");
        if (const char* why=preflight(root,true,faulted)) return why;
        static Registry g;
        readRegistry(g);
        uintptr_t node=0;
        if (g.ok) for (int i=0;i<g.count && i<kMaxOpenProjects;++i)
            if (g.projects[i].active) node=g.projects[i].node;
        observeScope(g.ok?g.manager:0,g.ok?g.activeObject:0,node);   // a switch and back again is seen too
        if (!g.ok || g.activeRoot!=root || node!=activeNode || state.scopeEpoch!=epoch || !midiLocalHistory(history))
            return fail("active_project_or_history_changed");
        return nullptr;
    }
};
