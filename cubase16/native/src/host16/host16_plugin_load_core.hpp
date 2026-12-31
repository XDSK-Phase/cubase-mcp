#pragma once
// P3. Host-independent grammar and immutable evidence model for F1/F2.
// No SetFx, selection service, editor, scan, module load or registry call.
#include <cstdint>
#include <cstring>
#include <string_view>
#include <charconv>
// Reuse the immutable v15 slot request type. Its legacy parse() contains two
// deprecated numeric sscanf calls and is not used by this v16 adapter.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable:4996)
#endif
#include "../p0_insert_slots_core.hpp"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#include "../p0_background_plugin_load_core.hpp"
#include "host16_plugin_select_profile.hpp"
#include "host16_slot_kind.hpp"
namespace host16_plugin_load_core {
namespace scoped = p0_background_plugin_load;
using Text = std::string_view;
using Addr = uintptr_t;
constexpr bool kRegistryVerified = false;
constexpr bool kLoadVerified = false;
constexpr bool kClearVerified = false;
constexpr bool kStateCaptureVerified = false;
constexpr bool kStateApplyVerified = false;
constexpr const char kLoadBarrier[] = "insert_SetFx_static_gate_failed(sim=378,calls=8/2)";
constexpr const char kSynthBarrier[] = "instrument_SetFx_call_alignment_failed(4/6);base_SetFx_static_gate_failed(sim=378,calls=8/2)";
constexpr const char kNoReceipt[] = "no_scoped_plugin_load_receipt_on_this_build";
constexpr const char kStateReadBarrier[] = "IComponent_wrapper_identity_unverified_on_16";
constexpr const char kStateWriteBarrier[] = "state_write_disabled(wrapper_identity_unverified;restart_body_1194_exceeds_1024;native_notification_not_approved)";
constexpr const char kNoStateReceipt[] = "no_preset_state_receipt_on_this_build";
constexpr const char kStale[] = "project_channel_or_instance_changed_during_plugin_observation";
constexpr const char kRegistryBarrier[] = "plugin_registry_layout_not_live_confirmed";
static_assert(!kLoadVerified && !kClearVerified && !kStateCaptureVerified && !kStateApplyVerified,
              "P3 observations cannot enable execution. Requires independently reviewed implementations.");
struct ClassID {
    unsigned char data[16]{};
    bool present() const { for (auto x : data) if (x) return true; return false; }
    bool operator==(const ClassID& b) const {return !memcmp(data,b.data,sizeof(data));}
    // COM-compatible FUID mapping of 15 instrument-preset-formal-bridge.inc.
    static constexpr unsigned address(unsigned i) {
        constexpr unsigned order[] = {3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
        return order[i];
    }
    static int digit(char c) {
        return c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : c>='A' && c<='F' ? c-'A'+10 : -1;
    }
    bool parse(Text t) {
        if (t.size()!=32) return false;
        ClassID v;
        for(unsigned i=0;i<16;++i) {
            const int a=digit(t[2*i]),b=digit(t[2*i+1]); if(a<0 || b<0) return false;
            v.data[address(i)]=static_cast<unsigned char>(a*16+b);
        }
        *this=v; return v.present();
    }
    void print(char(&out)[33]) const {
        constexpr const char hex[]="0123456789ABCDEF";
        for(unsigned i=0;i<16;++i) {
            const unsigned c=data[address(i)]; out[2*i]=hex[c/16]; out[2*i+1]=hex[c%16];
        }
        out[32]=0;
    }
};
static_assert(sizeof(ClassID)==16,"FUID payload size");
template<class UInt> inline bool number(Text t,UInt& result,int base=10) {
    if (t.empty() || (t.size()>1 && t[0]=='0')) return false;
    const auto p=std::from_chars(t.data(),t.data()+t.size(),result,base);
    return p.ec==std::errc{} && p.ptr==t.data()+t.size();
}
constexpr unsigned kMaxPage=128, kMaxNodes=65536, kMaxDescriptions=131072, kMaxUnits=512;
struct Query { unsigned limit=20, offset=0; ClassID cid; bool filter=false; };
inline const char* query(Text wire,Query& q) {
    q=Query{};
    if(wire.empty()) return nullptr;
    unsigned used=0;
    while(!wire.empty()) {
        if(wire.front()!=':') return "plugin_registry_named_fields_required";
        wire.remove_prefix(1);
        const auto end=wire.find(':'); const auto field=wire.substr(0,end);
        const auto eq=field.find('=');
        if (eq==Text::npos) return "registry_expected_limit_offset_or_class_id";
        const auto name=field.substr(0,eq); const auto v=field.substr(eq+1);
        const unsigned bit=name=="limit"?1u:name=="offset"?2u:name=="class_id"?4u:0;
        if(!bit) return "registry_expected_limit_offset_or_class_id";
        if(used & bit) return "duplicate_registry_field";
        used|=bit;
        if(bit==1 && (!number(v,q.limit) || !q.limit || q.limit>kMaxPage)) return "registry_limit_1_to_128";
        if(bit==2 && (!number(v,q.offset) || q.offset>kMaxDescriptions)) return "registry_offset_out_of_bounds";
        if(bit==4) { if(!q.cid.parse(v)) return "nonzero_plugin_class_id_32_hex_required"; q.filter=true; }
        if(end==Text::npos) break;
        wire.remove_prefix(end);
    }
    return nullptr;
}
struct Hash {
    uint64_t h=14695981039346656037ull;
    void bytes(const void* p,size_t n) {
        const auto* b=static_cast<const unsigned char*>(p);
        for(size_t i=0;i<n;++i) { h^=b[i]; h*=1099511628211ull; }
    }
    template<class T> void add(const T& x) {bytes(&x,sizeof(x));}
};
struct Desc {
    ClassID cid;
    int32_t maxInstances=0;
    uint8_t enabled=0;
    unsigned units=0;
    char16_t category[kMaxUnits+1]{};
    bool same(const Desc& b) const {
        return cid==b.cid && maxInstances==b.maxInstances && enabled==b.enabled && units==b.units &&
               units<=kMaxUnits && !memcmp(category,b.category,units*sizeof(char16_t));
    }
};
// A descriptor this reader cannot interpret is skipped and counted, never guessed at. 15 looks up one descriptor and does
// not walk; on a live 16 the walk ended at the first descriptor of another class (R32 series A, finding F3).
struct Unread {Addr vtable=0,view=0; const char* why=nullptr; unsigned count=0;};
constexpr unsigned kMaxUnreadKinds=4;
struct Page {
    unsigned nodes=0, total=0, matches=0, returned=0, unread=0, unreadKinds=0;
    Unread kinds[kMaxUnreadKinds];
    Hash hash;
    Desc items[kMaxPage];
    // Local to this read. Never serialised or retained as a slot identity.
    Addr firstClassNode=0, firstDescriptor=0;
    void reset() {firstClassNode=firstDescriptor=0; nodes=total=matches=returned=unread=unreadKinds=0; hash=Hash{}; for(auto& k:kinds) k=Unread{};}
    void skip(Addr vtable,Addr view,const char* why) {
        ++unread;
        for(unsigned i=0;i<unreadKinds;++i) if(kinds[i].vtable==vtable && kinds[i].view==view && kinds[i].why==why) {++kinds[i].count; return;}
        if(unreadKinds<kMaxUnreadKinds) {kinds[unreadKinds].vtable=vtable; kinds[unreadKinds].view=view; kinds[unreadKinds].why=why; kinds[unreadKinds++].count=1;}
    }
    bool same(const Page& other) const {
        if(firstClassNode!=other.firstClassNode || firstDescriptor!=other.firstDescriptor) return false;
        if(nodes!=other.nodes || total!=other.total || matches!=other.matches || returned!=other.returned || unread!=other.unread ||
           hash.h!=other.hash.h || returned>kMaxPage) return false;
        for(unsigned i=0;i<returned;++i) if(!items[i].same(other.items[i])) return false;
        return true;
    }
};
inline bool textValid(const char16_t* s,unsigned n) {
    if(n>kMaxUnits || s[n]!=0) return false;
    for(unsigned i=0;i<n;++i) {
        const unsigned c=s[i];
        if(!c || (c>=0xdc00 && c<=0xdfff)) return false;
        if(c>=0xd800 && c<=0xdbff) {
            ++i; if(i==n || s[i]<0xdc00 || s[i]>0xdfff) return false;
        }
    }
    return true;
}
// Reject invalid UTF-16 instead of matching truncated/sanitized category names.
// Caller allocates kMaxUnits*3+1. A surrogate pair yields four UTF-8 bytes.
inline bool utf8(const Desc& d,char(&s)[kMaxUnits*3+1]) {
    if(!textValid(d.category,d.units)) return false;
    size_t n=0;
    auto emit=[&](unsigned b){s[n++]=static_cast<char>(b);};
    for(unsigned i=0;i<d.units;++i) {
        unsigned c=d.category[i];
        if(c>=0xd800 && c<=0xdbff) { ++i; c=0x10000+((c-0xd800)<<10)+(d.category[i]-0xdc00); }
        if(c<128) emit(c);
        else {
            if(c<2048) emit(0xc0|(c>>6));
            else {
                if(c<65536) emit(0xe0|(c>>12));
                else { emit(0xf0|(c>>18)); emit(0x80|((c>>12)&63)); }
                emit(0x80|((c>>6)&63));
            }
            emit(0x80|(c&63));
        }
    }
    s[n]=0; return true;
}
inline bool hasCategory(const Desc& d,std::u16string_view name) {
    if(!textValid(d.category,d.units)) return false;
    std::u16string_view v(d.category,d.units);
    while(!v.empty()) {
        const auto bar=v.find(u'|');
        if(v.substr(0,bar)==name) return true;
        if(bar==v.npos) break;
        v.remove_prefix(bar+1);
    }
    return false;
}
template<class Mem,class T> bool field(const Mem& m,Addr p,Addr off,T& result) {
    if(!p || p>UINTPTR_MAX-off || p+off>UINTPTR_MAX-sizeof(T)) return false;
    return m.read(p+off,&result,sizeof(T));
}
template<class Mem> const char* description(const Mem& m,Addr p,Desc& d) {
    if(!m.descriptor(p)) return "registry_descriptor_class_or_interface_unverified";
    if(!field(m,p,0x118,d.cid) || !field(m,p,0x48,d.maxInstances) || !field(m,p,0x130,d.enabled))
        return "registry_descriptor_fields_unreadable";
    // Only direct class ID bytes. An all-zero ID is displayed as unsupported;
    // it never matches a requested CID and never witnesses a loadable class.
    Addr n=0,capacity=0,buffer=0;
    if(!field(m,p,0xa0,n) || !field(m,p,0xa8,capacity) || n>kMaxUnits || capacity<n || capacity<7)
        return "registry_subcategories_size_or_capacity_unverified";
    if(capacity==7) buffer=p+0x90;
    else if(!field(m,p,0x90,buffer) || !buffer || (buffer & 1) || !m.storage(buffer))
        return "registry_subcategories_buffer_unavailable";
    d.units=static_cast<unsigned>(n);
    const size_t bytes=(n+1)*sizeof(char16_t);
    if(buffer>UINTPTR_MAX-bytes || !m.read(buffer,d.category,bytes) || !textValid(d.category,d.units))
        return "registry_subcategories_utf16_unverified";
    return nullptr;
}
// R20 F section 0. These names are observations of the slot's category,
// never an eligibility decision. Keep unknown numbers unknown.
constexpr const char16_t* const categories[]={u"Fx",u"Instrument",u"Spatial",u"Up-Downmix",u"Channel EQ",
                                             u"Gate",u"Compressor",u"Limiter",u"Saturator",u"Channel Tools"};
inline const char* descriptorEvidence(const Desc& d,uint32_t category) {
    if(!d.enabled) return "plugin_descriptor_disabled";
    if(d.enabled!=1) return "plugin_descriptor_enabled_flag_unrecognized";
    if(!d.maxInstances) return "plugin_descriptor_zero_max_instances";
    if(category==10) return textValid(d.category,d.units) && std::u16string_view(d.category,d.units).find(u"Modulator")!=std::u16string_view::npos?nullptr:"plugin_descriptor_slot_category_disagrees";   // the word Cubase itself looks for (modulation-r1 Q4, Q5)
    if(category>=sizeof(categories)/sizeof(categories[0])) return "slot_category_unknown";
    if(!hasCategory(d,categories[category])) return "plugin_descriptor_slot_category_disagrees";
    return nullptr;
}
inline const char* registryEvidence(const Page& page,const ClassID& wanted,uint32_t category) {
    if(wanted.present() && !page.matches && page.unread) return "requested_class_not_seen_but_descriptors_unread";
    if(!wanted.present() || !page.matches) return "requested_class_not_seen_in_registry";
    if(page.matches!=1) return "ambiguous_plugin_registry_descriptor";
    if(page.returned!=1 || !(page.items[0].cid==wanted)) return "plugin_registry_class_witness_missing";
    return descriptorEvidence(page.items[0],category);
}
// A modulator is loaded by a service that takes any class it is given, so Cubase's registry must say "Modulator" first: about every descriptor of the class.
inline const char* modulatorEvidence(const Page& page,const ClassID& wanted) {
    if(page.matches<2) return registryEvidence(page,wanted,10);
    if(page.returned!=page.matches) return "ambiguous_plugin_registry_descriptor";
    for(unsigned i=0;i<page.returned;++i) {
        if(!(page.items[i].cid==wanted)) return "plugin_registry_class_witness_missing";
        if(const char* why=descriptorEvidence(page.items[i],10)) return why;
    }
    return nullptr;
}
struct Entry {Addr node=0, left=0, parent=0, right=0;};
struct Scratch {
    // At most 2 log2(N+1) in a valid std::map. Additional room is diagnostic only.
    Entry stack[64]; Desc current;
};
template<class Mem> const char* registry(const Mem& m,const Query& q,Page& out,Scratch& work) {
    out.reset();
    if(!q.limit || q.limit>kMaxPage || q.offset>kMaxDescriptions) return "registry_page_out_of_bounds";
    Addr registryObject=0, head=0, root=0, first=0, last=0;
    if(!m.registry(registryObject) || !field(m,registryObject,0x78,head) || !m.object(head))
        return "registry_singleton_or_map_unavailable";
    uint8_t nil=0;
    if(!field(m,head,0x19,nil) || nil!=1 || !field(m,head,0,first) || !field(m,head,8,root) ||
       !field(m,head,16,last) || !root || !first || !last) return "registry_map_sentinel_unverified";
    if((root==head)!=(first==head) || (root==head)!=(last==head)) return "registry_map_ends_disagree";
    out.hash.add(registryObject); out.hash.add(head); out.hash.add(root);
    unsigned depth=0;
    Addr at=root, parent=head, previous=head;
    while(at!=head || depth) {
        while(at!=head) {
            if(depth>=64 || out.nodes>=kMaxNodes) return "registry_map_bound_or_cycle";
            if(!m.object(at)) return "registry_map_node_unreadable";
            Entry& e=work.stack[depth]; e.node=at;
            if(!field(m,at,0,e.left) || !field(m,at,8,e.parent) || !field(m,at,16,e.right) ||
               !field(m,at,0x19,nil) || nil || parent!=e.parent || !e.left || !e.right ||
               e.left==at || e.right==at || (e.left==e.right && e.left!=head))
                return "registry_map_links_or_parent_inconsistent";
            out.hash.add(at); out.hash.add(e.left); out.hash.add(e.right);
            parent=at; at=e.left; ++depth; ++out.nodes;
        }
        const Entry& e=work.stack[--depth];
        if(previous==head && e.node!=first) return "registry_map_first_node_mismatch";
        previous=e.node;
        Addr begin=0,end=0;
        if(!field(m,e.node,0x38,begin) || !field(m,e.node,0x40,end) ||
           (begin&7) || (end&7) || end<begin || (!begin && end) ||
           (end-begin)/sizeof(Addr)>kMaxDescriptions-out.total ||
           (begin!=end && (!m.storage(begin) || !m.storage(end-1)))) return "registry_descriptor_vector_unverified";
        out.hash.add(begin); out.hash.add(end);
        for(Addr it=begin;it<end;it+=sizeof(Addr)) {
            Addr p=0;
            if(!field(m,it,0,p)) return "registry_descriptor_pointer_unreadable";
            Desc& d=work.current;
            if(const char* why=description(m,p,d)) {
                Addr vtable=0,view=0;
                if(!field(m,p,0,vtable)) vtable=0;
                if(!field(m,p,16,view)) view=0;
                out.hash.add(p); out.hash.add(vtable); out.hash.add(view); ++out.total;
                out.skip(vtable,view,why); continue;
            }
            out.hash.add(p); out.hash.add(d.cid); out.hash.add(d.maxInstances); out.hash.add(d.enabled);
            out.hash.add(d.units); out.hash.bytes(d.category,d.units*sizeof(char16_t));
            ++out.total;
            if(q.filter && !(q.cid==d.cid)) continue;
            if(q.filter && !out.matches) {out.firstClassNode=e.node; out.firstDescriptor=p;}
            if(out.matches++>=q.offset && out.returned<q.limit) out.items[out.returned++]=d;
        }
        at=e.right; parent=e.node;
    }
    if(previous!=last) return "registry_map_last_node_mismatch";
    return nullptr;
}
template<class Mem> const char* stableRegistry(const Mem& m,const Query& q,Page& out,Page& check,Scratch& work) {
    if(const char* why=registry(m,q,out,work)) return why;
    if(const char* why=registry(m,q,check,work)) return why;
    return out.same(check)?nullptr:"registry_changed_during_read";
}

struct Binding {
    Addr channel=0, slot=0, node=0, controller=0, controllerWrapper=0;
    Addr component=0, componentWrapper=0, componentWrapperVt=0;
    ClassID cid;
    uint32_t selectedRaw=0, currentRaw=0, mode=0, category=0;
    bool instrument=false, verified=false, empty=false, hasCid=false, hasIndices=false, hasControl=false;
    bool strip=false, rolePresent=false, hasComponent=false, handlerTwo=false, editRestrictionKnown=false, editRestricted=false;
    bool same(const Binding& b) const {
        return channel==b.channel && slot==b.slot && node==b.node && controller==b.controller &&
               controllerWrapper==b.controllerWrapper && component==b.component &&
               componentWrapper==b.componentWrapper && componentWrapperVt==b.componentWrapperVt &&
               cid==b.cid && selectedRaw==b.selectedRaw && currentRaw==b.currentRaw && mode==b.mode &&
               category==b.category && instrument==b.instrument && strip==b.strip && verified==b.verified &&
               empty==b.empty && hasCid==b.hasCid && hasIndices==b.hasIndices && hasControl==b.hasControl &&
               rolePresent==b.rolePresent && hasComponent==b.hasComponent && handlerTwo==b.handlerTwo &&
               editRestrictionKnown==b.editRestrictionKnown && editRestricted==b.editRestricted;
    }
    bool occupied() const {
        return rolePresent && slot && channel && !empty && node && hasControl && controller &&
               controllerWrapper && hasCid && cid.present();
    }
    bool blank() const {
        return rolePresent && slot && channel && empty && !node && !hasControl && !controller && !controllerWrapper && !hasCid && !cid.present();
    }
};
// Accept the 15 load-only optional parameter page suffix. No strings or
// plugin values are allocated or fetched by the observation. Keep the
// grammar in sync with takeWithParameters via tests against the 15 parser.
inline bool parseScoped(Text wire,scoped::Request& r) {
    r=scoped::Request{};
    constexpr Text suffix=":with_parameters=";
    const auto at=wire.rfind(suffix);
    if(at!=Text::npos) {
        const Text op=wire.substr(0,wire.find(':'));
        if(op!="insert_plugin_suppress_editor_window" && op!="load_instrument_suppress_editor_window") return false;
        const Text v=wire.substr(at+suffix.size());
        unsigned limit=0;
        if(v!="all" && (!number(v,limit) || !limit || limit>256)) return false;
        wire=wire.substr(0,at);
    }
    return scoped::parse(wire,r);
}
inline const char* preflight(const scoped::Request& q,const Binding& b,const ClassID& expected) {
    if(q.action==scoped::Action::Undo || q.action==scoped::Action::Retain) return kNoReceipt;
    if(q.action!=scoped::Action::Clear && q.action!=scoped::Action::Load) return "not_a_plugin_lifecycle_request";
    if((q.kind==scoped::TargetKind::Instrument)!=b.instrument || !b.rolePresent) return "slot_role_not_established";
    if(!b.blank() && !b.occupied()) return "slot_occupancy_not_established";
    if(!expected.present()) return "nonzero_plugin_class_id_32_hex_required";
    if(q.action==scoped::Action::Clear) {
        if(b.blank()) return "slot_already_empty";
        if(!(b.cid==expected)) return "current_plugin_class_differs_from_expected";
        if(q.expectedInstance && q.expectedInstance!=b.node) return "plugin_instance_changed";
    } else if(q.requireEmpty && !b.blank()) return "slot_no_longer_empty";
    if(!b.instrument && !b.editRestrictionKnown) return "slot_edit_restriction_unverified";
    if(b.editRestrictionKnown && b.editRestricted) return "slot_edit_restricted";
    return b.instrument?kSynthBarrier:kLoadBarrier;
}
struct Scope {unsigned pid=0, serial=0; Addr root=0, epoch=0; bool instrument=false; int slot=-1; unsigned long long node=0,controller=0;};
inline bool scopedAddress(Text text,Scope& scope,bool allowStrips=false,bool allowModulators=false) {
    using p0_insert_preset::consume;
    scope=Scope{}; Text fieldValue;
    if(text.empty() || text.back()==':' ||
       !consume(text,"expected_pid=",fieldValue) || !number(fieldValue,scope.pid) || !scope.pid ||
       !consume(text,"expected_root=",fieldValue) || !number(fieldValue,scope.root,16) || !scope.root ||
       !consume(text,"track_id=",fieldValue)) return false;
    const auto dash=fieldValue.find('-');
    if(dash==Text::npos || !number(fieldValue.substr(0,dash),scope.epoch,16) || !scope.epoch ||
       !number(fieldValue.substr(dash+1),scope.serial) || !scope.serial ||
       !consume(text,"section=",fieldValue)) return false;
    if(fieldValue=="Instrument" || fieldValue=="Synth") scope.instrument=true;
    else {
        const bool strip=allowStrips && fieldValue=="Strips";
        const bool modulator=allowModulators && fieldValue=="Modulators";
        if((!modulator && !strip && fieldValue!="Inserts") || !consume(text,"slot=",fieldValue)) return false;
        const unsigned count=strip?::host16_slot_kind::kStripSlots:
                             modulator?::host16_slot_kind::kModulatorSlots:16;
        const int base=strip?::host16_slot_kind::kStripBase:
                       modulator?::host16_slot_kind::kModulatorBase:0;
        unsigned index=0;
        if(!number(fieldValue,index) || index>=count) return false;
        scope.slot=static_cast<int>(index)+base;
    }
    if(text.empty()) return true;
    return consume(text,"node=",fieldValue) &&
       plugin_target_guard::hexToken(fieldValue.data(),fieldValue.data()+fieldValue.size(),scope.node) &&
       consume(text,"controller=",fieldValue) &&
       plugin_target_guard::hexToken(fieldValue.data(),fieldValue.data()+fieldValue.size(),scope.controller) && text.empty();
}
inline bool sameScope(const Scope& s,unsigned pid,Addr root,Addr epoch) {
    return s.pid && s.root && s.epoch && s.serial && s.pid==pid && s.root==root && s.epoch==epoch;
}
enum class Kind {Registry,InstrumentLoad,InstrumentSlot,Binding,InsertState,InstrumentState,
                 Scoped,OldInsert,OldSynth,NoState,NoReceipt,Selection,Acknowledge,Unknown};
struct Route { const char* name; Kind kind; };
constexpr Route routes[] = {
    {"inspect_plugin_registry",Kind::Registry},
    {"inspect_instrument_load",Kind::InstrumentLoad},
    {"inspect_instrument_slot",Kind::InstrumentSlot},
    {"inspect_plugin_state_binding",Kind::Binding},
    {"inspect_plugin_selection_service",Kind::Selection},
    {"acknowledge_unverified_plugin_slot_change",Kind::Acknowledge},
    {"insert_plugin_preset_state",Kind::InsertState},
    {"instrument_preset_state",Kind::InstrumentState},
    {"retain_insert_plugin_preset_state",Kind::NoState},
    {"undo_insert_plugin_preset_state",Kind::NoState},
    {"insert_plugin",Kind::Scoped},
    {"load_instrument",Kind::Scoped},
    {"insert_plugin_suppress_editor_window",Kind::Scoped},
    {"load_instrument_suppress_editor_window",Kind::Scoped},
    {"clear_scoped_plugin_slot",Kind::Scoped},
    {"retain_scoped_plugin_load",Kind::NoReceipt},
    {"undo_scoped_plugin_load",Kind::NoReceipt},
    {"retain_tool_plugin",Kind::NoReceipt},
    {"reconcile_instrument_slot_clear",Kind::NoReceipt},
    {"remove_tool_plugin",Kind::OldInsert},
    {"clear_insert_plugin",Kind::OldInsert},
    {"clear_instrument_slot",Kind::OldSynth},
    {"unload_instrument",Kind::OldSynth}
};
inline Kind route(Text operation) {
    for(const auto& r : routes) if(operation==r.name) return r.kind;
    return Kind::Unknown;
}
inline const char* refusedReason(Text name) {
    switch(route(name)) {
        case Kind::OldInsert:return kLoadBarrier;
        case Kind::OldSynth:return kSynthBarrier;
        case Kind::Scoped:return name=="load_instrument"?kSynthBarrier:kLoadBarrier;
        default:return nullptr;
    }
}
constexpr const char kStaticEvidence[]="inspect_plugin_state_binding for memory evidence only; F3/F4 require independent static approval first";
inline const char* observationArgs(Text tail,bool location,unsigned& serial,unsigned& depth) {
    depth=3; serial=0;
    if(tail.empty()) return nullptr;
    if(tail.front()!=':') return "instrument_read_argument_required";
    tail.remove_prefix(1);
    if(location) {
        if(!number(tail,depth) || depth>4) return "instrument_locator_depth_0_to_4_required";
        return nullptr;
    }
    if(!number(tail,serial) || !serial) return "invalid_channel_serial";
    return nullptr;
}

struct Context {
    unsigned pid=0;
    Addr project=0, epoch=0;
    bool playingKnown=false, playing=false, recordingKnown=false, recording=false;
};
inline const char* verifyAddress(const Scope& q,const Context& c) {
    if(!q.pid || q.pid!=c.pid) return "plugin_expected_pid_mismatch";
    if(!q.root || q.root!=c.project) return "plugin_expected_root_is_not_active";
    if(!q.serial || !q.epoch || q.epoch!=c.epoch) return "plugin_channel_epoch_or_serial_unavailable";
    if(q.instrument ? q.slot!=-1 : ((q.slot<0 || q.slot>15) && !::host16_slot_kind::isStrip(q.slot) && !::host16_slot_kind::isModulator(q.slot))) return "plugin_slot_address_or_section_invalid";
    return nullptr;
}
inline const char* mutationGuard(const Scope& q,const Context& before,const Context& after) {
    if(const char* why=verifyAddress(q,before)) return why;
    if(const char* why=verifyAddress(q,after)) return why;
    if(!before.recordingKnown || !after.recordingKnown) return "recording_state_unreadable";
    // 15 only tests that the transport can be read (p0_background_plugin_load_native.inc:413); a take does not refuse.
    return nullptr;
}
template<class Mem> const char* readCid(const Mem& mem,Addr effect,ClassID& out) {
    ClassID a,b;
    if(!mem.effect(effect) || !mem.fuid(effect) || !field(mem,effect,0x468,a) || !a.present())
        return "plugin_device_fuid_unreadable_or_unqualified";
    if(!mem.effect(effect) || !mem.fuid(effect) || !field(mem,effect,0x468,b) || !(a==b))
        return "plugin_class_id_changed_during_read";
    out=a; return nullptr;
}
} // namespace host16_plugin_load_core
