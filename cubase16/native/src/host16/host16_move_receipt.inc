// Controls of an explicitly bound movement. Never consume them through a delayed 15-style bare command.
static void emitMoveRelease(FILE* f, const PartReceipt& r, bool verified) {
    fprintf(f, "\"%s\":\"retain_midi_part_geometry:expected_pid=%u:expected_root=%llx:mutation_request_id=%llu%s\",",
            verified ? "retain" : "release_if_acknowledged", r.pid, static_cast<unsigned long long>(r.root), r.serial,
            verified ? "" : ":acknowledge_unknown_effect=1");
}
static void emitMoveInteraction(FILE* f, const PartReceipt& r, bool verified) {
    const auto& b = r.interaction;
    fprintf(f, "\"interaction_bound\":true,\"interaction_preserved\":%s,\"result_unknown\":%s,"
            "\"retry_automatically\":false,\"receipt_preserved\":true,\"move_request_id\":%llu,\"undo\":",
            jb(b.boundary != 0), jb(!verified), r.serial);
    if (verified)
        fprintf(f, "\"undo_midi_part_geometry:expected_pid=%u:expected_root=%llx:mutation_request_id=%llu"
                ":expected_history=%016llx:expected_project_hwnd=%llx:expected_observation=%llu\",",
                r.pid, static_cast<unsigned long long>(r.root), r.serial, b.boundary,
                static_cast<unsigned long long>(b.window), b.observation);
    else fputs("null,", f);
    emitMoveRelease(f,r,verified);
}
// Returns true only when the caller can continue with the original checked Undo or retain code.
static bool moveControlScope(FILE* f, const char* op, bool undo, const live_ui::Hold& hold) {
    auto fail = [&](const char* why) { refuse15(f, why); return false; };
    if (!hold.valid) return fail("invalid_part_move_receipt_observation");
    if (!grc.interaction.bound()) {
        if (!*argsOf(op)) return true;
        if (undo || hold.bound)
            return fail(undo ? "no_owned_part_geometry_undo_receipt" : "no_verified_part_geometry_state_to_retain");
    }
    unsigned pid = 0; unsigned long long root = 0, mutation = 0;
    const char* args = argsOf(hold.args());
    const bool ack = !undo && !hold.bound && twc::parseControl(args, pid, root, mutation, true);
    if (!grc.interaction.bound() && !ack)
        return fail("no_verified_part_geometry_state_to_retain");
    if ((!ack && !twc::parseControl(args, pid, root, mutation, false)) || !grc.serial ||
        pid != GetCurrentProcessId() || pid != grc.pid || root != grc.root || mutation != grc.serial)
        return fail("part_move_receipt_requires_original_process_root_and_request");
    if (undo || hold.bound) {
        if (!grc.verified || !grc.interaction.sameClaim(hold))
            return fail("part_move_needs_verified_receipt_and_original_interaction");
        return true;
    }
    // Explicit disposition. Never infer the current state or call Edit|Undo after a user takes over.
    if (ack != (!grc.verified || grc.undoAttempted))
        return fail("part_move_receipt_needs_matching_verification_or_explicit_unknown_acknowledgment");
    static Registry releaseRegistry;
    if (!guardedRegistry(releaseRegistry) || !grc.root || releaseRegistry.activeRoot != grc.root)
        return fail("part_move_original_project_not_active_no_release");
    rc::resetInPlace(grc); ++acount.released;
    fprintf(f, "\"ok\":true,\"mutation_request_id\":%llu,\"receipt_released\":true,"
            "\"unknown_effect_acknowledged\":%s,\"current_effect_verified\":false,\"saved\":false,"
            "\"project_content_changed\":false,\"history_command_called\":false,\"host_calls_this_request\":0}", mutation, jb(ack));
    return false;
}
