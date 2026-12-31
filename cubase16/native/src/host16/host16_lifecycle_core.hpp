#pragma once
#include "host16_lifecycle_profile.hpp"
#include <cstddef>
#include <cstdint>
#include <string_view>

// R20-I O chain. No unverified virtual call, OS query, UI action, product query or data mutation.
namespace host16_lifecycle {
constexpr int maxWindows = 512; // same window bound as window_context.hpp
constexpr int maxProjects = 64;
constexpr Type docType{0x41ecf60, ".?AVUDocWindow@Steinberg@@", 0};
constexpr Type timeEditorType{0x459fde0, ".?AVMTimeEditController@Steinberg@@", 0};
constexpr Type timeOwnerType{0x45a0070, ".?AVMTimeEditController@Steinberg@@", 16};
struct Window {
    uintptr_t node=0, window=0, vt=0, owner=0, ownerVt=0, editor=0, current=0;
    uintptr_t unit=0, unitNode=0, arrangement=0, primary=0, root=0;
    uintptr_t state=0, platform=0, platformVt=0, platformMethod=0;
    int units=0, arrangeUnits=-1, rootMatches=-1;
    bool currentOwned=false;
    bool stateBack=false, slotInCode=false;
    const char* problem=nullptr;
};
struct Scan {
    uintptr_t desktop=0; int count=0, mapped=0, derived=0, observed=0;
    const char* error=nullptr;
    Window windows[maxWindows];
};
struct Item { uintptr_t node=0, object=0, vt=0; };
struct Scratch { Item all[maxWindows], units[maxWindows]; };
template<class M>
static bool list(M& m, uintptr_t addr, int& count, Item* rows) {
    uintptr_t node=0,tail=0;
    if (!m.is(addr,listType) || !m.integer(addr+0x10,count) || count<0 || count>maxWindows ||
        !m.word(addr+0x18,node) || !m.word(addr+0x20,tail) ||
        (count==0)!=(node==0) || (count==0)!=(tail==0)) return false;
    for (int i=0;i<count;++i) {
        auto& item=rows[i];
        item.node=node;
        if (!m.object(node) || !m.word(node+8,item.object) || !m.object(item.object) ||
            !m.word(item.object,item.vt) || !m.table(item.vt) || !m.word(node,node)) return false;
        for (int j=0;j<i;++j)
            if (rows[j].node==item.node || rows[j].object==item.object) return false;
    }
    if (node || (count && rows[count-1].node!=tail)) return false;
    // Include intermediate rows and the final tail, even for controllers we never traverse.
    int n=0;
    if (!m.is(addr,listType) || !m.integer(addr+0x10,n) || n!=count ||
        !m.same(addr+0x18,count?rows[0].node:0) || !m.same(addr+0x20,tail)) return false;
    for (int i=0;i<count;++i) {
        auto& r=rows[i];
        if (!m.same(r.node,i+1==count?0:rows[i+1].node) || !m.same(r.node+8,r.object) ||
            !m.same(r.object,r.vt)) return false;
    }
    return true;
}
template<class M,class Registry>
static const char* inspect(M& m,const Registry& g,Window& w,Scratch& tmp) {
    // 15 window_context.hpp and 16 piano::find: exact primary only.
    if (!m.is(w.window,w.vt==m.base+docType.rva ? docType : windowType))
        return "window_identity_unverified";
    if (!m.word(w.window+ownerAt,w.owner)) return "window_owner_unreadable";
    if (!w.owner) return nullptr;
    if (!m.object(w.owner) || !m.word(w.owner,w.ownerVt) || !m.table(w.ownerVt))
        return "window_owner_vt_unreadable";
    const bool plain=w.ownerVt==m.base+timeOwnerType.rva;
    if (!plain && w.ownerVt!=m.base+ownerType.rva) return nullptr;
    const auto owner=plain ? timeOwnerType : ownerType;
    if (w.owner<=owner.adjustment || !m.is(w.owner,owner)) return "project_owner_identity_unverified";
    w.editor=w.owner-owner.adjustment;
    if (!m.is(w.editor,plain ? timeEditorType : editorType)) return "project_editor_identity_unverified";
    // The R20-I inline unit-container layout is conditional. Never fall back to a guessed array.
    if (!m.word(w.editor+currentAt,w.current) || !list(m,w.editor+unitsAt,w.units,tmp.units))
        return "editor_unit_container_unverified";
    w.arrangeUnits=0;
    for (int i=0;i<w.units;++i) {
        const auto& v=tmp.units[i];
        if (v.object==w.current) w.currentOwned=true;
        if (v.vt!=m.base+controllerType.rva) continue;
        if (!m.is(v.object,controllerType)) return "arrange_controller_identity_unverified";
        w.unit=v.object; w.unitNode=v.node; ++w.arrangeUnits;
    }
    // A standalone MTime editor does not own Project selection. Never
    // ignore a broken or ambiguous arrange candidate as a standalone editor.
    if (plain && !w.arrangeUnits) return nullptr;
    if (w.arrangeUnits!=1) return "arrange_controller_missing_or_ambiguous";
    if (!m.word(w.unit+arrangementAt,w.arrangement) || !m.is(w.arrangement,arrangementType) ||
        !m.word(w.arrangement+primaryAt,w.primary) || !m.is(w.primary,rootType) ||
        !m.same(w.primary+0x180,w.arrangement)) return "arrangement_project_link_unverified";
    int matches=0;
    for(int i=0;i<g.count;++i)
        if(g.projects[i].object==w.primary && g.projects[i].root==w.primary+0x98) ++matches;
    w.rootMatches=matches;
    if(matches!=1) return "arrangement_outside_registry_or_ambiguous";
    // No getter invocation. Record enough address-class evidence for the next independent review.
    uintptr_t back=0;
    if (!m.word(w.window+stateAt,w.state) || !m.object(w.state) ||
        !m.word(w.state,back) || back!=w.window) return "window_state_back_link_unverified";
    w.stateBack=true;
    if (!m.word(w.state+platformAt,w.platform) || !m.object(w.platform) ||
        !m.word(w.platform,w.platformVt) || !m.table(w.platformVt) ||
        !m.word(w.platformVt+windowSlot*sizeof(uintptr_t),w.platformMethod) || !m.code(w.platformMethod))
        return "platform_method_identity_unverified";
    w.slotInCode=true;
    if (!m.same(w.window+ownerAt,w.owner) || !m.same(w.window+stateAt,w.state) ||
        !m.same(w.editor+currentAt,w.current) || !m.same(w.unitNode+8,w.unit) ||
        !m.same(w.unit+arrangementAt,w.arrangement) || !m.same(w.arrangement+primaryAt,w.primary) ||
        !m.same(w.state+platformAt,w.platform) || !m.same(w.platform,w.platformVt) ||
        !m.same(w.platformVt+windowSlot*sizeof(uintptr_t),w.platformMethod))
        return "project_window_changed";
    w.root=w.primary+0x98;
    return nullptr;
}
template<class M,class Registry>
static bool scan(M& m,const Registry& g,Scan& s,Scratch& tmp,uintptr_t disambiguateRoot=0) {
    s.desktop=0; s.count=s.mapped=s.derived=s.observed=0; s.error=nullptr;
    auto fail=[&](const char* why) { s.error=why; return false; };
    if (g.count<0 || g.count>maxProjects) return fail("registry_count_out_of_range");
    if (!m.word(m.base+desktopSlot,s.desktop) || !m.is(s.desktop,desktopType))
        return fail("desktop_identity_unverified");
    if (!list(m,s.desktop+windowsAt,s.count,tmp.all)) return fail("window_container_unverified");
    const char* partial=nullptr;
    for (int i=0;i<s.count;++i) {
        Window& w=s.windows[i]; w=Window{};
        w.node=tmp.all[i].node; w.window=tmp.all[i].object; w.vt=tmp.all[i].vt;
        ++s.observed;
        if (w.vt!=m.base+windowType.rva && w.vt!=m.base+docType.rva) { ++s.derived; continue; }
        w.problem=inspect(m,g,w,tmp);
        if (w.problem && !partial) partial=w.problem;
        if (w.root) {
            for(int k=0;k<i;++k) if(s.windows[k].root==w.root && w.root!=disambiguateRoot && !partial) partial="project_has_multiple_windows";
            ++s.mapped;
        }
    }
    if (!m.same(m.base+desktopSlot,s.desktop)) return fail("desktop_changed_during_read");
    if (partial) return fail(partial);
    return true;
}
static bool same(const Scan& a,const Scan& b) {
    if (a.error || b.error || a.desktop!=b.desktop || a.count!=b.count ||
        a.mapped!=b.mapped || a.derived!=b.derived) return false;
    for(int i=0;i<a.count;++i) {
        const auto& x=a.windows[i]; const auto& y=b.windows[i];
        if (x.node!=y.node || x.window!=y.window || x.vt!=y.vt || x.owner!=y.owner || x.ownerVt!=y.ownerVt ||
            x.currentOwned!=y.currentOwned || x.arrangeUnits!=y.arrangeUnits || x.rootMatches!=y.rootMatches ||
            x.editor!=y.editor || x.current!=y.current || x.units!=y.units || x.unitNode!=y.unitNode ||
            x.unit!=y.unit || x.arrangement!=y.arrangement || x.primary!=y.primary || x.root!=y.root ||
            x.state!=y.state || x.platform!=y.platform || x.platformVt!=y.platformVt ||
            x.platformMethod!=y.platformMethod || x.stateBack!=y.stateBack || x.slotInCode!=y.slotInCode)
            return false;
    }
    return true;
}
template<class Registry>
static bool sameRegistry(const Registry& a,const Registry& b) {
    if (!a.ok || !b.ok || a.count<0 || a.count>maxProjects || a.count!=b.count ||
        a.manager!=b.manager || a.service!=b.service || a.list!=b.list ||
        a.activeObject!=b.activeObject || a.activeRoot!=b.activeRoot) return false;
    for (int i=0;i<a.count;++i) {
        const auto& x=a.projects[i]; const auto& y=b.projects[i];
        if (!x.root || !x.object || !x.node || x.root!=y.root || x.object!=y.object ||
            x.node!=y.node || x.active!=y.active) return false;
        for (int j=0;j<i;++j) if (a.projects[j].root==x.root) return false;
    }
    return true;
}
static bool expectedPid(std::string_view req,uint32_t actual) {
    const std::string_view key="expected_pid=";
    if (!actual || req.substr(0,key.size())!=key) return false;
    req.remove_prefix(key.size());
    if (req.empty() || req.size()>10 || req.front()=='0') return false;
    uint64_t v=0;
    for (char c:req) { if (c<'0' || c>'9') return false; v=v*10+uint64_t(c-'0'); }
    return v==actual;
}
} // host16_lifecycle
