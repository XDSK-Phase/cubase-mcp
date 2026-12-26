# Verification Matrix & Reference Benchmarks

This document records the automated checks and controlled reference measurements executed across the Python MCP server, native C++ bridge, and optional extensions.

> Reference measurements reflect specific test environments and synthetic projects—they are not cross-machine performance guarantees. Always verify live behavior on your own Windows x64 + Cubase Pro 15.0.30.287 setup with disposable projects.

---

## 2.0.0 release checks

| Component | Result | Scope |
| --- | --- | --- |
| Source checkout | 580 Python tests passed. All 37 optional listening tests passed separately. | Windows x64, Python 3.14. The listening suite uses synthetic audio and a mock mailbox. |
| Wheel | All 233 packaged client files matched the source and the installed files. `pip check` passed. 568 tests ran against the installed package with the test fixtures and example scripts available. | The 10 inventory tests and two native dispatch checks ran in the source checkout. Do not add these numbers to the source total. |
| Stdio | The wheel returned 49 core, 81 full and 84 maintenance tools. [Published schemas](tools.full.json) and the tool table were checked against the registered tools. MIDI file round trip and the synthetic Vital 85 ms edit passed. | No DAW or licensed plug-in needed for these examples. |
| Native bridge | MSVC x64 release build `c503deea8bd70683`, 900 source inputs and 370 components. All ten offline C++ test programs passed with compiler warnings. | A local DLL was temporarily loaded in Cubase Pro 15.0.30.287. Installer ownership changes and physical ASIO continuity were outside this test. |
| Recovery | An offline survey scanned 6,220 saved results from 69 tools across development builds. It located a historical two-step undo hint for an entry folded to one. A separate real stdio client log showed three results and no unmatched starts. Removing the last line of a copy identified the unmatched third call. | These are targeted consistency checks. They cannot determine the outcome of an unobserved command. |

### Live checks on disposable projects

- **Save and undo.** During development, importing a second WAV, undoing the import, moving the first event and saving could leave the project unusable. After the fix, the test project reopened with the first event only. Saving a copy after a fader, MIDI or plug-in edit kept unsaved changes on the source. These scenarios ran on earlier candidates in the 2.0 series.
- **Large project.** The final public bridge opened a test copy with 60 tracks, 1,203 audio events and 24 MIDI parts. A single call set gain to −4.75 dB and turned mute on for 1,196 events across 13 tracks. That call took 1.131 seconds in this run. Repeating it reported zero modifications. One native undo restored the original values on all 1,196 events. A separate test changed a target between deletion pages. The first 55 deletions remained confirmed and the remaining 75 targets were reported unsent. The intervening edit survived.
- **Punch.** A review of the two 1.3 release tags confirmed that they read pre-roll and post-roll into the Punch fields. The warning was tested with synthetic 1.3 replies. The final client also preserved all 58 native position snapshots replayed from two 2.0 bridge builds. This comparison did not exercise every recording mode.
- **Inserts.** In a ten-slot rack the final bridge moved an insert from slot 0 to 9 during playback, with nine distinct move and retain pairs. A stale order was rejected. The returned inverse restored the rack. A later independent fader edit still succeeded. The two stopped forward calls took 2.04 and 1.98 seconds, with longest observed window waits of 236 and 117 ms.
- **Cooperation.** Two clients saw the same project entry. The second client undid it and the first observed it on the Redo side. In a separate keyboard test during development, starting playback after the first file left that file intact, deferred the next file and allowed a later read and fader edit. A stale Stop did not take over playback.
- **Blind production exercises.** Five independent sessions used different tasks across development builds. The last added eight tracks to a project with 60 tracks, 28 MIDI parts and 1,202 audio events. It checked 364 notes, 640 CC events, 68 pitch bends, 108 percussion events and 193 automation points. Across 85 ordinary requests the sampled window wait was 67 ms at P95 and 495 ms at its longest. Four synchronous export requests produced seven files, with a maximum observed window wait of 1.57 seconds. The final bridge was checked separately on the cases above.

### Timing comparisons during development

These pairs compare particular revisions of a single path. The units are milliseconds. Window waits use `WM_NULL` and measure responsiveness of the message loop. They cannot establish physical audio continuity or predict every user's drag latency.

| Operation | Baseline | After | Measure |
| --- | ---: | ---: | --- |
| Set gain on five audio events | 525.5 | 189.5 | Median tool call across eight runs per variant, alternating which version ran first |
| Same five-event gain edit | 343.16 | 75.86 | Longest observed window wait |
| Read the first eight notes with mute flags from a 2,048-note part | 2,621.5 | 103.5 | Median tool call across six runs per variant with the same eight notes and mute flags |
| Read send 1 with destination choices | 391 | 135 and 140 | Median of six calls per run, with two runs of the revised bridge on the same saved test project |

**Correction to the v2.0.0 tag.** The first two rows measure the same five events. Each call changed gain only. The tagged document mislabeled that sample as 256 events with gain and mute. The 1,196-event check above was a separate run.

Cold plug-in initialization and synchronous rendering can still stall the UI. Unusual WAV encodings, every shared MIDI copy, every recording state, third-party presets, physical audio drivers and other Cubase builds were not exhaustively tested. The [test guide](TESTING.md) describes how to reproduce selected cases locally.

## Earlier extension checks

The synth host previously passed three CTest checks for manifests and argument guards, plus isolated envelope and Init checks on Serum 2, Vital, Phase Plant, Spire and NEXUS. The listening VST3 previously passed a validator run. Those plug-in checks were not repeated for every 2.0 candidate.

---

## Compact Receipt Payload Comparison (`v1.3.1`)

In a controlled write of two batches totaling **491 notes and 42 CC events** followed by a velocity edit referencing the first note ID:

| `receipt` Mode | Serialized JSON Response Size |
| --- | ---: |
| `"full"` *(default)* | ~97,000 characters |
| `"ids"` | ~8,400 characters (~91% reduction) |

Both modes preserve request metadata and exception `event_details`, and downstream `cubase_batch` steps retain full `${step.added...}` access.

---

## Earlier large-project pagination benchmark (1.3 series)

Controlled single-machine comparison on a synthetic **Cubase Pro 15.0.30** project with **50 tracks and 1,200 audio events**, executing 13 sequential stdio reads (`cubase_status`, `project_overview`, full 10-page traversal at `limit=128`, repeated head/tail pages, and single-event detail read) before and after scoped pagination (`D98` vs. `D99`):

| Metric (milliseconds) | Legacy Traversal (`D98`) | Scoped Pagination (`D99`) |
| --- | ---: | ---: |
| Median single-request round-trip | `614.0 ms` | `131.5 ms` |
| Peak window message wait (`WM_NULL` probe) | `322.1 ms` | `61.6 ms` |
| Longest bridge main-thread hold | `266.0 ms` | `48.6 ms` |
| Longest single event-geometry read | `266.0 ms` | `22.7 ms` |
| Total round-trip time across all 10 pages | `6,320.9 ms` | `1,386.0 ms` |

- All 13 arrangement readbacks matched item-for-item by object correspondence across both runs, reducing bridge exchanges from 40 to 27.
- In a follow-up single-call read of 1,201 audio events sharing one track-row observation across 10 internal batches, total round-trip measured `574.4 ms` with a `44.7 ms` peak `WM_NULL` wait.
- In subsequent `v1.3` optimizations (`D153`), listing 20 instrument tracks dropped from 42 native calls to 23, with peak `WM_NULL` waits of `44.56 ms` and `27.43 ms` across two six-event detail sequences.
- `WM_NULL` wait probes measure message-loop latency only and do not directly quantify mouse feel or ASIO audio dropout margins.

To measure performance on your own system, follow [docs/PAGING.md](PAGING.md) and [docs/INTERACTION.md](INTERACTION.md).
