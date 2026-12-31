#pragma once
// P9 batch 1: THE INTERFACE of the shared audio event edit core (declarations only; read this file to add an operation).
// Included by host16_audio_edit.inc inside namespace host16_read_chain::wr::ae. Types: host16_audio_edit_core.hpp (alias ac).
//
// One request = one Job = one mode-0 aggregate = one Submit = one history entry of the host. The engine owns the order:
//   level 11 (route) -> pid, no pending receipt, project = expected_root -> gates closed on this build refuse here, by name, no host call
//   -> transport, idle history, user not busy -> tree, targets by reference -> contexts -> two equal frames -> token -> lock
//   -> Operation::check (no edit object exists yet) -> aggregate, setMode(0) -> Operation::queue
//   -> frames, tree and history once more (changed: everything released, nothing submitted) -> ONE Submit
//   -> history ownership -> tree outside the targets unchanged -> two equal frames -> Operation::compare -> receipt, reply.
// Nothing is ever submitted twice. A fault, a takeover or an unreadable result leaves a pending receipt "unknown".
//
// HOW TO ADD AN OPERATION (split, fades, crossfade):
//   1. a function  static void opX(FILE* f, const char* args)  that parses, then  open(kind); job.addTarget(...); execute(f, op, pid, root);
//   2. host targets are called only from check / queue / compare, each through its gate (fixedTarget, ftarget on your own GateTable);
//   3. your fixed rows: a FixedTarget table in your own profile header + one line in kFixedTables (host16_audio_edit_routes.inc is
//      included last, the table list lives in host16_audio_edit_run.inc under "FIXED TABLES");
//   4. your op ids: one line each in dispatch() (host16_audio_edit_routes.inc), direct calls only. Receipt ops: one receipts(...) line.
//      Then the wired rows in host16_tracks_write_arrange.inc (kArrangeRows) and host16_op_levels.hpp.

struct Track {                 // one audio track that holds at least one target; context held for the whole request
    uintptr_t object;          // MAudioTrackEvent primary (generic reference = object + 0x20)
    uintptr_t owner;           // its event list (the "content" / owner every timeline command takes)
    uintptr_t lease;           // MEditContext@224 of the track; primary = lease - 0xe0
    unsigned outer, partChildren;       // zero for an actual track, else 1 + track index and child count
    uint64_t partShape, peerShape;      // only topology/ownership participates in the target token
    bool peerIncomplete, peerChanged;   // sibling payload observation only, never part of eligibility
    unsigned targets;          // number of request targets on it
    ac::Witness witness;       // descriptors + origin, equal in every pass
};
struct Target {                // one event the request names
    uintptr_t id;              // generic reference (primary + 0x20), as every reply prints it
    uintptr_t part; unsigned scope;     // immediate parent ID and index into job.part for properties
    ac::Path path;             // depth 0 = the request gave none
    char token[65];            // the caller's state token (64 lowercase hex)
    unsigned track;            // index into job.tracks
    bool removed;              // set by queue(): the event must be gone afterwards
    ac::Frame before, after;   // full frames; after is valid only when job.afterRead
};
struct Created {               // an event this request put into the project
    uintptr_t id;              // generic reference; 0 until known (host-made events are found in the after tree)
    unsigned track, source;    // track index, source target index (kNotOurs: see Job::othersCounted)
    bool clone;                // true: our detached clone, queued with Add; false: made by a host command (split)
    double seconds;            // what the request asked for
    ac::Frame after;           // duplicate uses this space for its detached payload before Submit; readback replaces it
};
struct Job {
    ac::Kind kind;
    uintptr_t root;
    Target target[ac::kMaxTargets];   unsigned targets;
    Track track[ac::kMaxTargets];     unsigned tracks;
    Track part[ac::kMaxTargets];      unsigned parts, children;
    Created* created;                 unsigned creates;   // expectCreated / addEvent make room
    uintptr_t aggregate;              // PProjectEdit@16 while the queue is open, else 0
    unsigned commands;                // commands + Add + Remove queued
    bool afterRead;                   // two equal after frames were read
    // queue() may set it when the host command also changes events the request does not name (15 split, relaxedPair: a grouped or locked
    // source). Then other events may appear, change or go anywhere; they are counted, never judged. New audio events on the tracks of the
    // request are appended to `created` (source = kNotOurs, after.token empty if unreadable): compare() finds its own by content.
    // Tracks, folders, the targets, history ownership and the undo check stay as strict as ever.
    bool othersCounted;
    int otherEvents;                  // after Submit: audio events in the project more than this request accounts for
    const char* resolver;             // optional: the observation that settles a named refusal
    // false: too many targets or the same event twice
    bool addTarget(uintptr_t id, const ac::Path& path, const char* token64);
};
static constexpr unsigned kNotOurs = 0xffffffffu;
static Job job;                       // the only instance; reset by open()

struct Operation {
    ac::Kind kind;
    const wchar_t* label;             // 15 label prefix without the final space: "<label> <pid> <request>[ <serial>]"
    bool serial;                      // 15 geometry labels end with a serial number
    const char* requestKey;           // reply key of the request id, "geometry_request_id", "audio_properties_request_id", ...
    const char* stale;                // 15 error for a token that no longer matches
    const char* unverified;           // 15 error for a submitted edit whose effect or ownership is unproven
    const char* (*check)();           // frames read, tokens equal, not locked (Properties: asks itself). nullptr = go on; kNoChange = nothing to do
    const char* (*queue)();           // the aggregate is open in mode 0; use the helpers below only
    const char* (*compare)();         // both after frames read. nullptr = the project holds exactly what was asked
    void (*members)(FILE*, bool submitted);  // more reply members, each with a leading comma (also for a refusal after the frames)
    const char* (*precommit)() = nullptr;   // optional memory-only check after all commands and the source frame refresh
};
static constexpr const char* kNoChange = "no_change_requested";

// Resets job. Call before addTarget.
static void open(ac::Kind kind);
// The whole sequence and the whole reply (one JSON object body, as every operation of the read chain writes it).
static void execute(FILE* f, const Operation& op, unsigned pid, uintptr_t root);

// ── helpers for check() / queue() / compare(); each passes the existing gates before every host call ──
// A failed helper names its reason in failure(); return that from check / queue.
static const char* failure();
static const Track& trackOf(const Target& t);
static bool toNative(const Track& t, double seconds, double& stored);     // project seconds -> stored position of the track
static bool toSeconds(const Track& t, double stored, double& seconds);
static bool formalTime(const Track& t, uintptr_t reference, const char* getter, double& seconds);   // "e.ev.startSec" / "e.ev.lengthSec" / "e.ev.endSec"
static const char* emptyVolumeModel(const Target& t);                     // nullptr = proven empty (or none); split and duplicate need it
static uintptr_t fixedTarget(const char* id);                             // shared fixed-address gate; 0 = refused
static uintptr_t allocate(size_t bytes);                                  // the host's operator new; zeroed
// {vtable pair, event primary, owner, value at +0x38}. Written only into memory allocate() returned.
static uintptr_t commandFromParts(const ac::CommandClass& c, uintptr_t event, uintptr_t owner, const void* value, size_t bytes);
// A command made by a host constructor: class (RTTI), event and owner fields. false: it is not released (unproven object, latched).
static bool constructed(void* made, uintptr_t memory, const char* rtti, uintptr_t event, unsigned eventAt, uintptr_t owner, unsigned ownerAt);
static bool enqueue(uintptr_t command);                                   // the aggregate takes the command over
static bool addEvent(const Track& t, uintptr_t reference, unsigned source, double seconds);   // takes over our reference
static bool removeEvent(const Track& t, Target& target);
static bool expectCreated(unsigned track, unsigned source, double seconds);   // an event a queued host command will make
static void emitEvent(FILE* f, const ac::Frame& frame, bool properties=false, bool detail424=false);                  // one event object, 15 names
// Everything of the frame except the named parts is bit-equal (ac::Part mask). nullptr or the name of what differs.
static const char* unchangedExcept(const ac::Frame& before, const ac::Frame& after, unsigned parts);

// ── receipts (one pending audio receipt at a time, together with markers and MIDI parts) ──
enum class Control : unsigned char { Retain, Undo, Acknowledge };
static void control(FILE* f, const char* args, ac::Kind kind, Control what);
static bool pending();                                                    // also releases an undone receipt and the receipt of a closed project
