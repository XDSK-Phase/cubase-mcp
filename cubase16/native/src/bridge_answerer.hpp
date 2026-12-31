#pragma once
// R11-N11 (two bridge files). WHICH FILE ANSWERS IN THIS PROCESS. Pure functions over a resolution of
// host_profile.hpp; no measurement, no state. Both files are installed side by side and both are created by every
// host; each measures the host itself (same code, host_fingerprint.inc) and serves only its own hosts:
//   CodexMultiBridge.dll   (15, frozen):  answers15 == the Full profile (supportedHostBinary(), unchanged code);
//   CodexMultiBridge16.dll (16, evolving): answers16 == a Cubase process that is neither the Full profile nor a
//                                          15 lookalike whose digest could not be read.
// Over one resolution the two are never both true; for every Cubase process exactly one is true, except the 15
// lookalike (no digest, nothing measured contradicts the 15 row), where neither answers: a transient digest failure in
// the real 15 (Neon B2) then leaves the process without a bridge until the host restarts, instead of putting the 16
// file's identity service into a Cubase 15 process. Not a Cubase process: neither answers (as f97a: inert).
#include <string.h>
namespace bridge_answerer {
inline bool looksLike15WithoutDigest(const host_profile::HostProfileResolution& r) {
    if (r.observed.hashKnown) return false;
    const host_profile::HostProfileEntry* e = host_profile::entryFor(host_profile::HostProfileId::Cubase15_0_30_287);
    if (!e) return false;
    if (r.observed.versionKnown && memcmp(r.observed.version, e->version, sizeof(r.observed.version))) return false;
    if (r.observed.peKnown && (r.observed.peTimestamp != e->peTimestamp || r.observed.imageSize != e->imageSize)) return false;
    // file name: informational for matching, but a measured name that is not the 15 row's is contradicting evidence
    if (r.observed.exeName[0] && _stricmp(r.observed.exeName, e->exeName)) return false;
    return true;
}
inline bool answers15(const host_profile::HostProfileResolution& r) { return r.full(); }
inline bool answers16(const host_profile::HostProfileResolution& r) {
    return r.cubaseProduct && !r.full() && !looksLike15WithoutDigest(r);
}
}  // namespace bridge_answerer
