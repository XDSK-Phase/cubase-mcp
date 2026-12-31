#pragma once
// fable-tracks (2026-12-23): build decisions for adding and deleting tracks on 16. Promote each observed role independently. A create / remove
// switch says that this kind's rows were seen matching in a running 16 (live item T1) or, for removal, that the host's own
// "may be removed" answer was seen (T3). No request changes them. HOST16_TRACK_LIFECYCLE_TEST_* is defined by the test files only.
#include <cstring>
namespace host16_track_lifecycle {
enum Kind : unsigned { Midi = 1, Instrument = 2, Folder = 4, Audio = 8, Marker = 16, Group = 32, Fx = 64, Sampler = 128, Drum = 256, Arranger = 512, Chord = 1024 };   // create_tracks
enum Class : unsigned { MidiTrack = 1, InstrumentTrack = 2, AudioTrack = 4, FolderTrack = 8, GroupTrack = 16, FxTrack = 32, VcaTrack = 64 };   // remove_tracks_any, the classes of the edit aggregate; channel tracks by role
// W2e/c-02 041..065: native-default creation. Explicit layouts and public Group/FX creation remain separate.
static constexpr bool kMidiCreateObserved = true;
static constexpr bool kInstrumentCreateObserved = true;
static constexpr bool kFolderCreateObserved = true;
static constexpr bool kAudioCreateObserved = true;
static constexpr bool kMarkerCreateObserved = true;
static constexpr bool kGroupCreateObserved = true;
static constexpr bool kFxCreateObserved = true;
static constexpr bool kSpeakerChoiceObserved = true;     // the mono / stereo / bus arrangement of a new Audio, Group or FX channel
static constexpr uintptr_t kBusStateVtRva = 0x41dc610;   // class of the channel state of a new Group or FX track: live W2b c-01, replies 073-state (Group) and 080-state (FX), 2026-12-23
// W2e/c-02 067..136: stale preview, six aggregate classes, marker preparer, and native undo.
static constexpr bool kRemovePreviewObserved = true;
static constexpr bool kMidiRemoveObserved = true;
static constexpr bool kInstrumentRemoveObserved = true;
static constexpr bool kAudioRemoveObserved = true;
static constexpr bool kFolderRemoveObserved = true;
static constexpr bool kGroupRemoveObserved = true;     // Group, FX and VCA share one class; each role has its own live item
static constexpr bool kFxRemoveObserved = true;
static constexpr bool kVcaRemoveObserved = true;
// The host's own command preparer (what its Remove Selected Tracks runs). Its remove slot has 44/45/43 calls, so nothing but a recorded live observation opens it.
static constexpr bool kMarkerRemoveObserved = true;        // T6-marker: a marker track, by the same route; live W2d c-02
// T6, one live item per class; the switch of a class opens that class only
static constexpr bool kTempoRemoveObserved = true;
static constexpr bool kSignatureRemoveObserved = true;
static constexpr bool kChordRemoveObserved = true; // side283b 009-010
static constexpr bool kRulerRemoveObserved = true;
static constexpr bool kArrangerRemoveObserved = false;
static constexpr bool kTransposeRemoveObserved = false;
static constexpr bool kVideoRemoveObserved = false;
static constexpr bool kDrumRemoveObserved = false;
static constexpr bool kSamplerRemoveObserved = true; // side283b 009-010
static constexpr bool kLinkedFolderRemoveObserved = false;  // T7: a folder together with its group track
static constexpr bool kStackRemoveObserved = true; // bird202a 057-058 and loaded stack 070-073.         // T9: an instrument stack with its layers, its MIDI track and its own group track (16 only)
// Separate role observations. The older umbrella switches also serve unobserved operations.
static constexpr bool kSamplerTransferObserved231 = true; // braid202b 008, 011-013
static constexpr bool kStackDestinationObserved231 = true; // braid202b 011 and forge224a 030
static constexpr bool kStackNestObserved231 = true; // braid202b 018-021
static constexpr bool kStackMoveObserved = false;           // S1a, S1b, S1d: sampler and drum tracks moved; a folder with its own group track as destination (stacks, folders with a group channel)
static constexpr bool kFolderNestObserved = false;          // S1e, S1f, S1g, and first G1 (the pinned system-folder check 0x2784530: a system folder without channels passes the stand-in): a folder into a folder; one with its own group track into a folder or grouped into a new one
static constexpr bool kPaletteReadObserved = true;         // C1: the project palette, read only
static constexpr bool kColorWriteObserved = true;          // C2: set_project_track_color with its receipt
static constexpr bool kCreateColorObserved = true; // glue198a 012 + 014, MIDI and explicit speaker configs         // C3: a palette colour on new tracks
static constexpr bool kSelectObserved = true;              // V1: track selection without the project window
static constexpr bool kNewFolderObserved = true;           // V2: a new folder from tracks, one edit
static constexpr bool kChannelRenameObserved = true;       // N1: Group, FX, VCA, input and output tracks renamed by the setter of the other tracks
static constexpr bool kFolderRenameObserved = true; // bird202a 043-045 linked group and folder.        // N2: a folder renamed together with its group track
static constexpr bool kLayoutReadObserved = true;          // L1: mono / stereo of an existing track, reading
static constexpr bool kLayoutWriteObserved = true;         // L2: the same, changed by the channel's own setter
static constexpr bool kViewObserved = true;                // V3: fold / unfold, automation view
// Legacy fixture marker. Shipping actions use their measured profiles below.
static constexpr bool kTrial = false;
static inline unsigned createKinds() {
    unsigned m = kMidiCreateObserved * Midi | kInstrumentCreateObserved * Instrument | kFolderCreateObserved * Folder | kAudioCreateObserved * Audio | kMarkerCreateObserved * Marker | kGroupCreateObserved * Group | kFxCreateObserved * Fx | Sampler | Drum | Arranger | Chord;  // W12 type contract, no independent callback
#ifdef HOST16_TRACK_LIFECYCLE_TEST_MIDI_CREATE
    m |= HOST16_TRACK_LIFECYCLE_TEST_MIDI_CREATE() * Midi | HOST16_TRACK_LIFECYCLE_TEST_INSTRUMENT_CREATE() * Instrument | HOST16_TRACK_LIFECYCLE_TEST_FOLDER_CREATE() * Folder |
         HOST16_TRACK_LIFECYCLE_TEST_AUDIO_CREATE() * Audio | HOST16_TRACK_LIFECYCLE_TEST_MARKER_CREATE() * Marker | HOST16_TRACK_LIFECYCLE_TEST_GROUP_CREATE() * Group | HOST16_TRACK_LIFECYCLE_TEST_FX_CREATE() * Fx;
#endif
    return m;
}
static inline unsigned removeClasses() {
    unsigned m = kMidiRemoveObserved * MidiTrack | kInstrumentRemoveObserved * InstrumentTrack | kAudioRemoveObserved * AudioTrack | kFolderRemoveObserved * FolderTrack | kGroupRemoveObserved * GroupTrack | kFxRemoveObserved * FxTrack | kVcaRemoveObserved * VcaTrack;
#ifdef HOST16_TRACK_LIFECYCLE_TEST_MIDI_REMOVE
    m |= HOST16_TRACK_LIFECYCLE_TEST_MIDI_REMOVE() * MidiTrack | HOST16_TRACK_LIFECYCLE_TEST_INSTRUMENT_REMOVE() * InstrumentTrack | HOST16_TRACK_LIFECYCLE_TEST_AUDIO_REMOVE() * AudioTrack |
         HOST16_TRACK_LIFECYCLE_TEST_FOLDER_REMOVE() * FolderTrack | HOST16_TRACK_LIFECYCLE_TEST_GROUP_REMOVE() * GroupTrack |
         HOST16_TRACK_LIFECYCLE_TEST_FX_REMOVE() * FxTrack | HOST16_TRACK_LIFECYCLE_TEST_VCA_REMOVE() * VcaTrack;
#endif
    return m;
}
static inline bool speakerOpen() {
#ifdef HOST16_TRACK_LIFECYCLE_TEST_SPEAKER_CHOICE
    if (HOST16_TRACK_LIFECYCLE_TEST_SPEAKER_CHOICE()) return true;
#endif
    return kSpeakerChoiceObserved;
}
// The client asks for stereo when the caller names no layout for a Group or FX (core/host16_track_lifecycle.py, as 15): these kinds open only together with the layout choice.
static_assert(kSpeakerChoiceObserved || !(kGroupCreateObserved || kFxCreateObserved), "Group and FX creation open together with kSpeakerChoiceObserved");
struct OtherKind { const char* cls; bool observed; };
static constexpr OtherKind kOtherKinds[] = {{"MTempoTrackEvent", kTempoRemoveObserved}, {"MSignatureTrackEvent", kSignatureRemoveObserved}, {"MChordTrackEvent", kChordRemoveObserved}, {"MTimeScaleTrack", kRulerRemoveObserved}, {"MPlayRangeTrackEvent", kArrangerRemoveObserved}, {"MTransposeTrackEvent", kTransposeRemoveObserved}, {"MVideoTrackEvent", kVideoRemoveObserved}, {"MDrumTrackEvent", kDrumRemoveObserved}, {"MSamplerTrackEvent", kSamplerRemoveObserved}};
constexpr unsigned kOtherKindCount = sizeof(kOtherKinds) / sizeof(kOtherKinds[0]);
#ifdef HOST16_TRACK_LIFECYCLE_TEST_TEMPO_REMOVE
static inline bool otherKindOpen(unsigned i) {
    const bool test[] = {HOST16_TRACK_LIFECYCLE_TEST_TEMPO_REMOVE(), HOST16_TRACK_LIFECYCLE_TEST_SIGNATURE_REMOVE(), HOST16_TRACK_LIFECYCLE_TEST_CHORD_REMOVE(), HOST16_TRACK_LIFECYCLE_TEST_RULER_REMOVE(), HOST16_TRACK_LIFECYCLE_TEST_ARRANGER_REMOVE(), HOST16_TRACK_LIFECYCLE_TEST_TRANSPOSE_REMOVE(), HOST16_TRACK_LIFECYCLE_TEST_VIDEO_REMOVE(), HOST16_TRACK_LIFECYCLE_TEST_DRUM_REMOVE(), HOST16_TRACK_LIFECYCLE_TEST_SAMPLER_REMOVE()};
    return kOtherKinds[i].observed || test[i];
}
static inline bool selectOpen() { return kSelectObserved || HOST16_TRACK_LIFECYCLE_TEST_SELECT(); }
static inline bool newFolderOpen() { return kNewFolderObserved || HOST16_TRACK_LIFECYCLE_TEST_NEW_FOLDER(); }
static inline bool viewOpen() { return kViewObserved || HOST16_TRACK_LIFECYCLE_TEST_VIEW(); }
static inline bool layoutWriteOpen() { return kLayoutWriteObserved || HOST16_TRACK_LIFECYCLE_TEST_LAYOUT_WRITE(); }
static inline bool layoutReadOpen() { return kLayoutReadObserved || HOST16_TRACK_LIFECYCLE_TEST_LAYOUT_READ() || layoutWriteOpen(); }
static inline bool channelRenameOpen() { return kChannelRenameObserved || HOST16_TRACK_LIFECYCLE_TEST_CHANNEL_RENAME(); }
static inline bool folderRenameOpen() { return kFolderRenameObserved || HOST16_TRACK_LIFECYCLE_TEST_FOLDER_RENAME(); }
static inline bool markerRemoveOpen() { return kMarkerRemoveObserved || HOST16_TRACK_LIFECYCLE_TEST_MARKER_REMOVE(); }
static inline bool linkedFolderOpen() { return kLinkedFolderRemoveObserved || HOST16_TRACK_LIFECYCLE_TEST_LINKED_FOLDER_REMOVE(); }
static inline bool stackOpen() { return kStackRemoveObserved || HOST16_TRACK_LIFECYCLE_TEST_STACK_REMOVE(); }
static inline bool stackMoveOpen() { return kStackMoveObserved || HOST16_TRACK_LIFECYCLE_TEST_STACK_MOVE(); }
static inline bool folderNestOpen() { return kFolderNestObserved || HOST16_TRACK_LIFECYCLE_TEST_FOLDER_NEST(); }
static inline bool colorWriteOpen() { return kColorWriteObserved || HOST16_TRACK_LIFECYCLE_TEST_COLOR_WRITE(); }
static inline bool createColorOpen() { return kCreateColorObserved || HOST16_TRACK_LIFECYCLE_TEST_CREATE_COLOR(); }
static inline bool paletteOpen() { return kPaletteReadObserved || HOST16_TRACK_LIFECYCLE_TEST_PALETTE_READ() || colorWriteOpen() || createColorOpen(); }
#else
static inline bool markerRemoveOpen() { return kMarkerRemoveObserved; }
static inline bool otherKindOpen(unsigned i) { return kOtherKinds[i].observed; }
static inline bool selectOpen() { return kSelectObserved; }
static inline bool newFolderOpen() { return kNewFolderObserved; }
static inline bool viewOpen() { return kViewObserved; }
static inline bool layoutWriteOpen() { return kLayoutWriteObserved; }
static inline bool layoutReadOpen() { return kLayoutReadObserved || layoutWriteOpen(); }   // a change reads before and after
static inline bool channelRenameOpen() { return kChannelRenameObserved; }
static inline bool folderRenameOpen() { return kFolderRenameObserved; }
static inline bool linkedFolderOpen() { return kLinkedFolderRemoveObserved; }
static inline bool stackOpen() { return kStackRemoveObserved; }
static inline bool stackMoveOpen() { return kStackMoveObserved; }
static inline bool folderNestOpen() { return kFolderNestObserved; }
static inline bool colorWriteOpen() { return kColorWriteObserved; }
static inline bool createColorOpen() { return kCreateColorObserved; }
static inline bool paletteOpen() { return kPaletteReadObserved || colorWriteOpen() || createColorOpen(); }   // a colour is chosen from the palette
#endif
static inline bool specialRemove297(const char* cls) {
    return !strcmp(cls, "MPlayRangeTrackEvent") || !strcmp(cls, "MTransposeTrackEvent") ||
           !strcmp(cls, "MVideoTrackEvent") || !strcmp(cls, "MDrumTrackEvent");
}
static inline bool kindRemoveOpen(const char* cls) {
    for (unsigned i = 0; i < kOtherKindCount; ++i)
        if (!strcmp(kOtherKinds[i].cls, cls)) return otherKindOpen(i) || specialRemove297(cls);
    return false;
}
static inline bool anyOtherKindOpen() { for (unsigned i = 0; i < kOtherKindCount; ++i) if (otherKindOpen(i)) return true; return false; }
static inline bool preparerOpen() { return markerRemoveOpen() || anyOtherKindOpen() || linkedFolderOpen() || stackOpen(); }
static inline bool createOpen() { return createKinds() != 0; }
static inline bool previewOpen() {   // a deletion needs its preview, so an open class opens it too
#ifdef HOST16_TRACK_LIFECYCLE_TEST_REMOVE_PREVIEW
    if (HOST16_TRACK_LIFECYCLE_TEST_REMOVE_PREVIEW()) return true;
#endif
    return kRemovePreviewObserved || removeClasses() != 0 || preparerOpen();
}
static inline bool removeOpen() { return removeClasses() != 0 || preparerOpen(); }
static constexpr const char kCreateBlock[] =
    "track_creation_unconfirmed_on_live_host(MRoot@152 slot 17 createObject 0x2757a50 and the per-kind factories are static matches only)";
static constexpr const char kPreviewBlock[] =
    "track_removal_preview_unconfirmed_on_live_host(the removable getter, slot 133, is a static match only; no PTrackListCollection is used)";
static constexpr const char kRemoveBlock[] =
    "track_removal_unconfirmed_on_live_host(PProjectEdit@16 slot 6 Remove 0x2726550 on a track is a static match only; no PTrackListCollection is used)";
static constexpr const char kCreateObservation[] =
    "T1 inspect_write_call_targets:rung=12 with track_lifecycle.all_match true, then T4 on a sandbox copy, one kind at a time: one new row with the name, one history entry with the returned label, no dialog; undo_created_tracks restores the tree";
static constexpr const char kSpeakerObservation[] =
    "T4-speaker on a sandbox copy: a stereo audio track, a stereo Group and a stereo FX, read back with their layout";
static constexpr const char kPreparerObservation[] =
    "T6 (other kinds), T7 (a folder with its group track) or T8 (an instrument stack) on a sandbox copy: deleted with the host's own command preparer, one history entry, everything back after one Edit|Undo";
static constexpr const char kSelectBlock[] = "track_selection_unconfirmed_on_live_host(slot 39 of each track; no PTrackListCollection is used)";
static constexpr const char kSelectObservation[] =
    "V1 on a sandbox copy: select one MIDI track, two tracks, a folder with a group track, none; the project window shows it at once, the history does not move; record enable and automation follow only where the preferences say so";
static constexpr const char kNewFolderBlock[] = "folder_from_tracks_unconfirmed_on_live_host(a folder that is only queued gets the tracks in the same edit, MAP 4.2)";
static constexpr const char kNewFolderObservation[] =
    "V2 after T4-folder on a sandbox copy: two tracks into a new folder, one history entry; undo_created_tracks puts them back";
static constexpr const char kChannelRenameBlock[] = "channel_track_rename_unconfirmed_on_live_host(generic slot 11 of MDeviceTrackEvent is a static match only)";
static constexpr const char kChannelRenameObservation[] =
    "N1 on a sandbox copy: one Group and one FX track renamed, the mixer channel shows the new name, one history entry, undone";
static constexpr const char kFolderRenameBlock[] = "folder_rename_unconfirmed_on_live_host(the folder's own SetName 0x27c4c40 is a static match only)";
static constexpr const char kFolderRenameObservation[] =
    "N2 on a sandbox copy: a plain folder and a folder with a group track renamed, the group track takes the name, one history entry, undone";
static constexpr const char kLayoutReadBlock[] = "track_channel_layout_read_unconfirmed_on_live_host(the getters of the creation route, on a track that is already in the project)";
static constexpr const char kLayoutBlock[] = "track_channel_layout_change_unconfirmed_on_live_host(channel slot 128, set(channel, id), is a static reading only)";
static constexpr const char kLayoutObservation[] =
    "L1 inspect_project_track_channel_settings on a mono and a stereo audio track and a Group (nothing is edited), then L2 on a sandbox copy: audio mono to stereo and a Group, the mixer shows it, output bus and both undo lists noted before and after, then back";
static constexpr const char kViewObservation[] =
    "V3 on a sandbox copy: a folder folded and unfolded, the automation of one track shown and hidden, the used lanes shown; no history entry; view_words before and after go to the automation lane";
static constexpr const char kPaletteBlock[] =
    "track_colour_palette_unconfirmed_on_live_host(the project's UColorSet is read through 0x166d130; static match only)";
static constexpr const char kColorBlock[] =
    "track_colour_unconfirmed_on_live_host(MColorCommand 0x270d7c0 queued with 0x2722540 is a static match only)";
static constexpr const char kColorObservation[] =
    "C1 inspect_track_creation_palette (nothing is edited), then C2 on a sandbox copy: one track to another palette index, one history entry, undo_track_color_edit gives the old colour back";
static constexpr const char kRemovableObservation[] =
    "T3: preview_remove_tracks_any on an ordinary track of a project that has an input or output channel; nothing is edited";
static constexpr const char kRemoveObservation[] =
    "T1 as for creation and T3 preview_remove_tracks_any (a MIDI track true, Stereo Out not removable), then T5 on a sandbox copy, one class at a time: one history entry, no dialog; Edit|Undo restores the tree, the channels, sends and plug-in state";
}
