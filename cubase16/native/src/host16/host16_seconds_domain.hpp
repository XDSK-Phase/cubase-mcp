#pragma once
// R16-N12 (2026-12-21): the raw time domain of the stored start / length values the 16 tracks reads serve, per column --
// DATA ONLY (no code that reads memory). Used by host16_tracks_read.inc (inspect_marker_tracks start_seconds /
// end_seconds, inspect_audio_events_all project_start_seconds / project_end_seconds). Nothing here is host-verified.
//
// Rule: "confirmed bit-equal or refuse per column". A seconds column is served only when its raw value's domain is
// confirmed below AND the tempo map replica's seconds are confirmed (host16_timebase_read.inc tempo.secondsOk, the same
// rule read_midi_parts uses). Otherwise the column is null and named (reason below) -- never a guess.
//
// Why unconfirmed: on 15 the marker / audio seconds come from the generic context-aware time getters (marker generic
// slot 20 / 22 with the owning MContext, audio event context parentStart / formalEnd), which convert by the owning
// track's time domain (musical vs linear). 16 reads the stored doubles (marker +0x50 / range +0x80, audio event
// +0x60 / +0x68) behind pinned plain accessors; the unit of those doubles is not proven statically:
//   * marker start / length: PPQ-480 ticks on a musical marker track is consistent with the 15 oracle (marker 5 s at
//     tick 4800 at 120 bpm) but a LINEAR marker track may store seconds or samples;
//   * audio event start / length: the parent-domain scalar (15 `native_start_parent_domain`); samples on a linear
//     audio track, ticks on a musical one are both possible.
// Live checks that flip a row (handoff/notes/R16-N12-fixes.md §4): for each column, on a MUSICAL and on a LINEAR track,
// read the 16 raw value and the 15 seconds of the same object in the same project (B-4 markers, B-5 audio events) and
// require toSeconds(raw) (ticks) or raw (seconds) to equal the 15 seconds BIT FOR BIT on every object; a track-mode
// dependence keeps the row Unconfirmed (a per-track-mode row would need the mode bit pinned first).
#include <stdint.h>

namespace host16_seconds_domain {

enum class RawDomain : uint8_t { Unconfirmed, ProjectTicks480, ProjectSeconds };

struct Domains {
    RawDomain markerStart;        // MMarkerEvent / MRangeMarkerEvent +0x50 (slot 27)          -> start_seconds
    RawDomain markerLength;       // MRangeMarkerEvent +0x80 (slot 29)                          -> end_seconds = seconds(start + length)
    RawDomain audioEventStart;    // MAudioEvent +0x60 (slot 27)                                -> project_start_seconds
    RawDomain audioEventLength;   // MAudioEvent +0x68 (slot 29)                                -> project_end_seconds = seconds(start + length)
};
// all Unconfirmed = the state of this build (the next change set flips rows by editing this line only)
static constexpr Domains kDomains = {RawDomain::Unconfirmed, RawDomain::Unconfirmed, RawDomain::Unconfirmed, RawDomain::Unconfirmed};

constexpr char kWhyMarkerDomain[] = "marker_raw_time_domain_unconfirmed_on_build";
constexpr char kWhyAudioDomain[] = "audio_event_raw_time_domain_unconfirmed_on_build";
constexpr char kWhyLengthDomain[] = "length_raw_time_domain_differs_from_start_or_unconfirmed";

}  // namespace host16_seconds_domain
