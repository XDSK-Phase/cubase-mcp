// P222. Pure 16 registry and ownership witnesses. No notification or host call.
namespace switch222 {
namespace api=host16_switch222;
namespace life=wr::pr::life16;
namespace lc=host16_lifecycle;
namespace probe=life::proof221;
using Snapshot=api::project_activation_candidate::Snapshot;
using Pending=api::NativeActivationPending;
using Request=api::NativeActivationRequest;
using Result=api::NativeActivationResult;
static_assert(lc::maxProjects==64 && a16::objectRoot.value16==cg::kRootInPrimary &&
              a16::serviceOffset.value16==16,"registry views differ");
static Snapshot projectView(const Registry& g) {
    Snapshot v;
    if (!g.ok || g.count<0 || g.count>lc::maxProjects) {
        v.error=g.error?g.error:"fresh_registry_unavailable"; return v;
    }
    // HIGH R20-I a.mgr.busy. Do not depend on the old auxiliary +0x100 read.
    if (probe::observedIdle(g)<0) { v.error="project_manager_flags_unavailable"; return v; }
    v.manager=g.manager; v.service=g.service; v.count=g.count;
    v.busy=g.busy!=0; v.blocked=g.blocked!=0;
    v.activeRoot=g.activeRoot; v.activeObject=g.activeObject;
    for (int i=0;i<g.count && i<lc::maxProjects;++i) {
        const auto& x=g.projects[i];
        v.rows[i]={x.object,x.root,x.rootCheck.vtable,x.active};
    }
    v.available=true; v.error=nullptr;
    return v;
}
struct Address {
    uintptr_t root=0,primary=0,arrangement=0,controller=0,editor=0,unitNode=0;
};
static bool same(const Address& a,const Address& b) {
    return a.root==b.root && a.primary==b.primary && a.arrangement==b.arrangement &&
           a.controller==b.controller && a.editor==b.editor && a.unitNode==b.unitNode;
}
// life::snapshot already checks each desktop -> window -> typed editor -> unit ->
// arrangement -> primary chain, the reverse links and registry membership.
// A second open project may have a separate window. It cannot be our target.
static const char* choose(const lc::Scan& scan,uintptr_t wanted,Address& result) {
    result={};
    if (!wanted || scan.error || scan.count<0 || scan.count>lc::maxWindows)
        return scan.error?scan.error:"project_window_scan_unavailable";
    for (int i=0;i<scan.count && i<lc::maxWindows;++i) {
        const auto& w=scan.windows[i];
        if (w.root!=wanted) continue;
        if (w.problem || !w.unit || !w.arrangement || !w.editor || !w.unitNode ||
            !w.primary || w.primary+cg::kRootInPrimary!=wanted || w.rootMatches!=1 || w.arrangeUnits!=1)
            return "target_controller_link_unverified";
        const Address found{w.root,w.primary,w.arrangement,w.unit,w.editor,w.unitNode};
        if (result.root && !same(result,found)) return "multiple_arrange_controllers_for_target";
        result=found;
    }
    return result.root ? nullptr : "project_controller_not_found_for_target";
}
static int hits(const Registry& g,uintptr_t root) {
    if (!g.ok || !root || g.count<0 || g.count>lc::maxProjects) return -1;
    int n=0;
    for (int i=0;i<g.count && i<lc::maxProjects;++i) if (g.projects[i].root==root) ++n;
    return n;
}
// 15 receipt-owner-recovery-core.hpp:26-35. A bare root pointer is not a
// retained reference. A current matching history witness is an independent route.
struct Receipt {
    const char* kind=nullptr;
    uint64_t id=0;
    uintptr_t root=0,history=0,entry=0,node=0;
    uint32_t entryState=0;
    wchar_t label[96]={};
    bool matches(const wr::History& h) const {
        if (!root || !history || !entry || !node || !label[0] ||
            !h.ok || h.busy || h.root!=root || h.history!=history ||
            (entryState!=1 && entryState!=2)) return false;
        const auto& top=entryState==1?h.top:h.redo;
        return top.entry==entry && top.node==node && top.stateValue==entryState &&
               wr::fullLabel(top) && wr::sameLabel(top,label);
    }
    bool equals(const Receipt& r) const {
        return kind && r.kind && !strcmp(kind,r.kind) && id==r.id && root==r.root && history==r.history &&
               entry==r.entry && node==r.node && entryState==r.entryState && !wcscmp(label,r.label);
    }
};
struct Inventory {
    Pending raw;
    Receipt items[64];
    // Unlike the literal category names, parked names are owned by a mutable
    // vector. Callback reentry can destroy or move it before the reply.
    char parkedNames[64][128]={};
    void parked(const std::string& name,uint64_t id) {
        if (raw.count>=64) {raw.overflow=true;return;}
        auto& text=parkedNames[raw.count];
        if (name.empty() || name.size()>=sizeof(text) || name.find('\0')!=std::string::npos) {
            add("unresolved_parked_receipt",id);
            return;
        }
        memcpy(text,name.c_str(),name.size()+1);
        add(text,id);
    }
    void add(const char* kind,uint64_t id,uintptr_t root=0,uintptr_t history=0,uintptr_t entry=0,
             uintptr_t node=0,const wchar_t* label=nullptr,uint32_t entryState=0) {
        if (raw.count>=64) {raw.overflow=true; return;}
        auto& x=items[raw.count];
        x.kind=kind; x.id=id; x.root=root; x.history=history; x.entry=entry; x.node=node; x.entryState=entryState;
        if (label) {
            // Terminated label from the typed native receipt. Refuse truncation.
            const wchar_t* end=wmemchr(label,L'\0',_countof(x.label));
            if (end && end>label) wmemcpy(x.label,label,size_t(end-label));
        }
        raw.add(true,kind,id);
    }
    template<class Item> void witnessed(const char* kind,uint64_t id,const Item& x,bool owned,uint32_t stateValue=1) {
        static_assert(_countof(x.label)>=96,"receipt label too small");
        add(kind,id,x.root,x.history,x.entry,x.node,x.label,owned?stateValue:0);
    }
    bool sameCapture(const Inventory& b) const {
        if (raw.overflow || b.raw.overflow || raw.count>64 || raw.count!=b.raw.count) return false;
        for (unsigned i=0;i<raw.count && i<64;++i) if (!items[i].equals(b.items[i])) return false;
        return true;
    }
    bool uniqueOwner(const Registry& g,uintptr_t target,const wr::History& h) const {
        if (raw.overflow || !raw.count || raw.count>64 || hits(g,target)!=1) return false;
        for (unsigned i=0;i<raw.count && i<64;++i)
            if (items[i].root!=target || !items[i].matches(h)) return false;
        return true;
    }
};
} // switch222
