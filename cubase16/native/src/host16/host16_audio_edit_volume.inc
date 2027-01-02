#pragma once
// P9 batch 1: the volume curve object of an audio event (MAudioEvent +0x50). Memory only, no host call. Inside wr::ae.
// The checks are those of 15 (p0_audio_event_volume_model.hpp) with the 16 classes. The class addresses come from the vtable map;
// the object size (272) from its sized delete. The offsets INSIDE the object are 15's and unverified on 16: observation E-A4.
static constexpr bool kEmptyVolumeModelProfile = true;   // true only after E-A4: lets duplicate accept an event whose curve object is proven empty
static bool emptyModelServed() {
#ifdef HOST16_AUDIO_EDIT_TEST_MODEL
    return HOST16_AUDIO_EDIT_TEST_MODEL();   // offline harness only
#else
    return kEmptyVolumeModelProfile;
#endif
}
static constexpr const char* kModelResolver = "inspect_audio_event_properties: event, clip and volume model owner must agree";
static constexpr uintptr_t kModelVt = 0x41b6950, kObserverListVt = 0x4192350, kPointListVt = 0x41df468, kMemberArrayVt = 0x4825ab8;
static constexpr unsigned kModelWords = 34;   // 272 bytes
enum class ModelPhase : unsigned char { Source, Detached, Bound };   // an event in the project / a clone not yet added / a clone after the edit
struct ModelRead {
    uintptr_t event, clip, object, clipOwner; uint64_t clipScale; uint32_t clipKind; bool read, eventOk, clipOk, classOk;   // read: every word below was read
    uint64_t word[kModelWords], observer[2];
    uint32_t low(unsigned offset) const { return static_cast<uint32_t>(word[offset / 8] >> (offset % 8 * 8)); }   // one dword
    uint64_t at(unsigned offset) const { return word[offset / 8]; }
};
static bool classAt(uintptr_t p, uintptr_t vt, const char* rtti) { return p && !(p & 7) && tr::vtIs(p, 0, vt, rtti, 0); }
static void readModel(uintptr_t event, ModelRead& m) {
    memset(&m, 0, sizeof(m)); m.event = event;
    if (!is(event, kEventVt) || !rdv(event + 0x48, m.clip) || !rdv(event + 0x50, m.object)) return;
    m.eventOk = true;
    m.clipOk = m.clip && is(m.clip, kClipVt) && rdv(m.clip + 0x30, m.clipOwner) && rdv(m.clip + 0x38, m.clipKind) && rdv(m.clip + 0x40, m.clipScale);
    if (!m.object) { m.read = true; return; }
    m.classOk = objectAddressOk(m.object) && classAt(m.object, kModelVt, ".?AVVolumeCurveDataNode@Steinberg@@");
    if (!m.classOk || !rd(m.object, m.word, sizeof(m.word))) return;   // another class: its size is unknown, nothing more is read
    m.read = !m.at(0x70) || !objectAddressOk(m.at(0x70)) || rd(m.at(0x70), m.observer, sizeof(m.observer));
}
static constexpr const char* kModelChecks[] = {"clip_class", "clip_owner_is_the_project", "base_attributes_empty", "model_owner", "name_empty", "sample_descriptor", "flags", "runtime_state_empty", "observer_is_this_event",
                                               "point_list_class", "point_list_empty", "member_arrays_empty"};
static constexpr unsigned kModelCheckCount = sizeof(kModelChecks) / sizeof(kModelChecks[0]);
static bool projectObject(uintptr_t p) { return p && (p == job.root || p == job.root - cg::kRootInPrimary); }   // 15 has one address for both; which one 16 uses is part of E-A4
static unsigned modelFailures(const ModelRead& m, ModelPhase phase, uintptr_t root=job.root) {   // one bit per failed check; 0 = proven empty
    if (!m.read || !m.classOk) return ~0u;
    const uint32_t flags = m.low(0x50); bool arrays = true;
    for (unsigned at : {0xc0u, 0xe8u}) arrays = arrays && classAt(m.object + at, kMemberArrayVt, ".?AVCmArray@Steinberg@@") && !m.low(at + 0x1c) && !m.at(at + 0x20);
    const bool pass[] = {
        m.clipOk, m.clipOwner && (m.clipOwner==root || m.clipOwner==root-cg::kRootInPrimary), !m.at(0x10), phase == ModelPhase::Detached ? !m.at(0x30) : m.at(0x30) == m.clipOwner,
        classAt(m.object + 0x18, calls::facts::kFStringVtRva, ".?AVFString@Steinberg@@") && !(m.low(0x28) & calls::facts::kFStringLenMask),
        m.low(0x38) == 10 && m.clipKind == 10 && m.clipScale && m.at(0x40) == m.clipScale,
        flags == 0x608 || (phase == ModelPhase::Source && flags == 0x408),   // 15: 0x408 after an import, 0x608 on every clone
        !m.at(0x80) && !m.at(0x88) && !m.low(0x90),
        classAt(m.object + 0x58, kObserverListVt, ".?AVCmLinkedList@Steinberg@@") && m.low(0x68) == 1 && m.at(0x70) && m.at(0x78) == m.at(0x70) && !m.observer[0] && m.observer[1] == m.event,
        classAt(m.object + 0x98, kPointListVt, ".?AVCmIDLinkedList@Steinberg@@"), !m.low(0xa8) && !m.at(0xb0) && !m.at(0xb8), arrays};
    static_assert(sizeof(pass) == kModelCheckCount, "one name per check");
    unsigned failedChecks = 0; for (unsigned i = 0; i < kModelCheckCount; ++i) failedChecks |= pass[i] ? 0u : 1u << i;
    return failedChecks;
}

static bool hostCurveOwner(const ModelRead& m, unsigned bad) {
    static_assert(kModelCheckCount==12,"review the model tests");
    static_assert(kModelChecks[2][0]=='b' && kModelChecks[10][0]=='p',"review contents mask");
    // E-A4 hand-drawn: a point list and base attributes. A cleared curve
    // can still have base attributes. Neither is ownership evidence.
    constexpr unsigned contents=(1u<<2)|(1u<<10);
    return m.eventOk && m.clipOk && m.classOk && m.read &&
           m.at(0)==state.base+kModelVt && !(bad & ~contents);
}
// p0_audio_event_properties_operations.inc::emitVolumeModel, restricted to
// the header, list and attributes mapped on 16. Never follow point links.
struct CurvePropertySnapshot {
    ModelRead model;
    unsigned bad;
    bool joined, attributesKnown;
    int32_t capacity, count;
    uintptr_t storage;
    struct Item { uintptr_t object; uint32_t key; uint16_t type; } items[ac::kMaxAttributes];
};
static CurvePropertySnapshot volumeFirst, volumeSecond;
static bool volumeStable;

// Same list/item witnesses and limits as readAttributes. Like 15 report
// only key/type, without interpreting values, raw pointers or edit links.
static bool volumeAttributeKeys(CurvePropertySnapshot& v) {
    const uintptr_t list = v.model.at(0x10);
    if (!list) return true;
    if (!objectAddressOk(list) || !is(list, kAttributeListVt) ||
        !rdv(list+0x10,v.capacity) || !rdv(list+0x1c,v.count) || !rdv(list+0x20,v.storage) ||
        v.count<0 || v.count>static_cast<int32_t>(ac::kMaxAttributes) ||
        v.capacity<v.count || v.capacity>4096 || (v.count && !objectAddressOk(v.storage))) return false;
    for (int32_t i=0; i<v.count; ++i) {
        auto& item=v.items[i];
        if (!rdv(v.storage+8ull*i,item.object) || !objectAddressOk(item.object) ||
            !is(item.object,kAttributeVt) || !rdv(item.object+0x18,item.type) ||
            !rdv(item.object+0x20,item.key)) return false;
    }
    return true;
}
static void sampleVolumeProperties(const host16_audio_scope::Raw& raw, uintptr_t root, bool second) {
    auto& v=second ? volumeSecond : volumeFirst;
    memset(&v,0,sizeof(v));
    volumeStable=false;
    auto& m=v.model;
    if (!raw.object || raw.event!=raw.object+ttp::kGeneric || !root) return;
    readModel(raw.object,m);
    if (!m.eventOk || !m.read || !m.clipOk || m.clip!=raw.clip || m.object!=raw.model) return;
    if (m.object) {
        if (!m.classOk || m.at(0)!=state.base+kModelVt || (m.at(0x70) && !objectAddressOk(m.at(0x70)))) return;
        v.bad=modelFailures(m,ModelPhase::Source,root);
        // Clip, project, model owner, name, sample descriptor, observer and point-list class.
        // As in 15, base attributes and flags are not proof of a populated list.
        static_assert(kModelCheckCount==12,"review E-A4 mask when model checks change");
        v.joined=!(v.bad & ((1u<<0)|(1u<<1)|(1u<<3)|(1u<<4)|(1u<<5)|(1u<<8)|(1u<<9)));
        if (v.joined) v.attributesKnown=volumeAttributeKeys(v);
    }
    volumeStable=second && !memcmp(&volumeFirst,&volumeSecond,sizeof(v));
}
static void emitVolumeProperties(FILE* f) {
    const auto& v=volumeFirst;
    const auto& m=v.model;
    if (!volumeStable || (m.object && !v.joined)) {
        fputs(",\"volume_curve\":{\"status\":\"unknown\",\"point_count\":null,\"source_model_qualified\":null,"
              "\"check\":\"unverified_profile_or_unstable_model\"}",f);
        return;
    }
    if (!m.object) {
        fputs(",\"volume_curve\":{\"status\":\"absent\",\"point_count\":null,\"source_model_qualified\":true}",f);
        return;
    }
    const auto count=m.low(0xa8);
    const auto head=m.at(0xb0), tail=m.at(0xb8);
    // p0_audio_event_volume_model.hpp:310. 15 bridge_ceiling::kChildrenPerNode.
    const bool known=count<=(1u<<22) && (!count ? !head&&!tail :
        objectAddressOk(head)&&objectAddressOk(tail)&&((count==1)==(head==tail)));
    fputs(",\"volume_curve\":{\"status\":",f);
    js(f,known ? (count ? "points_present":"empty_list"):"unknown");
    if (known) fprintf(f,",\"point_count\":%u",count);
    else fprintf(f,",\"point_count\":null,\"observed_header_count\":%u,\"point_issue\":\"point_header_inconsistent\"",count);
    if (known && count)
        fputs(",\"point_values_verified\":false,\"point_issue\":\"volume_point_layout_unverified_on_16\"",f);
    fprintf(f,",\"source_model_qualified\":%s,\"flags\":\"%x\",\"class_rva\":\"%llx\"",
            jb(hostCurveOwner(m,v.bad)),m.low(0x50),static_cast<unsigned long long>(kModelVt));
    if (v.bad && !hostCurveOwner(m,v.bad)) {
        fputs(",\"check\":",f);
        js(f,!known ? "model_point_list" : m.at(0x10) ? "model_base_attributes_present" :
             count ? "volume_point_layout_unverified_on_16" : "model_not_qualified");
    }
    fprintf(f,",\"base_attributes\":{\"present\":%s",jb(m.at(0x10)!=0));
    if (m.at(0x10)) {
        if (v.attributesKnown) {
            fprintf(f,",\"class_rva\":\"%llx\",\"count\":%d,\"items\":[",static_cast<unsigned long long>(kAttributeListVt),v.count);
            for (int32_t i=0;i<v.count;++i)
                fprintf(f,"%s{\"key_hex\":\"%08x\",\"type_hex\":\"%x\"}",i?",":"",v.items[i].key,static_cast<unsigned>(v.items[i].type));
            fputc(']',f);
        } else fputs(",\"issue\":\"attribute_list_not_verified\"",f);
    }
    fputs("}}",f);
}

static const char* modelState(const ModelRead& m, unsigned bad) {
    if (!m.eventOk) return "event_unreadable";
    if (!m.object) return "absent";
    if (!m.classOk) return "unknown_class";
    if (!m.read) return "unreadable";
    if (!bad) return "empty";
    return classAt(m.object + 0x98, kPointListVt, ".?AVCmIDLinkedList@Steinberg@@") && m.low(0xa8) && objectAddressOk(m.at(0xb0)) ? "has_points" : "not_proven";
}
// Called only for a model present in the captured frame. No links
// followed. Endpoint presence is informational, never a content verdict.
enum class CurveEnds : unsigned char { Unknown, None, Both };
static CurveEnds sourceEnds[ac::kMaxTargets], cloneEnds[ac::kMaxCreated];
static bool ownedVolumeModel(const ac::scope::Raw& r, uintptr_t eventId, ModelPhase phase,
                             CurveEnds* ends=nullptr) {
    if (!r.model || !r.clip || !r.object || r.event!=eventId || r.object+ttp::kGeneric!=eventId) return false;
    static ModelRead m;
    readModel(r.object,m);
    if (m.object!=r.model || m.clip!=r.clip || !hostCurveOwner(m,modelFailures(m,phase))) return false;
    if (ends) {
        const auto head=m.at(0xb0), tail=m.at(0xb8);
        *ends=!head && !tail ? CurveEnds::None :
              head && tail && objectAddressOk(head) && objectAddressOk(tail) ? CurveEnds::Both : CurveEnds::Unknown;
    }
    return true;
}
static const char* duplicateVolumeOwner(const Target& t) {
    if (!t.before.raw.model) return nullptr;
    if (job.kind==ac::Kind::Duplicate && emptyModelServed() &&
        ownedVolumeModel(t.before.raw,t.id,ModelPhase::Source)) return nullptr;
    job.resolver=kModelResolver;
    return "source_audio_duplicate_volume_curve_owner_unverified";
}

// inspect_audio_event_geometry:expected_pid=:expected_root=:volume_model=<event_id>[,<event_id>...]   (1..64, level 0)
static const char* word(uint64_t v, const ModelRead& m, char (&out)[160]) {   // what a stored word is, never a bare heap address
    if (!v) return "0";
    if (v == m.event || v == m.event + ttp::kGeneric) return v == m.event ? "this_event" : "this_event+0x20";
    if (v == m.clip) return "source_clip";
    if (projectObject(v)) return v == job.root ? "project_interface" : "project_primary";
    if (v >= m.object && v < m.object + 8 * kModelWords) { snprintf(out, sizeof(out), "self+0x%llx", static_cast<unsigned long long>(v - m.object)); return out; }
    if (v >= state.base && v - state.base < state.report.image.size) {
        const auto r = vtableAddressOk(v) ? rc::rttiOfVtable(state.report.image, v, Reader{}) : decltype(rc::rttiOfVtable(state.report.image, v, Reader{})){};
        snprintf(out, sizeof(out), "image+0x%llx%s%.100s", static_cast<unsigned long long>(v - state.base), r.ok ? " " : "", r.ok ? r.name : ""); return out;
    }
    if (objectAddressOk(v)) return "pointer";
    snprintf(out, sizeof(out), "0x%llx", static_cast<unsigned long long>(v)); return out;
}
// E-A4 only. Resolve RTTI, pointer descriptions and model checks during
// both guarded passes. Emission below reads only this detached snapshot.
struct ModelObservation {
    ModelRead data;
    unsigned bad;
    uintptr_t unknownVt;
    char stateText[24], text[kModelWords + 3][160];   // + clip owner and two observer words
};
static void describeWord(char (&out)[160], uint64_t v, const ModelRead& m) {
    const char* value = word(v, m, out);
    if (value != out) snprintf(out, sizeof(out), "%s", value);
}
static const char* captureModel(uintptr_t event, ModelObservation& row) {
    memset(&row, 0, sizeof(row));
    ModelRead& m = row.data;
    readModel(event, m);
    if (tr::identityMismatch) return "audio_tree_runtime_identity_mismatch";
    if (!m.eventOk) return "volume_curve_event_unreadable";
    if (!m.clipOk) return "volume_curve_clip_unreadable";
    if (m.object && !m.classOk) {
        // An unknown class is never a usable model. When its actual image
        // vtable is readable, preserve that diagnostic without reading its body.
        if (!objectAddressOk(m.object) || !rdv(m.object, row.unknownVt) || row.unknownVt == state.base + kModelVt || !vtableAddressOk(row.unknownVt))
            return "volume_curve_object_class_unreadable";
        describeWord(row.text[0], row.unknownVt, m);
    } else if (m.object) {
        if (!m.read || (m.at(0x70) && !objectAddressOk(m.at(0x70)))) return "volume_curve_object_unreadable";
        if (m.at(0) != state.base + kModelVt) return "volume_curve_object_changed_during_read";
        row.bad = modelFailures(m, ModelPhase::Source);
        if (tr::identityMismatch) return "audio_tree_runtime_identity_mismatch";
        for (unsigned i = 0; i < kModelWords; ++i) describeWord(row.text[i], m.word[i], m);
        describeWord(row.text[kModelWords], m.clipOwner, m);
        for (unsigned i = 0; i < 2; ++i) describeWord(row.text[kModelWords + 1 + i], m.observer[i], m);
    }
    snprintf(row.stateText, sizeof(row.stateText), "%s", modelState(m, row.bad));
    return nullptr;
}
static void emitModel(FILE* f, const ModelObservation& row, bool emptyAccepted) {
    const ModelRead& m = row.data;
    fprintf(f, "{\"event_id\":\"%llx\",\"volume_model\":\"%s\",\"class_ok\":%s,\"blocks_duplicate\":%s", static_cast<unsigned long long>(m.event + ttp::kGeneric),
            row.stateText, m.object ? jb(m.classOk) : "null", jb(m.object && !(emptyAccepted && hostCurveOwner(m,row.bad))));
    if (row.unknownVt) { fputs(",\"class\":", f); js(f, row.text[0]); }
    else if (m.object) {
        bool first = true;
        fputs(",\"checks_failed\":[", f);
        for (unsigned i = 0; i < kModelCheckCount; ++i) if (row.bad >> i & 1) { fprintf(f, "%s\"%s\"", first ? "" : ",", kModelChecks[i]); first = false; }
        fprintf(f, "],\"flags\":\"%x\",\"points\":%u,\"owner\":", m.low(0x50), m.low(0xa8)); js(f, row.text[0x30 / 8]);
        fputs(",\"clip_owner\":", f); js(f, row.text[kModelWords]);
        fputs(",\"observer\":[", f); js(f, row.text[kModelWords + 1]); fputc(',', f); js(f, row.text[kModelWords + 2]);
        fputs("],\"words\":[", f); for (unsigned i = 0; i < kModelWords; ++i) { if (i) fputc(',', f); js(f, row.text[i]); }
        fputc(']', f);
    }
    fputc('}', f);
}
