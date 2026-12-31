#pragma once
// P9 batch 1 (2026-12-23): audio event edits. Included by host16_write.inc inside namespace host16_read_chain::wr, after the P9 reads
// (host16_audio_scope.inc). Built and offline-tested against a fake host; NOT host-verified. Off by default twice:
//   * the level: rung 11 cannot be raised while edit_object_acquisition is unconfirmed (host16_write_confirm.hpp);
//   * kAudioEditProfile below: false until the read observation E-A1 (the token read twice) was compared on 16.
// kAudioTokenReadProfile opens the token READ alone, so that E-A1 can be done in a build that still refuses every edit.
namespace ai { static void emitWavObservation(FILE*); }
namespace ae {
namespace ac = host16_audio_edit;
namespace ap = host16::audio_edit_profile;
namespace aj = host16_audio_join; namespace ajp = host16::audio_join_profile;   // batch 2: split, fades, crossfade
static constexpr bool kAudioTokenReadProfile = true;
static constexpr bool kAudioEditProfile = true;
static constexpr const char* kProfileOff = "audio_edit_profile_not_independently_enabled";
static constexpr const char* kProfileResolver = "E-A1: inspect_audio_event_geometry and _properties with the token of one plain, one faded and one crossfaded event on 16, read twice (equal), then after one edit by hand (different)";
enum class Profile : int { Closed, TokenRead, Edit };
static Profile profile() {
#ifdef HOST16_AUDIO_EDIT_TEST_PROFILE
    return HOST16_AUDIO_EDIT_TEST_PROFILE() ? Profile::Edit : HOST16_AUDIO_EDIT_TEST_TOKEN() ? Profile::TokenRead : Profile::Closed;   // offline harness only
#else
    return kAudioEditProfile ? Profile::Edit : kAudioTokenReadProfile ? Profile::TokenRead : Profile::Closed;
#endif
}
static bool profileEnabled() { return profile() == Profile::Edit; }
#include "host16_audio_edit_api.inc"
#include "host16_audio_edit_frame.inc"
#include "host16_audio_edit_volume.inc"
#include "host16_audio_edit_run.inc"
#include "host16_audio_edit_ops.inc"
#include "host16_audio_edit_read.inc"
#include "host16_audio_join_ops.inc"
#include "host16_audio_edit_routes.inc"
static bool report(FILE* f) {   // report-only: every row and body against the image, no host call
    const bool slots = freport(f, "audio_edit", slotTable, ap::kSlotStages); bool fixedOk = true;
    fputs(",\"audio_edit_fixed\":[", f);
    for (size_t i = 0; i < sizeof(ap::kFixed) / sizeof(ap::kFixed[0]); ++i) {
        host16::fixed::FixedResult r;
        auto body = [&] { NativeRegionCacheScope regions; r = host16::fixed::check(state.base, &ap::kFixed[i], [](uintptr_t a) { return rc::imageClass(state.report.image, a) == rc::AddressClass::ImageCode; }, Reader{}); };
        if (!state.report.passed || !H16_GUARD(body, "host16_audio_edit_report")) { r.ok = false; r.why = "read_chain_self_check_or_guard_failed"; }
        fixedOk = fixedOk && r.ok;
        if (i) fputc(',', f);
        fputs("{\"id\":", f); js(f, ap::kFixed[i].id); fprintf(f, ",\"target_ok\":%s,\"why\":", jb(r.ok)); js(f, r.why); fputc('}', f);
    }
    fprintf(f, "],\"audio_edit_profile\":{\"enabled\":%s,\"token_read_enabled\":%s,\"targets_ok\":%s,\"max_targets\":%u,\"max_copies\":%u,\"receipt_pending\":%s,\"submitted\":%llu,\"verified\":%llu,\"undone\":%llu,\"released\":%llu,\"unknown\":%llu,\"host_verified_on_build\":false}",
            jb(profileEnabled()), jb(profile() != Profile::Closed), jb(slots && fixedOk), ac::kMaxItems, ac::kMaxCreated, jb(held.request != 0), counters.submitted, counters.verified, counters.undone, counters.released, counters.unknown);
    return slots && fixedOk;
}
}  // namespace ae
static bool audioEditPending() { return ae::pending(); }
static bool audioEditDispatch(FILE* f, const char* op, size_t n) { return ae::dispatch(f, op, n); }
static bool audioEditReport(FILE* f) { return ae::report(f); }
static bool audioJoinReport(FILE* f) { return ae::joinReport(f); }
static const char* audioPageTokens(uintptr_t root, unsigned count, uint64_t tree) { return ae::pageTokens(root, count, tree); }
static const char* audioPageToken(unsigned row, const char*& why, bool& linked) { const ae::PageToken& p = ae::pageToken[row]; why = p.why; linked = !p.why && p.token[0] && p.linked; return p.why ? nullptr : p.token; }
static bool audioEditEnabled() { return ae::profileEnabled() && !editGateRefusal(); }
static bool audioEventTokenServed() { return ae::tokenServed(); }   // status: audio_event_features.write_token
static bool audioDuplicateBatchServed() { return ae::profileEnabled() && !editGateRefusal(); }   // status: capability audio_duplicate_batch_v2
// For another lane (source files, detail form): the state token of one event, exactly the one inspect_audio_event_geometry gives.
// nullptr = `token` holds 64 hex digits; otherwise the reason, by name. Acquires and releases its own contexts; never touches a receipt.
[[maybe_unused]] static const char* audioEventToken(uintptr_t root, uintptr_t event, char (&token)[65]) { return ae::eventToken(root, event, token); }
