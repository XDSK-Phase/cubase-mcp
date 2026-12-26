#pragma once
#include "p0_native_pin_verify.hpp"
#include <cstdint>
#include <vector>
#include <new>
#include <stdexcept>
#include "cc_curve_shape.hpp"
#include "automation1530-profile.hpp"
#include "bridge-collection-ceiling.hpp"

// Only stock 15.0.30 VolumeCurveDataNode data. Read from the selected
// event, clip and source model under the caller's existing project lifetime.
// No model calls. Duplicate uses the normal AAudioEvent deep clone.
namespace p0_audio_volume_model {

static constexpr uintptr_t modelVtable = 0x5f97008;
static constexpr uintptr_t clipVtable = 0x5f97c08;

template<class Read>bool profile(uintptr_t image, Read& read) {
    static constexpr p0_native_pin_verify::Pin pins[] = {
        {0x1e28333, ::compat_pins::tokens.k1405},
        {0x1e28399, ::compat_pins::tokens.k1406},
        {0x1e28538, ::compat_pins::tokens.k1407},
        {0x1e2932b, ::compat_pins::tokens.k1408},
        {0x1e29365, ::compat_pins::tokens.k1409},
        {0x1e303e4, ::compat_pins::tokens.k1410},
        // The stock model clone starts with no owner. Kind 10 copies kind/scale;
        // descriptor +0x10 is only copied by the separate kinds 0 and 17 path.
        {0x318c651, ::compat_pins::tokens.k1411},
        // The base preserves bits 2 and 3. The derived clone preserves bit 10
        // and sets bit 9, so the exact 0x408 source becomes a 0x608 clone.
        {0x318c6a0, ::compat_pins::tokens.k1412},
        {0x31b869b, ::compat_pins::tokens.k1413},
        {0x31b88c4, ::compat_pins::tokens.k1414},
        {0x318c827, ::compat_pins::tokens.k1415},
        {0x3433bf6, ::compat_pins::tokens.k1416},
        {0x4553b19, ::compat_pins::tokens.k1417},
        {0x4550a13, ::compat_pins::tokens.k1418},
        // Split explicitly rebinds both clones to the clip owner through the
        // event's owned-model accessor before submit.
        {0x31a6154, ::compat_pins::tokens.k1419},
        {0x1e2953b, ::compat_pins::tokens.k1420},
        {0x1e29600, ::compat_pins::tokens.k1421},
        {0x31a7d5d, ::compat_pins::tokens.k1422},
        {0x31a7dc3, ::compat_pins::tokens.k1423},
        // A copied model skips first-clip initialization. Split's empty-model
        // reassignment writes the project owner and leaves its clone flags intact.
        {0x1e292e3, ::compat_pins::tokens.k1424},
        {0x318d268, ::compat_pins::tokens.k1425},
        {0x318d3f2, ::compat_pins::tokens.k1426},
    };
    static constexpr p0_native_pin_verify::SlotPin slots[] = {
        {modelVtable, 0x30, 0x1e2fd90}, {modelVtable, 0x60, 0x318d3e0},
        {modelVtable, 0xc0, 0x1e303c0}, {modelVtable, 0xd8, 0x31b8970}, {modelVtable, 0x138, 0x31b8f50},
        {0x5f968e8, 0x1f8, 0x1e293e0}, {0x5f968e8, 0x228, 0x1e291e0},
        {0x5f968e8, 0x388, 0x1e29520}, {0x5f968e8, 0x398, 0x1e29600},
        {0x5ede808, 0xe0, 0x4553ae0}, {0x5f48e68, 0xd0, 0x19b73d0}, {0x6595b28, 0xd0, 0x19b73c0},
    };
    return p0_native_pin_verify::verifyTables(image, read, pins, slots, nullptr);
}

enum class Phase { ImportedSource, DetachedClone, ProjectBoundClone };

static constexpr uint32_t importedModelFlags = 0x408;
static constexpr uint32_t clonedModelFlags = 0x608;

// Optional, read-only list metadata. The count alone never qualifies a clone.
struct Observation {
    bool flagsKnown = false, listKnown = false;
    uint32_t count = 0;
    uintptr_t head = 0, tail = 0;
    bool headerRead = false, modelRead = false, attributesRead = false;
    uintptr_t modelClass=0, attributes=0;
    bool operator==(const Observation& x) const {
        return flagsKnown==x.flagsKnown && listKnown==x.listKnown && count==x.count &&
               head==x.head && tail==x.tail && headerRead==x.headerRead &&
               modelRead==x.modelRead && modelClass==x.modelClass && attributesRead==x.attributesRead &&
               attributes==x.attributes;
    }
};

// List count is not a class witness. A VolumeCurveEvent and an automation
// MParamEvent have different value representations. Never narrow one to the other.
// Pulse2.cpr and Manual Split.cpr VolumeCurveEvent. Independent 15
// captures p5vaevent / p5vdlook0,1 compared raw doubles to the saved
// pairs bit for bit. This class has no MParamEvent float interface.
static constexpr uintptr_t volumePointClass=0x5f9bf18;
static constexpr uintptr_t volumePointGeneric=0x5f9c2b8;
static constexpr uintptr_t volumePointShape=0x5f9c3c0;
struct Point {
    uintptr_t id=0, attributes=0, shapeId=0, interpolator=0, interpolatorVt=0;
    uint32_t flags=0;
    double position=0,amplitude=0;
    float value=0,x=0,y=0,w=0;
    bool bezier=false,shapeKnown=true;
    uintptr_t shapeVt=0;
    bool operator==(const Point& p) const {
        return id==p.id && shapeKnown==p.shapeKnown && shapeVt==p.shapeVt && attributes==p.attributes && shapeId==p.shapeId && flags==p.flags &&
               interpolator==p.interpolator && interpolatorVt==p.interpolatorVt && bezier==p.bezier &&
               !memcmp(&amplitude,&p.amplitude,sizeof(amplitude)) &&
               !memcmp(&position,&p.position,sizeof(position)) && !memcmp(&value,&p.value,sizeof(value)) &&
               !memcmp(&x,&p.x,sizeof(x)) && !memcmp(&y,&p.y,sizeof(y)) && !memcmp(&w,&p.w,sizeof(w));
    }
};

struct Detail {
    std::vector<Point> rows;
    const char* issue=nullptr;
    uintptr_t classRva=0;
    bool operator==(const Detail& d) const {
        return rows==d.rows && classRva==d.classRva && bool(issue)==bool(d.issue) && (!issue||!strcmp(issue,d.issue));
    }
};

struct Scope {
    uintptr_t image=0,projectObject=0;
    uint64_t sampleScale=0;
    Phase source=Phase::ImportedSource;
    uintptr_t sourcePrimary=0,sourceModel=0;
    Detail expected;
};

// Source and copies own their models and doubly-linked lists independently.
// A shared node in two fully verified lists necessarily shares the head too.
// Point IDs must stay put on the source but must differ on a new clone.
inline bool samePointData(const Point& x,const Point& y){
    return !memcmp(&x.position,&y.position,sizeof(x.position)) &&
           !memcmp(&x.amplitude,&y.amplitude,sizeof(x.amplitude)) &&
           x.flags==y.flags && !x.attributes && !y.attributes && x.shapeKnown && y.shapeKnown &&
           bool(x.shapeId)==bool(y.shapeId) && x.shapeVt==y.shapeVt && x.bezier==y.bezier &&
           x.interpolator==y.interpolator && x.interpolatorVt==y.interpolatorVt &&
           !memcmp(&x.x,&y.x,sizeof(x.x)) && !memcmp(&x.y,&y.y,sizeof(x.y)) && !memcmp(&x.w,&y.w,sizeof(x.w));
}
inline bool exactCopy(const Detail& a,const Detail& b){
    if(a.issue||b.issue||a.rows.size()!=b.rows.size())return false;
    if(a.rows.empty())return true;
    if(a.classRva!=volumePointClass||b.classRva!=volumePointClass||
       a.rows.front().id==b.rows.front().id)return false;
    for(size_t i=0;i<a.rows.size();++i)
        if(!samePointData(a.rows[i],b.rows[i]))return false;
    return true;
}
// Two saved 15 sandbox models show that the native split keeps the
// full original list on EACH half (also the off-event points). Only new
// endpoints may be introduced. Compare the shared cut exactly, including
// gain; don't approximate the host's interpolation with our own DSP.
template<class Same>bool splitContent(const Detail& source,const Detail& left,const Detail& right,
                                      double begin,double cut,double end,Same same) {
    if(source.issue||source.classRva!=volumePointClass||source.rows.empty()||
       left.rows.empty()||right.rows.empty()||left.rows.front().id==right.rows.front().id||
       !(begin<cut&&cut<end))return false;
    auto half=[&](const Detail& result,double outer)->const Point*{
        if(result.issue||result.classRva!=volumePointClass||
           result.rows.front().id==source.rows.front().id)return nullptr;
        const Point* boundary=nullptr;
        bool edge=false;
        size_t i=0;
        for(const auto& point:result.rows){
            if(i<source.rows.size()&&samePointData(source.rows[i],point)){
                ++i;
            }else if(point.attributes||!point.shapeKnown||!std::isfinite(point.amplitude)){
                return nullptr;
            }else if(!edge&&same(point.position,outer)){
                edge=true;
            }else if(boundary||!same(point.position,cut)){
                return nullptr;
            }
            if(same(point.position,cut))boundary=&point;
        }
        return i==source.rows.size()?boundary:nullptr;
    };
    const Point* a=half(left,begin);
    const Point* b=half(right,end);
    return a&&b&&samePointData(*a,*b);
}
template<class Read>bool pointProfile(uintptr_t image,Read& read) {
    // The two getters pinned by note-expression-census-pins.hpp p7/p8
    // and the concrete point endpoints in automation_exact_point_writer.inc.
    static constexpr p0_native_pin_verify::Pin pins[] = {
        {0x222bd50,"f20f104158c3cccc"}, {automation1530::pointGet,"f30f104110c3cccc"},
    };
    static constexpr p0_native_pin_verify::SlotPin slots[] = {
        {automation1530::pointGeneric,21*8,automation1530::pointTime},
        {automation1530::pointFloat,3*8,automation1530::pointGet},
    };
    return p0_native_pin_verify::verifyTables(image,read,pins,slots,nullptr);
}

template<class Read>Detail readPoints(Read& read,uintptr_t image,const Observation& a) try {
    Detail out;
    if(!a.listKnown||!a.count)return out;
    // The same 15 event list header, head and reciprocal links as
    // folder-sidecar-role.hpp and folder-summary-core.hpp. Read no body for
    // unknown elements. Checking the predecessor and terminal node rejects
    // both a cycle and a chain shorter/longer than the declared count.
    auto get=[&](uintptr_t p,size_t off,auto& v) {
        return p && off<=UINTPTR_MAX-p && sizeof(v)<=UINTPTR_MAX-p-off && read(p+off,&v,sizeof(v));
    };
    uintptr_t id=a.head,prev=0;
    for(uint32_t i=0;i<a.count;++i){
        Point p;
        p.id=id;
        uintptr_t vt=0,generic=0,shape=0,typed=0,next=0,previous=0;
        if(!get(id,0,vt)){out.issue="point_identity_unreadable";return out;}
        const bool volume=vt==image+volumePointClass;
        if(!volume&&vt!=image+automation1530::pointPrimary){
            out.issue="point_class_unmapped";
            if(vt>image&&vt-image<p0_native_pin_verify::imageSize)out.classRva=vt-image;
            return out;
        }
        if(i&&out.classRva!=vt-image){out.issue="point_class_mixed";return out;}
        out.classRva=vt-image;
        if(!volume&&!i&&!pointProfile(image,read)){out.issue="point_profile";return out;}
        if(!get(id,0x20,generic)||generic!=image+(volume?volumePointGeneric:automation1530::pointGeneric)||
           !get(id,0x40,shape)||shape!=image+(volume?volumePointShape:automation1530::pointShape)||
           (!volume&&(!get(id,0x50,typed)||typed!=image+automation1530::pointFloat))){
            out.issue="point_interface_unverified";return out;
        }
        if(!get(id,0x10,next)||!get(id,0x18,previous)||previous!=prev||
           (i+1==a.count ? (id!=a.tail||next) : (!next||id==a.tail))){
            out.issue="point_links_or_count";return out;
        }
        if(!get(id,0x28,p.attributes)||!get(id,0x30,p.flags)||!get(id,0x48,p.shapeId)||
           !get(id,volume?0x50:0x58,p.position)||!std::isfinite(p.position)||
           (volume?(!get(id,0x58,p.amplitude)||!std::isfinite(p.amplitude)):
                   (!get(id,0x60,p.value)||!std::isfinite(p.value)))){
            out.issue="point_payload_unreadable";return out;
        }
        if(volume&&!out.rows.empty()&&p.position<out.rows.back().position){
            out.issue="volume_point_order";return out;
        }
        if(p.shapeId){
            auto readShape=[](void* c,uintptr_t addr,void* into,size_t n)->bool {
                return (*static_cast<Read*>(c))(addr,into,n);
            };
            // The projected +0x40 interface is followed by the same shape
            // store as the existing point reader. Never decode an unknown
            // owner. Preserve measured coordinates even for an unknown shape.
            if(get(p.shapeId,0,p.shapeVt)&&(p.shapeVt==image+0x61cfdc0||p.shapeVt==image+0x5f91908)){
                const auto curve=ccReadCurveShape(&read,readShape,p.shapeId,image);
                if(!curve.available){out.issue="point_shape_unverified";return out;}
                p.interpolator=curve.interpolator;
                p.interpolatorVt=curve.interpolatorVtable;
                p.bezier=curve.parameterNamesVerified;
                p.x=curve.x;p.y=curve.y;p.w=curve.w;
            }else if(volume)p.shapeKnown=false;
            else{out.issue="point_shape_unverified";return out;}
        }
        out.rows.push_back(p);
        prev=id;
        id=next;
    }
    return out;
} catch(const std::bad_alloc&){ Detail d;d.issue="point_detail_memory";return d; }
  catch(const std::length_error&){ Detail d;d.issue="point_detail_size";return d; }

template<class Read>bool inspectModel(Read& read, const Scope& scope, uintptr_t primary, uintptr_t clip,
                               uintptr_t model, Phase phase, const char** failure = nullptr, Observation* observed = nullptr, Detail* pointsOut = nullptr) {
    if (failure) *failure = nullptr;
    Observation local;
    if (pointsOut) {
        *pointsOut = {};
        if (!observed) observed = &local;
    }
    const auto fail = [&](const char* field) {
        if (failure) *failure = field;
        return false;
    };
    if (!scope.image || !scope.projectObject || !scope.sampleScale || !primary || !clip || !model ||
        primary == model || primary == clip || clip == model) return fail("scope_or_identity");
    auto field = [&](uintptr_t address, size_t offset, auto value) {
        decltype(value) actual = {};
        return address && address <= UINTPTR_MAX - offset && read(address + offset, &actual, sizeof(actual)) &&
               actual == value;
    };
    const auto ptr = [&](uintptr_t address, size_t offset, uintptr_t value) {
        return field(address, offset, value);
    };
    const auto nativeClass = [&](uintptr_t address, size_t offset, uintptr_t rva) {
        return ptr(address, offset, scope.image + rva);
    };
    const auto expectedOwner = phase == Phase::DetachedClone ? uintptr_t{0} : scope.projectObject;
    const auto expectedFlags = phase == Phase::ImportedSource ? importedModelFlags : clonedModelFlags;
    if (!nativeClass(primary, 0, 0x5f968e8) || !ptr(primary, 0x48, clip) || !ptr(primary, 0x50, model))
        return fail("event_clip_or_model_binding");
    if (!nativeClass(clip, 0, clipVtable) || !ptr(clip, 0x30, scope.projectObject))
        return fail("clip_class_or_project_owner");
    uintptr_t modelClass=0,attributes=0;
    if (!read(model,&modelClass,sizeof(modelClass))) return fail("model_class_unreadable");
    if (observed) { observed->modelRead=true; observed->modelClass=modelClass; }
    if (modelClass!=scope.image+modelVtable) return fail("model_class_unmapped");
    if (model>UINTPTR_MAX-0x110||!read(model+0x10,&attributes,sizeof(attributes)))
        return fail("model_base_attributes_unreadable");
    if (observed) { observed->attributesRead=true; observed->attributes=attributes; }
    if (attributes&&!observed) return fail("model_base_attributes_present");
    if (!ptr(model, 0x30, expectedOwner)) return fail("model_owner");

    uint32_t nameFlags = 0;
    if (!nativeClass(model, 0x18, 0x5ec8c78) || model > UINTPTR_MAX - 0x110 ||
        !read(model + 0x28, &nameFlags, sizeof(nameFlags)) || (nameFlags & 0x3fffffff))
        return fail("model_name");
    if (!field(model, 0x38, uint32_t{10}) || !field(model, 0x40, scope.sampleScale))
        return fail("model_sample_descriptor");
    if (observed) {
        // Even an unknown flags combination can have a verified list header.
        // Empty list and fully qualified empty model are separate evidence.
        auto& a=*observed;
        a.headerRead=nativeClass(model,0x98,0x5f48e68)&&read(model+0xa8,&a.count,sizeof(a.count))&&
                     read(model+0xb0,&a.head,sizeof(a.head))&&read(model+0xb8,&a.tail,sizeof(a.tail));
        a.listKnown=a.headerRead && a.count<=bridge_ceiling::kChildrenPerNode &&
                    (!a.count ? !a.head&&!a.tail : a.head&&a.tail&&((a.count==1)==(a.head==a.tail)));
    }
    // A populated attribute list invalidates empty-model cloning. It does
    // not invalidate the list header on a fully joined, typed event model.
    if (attributes) return fail("model_base_attributes_present");
    if (!field(model, 0x50, expectedFlags)) return fail("model_flags");
    if (!ptr(model, 0x80, 0) || !ptr(model, 0x88, 0) || !field(model, 0x90, uint32_t{0}))
        return fail("model_runtime_state");

    uintptr_t observer = 0;
    if (!nativeClass(model, 0x58, 0x5ede808) || !field(model, 0x68, uint32_t{1}) ||
        !read(model + 0x70, &observer, sizeof(observer)) || !observer || !ptr(model, 0x78, observer) ||
        !ptr(observer, 0, 0) || !ptr(observer, 8, primary)) return fail("model_observer_list");
    uint32_t points = 0;
    if (!nativeClass(model, 0x98, 0x5f48e68) || !read(model + 0xa8, &points, sizeof(points)))
        return fail("model_point_list");
    if (points) {
        if (!pointsOut) return fail("model_curve_points_present");
        if (!observed->listKnown || observed->count!=points) return fail("model_point_list");
        *pointsOut=readPoints(read,scope.image,*observed);
        if (pointsOut->classRva!=volumePointClass) return fail("model_curve_points_present");
        if (pointsOut->issue) return fail(pointsOut->issue);
        if (pointsOut->rows.size()!=points) return fail("model_point_list");
        for(const auto& point:pointsOut->rows){
            if(point.attributes) return fail("volume_point_attributes_present");
            if(!point.shapeKnown) return fail("volume_point_shape_unverified");
        }
    } else if (!ptr(model, 0xb0, 0) || !ptr(model, 0xb8, 0)) return fail("model_point_list");

    static constexpr size_t memberLists[] = {0xc0, 0xe8};
    for (size_t list : memberLists)
        if (!nativeClass(model, list, 0x6595b28) || !field(model, list + 0x1c, uint32_t{0}) ||
            !ptr(model, list + 0x20, 0)) return fail("model_member_attributes");

    if (!ptr(primary, 0x48, clip) || !ptr(primary, 0x50, model) || !ptr(model, 0x70, observer))
        return fail("model_identity_changed_during_read");
    return true;
}

// A source event qualifies in either project-owned state observed live on
// 15.0.30 (b1103d99 probe): 0x408 for headless imports and Render-in-Place
// products, 0x608 for Split and Duplicate products (pinned clone sets bit 9 and
// keeps bits 2/3/10, so a 0x608 source clones to 0x608 again). Every other layout
// predicate stays exact; any other flags value is refused before submit.
template<class Read>bool qualifiedSource(Read& read, Scope& scope, uintptr_t primary, uintptr_t clip,
                                         uintptr_t model, const char** failure = nullptr,
                                         uint32_t* observedFlags = nullptr, Observation* observed = nullptr) {
    uint32_t flags = 0;
    uintptr_t cls=0;
    const bool flagsRead = model && model <= UINTPTR_MAX - 0x54 && read(model,&cls,sizeof(cls)) &&
                           cls==scope.image+modelVtable && read(model + 0x50, &flags, sizeof(flags));
    if (observedFlags) *observedFlags = flagsRead ? flags : 0;
    if (observed) { *observed = {}; observed->flagsKnown = flagsRead; }
    const Phase phase = flagsRead && flags == clonedModelFlags ? Phase::ProjectBoundClone : Phase::ImportedSource;
    if (!inspectModel(read, scope, primary, clip, model, phase, failure, observed, &scope.expected)) return false;
    scope.source = phase;
    scope.sourcePrimary = primary;
    scope.sourceModel = model;
    return true;
}

template<class Read>bool unchangedOrCopy(Read& read,const Scope& scope,uintptr_t primary,
                                           uintptr_t clip,uintptr_t model,Phase phase,const char** failure=nullptr,
                                           uintptr_t* observedHead=nullptr) {
    Detail current;
    if (!inspectModel(read,scope,primary,clip,model,phase,failure,nullptr,
                      scope.expected.rows.empty()?nullptr:&current)) return false;
    if(observedHead)*observedHead=current.rows.empty()?0:current.rows.front().id;
    const bool original=primary==scope.sourcePrimary;
    const bool same=original?(scope.sourceModel==model&&phase==scope.source&&scope.expected==current):
                             (model!=scope.sourceModel&&exactCopy(scope.expected,current));
    if (!same&&failure) *failure=original?"source_volume_points_changed":"clone_volume_points_differ";
    return same;
}

// Add only observed raw content. This protects a read/edit turn even when
// Cubase edited the same point objects in place. Empty models keep their
// existing token and do not pay for a point scan or a profile per event.
template<class Add>void appendContent(const Detail& d, Add& add) {
    if(d.issue||d.classRva!=volumePointClass||d.rows.empty())return;
    add(d.classRva);add(d.rows.size());
    for(const auto& p:d.rows){
        add(p.id);add(p.flags);add(p.position);add(p.amplitude);
        add(p.attributes);add(p.shapeId);add(p.shapeVt);add(p.interpolator);add(p.interpolatorVt);
        add(p.bezier);add(p.x);add(p.y);add(p.w);
    }
}

template<class Read,class Add>void appendBoundContent(Read& read,uintptr_t image,
        uintptr_t primary,uintptr_t clip,uintptr_t model,uint64_t scale,Add& add) {
    uintptr_t vt=0,owner=0;
    uint32_t count=0;
    if(!model||model>UINTPTR_MAX-0x110||!clip||clip>UINTPTR_MAX-0x38||
       !read(model,&vt,8)||vt!=image+modelVtable||!read(model+0xa8,&count,4)||!count||
       !read(clip,&vt,8)||vt!=image+clipVtable||!read(clip+0x30,&owner,8)||!owner||
       !profile(image,read))return;
    Scope scope{image,owner,scale};
    if(qualifiedSource(read,scope,primary,clip,model))appendContent(scope.expected,add);
}

}  // namespace p0_audio_volume_model
