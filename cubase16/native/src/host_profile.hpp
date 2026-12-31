#pragma once
// R1-N1 (2026-12-18). Host identity -> host profile -> per-operation availability.
//
// PURE C++: no <windows.h>, no host access. The Win32 half that MEASURES the running host lives in
// host_fingerprint.inc; this header only DECIDES. That split is the test seam: the offline harness
// (results/r1-native/tests) compiles this header alone and feeds it synthetic identities.
//
// RULES THIS FILE ENFORCES
//  * A host is a KNOWN profile only when its exe SHA-256 equals a table row AND no other measured field
//    contradicts that row: file version (VS_FIXEDFILEINFO), PE TimeDateStamp and SizeOfImage of the
//    mapped image. Anything else is "unknown" and is reported with what was actually measured. Unknown
//    is NEVER mapped to 15 or 16; a same-version-different-hash exe is unknown.
//  * Only a profile of kind Full runs the complete bridge (every 15 pin, table and per-operation check
//    unchanged). Every other profile runs the identity service (host_minimal_service.inc), whose
//    dispatch consults kOperationAvailability before anything else.
//  * The availability table is DATA. A later round enables an operation on a build by adding that
//    build's profile bit to the operation's row after its pins are verified for that build.
//
// PLUGGING IN STATICALLY DERIVED DATA FOR ANOTHER BUILD (e.g. candidate/native/host16/, owned by
// another lane): add pin tables keyed by HostProfileId there, then (a) add the operation's profile bit
// in kOperationAvailability and (b) make the handler select its table by bridgeActiveHostProfileId().
// Nothing in this file has to change shape for that.
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace host_profile {

enum class HostProfileId : uint32_t { Unknown = 0, Cubase15_0_30_287 = 1, Cubase16_0_5_174 = 2 };
enum class ProfileKind : uint32_t { Unknown = 0, Full = 1, Identified = 2 };

inline constexpr uint32_t profileBit(HostProfileId id) { return 1u << static_cast<uint32_t>(id); }
inline constexpr uint32_t kAllProfiles = 0xffffffffu;

struct HostProfileEntry {
    HostProfileId id;
    const char* profileName;      // stable machine id, also the mailbox leaf for non-legacy profiles
    const char* product;
    const char* exeName;          // informational: matching does not depend on the file name
    uint16_t version[4];          // VS_FIXEDFILEINFO dwFileVersionMS/LS
    uint32_t peTimestamp;         // IMAGE_FILE_HEADER.TimeDateStamp of the mapped main image
    uint32_t imageSize;           // IMAGE_OPTIONAL_HEADER64.SizeOfImage of the mapped main image
    const unsigned char* sha256;  // whole exe file on disk
    ProfileKind kind;
    int sendSlotBound;            // host-true number of sends per channel for this build
    bool legacyMailbox;           // true: serve the original mailbox directory unchanged
    const char* pinsStatus;       // what is verified for this build
};

// File-scope objects so the digests are real .rdata objects (auditable by byte search in the DLL),
// the same reason host_fingerprint.inc gave for gPinnedHostDigest.
// Cubase15.exe 15.0.30.287: 8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763
static const unsigned char kDigestCubase15_0_30_287[32] = {
    0x8d,0xa1,0xef,0x82,0xab,0x0d,0x00,0x5c,0xa8,0x75,0x68,0x30,0x82,0x12,0x62,0x9e,
    0xb5,0x5f,0xa4,0xa0,0xae,0x01,0xef,0x0a,0xef,0xc7,0x20,0xec,0xcf,0x37,0x37,0x63};
// Cubase 16.exe 16.0.5.174: 3efae856c8565c11bd1198d76d4703d6d55c34abd0cae389ea4d13445de6b422
static const unsigned char kDigestCubase16_0_5_174[32] = {
    0x3e,0xfa,0xe8,0x56,0xc8,0x56,0x5c,0x11,0xbd,0x11,0x98,0xd7,0x6d,0x47,0x03,0xd6,
    0xd5,0x5c,0x34,0xab,0xd0,0xca,0xe3,0x89,0xea,0x4d,0x13,0x44,0x5d,0xe6,0xb4,0x22};

static const HostProfileEntry kHostProfiles[] = {
    {HostProfileId::Cubase15_0_30_287, "c15_0_30_287", "Cubase", "Cubase15.exe", {15, 0, 30, 287},
     0x6a1d4730u, 0x824c000u, kDigestCubase15_0_30_287, ProfileKind::Full, 8, true,
     "all_pins_of_this_bridge_target_this_build"},
    {HostProfileId::Cubase16_0_5_174, "c16_0_5_174", "Cubase", "Cubase 16.exe", {16, 0, 5, 174},
     0x6adf121bu, 0x6264000u, kDigestCubase16_0_5_174, ProfileKind::Identified, 16, false,
     "pins_not_verified_for_this_build"},
};
inline constexpr size_t kHostProfileCount = sizeof(kHostProfiles) / sizeof(kHostProfiles[0]);

inline const HostProfileEntry* entryFor(HostProfileId id) {
    for (size_t i = 0; i < kHostProfileCount; ++i)
        if (kHostProfiles[i].id == id) return &kHostProfiles[i];
    return nullptr;
}

// What host_fingerprint.inc measured. Every *Known flag is false when that measurement failed.
struct ObservedHostIdentity {
    char exeName[260] = {};       // UTF-8 file name of the process image (no directory)
    bool versionKnown = false;
    uint16_t version[4] = {};
    bool peKnown = false;
    uint32_t peTimestamp = 0, imageSize = 0;
    bool hashKnown = false;       // the whole file was hashed and was stable (size/mtime) while hashed
    unsigned char sha256[32] = {};
};

struct HostProfileResolution {
    const HostProfileEntry* entry = nullptr;   // nullptr = unknown host
    ObservedHostIdentity observed;
    bool cubaseProduct = false;                 // exe file name starts with "Cubase" (case-insensitive)
    const char* reason = nullptr;               // why the host is unknown; nullptr when known
    char profileName[96] = {};                  // entry->profileName, or unknown_<version>_<sha8>
    char versionText[32] = {};                  // measured version "a.b.c.d" or "unreadable"
    char sha256Hex[65] = {};                    // measured digest or "" when not hashed
    char mailboxLeaf[128] = {};                 // "" = legacy directory; else "hosts\\<profileName>\\"
    bool known() const { return entry != nullptr; }
    bool full() const { return entry && entry->kind == ProfileKind::Full; }
    HostProfileId id() const { return entry ? entry->id : HostProfileId::Unknown; }
};

inline bool startsWithCubase(const char* name) {
    static const char kPrefix[] = "cubase";
    for (size_t i = 0; i + 1 < sizeof(kPrefix); ++i) {
        const char c = name[i];
        if (!c) return false;
        const char lower = (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
        if (lower != kPrefix[i]) return false;
    }
    return true;
}

inline void hexDigest(const unsigned char (&digest)[32], char (&out)[65]) {
    static const char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i) {
        const size_t at = 2 * i;  // at + 1 < 65 because i < 32
        if (at + 1 >= sizeof(out)) break;
        out[at] = kHex[(digest[i] >> 4) & 0xf];
        out[at + 1] = kHex[digest[i] & 0xf];
    }
    out[sizeof(out) - 1] = 0;
}

// Pure. Same input, same output; no global state touched.
inline HostProfileResolution resolve(const ObservedHostIdentity& observed) {
    HostProfileResolution r;
    r.observed = observed;
    static_assert(sizeof(r.observed.exeName) == 260 && sizeof(r.versionText) == 32, "literal bounds below");
    r.observed.exeName[259] = 0;
    r.cubaseProduct = startsWithCubase(r.observed.exeName);
    if (observed.versionKnown)
        snprintf(r.versionText, sizeof(r.versionText), "%u.%u.%u.%u", unsigned(observed.version[0]),
                 unsigned(observed.version[1]), unsigned(observed.version[2]), unsigned(observed.version[3]));
    else
        snprintf(r.versionText, sizeof(r.versionText), "unreadable");
    if (observed.hashKnown) hexDigest(observed.sha256, r.sha256Hex);

    // Decide by the digest first: the digest is the identity the 15 gate always used.
    const HostProfileEntry* byDigest = nullptr;
    if (observed.hashKnown)
        for (size_t i = 0; i < kHostProfileCount; ++i)
            if (!memcmp(observed.sha256, kHostProfiles[i].sha256, 32)) { byDigest = &kHostProfiles[i]; break; }

    if (!observed.hashKnown) r.reason = "host_exe_not_hashable";
    else if (!byDigest) {
        bool sameVersion = false;
        for (size_t i = 0; observed.versionKnown && i < kHostProfileCount; ++i)
            if (!memcmp(observed.version, kHostProfiles[i].version, sizeof(observed.version))) sameVersion = true;
        r.reason = sameVersion ? "known_version_but_exe_sha256_differs" : "host_build_not_in_profile_table";
    }
    // The digest decides, as the D156 gate did. A secondary field that was MEASURED and DIFFERS is
    // conflicting evidence and makes the host unknown; a secondary read that FAILED is not evidence of
    // another build (the version resource and PE header are part of the hashed file / mapped image), so
    // it cannot demote the exact 15 exe the D156 gate accepted. It is reported in status as unreadable.
    else if (observed.versionKnown && memcmp(observed.version, byDigest->version, sizeof(observed.version)))
        r.reason = "exe_sha256_matches_but_file_version_differs";
    else if (observed.peKnown && (observed.peTimestamp != byDigest->peTimestamp || observed.imageSize != byDigest->imageSize))
        r.reason = "exe_sha256_matches_but_mapped_image_differs";
    else
        r.entry = byDigest;

    if (r.entry) {
        snprintf(r.profileName, sizeof(r.profileName), "%s", r.entry->profileName);
        if (!r.entry->legacyMailbox) snprintf(r.mailboxLeaf, sizeof(r.mailboxLeaf), "hosts\\%s\\", r.profileName);
    } else {
        // Unknown hosts get a directory of their own per (version, digest): two different unknown
        // builds can never read each other's requests.
        char version[32] = {};
        size_t n = 0;
        for (size_t i = 0; i < 32 && r.versionText[i] && n + 1 < sizeof(version); ++i)
            version[n++] = (r.versionText[i] >= '0' && r.versionText[i] <= '9') ? r.versionText[i] : '_';
        version[n < sizeof(version) ? n : sizeof(version) - 1] = 0;
        char sha8[9] = {};
        if (observed.hashKnown) memcpy(sha8, r.sha256Hex, sizeof(sha8) - 1); else memcpy(sha8, "nohash", 7);
        snprintf(r.profileName, sizeof(r.profileName), "unknown_%s_%s", version, sha8);
        snprintf(r.mailboxLeaf, sizeof(r.mailboxLeaf), "hosts\\%s\\", r.profileName);
    }
    return r;
}

// ── Availability ────────────────────────────────────────────────────────────────────────────────
// One row per operation that is enabled on more than the Full profile. An operation WITHOUT a row is
// available on Full profiles only. `basis` says why the row is safe on those profiles.
struct OperationAvailability {
    const char* operation;
    uint32_t profiles;
    const char* basis;
};
static const OperationAvailability kOperationAvailability[] = {
    // Served by host_minimal_service.inc itself: reads only this DLL's own constants and the identity
    // measured at initialize. No host address, vtable slot, struct offset, broker call or project
    // object is touched.
    {"status", kAllProfiles, "identity_service_own_state_only_no_host_object"},
};
inline constexpr size_t kOperationAvailabilityCount = sizeof(kOperationAvailability) / sizeof(kOperationAvailability[0]);

// Operation name = request text up to its first ':' (the wire convention every route uses).
inline size_t operationNameLength(const char* op) {
    size_t n = 0;
    while (op && op[n] && op[n] != ':' && n < 256) ++n;
    return n;
}

struct AvailabilityDecision {
    bool available = false;
    const char* reason = nullptr;   // machine-readable, set when !available
};

inline AvailabilityDecision available(const HostProfileResolution& host, const char* op) {
    AvailabilityDecision d;
    if (host.full()) { d.available = true; return d; }
    const size_t n = operationNameLength(op);
    for (size_t i = 0; i < kOperationAvailabilityCount; ++i) {
        const auto& row = kOperationAvailability[i];
        if (strlen(row.operation) == n && !memcmp(row.operation, op, n) && (row.profiles & profileBit(host.id()))) {
            d.available = true;
            return d;
        }
    }
    d.reason = host.known() ? "pins_not_verified_for_this_build" : "host_build_not_in_profile_table";
    return d;
}

// ── Process-wide active profile (set once in Service::initialize) ──────────────────────────────
inline const HostProfileResolution*& activeSlot() {
    static const HostProfileResolution* active = nullptr;
    return active;
}

}  // namespace host_profile

inline host_profile::HostProfileId bridgeActiveHostProfileId() {
    const auto* r = host_profile::activeSlot();
    return r ? r->id() : host_profile::HostProfileId::Unknown;
}

// Send slots per channel on the active host. Before the profile is resolved, and on unknown hosts,
// this is 8: the 15 value, i.e. never wider than the build every existing send path was written for.
// 15 profile: 8 (host-true for 15.0.30). 16 profile: 16 (Steinberg 16.0 documentation; NOT yet
// observed on the live host). Every send path that reads this is disabled on 16 by the availability
// table until its pins are verified, so on 16 the value is reported, not used.
inline int bridgeSendSlotBound() {
    const auto* r = host_profile::activeSlot();
    return (r && r->entry) ? r->entry->sendSlotBound : 8;
}
