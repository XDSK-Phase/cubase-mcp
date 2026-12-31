#pragma once
// P9 lane b2 (2026-12-23): the call targets, memory replicas and fixed-address functions of the 16 source-file read and the
// headless WAV import. Values copied from the sealed map results/r20-map/E-audio/rows.json (16.0.5.174; similarity / call
// counts / closure as the map's generator recorded them). Every row is checked by the existing gates before use
// (call_gate::check for slot rows, host16::fixed::check for fixed rows); nothing here relaxes a gate. NOT host-verified.
#include <stdint.h>
#include "host16_call_targets.hpp"
#include "host16_fixed_gate.hpp"
namespace host16 { namespace audio_import_profile {
using calls::CallTarget; using calls::Role; using calls::BodyPin;

// Build-time record of E-A2 (the report-only pool read matched the Pool window). Data only: no request, approval or level
// changes it. While false, import / retain / undo / reconcile are refused by name before any host call.
constexpr bool kPoolReadRecorded = true;
constexpr bool kAttachRecorded = true;   // independent of the memory and source census
// Trial only: an import may end with ":trial_attach=15|16:trial_checks=15|16" and picks its way to the Pool
// (host16_audio_import_core.hpp, Variant). While false that ending is no import request, as on 15.
constexpr bool kImportVariants = false;
// Build-time record of B-O1 (track channel configuration read = MixConsole). Only opens a REPORTED field of the import; while
// false the import makes none of the three calls in kFormat and answers target_track_channels:null with the reason.
constexpr bool kTrackFormatRecorded = true;   // R169 + glue198a B-O1, same track getter and release as layoutNow

// ── slot rows (object gate: RTTI class + this offset + exact vtable + slot + pin + body digest) ──
static constexpr CallTarget kTargets[] = {
    // source files (MAP §7)
    {"i.clip.fileCount", Role::Call, ".?AVPAudioClip@Steinberg@@", 0, 0x41b7698, 53, 0x1678360, "10:3fe4697b88403eae18d8edf0ce0d9e8f9acc3c10147ebb8f3ca3e8dc28116502", 0x1678360, 23, 0x472134f49bd8004bull, Confidence::High, true, nullptr, 0x1e33950, "R20_E_audio"},
    {"i.file.path(memory)", Role::Memory, ".?AVAudioFile@Steinberg@@", 0, 0x41fca40, 26, 0x1846b30, "05:479188a34dc7b0a45c10e45d7407899e7c2b877e629cb2aa7a809ed3a0a45e33", 0x1846b30, 5, 0x72d4801ff982b102ull, Confidence::High, false, nullptr, 0x21e43b0, "R20_E_audio"},   // whole body = mov rax,[rcx+0x78]; ret: read [file+0x78]
    // clip / file statistics of the census and the detached-clip readback
    {"i.clip.frames", Role::Call, ".?AVPAudioClip@Steinberg@@", 0, 0x41b7698, 67, 0x1677ef0, "10:436db5c1c59b4d12c802b8b1eeeba50549b63d7c44e7bd8d68196aafd9bd608a", 0x1677ef0, 27, 0x810904947dc8496dull, Confidence::High, true, nullptr, 0x1e3d240, "R20_E_audio"},
    {"i.clip.rate", Role::Call, ".?AVPAudioClip@Steinberg@@", 0, 0x41b7698, 68, 0x1678380, "10:436db5c1c59b4d12c802b8b1eeeba50549b63d7c44e7bd8d68196aafd9bd608a", 0x1678380, 28, 0x51a675343746728cull, Confidence::High, true, nullptr, 0x1e3d280, "R20_E_audio"},
    {"i.file.channels", Role::Call, ".?AVAudioFile@Steinberg@@", 16, 0x41fcb80, 7, 0x18460a0, "10:bab2dafe2273d07de6969f4823e8474317b155df1799d05c5f26ec409d7c4d9d", 0x18460a0, 170, 0x59a9eaa22fc80edaull, Confidence::High, true, nullptr, 0x21e5ae0, "R20_E_audio"},   // sim 808, calls 4/4/4
    {"i.file.bits", Role::Call, ".?AVAudioFile@Steinberg@@", 16, 0x41fcb80, 11, 0x1846cb0, "10:639f3bcdc4525a0390ad8636f226f2278c7c44987fb453138ced5f1c134cc79e", 0x1846cb0, 181, 0xa43ce96707e884b5ull, Confidence::High, true, nullptr, 0x21e5230, "R20_E_audio"},      // sim 816, calls 5/5/5
    {"i.file.rate", Role::Call, ".?AVAudioFile@Steinberg@@", 16, 0x41fcb80, 8, 0x1846b40, "10:c26803e44edea4f6794d6cf1651aa4260177bace1a61cb97237febead097aa7f", 0x1846b40, 178, 0x5cabf2f65ac0621bull, Confidence::High, false, "below_bar(sim_811_calls_4_4_aligned_3)", 0x21e4920, "R20_E_audio"},
    {"i.file.frames", Role::Call, ".?AVAudioFile@Steinberg@@", 16, 0x41fcb80, 9, 0x18463a0, "10:9b5c45a3e6063e0f430c9d5a8d979dab100577262cb15189d79acb185ca095c3", 0x18463a0, 152, 0xb7e467816b84a381ull, Confidence::High, false, "below_bar(sim_796_calls_4_4_aligned_3)", 0x21e4ce0, "R20_E_audio"},
    // Release (slot 2 -> the shared release body 0x3b89d20) of OUR reference to a detached clip / event. The E-audio rows do not list
    // these two slots. Evidence: 15 pins the twins (p0_wav_import_detached.hpp {0x5f97c08,+0x10,0x1e3dac0}; ticket3_audio_event.hpp
    // {0x5f968e8,+0x10,0x1e306d0}); the sealed xmap pairs both vtables with equal slot counts (91/91, 116/116) and both twins with
    // 0x15c31c0 (similarity 1.0). Slot, pin and body are compared with the image before the first host call of an import: a wrong
    // row refuses the import, it is never called.
    {"i.clip.release", Role::Call, ".?AVPAudioClip@Steinberg@@", 0, 0x41b7698, 2, 0x15c31c0, "05:36d9a8465d26cb219ab9f183eeb887a5941e62d0cfbbbded744f5072f89fa20d", 0x3b89d20, 65, 0x7f46e2ffe1fec733ull, Confidence::High, true, nullptr, 0x1e3dac0, "R20_xmap_vtable_pair"},
    // The reference 15 takes on a clip that is already in the Pool (audio-event-geometry-frame.inc:11 pin): slot 1 beside the release of slot 2,
    // the same two thunks as in the other object classes of this build (p.file.addRef[FNPath], reference.manager.addRef / .release).
    {"i.clip.addRef", Role::Call, ".?AVPAudioClip@Steinberg@@", 0, 0x41b7698, 1, 0x15c2c00, "05:8b01a0d9aed34d9ed8698fdaae3bf0e51b03308ef5500056caade0765826942e", 0x15c8390, 14, 0x29f18e1a731064b7ull, Confidence::High, true, nullptr, 0x0, "image_gate"},
    {"i.ev.release", Role::Call, ".?AVMAudioEvent@Steinberg@@", 0, 0x41b61e0, 2, 0x15c31c0, "05:36d9a8465d26cb219ab9f183eeb887a5941e62d0cfbbbded744f5072f89fa20d", 0x3b89d20, 65, 0x7f46e2ffe1fec733ull, Confidence::High, true, nullptr, 0x1e306d0, "R20_xmap_vtable_pair"},
    // target track: TRUE = THE STOCK INSERT REJECTS IT (15 editableTrack negates the twin; the sealed row name "track.editable" is misleading)
    {"i.track.rejects", Role::Call, ".?AVMAudioTrackEvent@Steinberg@@", 0, 0x41dc7e0, 60, 0x174a6b0, "10:ebc9b793f1e07d421b84e99d2451235274cb246ef63b035d14b5a7916e1805f2", 0x174a6b0, 53, 0x9608c17d80451c98ull, Confidence::High, true, nullptr, 0x1e83d90, "R20_E_audio"},   // sim 973, calls 2/2/2
    // the new event (MAudioEvent@0 setters write +0x60 / +0x68; @32 formal getters with the track context)
    {"i.ev.setStart", Role::Call, ".?AVMAudioEvent@Steinberg@@", 0, 0x41b61e0, 26, 0x1672690, "06:ab72a2bf45f7a5f68b01ec7f291ba631aad4e11d1bc536986dd11d33a8192aba", 0x1672690, 6, 0x9ec5f4c461544c65ull, Confidence::High, true, nullptr, 0x1e28da0, "R20_E_audio"},
    {"i.ev.setLength", Role::Call, ".?AVMAudioEvent@Steinberg@@", 0, 0x41b61e0, 28, 0x1671c40, "06:96c79739b0d6cb32a69a35aac5d4959c8927351fb2313690a62438473aa8ef46", 0x1671c40, 6, 0x9eaa44c4613c599dull, Confidence::High, true, nullptr, 0x1e28dc0, "R20_E_audio"},
    {"i.ev.startSec", Role::Call, ".?AVMAudioEvent@Steinberg@@", 32, 0x41b6588, 20, 0x27403e0, "10:86f849edaf2a3876a90ee0bd8d0d30e56462c4b8ecc894e5e57c23ec63c4d04b", 0x27403e0, 159, 0x28367ec2ba224cf3ull, Confidence::High, true, nullptr, 0x31a8d80, "R20_E_audio"},
    {"i.ev.lengthSec", Role::Call, ".?AVMAudioEvent@Steinberg@@", 32, 0x41b6588, 22, 0x273fdd0, "10:86f849edaf2a3876a90ee0bd8d0d30e56462c4b8ecc894e5e57c23ec63c4d04b", 0x273fdd0, 159, 0x5cbc98324f471209ull, Confidence::High, true, nullptr, 0x31a9020, "R20_E_audio"},
    {"i.ev.endSec", Role::Call, ".?AVMAudioEvent@Steinberg@@", 32, 0x41b6588, 24, 0x273fe80, "10:86f849edaf2a3876a90ee0bd8d0d30e56462c4b8ecc894e5e57c23ec63c4d04b", 0x273fe80, 155, 0x375f12b161f13ddaull, Confidence::High, true, nullptr, 0x31a92f0, "R20_E_audio"},
    // the attach route: PProjectAccessor@16 slot 20. Checked on its IMAGE vtable only (no live accessor object exists);
    // the call itself goes through the fixed row i.wav.accessorAttach below.
    {"i.wav.attach", Role::Call, ".?AVPProjectAccessor@Steinberg@@", 16, 0x424d9a0, 20, 0x1a28410, "10:0de5f5d6e85370b8c4f55f1ba9727dd69864b87271809cbae1145cf4307691bb", 0x1a28410, 73, 0x6dc5a9d5d0dd2219ull, Confidence::High, true, nullptr, 0x25f0660, "R20_E_audio"},
};

// ── fixed-address functions (host16::fixed::check: image code + prologue + body digest + the bar) ──
using host16::fixed::FixedTarget; using host16::fixed::Evidence;
static constexpr FixedTarget kFixed[] = {
    {"i.files.getAt", 0x18679c0, "10:0892a2bc8f21a48054a6c2817947c93083166ac58bdbff7a58d529ab878113b8", 166, 0x65e5bf85566debcaull, 0x2210570, 816, 7, 7, 7, 1, true, Evidence::StaticMatch15, nullptr, true, nullptr, 2},
    // the Pool row iterator of 15 scanPool (p0_headless_wav_import_pool.hpp); names follow what the 15 code does with each one:
    // ctor(buffer 0x50, tree, start row, 0xc), end -> bool, step before every row, row -> the current row and advance, dtor
    {"i.pool.iterCtor", 0x35e0db0, "10:2a8677b164152fe84aebe72e7019a500913d0529fde8565117642cb8fd8559a0", 374, 0xbcce6dee0908501eull, 0x480f7d0, 955, 8, 8, 8, 18, true, Evidence::StaticMatch15, nullptr, true, nullptr, 2},
    {"i.pool.iterEnd", 0x35e2330, "08:1624e58c7b8cc5e7762eed5dda11bb6649b7118a9f710ea466c331eded1085a3", 8, 0x543d69b885bb3793ull, 0x480f980, 1000, 0, 0, 0, 1, true, Evidence::StaticMatch15, nullptr, true, nullptr, 2},
    {"i.pool.iterStep", 0x35e31a0, "0f:763d7d8db5debf6a5221da6fb237df37600647471d922e7785ec85b8e3a351c9", 15, 0xa37f52f9273fd298ull, 0x480fe20, 1000, 0, 0, 0, 1, true, Evidence::StaticMatch15, nullptr, true, nullptr, 2},
    {"i.pool.iterRow", 0x35e4b90, "10:78fdbc3111b65c0f935bb89cc4cf3e9f648b73398c283a9d4a0fa446329a65f5", 207, 0xf9eecfb5ff049cf6ull, 0x480f990, 900, 3, 3, 3, 17, true, Evidence::StaticMatch15, nullptr, true, nullptr, 2},
    {"i.pool.iterDtor", 0x35e1080, "10:b48495914a7e6b58b6191c8b516db24ada41dbcde19f0c7c9d207bfb0be3647a", 27, 0x0f31346f8f6be72aull, 0x480f950, 1000, 0, 0, 0, 8, true, Evidence::StaticMatch15, nullptr, true, nullptr, 2},
    {"i.time.toNative", 0x272baf0, "10:96911a3d9a1896c9d1eb75cd41f4bb8df9dcbcc8154298177775e34d8994b707", 83, 0x6984f7be30d2b704ull, 0x3187110, 1000, 2, 2, 2, 4, true, Evidence::StaticMatch15, nullptr, true, nullptr, 11},
    {"i.time.toSeconds", 0x272b8a0, "10:e1b9576c4474225589d9aa954e6d8ba5fc580efce7e3833ff6119b5f1195825f", 60, 0x06e51a8da6bae830ull, 0x3186fe0, 1000, 1, 1, 1, 3, true, Evidence::StaticMatch15, nullptr, true, nullptr, 11},
    {"i.time.lenFromSeconds", 0x2728660, "05:052bdd71734ef0b8458d7dd29bb71d1cfe9818929073a37c17efe05aed8d482c", 5, 0x1aeb1c7ccc2cc2a5ull, 0x3187c10, 1000, 0, 0, 0, 4, true, Evidence::StaticMatch15, nullptr, true, nullptr, 11},   // jmp 0x27288e0 (body pin e.time.lenToSeconds of a9)
    {"i.ev.ctor", 0x166aba0, "10:bf19d4d72f53761c1d4e4e00db0b967b4bc615457ba5d22c620e413e0a313c1b", 345, 0x4613eb4a7c7b7ebcull, 0x1e28190, 1000, 13, 13, 13, 72, true, Evidence::StaticMatch15, nullptr, true, nullptr, 11},
    {"i.wav.resolve", 0x3b176d0, "10:cf16496eb822f0866cf1a404a54f8b094564d09c150f433fdc5db308e8de6258", 319, 0xf18b3dae2b1ba675ull, 0x45bc030, 993, 14, 14, 14, 30, true, Evidence::StaticMatch15, nullptr, true, nullptr, 11},
    {"i.wav.typeCopy", 0x3b183c0, "09:c488110ebad6b9946c509073b3e5d8d2145dca9b182f9babf585c2eeb448c913", 9, 0x4f71904acdd918cfull, 0x45bcf60, 1000, 0, 0, 0, 7, true, Evidence::StaticMatch15, nullptr, true, nullptr, 11},
    {"i.wav.clipCtor", 0x1673c80, "10:654e0ba1917fc1c9abed4afde1d709c3899fbca1e46b95120dae62ef39699124", 119, 0x4ced894511736228ull, 0x1e39020, 1000, 2, 2, 2, 19, true, Evidence::StaticMatch15, nullptr, true, nullptr, 11},
    // An ordinary host function that performs the product-feature query inside itself, exactly as its 15 twin does
    // (redReach16 && redReach15; user decision 2026-12-22, TO-ASTRA §6). Called as a target only; the query itself is never
    // called, read or followed by this bridge.
    {"i.wav.clipInit", 0x1679d70, "10:7f6128dcfb3bd921d47d5eaabe4e2d3b8dd3841122570f16b56bdb91c20bb74c", 175, 0xfe281d9dfa3b0599ull, 0x1e39160, 1000, 9, 9, 9, 256, true, Evidence::StaticMatch15, nullptr, true, nullptr, 11, true, true},
    {"i.wav.accessorAttach", 0x1a28410, "10:0de5f5d6e85370b8c4f55f1ba9727dd69864b87271809cbae1145cf4307691bb", 73, 0x6dc5a9d5d0dd2219ull, 0x25f0660, 1000, 2, 2, 2, 158, true, Evidence::StaticMatch15, nullptr, true, nullptr, 11},
    // the direct 15 attach target: rewritten on 16 -- refused by name, never a target
    {"i.wav.attachBody", 0x27f6700, "10:637384b09c493e1fe857352197ef3efc5d9f670d58d86fde8c64886892d861cb", 286, 0x792c7926cfd8ca6dull, 0x238d3f0, 554, 7, 6, 5, 156, true, Evidence::StaticMatch15, nullptr, false, "attach_body_rewritten_on_16(sim_554_calls_7_6_aligned_5)", 11},
};
// the target's channel count (B-tracks MAP 1.4: f.cfg.modelCtor, f.cfg.audioSpeaker, f.free). The 15 model destructor is below the bar
// (calls 2/3/2): the model's only allocation, its position vector, goes back through operator delete, as the map says.
static constexpr FixedTarget kFormat[] = {
    {"i.speaker.modelCtor", 0x18607d0, "10:cafe746561faf046e7e2103e2257e6c0a5823e300c7781235f2cce5cc780d20a", 158, 0xac3bbe2993fb6c82ull, 0x2206e80, 1000, 1, 1, 1, 18, true, Evidence::StaticMatch15, nullptr, true, nullptr, 2},
    {"i.track.speaker", 0x174a570, "10:7f6128dcfb3bd921d47d5eaabe4e2d3b8dd3841122570f16b56bdb91c20bb74c", 182, 0x9bd0ff7805e0398cull, 0x1e83dd0, 990, 5, 5, 5, 1, true, Evidence::StaticMatch15, nullptr, true, nullptr, 2},
    {"i.free", 0x3b9affc, "05:5c27bf593de707baf8d22dbc57ab4c05c7818e3704b6b522e6284919efc343a6", 5, 0xddf380020d309508ull, 0x4ccb360, 1000, 0, 0, 0, 3, true, Evidence::StaticMatch15, nullptr, true, nullptr, 2},
};
static_assert(host16::fixed::everyRowMeetsItsBar(kFormat), "a track-format row below the bar");
static_assert(host16::fixed::everyRowMeetsItsBar(kFixed), "a callable import row below the bar, or a refused row without a blocker");

// ── memory facts (MAP §9 steps 1, 2, 4, 7; rows.json offset rows; HIGH) ──
namespace facts {
constexpr uintptr_t kClipVtRva = 0x41b7698, kClipVt110Rva = 0x41b7978, kClipVt198Rva = 0x41b7a00, kClipSize = 0x1d8;
constexpr uint32_t kClipOwner = 0x30, kClipPool = 0x188, kClipElsewhere = 0x118 /* bit 0: the attach takes another folder */, kClipUsage = 0x190, kClipFiles = 0x1a8;
constexpr uintptr_t kClusterVtRva = 0x4203068, kClusterVt16Rva = 0x4203198;
constexpr uintptr_t kAudioFileVtRva = 0x41fca40, kAudioFileVt16Rva = 0x41fcb80, kWaveHandlerVtRva = 0x4203b00;
constexpr uint32_t kFilePath = 0x78, kFileDecoder = 0x38;
constexpr uintptr_t kEventVt0Rva = 0x41b61e0, kEventVt32Rva = 0x41b6588, kEventVt64Rva = 0x41b6698, kEventSize = 0x140;
constexpr uint32_t kEventClip = 0x48;
constexpr uintptr_t kRootPrimaryVtRva = 0x4471c40, kImplVtRva = 0x4472400, kArrangementVtRva = 0x42d96c0, kSetupVtRva = 0x42daf78;
constexpr uintptr_t kPoolVtRva = 0x448cf70, kTreeVtRva = 0x46fd6a0, kRowVtRva = 0x46fd868, kAccessorVt16Rva = 0x424d9a0;
constexpr uint32_t kRootImpl = 0x178, kRootArrangement = 0x180, kImplHistory = 0xc0, kImplFolder = 0xc8, kImplPool = 0x110;
constexpr uint32_t kArrRoot = 0x108, kArrSetup = 0x110, kSetupRate = 0xac, kSetupPull = 0xb0;
constexpr uint32_t kPoolProject16 = 0x138 /* 15: 0x140 -- MOVED */, kPoolTree = 0xc8, kPoolAudioRow = 0xd0, kTreeRootRow = 0x18;
constexpr uint32_t kRowNext = 0x10, kRowCategory = 0x20, kRowClip = 0x28, kRowChild = 0x30 /* a child CONTAINER, not a row */, kContainerFirst = 0x18, kRowParent = 0x38;
constexpr uint32_t kPoolIterBytes = 0x50, kPoolIterFlags = 0xc;   // 15 scanPool: the same buffer and selector mode
constexpr uint32_t kAccessorArrangement = 0x28, kAccessorBlock = 0x40;   // the zeroed heap block: vt16 at +0, arrangement at +0x28
constexpr uint32_t kFileTypeInFile = 0x30;
constexpr uintptr_t kTrackStateVtRva = 0x41dd060;                          // MAudioTrack (host16_mixer_profile.hpp kAudioTrackVt)
constexpr uint32_t kTrackState = 0x50, kTrackStateChannel = 0xc8, kSpeakerModelSize = 0x58;
}  // namespace facts
}}  // namespace host16::audio_import_profile
