#pragma once
// Included inside mr. D156 editor-unit-selection-views.hpp / editor-active-context.hpp,
// with the sealed R20-D rows.json ed.*, wm.*, uw.* and the existing 16 window-reader.
// A registered Key Editor supplies the current context. If none is registered,
// captureEvents may use the selected events of one selected MIDI Part (R57, R59).
// Selecting a Part alone never selects its notes. No visibility or focus claim.
namespace piano {
namespace lc = host16_lifecycle;
constexpr lc::Type manager{0x471dce8, ".?AVUWindowManager@Steinberg@@", 0};
constexpr lc::Type docWindow{0x41ecf60, ".?AVUDocWindow@Steinberg@@", 0};
constexpr lc::Type editor{0x459fde0, ".?AVMTimeEditController@Steinberg@@", 0};
constexpr lc::Type owner{0x45a0070, ".?AVMTimeEditController@Steinberg@@", 16};
constexpr lc::Type units[] = {
    {0x41ce148, ".?AVMEditUnitController@Steinberg@@", 0},
    {0x43a7c58, ".?AVMMidiEditController@Steinberg@@", 0},
    {0x43a8190, ".?AVMDrumEditController@Steinberg@@", 0},
    {0x4419b30, ".?AVMKeyEditController@Steinberg@@", 0}
};
constexpr lc::Type keyView{0x441b928, ".?AVPKeyEditViewer@Steinberg@@", 0};
constexpr lc::Type context{0x446e330, ".?AVMEditContext@Steinberg@@", 0};
constexpr uintptr_t unitOwner = 0x28, unitViews = 0x38, unitContexts = 0x128, indexAt = 0x150, held = 0x28;
struct Binding {
    uintptr_t window=0, controller=0, unit=0, view=0, ctx=0, primary=0;
    int index=-1, contexts=0;
    bool eventMarks=false;
    bool same(const Binding& b) const {
        return eventMarks==b.eventMarks && window==b.window && controller==b.controller && unit==b.unit && view==b.view &&
               ctx==b.ctx && primary==b.primary && index==b.index && contexts==b.contexts;
    }
};
struct Memory {
    uintptr_t base=state.base;
    bool word(uintptr_t p,uintptr_t& v) const { return rdv(p,v); }
    bool integer(uintptr_t p,int& v) const { return rdv(p,v); }
    bool same(uintptr_t p,uintptr_t v) const { uintptr_t now=0; return word(p,now) && now==v; }
    bool object(uintptr_t p) const { return heapObject(p); }
    bool table(uintptr_t p) const { return p>base && vtableAddressOk(p); }
    bool is(uintptr_t p,lc::Type type) const {
        ObjectCheck check;
        return checkObject(check,"midi_editor",p,type.rva,type.name,type.adjustment);
    }
};
// CmLinkedList as in D156 readUnitExactCmList. Only the desktop window count
// uses the lifecycle ceiling. The number of Parts is not limited to 512.
struct Owned {
    host16_rows::Table<lc::Item> items;
    host16_rows::IdIndex nodes, objects;
    int count=0;
    template<class M> bool read(M& m,uintptr_t address) {
        items.restart(); nodes.clear(); objects.clear();
        uintptr_t head=0,tail=0;
        if (!m.is(address,lc::listType) || !m.integer(address+0x10,count) || count<0 ||
            static_cast<unsigned>(count)>kMaxDirParts || !m.word(address+0x18,head) || !m.word(address+0x20,tail) ||
            (count==0)!=(!head) || (count==0)!=(!tail) || !items.room(count)) return false;
        uintptr_t next=head;
        for (int i=0;i<count;++i) {
            auto& item=items[i]; item.node=next;
            if (!m.object(next) || !nodes.add(next,i) || !m.word(next+8,item.object) ||
                !m.object(item.object) || !objects.add(item.object,i) || !m.word(item.object,item.vt) ||
                !m.table(item.vt) || !m.word(item.node,next)) return false;
        }
        if (next || (count && items[count-1].node!=tail)) return false;
        int n=0;
        if (!m.integer(address+0x10,n) || n!=count || !m.same(address+0x18,head) ||
            !m.same(address+0x20,tail) || !m.is(address,lc::listType)) return false;
        for (int i=0;i<count;++i) {
            const auto& item=items[i];
            if (!m.same(item.node,i+1<count ? items[i+1].node : 0) || !m.same(item.node+8,item.object) ||
                !m.same(item.object,item.vt)) return false;
        }
        return true;
    }
};
// P296, private OD-2 observation only. R20-I/C controller → arrangement →
// registered project, and the P252 Arrange child list. Unknown child types are
// reported via the existing RTTI reader, never followed, called or promoted.
struct Audit296 {
    struct Child {
        uint64_t window=0, view=0;
        uintptr_t type=0;
        rc::RttiView rtti{};
    };
    host16_rows::Table<Child> children;
    uintptr_t root=0;
    unsigned count=0, windows=0, unbound=0, unreadable=0;
    void start(uintptr_t active) {
        children.restart();
        root=active;
        count=windows=unbound=unreadable=0;
    }
    template<class M>
    void observe(M& m,const Binding& b) {
        uintptr_t arrangement=0, primary=0;
        if (!m.is(b.unit,lc::controllerType) || !m.word(b.unit+lc::arrangementAt,arrangement) ||
            !m.is(arrangement,lc::arrangementType) || !m.word(arrangement+lc::primaryAt,primary) ||
            !m.is(primary,lc::rootType) || !m.same(primary+0x180,arrangement) ||
            !m.same(b.controller+lc::currentAt,b.unit)) { ++unbound; return; }
        if (primary+0x98!=root) return;
        ++windows;
        // Same field as host16_part_select::rows::kUnitViews and life16::selectionView.
        static lc::Item items[lc::maxWindows];
        int n=0;
        if (!lc::list(m,b.unit+unitViews,n,items) || !children.room(count+static_cast<unsigned>(n))) {
            ++unreadable; return;
        }
        mc::Fnv window;
        window.add(root); window.add(b.window); window.add(b.controller); window.add(b.unit);
        for (int i=0;i<n;++i) {
            auto& child=children[count++];
            auto view=window;
            view.add(items[i].object); view.add(items[i].vt);
            child.window=window.h; child.view=view.h;
            child.type=rvaOf(items[i].vt);
            child.rtti=rc::rttiOfVtable(state.report.image,items[i].vt,Reader{});
        }
    }
    void emit(FILE* f,const Binding& b,const char* error) const {
        // Only a before-read observation. Never identifies the dock, command
        // focus, or editor selection, even if exactly one row has bit zero set.
        fprintf(f,"\"od2\":{\"root\":\"%llx\",\"at\":\"before_part_read\",\"desktop_error\":",
                static_cast<unsigned long long>(root));
        if (error) js(f,error); else fputs("null",f);
        fputs(",\"desktop_part_id\":",f);
        if (error || !b.primary) fputs("null",f);
        else fprintf(f,"\"%llx\"",static_cast<unsigned long long>(b.primary+0x20));
        fprintf(f,",\"arrange_windows\":%u,\"unbound_arrange\":%u,\"unreadable_lists\":%u,\"children\":[",
                windows,unbound,unreadable);
        for (unsigned i=0;i<count;++i) {
            const auto& child=children[i];
            fprintf(f,"%s{\"window_stamp\":\"%016llx\",\"view_stamp\":\"%016llx\",\"vt_rva\":\"%llx\",\"type\":",
                    i?",":"",static_cast<unsigned long long>(child.window),static_cast<unsigned long long>(child.view),
                    static_cast<unsigned long long>(child.type));
            if (child.rtti.ok) {
                js(f,child.rtti.name);
                fprintf(f,",\"this_adjustment\":%u",static_cast<unsigned>(child.rtti.thisOffset));
            } else fputs("null,\"this_adjustment\":null",f);
            fputc('}',f);
        }
        fputc(']',f);
    }
    static void flags(FILE* f,const PartRead& part) {
        // Complete ordinary MIDI rows, before projection, no score/lyric rows.
        fputs(",\"native_bit0_audit\":{\"source\":\"part_events_only\",\"editor_binding_claimed\":false,\"set_ids\":[",f);
        bool comma=false;
        for (unsigned i=0;i<part.count;++i) {
            const auto& r=midiRows()[part.firstRow+i];
            if (!r.selected) continue;
            fprintf(f,"%s\"%llx\"",comma?",":"",static_cast<unsigned long long>(r.id));
            comma=true;
        }
        fputs("]}",f);
    }
};
// Counts of observed desktop rows across all open documents. No focus, project or selection claim.
// Public on missing-editor only. The private OD-2 observation carries it separately.
struct Search252 {
    Audit296* audit296=nullptr;
    unsigned arrange=0, editor=0, keyViews=0, keySiblings=0, editSiblings=0;
    void emit(FILE* f) const {
        fprintf(f,",\"editor_search\":{\"scope\":\"desktop\",\"current_arrange_vt_matches\":%u,"
                  "\"edit_sibling_vt_matches\":%u,\"key_edit_sibling_vt_matches\":%u,"
                  "\"current_supported_editor_units\":%u,\"current_key_views\":%u}",
                  arrange,editSiblings,keySiblings,editor,keyViews);
    }
};
template<class M,class D>
static const char* find(M& m,const D& directory,Binding& out, Search252* summary=nullptr) {
    static lc::Item windows[lc::maxWindows];
    static Owned owned;
    uintptr_t desktop=0; int count=0;
    out=Binding{};
    if (!m.word(m.base+lc::desktopSlot,desktop) || !(m.is(desktop,lc::desktopType) || m.is(desktop,manager)) ||
        !lc::list(m,desktop+lc::windowsAt,count,windows)) return "editor_window_list_unverified";
    for (int i=0;i<count;++i) {
        const auto& w=windows[i];
        if (w.vt!=m.base+lc::windowType.rva && w.vt!=m.base+docWindow.rva) continue;
        uintptr_t ctrl=0,vt=0;
        if (!m.is(w.object,w.vt==m.base+docWindow.rva ? docWindow : lc::windowType) ||
            !m.word(w.object+lc::ownerAt,ctrl)) return "editor_window_owner_unverified";
        if (!ctrl) continue;
        if (!m.object(ctrl) || !m.word(ctrl,vt)) return "editor_owner_unreadable";
        const bool project=vt==m.base+lc::ownerType.rva;
        if (!project && vt!=m.base+owner.rva) continue;
        Binding b; b.window=w.object; b.controller=ctrl-owner.adjustment;
        if (!m.is(ctrl,project ? lc::ownerType : owner) || !m.is(b.controller,project ? lc::editorType : editor) ||
            !m.word(b.controller+lc::currentAt,b.unit)) return "editor_controller_unverified";
        if (!b.unit) continue;
        if (!owned.read(m,b.controller+lc::unitsAt) || owned.objects.at(b.unit)<0) return "editor_current_unit_unverified";
        uintptr_t uvt=owned.items[owned.objects.at(b.unit)].vt;
        const lc::Type* type=nullptr;
        for (const auto& row:units) if (uvt==m.base+row.rva) type=&row;
        if (!type) {
            // Already-read list rows. No host getters or reads of sibling fields.
            // A neighbouring editor can be inactive, stale or unrelated to visible selection.
            if (summary && uvt==m.base+lc::controllerType.rva) {
                ++summary->arrange;
                if (summary->audit296) summary->audit296->observe(m,b);
                for (int s=0;s<owned.count;++s) {
                    const auto& item=owned.items[s];
                    if (item.object==b.unit) continue;
                    if (item.vt==m.base+units[3].rva) ++summary->keySiblings;
                    for (const auto& k:units) if (item.vt==m.base+k.rva) {
                        ++summary->editSiblings;
                        break;
                    }
                }
            }
            continue;
        }
        if (!m.is(b.unit,*type) || !m.same(b.unit+unitOwner,b.controller) ||
            !owned.read(m,b.unit+unitViews)) return "editor_unit_views_unverified";
        unsigned views=0;
        for (int j=0;j<owned.count;++j) if (owned.items[j].vt==m.base+keyView.rva) {
            b.view=owned.items[j].object;
            if (!m.is(b.view,keyView)) return "editor_piano_view_unverified";
            ++views;
        }
        if (summary) {
            ++summary->editor;
            summary->keyViews+=views;
        }
        if (!views) continue;
        if (!m.integer(b.unit+indexAt,b.index) || !owned.read(m,b.unit+unitContexts)) return "editor_contexts_unverified";
        if (!owned.count) continue;
        if (b.index<0 || b.index>=owned.count) return "editor_context_index_invalid";
        b.contexts=owned.count;
        b.ctx=owned.items[b.index].object;
        if (!m.is(b.ctx,context) || !m.word(b.ctx+held,b.primary) || !b.primary) return "editor_current_part_unverified";
        unsigned matches=0;
        for (unsigned j=0;j<directory.partCount;++j) if (directory.parts[j].pe==b.primary) ++matches;
        if (!matches) continue;    // another project's editor cannot supply our selection
        if (matches!=1 || views!=1 || out.primary) return "editor_current_piano_view_ambiguous";
        int again=-1;
        if (!m.same(b.window+lc::ownerAt,ctrl) || !m.same(b.controller+lc::currentAt,b.unit) ||
            !m.integer(b.unit+indexAt,again) || again!=b.index || !m.same(b.ctx+held,b.primary))
            return "editor_context_changed_during_read";
        out=b;
    }
    if (!m.same(m.base+lc::desktopSlot,desktop)) return "editor_window_list_changed";
    return out.primary ? nullptr : "no_current_piano_editor_for_active_project";
}
static const char* capture(const Directory& directory,Binding& out, Search252* summary=nullptr) {
    // The mapped accessors are witnesses of the field layout, never called.
    if (!bytesAt(0x364c5b0,"08:564e39c00b60afc2f936ab0e4c2036fc7e308d39ba786531180b1a03b94a50dc") || !bytesAt(0x364c5c0,"10:e729c9c54c696af1523a29d856d5363f58806a5d937f0553e9423a247980840d") ||
        !bytesAt(0x2dcc280,"10:fe10631ad72b528b5d61008108ef83f71b05b850f33199379726c16a38b166f9") || !bytesAt(0x2740d90,"07:69945500f3887f0b3b7e6068b180bfc5e5c21efa655f55512540bd87b673c6d7"))
        return "editor_or_selected_flag_layout_unverified";
    Memory m;
    return find(m,directory,out,summary);
}
// R19-N3 S2, observation only. capture() classified this MEditContext and PKeyEditViewer
// twice. The correlation stamp identifies the observed editor binding, not selection,
// a command argument, a persistent ID or authority to perform any write.
static void emitLyricBinding(FILE* f, const Binding& b, uintptr_t root, uintptr_t part) {
    if (!root || !b.ctx || !b.primary || !b.view || b.primary + 0x20 != part ||
        b.index < 0 || b.index >= b.contexts) return;
    mc::Fnv stamp;
    stamp.add(root); stamp.add(part); stamp.add(b.window); stamp.add(b.controller);
    stamp.add(b.unit); stamp.add(b.view); stamp.add(b.ctx); stamp.add(b.index); stamp.add(b.contexts);
    fprintf(f,",\"editor_binding_stamp\":\"%016llx\",\"editor_context_count\":%d,"
              "\"editor_context_class\":\"MEditContext\",\"editor_context_vtable_rva\":\"%llx\"",
            static_cast<unsigned long long>(stamp.h), b.contexts, static_cast<unsigned long long>(context.rva));
}
static void emit(FILE* f,const Binding& b,uintptr_t root,const PartRead& part,const mt::Filter& filter) {
    fprintf(f,",\"selection_scope\":\"editor_selection\",\"editor_selection_complete\":true,"
            "\"editor_root\":\"%llx\",\"editor_part_id\":\"%llx\",\"current_context_index\":",
            static_cast<unsigned long long>(root),static_cast<unsigned long long>(part.id));
    if (b.eventMarks)
        fputs("null,\"editor_view_verified\":false,"
              "\"editor_source\":\"single_selected_part_native_midi_event_marks\",\"selected_event_ids\":[",f);
    else
        fprintf(f,"%d,\"editor_source\":\"current_PKeyEditViewer_part_and_native_selected_bit\","
                  "\"selected_event_ids\":[",b.index);
    bool comma=false;
    for (unsigned i=0;i<part.count;++i) {
        const auto& event=midiRows()[part.firstRow+i];
        if (!event.selected) continue;
        mt::Row row; row.kind=event.kind; row.word=event.word; row.local=part.clock.at(event.local);
        if (!filter.accept(row,0)) continue;
        fprintf(f,"%s\"%llx\"",comma ? "," : "",static_cast<unsigned long long>(event.id)); comma=true;
    }
    fputc(']',f);
}
// Key Editor selection identity. The existing Part token also covers all attributes,
 // unnamed events and shared-content binding. No candidate or host object is acquired.
static uint64_t scoreSelection(const Binding& b, uintptr_t root, uintptr_t part,
                               uint64_t bound, const MRow* rows, unsigned count) {
    if (!host16_live::strum_editor_commands || !root || !bound || !b.primary || b.primary + 0x20 != part ||
        (!b.eventMarks && b.contexts != 1) || !count || !rows) return 0;
    mc::Fnv digest;
    if (b.eventMarks) digest.add(uint32_t(0x4d41524b)); // distinct from a viewer/context
    digest.add(root); digest.add(part); digest.add(bound);
    digest.add(b.window); digest.add(b.controller); digest.add(b.unit);
    digest.add(b.view); digest.add(b.ctx); digest.add(b.index);
    unsigned notes = 0;
    for (unsigned i = 0; i < count; ++i) if (rows[i].selected) {
        digest.add(rows[i].id);
        if (rows[i].kind == mt::Note) ++notes;
    }
    return notes ? digest.h : 0;
}
} // namespace piano
