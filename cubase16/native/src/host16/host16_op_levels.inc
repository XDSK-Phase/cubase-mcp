// R19-I (2026-12-22): prints the table of host16_op_levels.hpp for inspect_write_ladder, included by host16_read_chain.inc after
// every lane (inside namespace host16_read_chain). Memory and bridge state only; no host call, no level needed.
//   "operation_levels": [{"operation", "form", "switch", "level", "default", "available_now", "refused", "also_needs"}]
//     form          which requests of the operation the row is for; null = all
//     switch        the operation that raises the level; null = none needed
//     default       "on" (no switch) or "off" (level 0 after start and after the idle drop)
//     available_now the switch stands at the level now
//     also_needs    a second switch and level that must stand first (mixer 1 / plug-in 2: write level 1; mixer 2: write level 2); null = none
//     refused       why this build does not serve it at any level; null = it can be reached
//   The read operations of the read chain follow from its own table (switch null = memory only, or the probe level).
//   "refused_operations": [{"operation", "reason", "live_observation_that_resolves_it"}]
namespace wr {
static const char* levelRefusal(const host16_op_levels::Row& r) {
    using host16_op_levels::Switch;
    if (r.never) return r.never;
    // Same E-A2 record as the import/retain/undo/reconcile handlers, then the standard W11 refusal below.
    if (r.also == host16_op_levels::Also::AudioPool && !ai::BridgeHost::poolReadRecorded()) return ai::core::kPoolRefusal;
    if (r.also == host16_op_levels::Also::AudioPool && !ai::BridgeHost::attachVerified()) return ai::core::kAttachRefusal;
    if (r.also == host16_op_levels::Also::StackCommand) { if (const char* why = !stackCommandConfirmed() ? host16_stack_confirm::kCommandUnconfirmedReason : !tr::stackMembersConfirmed() ? host16_stack_confirm::kMembersUnconfirmedReason : nullptr) return why; }
    if (r.sw == Switch::Write) if (const char* why = rungRefusal(r.level)) return why;
    if (r.also == host16_op_levels::Also::AudioEdit && !ae::profileEnabled()) return ae::kProfileOff;
    if (r.also == host16_op_levels::Also::AudioToken) if (const char* why = ae::tokenClosed()) return why;
    if (r.sw == Switch::Modulation) { const auto* w = md::row(r.operation, strlen(r.operation)); return w && !md::liveSeen(w->op) ? w->reason : nullptr; }
    return nullptr;
}
static bool levelStands(const host16_op_levels::Row& r) {
    using host16_op_levels::Switch;
    switch (r.sw) {
    case Switch::None: return true;
    case Switch::Write: return granted(r.level);
    case Switch::Mixer: return mw::ms.level >= r.level;
    case Switch::Plugin: return pp::ps.level >= r.level;
    case Switch::Modulation: return md::rung.level;
    case Switch::ReadProbe: return state.probeLevel >= r.level;
    }
    return false;
}
static unsigned alsoWrite(const host16_op_levels::Row& r) {   // the write level a mixer / plug-in level stands on (their own idle checks drop them with it)
    using host16_op_levels::Switch;
    return r.sw == Switch::Mixer ? r.level : r.sw == Switch::Plugin && r.level >= 2 ? 1u : 0u;
}
#include "lane_rows.inc"
static void emitOperationLevels(FILE* f) {
    namespace ol = host16_op_levels;
    mw::mcheck(); pp::pcheck();   // this table also publishes side-rung availability
    // MW1/MW2 follow the corresponding write grant up to the caller's own ceiling.
    // Publishing that ceiling is read-only. A normal write must never move it.
    fprintf(f, ",\"mixer_follows_write_v1\":true,\"mixer_write_limit\":%u", mw::ms.limit);
    fputs(",\"operation_levels\":[", f);
    bool comma = false;
    auto one = [&](const ol::Row& r) {
        if (r.sw == ol::Switch::Modulation && levelRefusal(r)) return;   // refused as a whole: in refused_operations only
        const char* sw = ol::kSwitchOps[static_cast<unsigned>(r.sw)]; const char* refused = levelRefusal(r);
        fputs(comma ? ",{\"operation\":" : "{\"operation\":", f); comma = true; js(f, r.operation); fputs(",\"form\":", f); js(f, r.form); fputs(",\"switch\":", f); js(f, sw);
        fprintf(f, ",\"level\":%u,\"default\":\"%s\",\"available_now\":%s,\"refused\":", r.level, sw || r.never ? "off" : "on", jb(!refused && levelStands(r))); js(f, refused);
        if (const unsigned w = alsoWrite(r)) fprintf(f, ",\"also_needs\":{\"switch\":\"set_write_level\",\"level\":%u}}", w); else fputs(",\"also_needs\":null}", f);
    };
    for (const auto& r : ol::kRows) one(r);
    one({"remove_crossfade", nullptr, ol::Switch::Write, 11, ol::Also::AudioEdit});
    one({"create_sampler_track_from_audio_event", nullptr, ol::Switch::Write, 11, ol::Also::AudioEdit});
    one({"duplicate_shared_midi_part", nullptr, ol::Switch::Write, 11, ol::Also::None});
    one({"make_midi_part_independent", nullptr, ol::Switch::Write, 11, ol::Also::None});
    one({"audio_event_transpose_up", nullptr, ol::Switch::Write, 11, ol::Also::None});
    one({"audio_event_transpose_down", nullptr, ol::Switch::Write, 11, ol::Also::None});
    one({"audio_event_close_gaps", nullptr, ol::Switch::Write, 11, ol::Also::None});
    eachLaneRow([&](const LaneRow& r) { if (laneRowListed(r)) one({r.operation, r.form, r.sw, r.level, ol::Also::None, r.open ? nullptr : r.why}); });
    for (const auto& r : rc::kOperations) one({r.operation, nullptr, r.memoryImplementation ? ol::Switch::None : ol::Switch::ReadProbe, r.memoryImplementation ? 0u : r.probeLevel});
    for (const char* name : rc::kServiceOperations) one({name, nullptr, ol::Switch::None, 0});
    fputs("],\"refused_operations\":[", f);
    comma = false;
    auto refuse = [&](const char* op, const char* why, const char* resolver) {
        if (laneOpen(op)) return;   // served now: listed above
        fputs(comma ? ",{\"operation\":" : "{\"operation\":", f); comma = true; js(f, op); fputs(",\"reason\":", f); js(f, why); fputs(",\"live_observation_that_resolves_it\":", f); js(f, resolver); fputc('}', f);
    };
    for (const auto& x : aw::kRefusedOps) {
        const bool legacy = strstr(x.op, "existing_automation_points") != nullptr; const auto& r = aw::refused(x.refusedId);   // as aw::opRefused answers
        refuse(x.op, legacy ? "existing_automation_points_wire_names_the_15_owner_object_use_the_channel_point_ops_on_16" : r.reason, legacy ? "none needed: inspect_channel_automation_lane and edit_channel_automation_points serve the same lanes" : r.liveResolver);
    }
    for (const TrackFamily* fam : kFamilies) for (size_t i = 0; i < fam->rowCount; ++i) if (fam->rows[i].wiring == twc::Wiring::Refused && !strchr(fam->rows[i].op, '(')) refuse(fam->rows[i].op, fam->rows[i].reason, fam->rows[i].resolver);
    for (const auto& r : twc::kOps) if (r.wiring == twc::Wiring::Refused && !familyRow(r.op, strlen(r.op))) refuse(r.op, r.reason, r.resolver);
    for (const auto& r : host16::project_profile::kProjectRefused) if (!host16_part_smf::servedImport(r.op)) refuse(r.op, r.reason, r.liveResolver);
    for (const auto& r : host16::mixer_write_profile::kOpsRefused) refuse(r.id, r.reason, r.liveResolver);
    for (const auto& r : host16::mixer_ops::kUnavailable) refuse(r.operation, r.reason, nullptr);
    for (const auto& r : md::mp::kWriteRows) if (!md::liveSeen(r.op)) refuse(r.op, r.reason, r.observation);
    eachLaneRow([&](const LaneRow& r) { if (r.refuseWhenOff && !laneRowListed(r)) refuse(r.operation, r.why, r.resolver); });
    refuse("set_modulator_parameter", "route_is_the_plugin_parameter_rung", "set_plugin_parameter:<epoch>-<serial>:modulator<slot 0..15>:...");
    fputs("]", f);
}
}  // namespace wr
