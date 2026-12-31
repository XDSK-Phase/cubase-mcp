#pragma once
// P3 preflight and state verdicts. The host-facing code has no VST3 call
// path on this candidate. Host-independent transactions use the unmodified
// 15 capture, durable-before-write, restore and release routines in tests.
#include "host16_plugin_load_core.hpp"
#include "../instrument-preset-container.hpp"
namespace host16_plugin_state_core {
namespace lc = host16_plugin_load_core;
namespace ips = instrument_preset_state;
namespace legacy = p0_insert_preset;
using Text=lc::Text;
struct StateRequest {
    lc::Scope s;
    uint64_t receipt=0; uintptr_t trackRef=0;
    Text action, path, archive, digest;
    bool keep=false;
};
inline bool instrument(Text wire,StateRequest& r) {
    r=StateRequest{};
    constexpr Text head="instrument_preset_state:";
    if(wire.size()>=9000 || wire.substr(0,head.size())!=head || wire.back()==':') return false;
    wire.remove_prefix(head.size());
    using legacy::consume; Text field;
    if(!consume(wire,"action=",r.action) ||
       !consume(wire,"expected_pid=",field) || !lc::number(field,r.s.pid) || !r.s.pid ||
       !consume(wire,"expected_root=",field) || !lc::number(field,r.s.root,16) || !r.s.root ||
       !consume(wire,"track_ref=",field) || !lc::number(field,r.trackRef,16) || !r.trackRef ||
       !consume(wire,"receipt=",field) || !lc::number(field,r.receipt) ||
       !consume(wire,"path_hex=",r.path) || !consume(wire,"file_sha256=",r.digest) ||
       !consume(wire,"archive_hex=",r.archive) || !consume(wire,"keep=",field) ||
       !(field=="0" || field=="1") || !wire.empty()) return false;
    r.s.instrument=true; r.keep=field=="1";
    const bool read=r.action=="inspect" || r.action=="probe_dirty";
    const bool capture=r.action=="capture";
    const bool apply=r.action=="apply" || r.action=="apply_dirty";
    if(!read && !capture && !apply && r.action!="settle" && r.action!="restore" &&
       r.action!="rebaseline" && r.action!="settle_seen") return false;
    if((capture || r.action=="probe_dirty") ? r.receipt!=0 : r.receipt==0) return false;
    if(capture ? (!legacy::hexField(r.archive,4,4096) || r.archive.size()%4) : r.archive!="-") return false;
    if(apply ? (!legacy::hexField(r.path,4,4096) || r.path.size()%4) : r.path!="-") return false;
    if(apply || r.action=="settle_seen") {
        if(r.digest.size()!=64 || r.digest.find_first_not_of("0123456789abcdef")!=Text::npos) return false;
    } else if(r.digest!="-" && !legacy::hexField(r.digest,64,64)) return false;
    return true;
}
inline const char* stateError(const StateRequest& r) {
    if(r.receipt) return lc::kNoStateReceipt;
    if(r.action=="probe_dirty") return lc::kStateWriteBarrier;
    return lc::kStateReadBarrier;
}
inline const char* insertError(const legacy::Request& r) {
    if(r.section!=legacy::Section::Inserts) return "channel_strip_preset_binding_unverified_on_16";
    if(r.scope.receipt) return lc::kNoStateReceipt;
    return lc::kStateReadBarrier;
}
struct Proof {
    bool sameIdentity=false, observed=false, exactComponent=false, controllerPresent=false, exactController=false;
    bool changed=false, originalExact=false, sdkAccepted=false, dirtyAccepted=false, effectVerified=false;
    bool resultUnknown=false, independentReadRequired=false;
    const char* why=nullptr;
};
inline Proof readback(const ips::Receipt& r,const ips::Outcome& z,const ips::Preset& target,
                      const ips::Frame* fresh,bool dirtyAccepted) {
    Proof p;
    p.sdkAccepted=z.ok && z.submitted && !z.resultUnknown;
    p.dirtyAccepted=dirtyAccepted;
    p.resultUnknown=z.resultUnknown;
    p.controllerPresent=target.hasCont;
    if(!r.number || !z.submitted) { p.why="no_state_submission_to_verify"; return p; }
    if(!fresh || !ips::bounded(fresh->state)) {
        p.why="independent_complete_state_unavailable";p.resultUnknown=true;return p;
    }
    p.observed=true;
    p.sameIdentity=fresh->identity==r.original.identity;
    if(!p.sameIdentity) {p.why="state_instance_changed_after_submission";p.resultUnknown=true;return p;}
    p.originalExact=fresh->state==r.original.state;
    p.changed=!p.originalExact;
    if(!target.hasComp || !ips::validFuid(target.processorFuid) || target.processorFuid!=fresh->identity.processorFuid) {
        p.why="different_preset_or_processor"; return p;
    }
    p.exactComponent=target.comp==fresh->state.comp;
    p.exactController=target.hasCont && !r.componentOnly && target.cont==fresh->state.cont;
    // A failed controller result with matching component bytes remains a
    // partial application, even if the processor has already made sound.
    if(!p.sdkAccepted) p.why="setter_failed_or_result_unknown_no_replay";
    else if(!dirtyAccepted) p.why="host_notifications_not_confirmed";
    else if(!r.expectedKnown || r.phase!=ips::Receipt::Applied || !(r.expected.identity==fresh->identity) ||
            !ips::same(r.expected,*fresh)) {
        p.why="state_changed_since_immediate_read_no_replay"; p.independentReadRequired=true;
    } else if(!p.exactComponent || (target.hasCont && !p.exactController)) {
        p.why="requested_state_not_byte_verified";
    } else p.effectVerified=true;
    return p;
}
inline const char* acceptInput(const ips::Bytes& raw,const std::string& witnessedHash,const std::string& requestedHash,
                               const ips::Receipt& owner,ips::Preset& target,std::string& why) {
    target=ips::Preset{}; why.clear();
    if(!ips::validHash(witnessedHash) || witnessedHash!=requestedHash) return "preset_source_digest_mismatch";
    ips::Preset parsed;
    if(!ips::parseContainer(raw,parsed,why)) return "invalid_vstpreset_container";
    if(!owner.number || owner.phase!=ips::Receipt::Captured || !owner.expectedKnown || owner.everSetter || owner.applyAttempts ||
       !owner.original.identity.formalFuidMappingVerified ||
       owner.original.identity.processorFuid!=parsed.processorFuid) return "preset_processor_fuid_mismatch";
    parsed.fileSha256=witnessedHash; target=std::move(parsed); return nullptr;
}
// No production host implementation is instantiated for Ops. All callbacks
// are typed, with the original 15 semantics and no pointer-bearing receipts.
template<class Ops,class Journal,bool IsInsert=false>
struct Session {
    Ops& ops;
    Journal& journal;
    ips::Receipt owned;
    ips::Outcome capture(uint64_t id,bool componentOnly=false,bool allowUnstable=false) {
        return ips::capture(ops,owned,id,journal,allowUnstable,componentOnly);
    }
    ips::Outcome apply(const ips::Preset& target) {
        if constexpr(IsInsert) return legacy::apply(ops,owned,target,owned.componentOnly,journal);
        else return ips::apply(ops,owned,target,journal);
    }
    ips::Outcome restore() {
        if constexpr(IsInsert) return legacy::restore(ops,owned,owned.componentOnly,journal);
        else return ips::restore(ops,owned,journal);
    }
    ips::Outcome settle(bool keep) { return ips::settle(ops,owned,keep,journal); }
};
} // namespace host16_plugin_state_core
