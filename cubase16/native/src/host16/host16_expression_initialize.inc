// P275, trial only, included inside wr after the ordinary MIDI stages.
// R20-D §7 / OD-1: ne.scaffold(note primary, part data) returns a command,
// never a stream/context reference. We neither manufacture nor execute it.
// queueCommand transfers it to this operation's mode-zero aggregate. The
// caller owns that aggregate, its final Submit decision and its release.
namespace ne275 {
namespace layout=host16_part_stretch;
struct Scaffold {
    // Public Note and Stream IDs. Other object identities are primaries.
    uintptr_t note=0,provider=0,stream=0,nested=0;
    uintptr_t macro=0,first=0,second=0,outer=0;
    uintptr_t part=0,data=0,aggregate=0;
    unsigned row=0;
    uint32_t macroRefs=0;
    uint16_t setFlags=0,insertFlags=0;
    bool made=false,observed=false,unchanged=false,transferred=false,queued=false;
};
static bool object275(uintptr_t p,uintptr_t extent) {
    return p && p<=UINTPTR_MAX-extent && mr::heapObject(p);
}
static bool pair275(uintptr_t p,uintptr_t primary,uintptr_t iface,const char* name) {
    return object275(p,0x40) && mr::vtIs(p,0,primary,name,0) &&
           mr::vtIs(p,16,iface,name,16);
}
static bool macro275(uintptr_t p) {
    return p<=UINTPTR_MAX-layout::kMacroBytes &&
           pair275(p,layout::kMacroVt,layout::kMacroVt16,".?AVMMacroCommand@Steinberg@@");
}
// Only the requested child count is supported. Read the two ends and all
// reciprocal links, including the last null, without following odd tails.
static bool children275(uintptr_t macro,uintptr_t& first,uintptr_t* second) {
    const auto list=macro+layout::kMacroList;
    uintptr_t vt=0,head=0,tail=0,back=0,next=0;
    int32_t count=0; uint16_t policy=0;
    if (!macro275(macro) || !rdv(list,vt) || vt!=state.base+layout::kMacroListVt ||
        !rdv(list+layout::kListCount,count) || count!=(second?2:1) ||
        !rdv(list+0x14,policy) || policy!=1 ||
        !rdv(list+layout::kListHead,head) || !rdv(list+layout::kListTail,tail) ||
        !object275(head,0x18) || !rdv(head+0x10,back) || back ||
        !rdv(head+layout::kNodeItem,first) || !first || first==macro ||
        !rdv(head+layout::kNodeNext,next)) return false;
    if (!second) return !next && head==tail;
    return head!=tail && next==tail && object275(tail,0x18) &&
           rdv(tail+0x10,back) && back==head && rdv(tail+layout::kNodeNext,next) && !next &&
           rdv(tail+layout::kNodeItem,*second) && *second && *second!=macro && *second!=first;
}
static bool emptyList275(uintptr_t p,uintptr_t vt,const char* cls) {
    uintptr_t head=1,tail=1;
    return object275(p,mr::kListLast+sizeof(uintptr_t)) && mr::vtIs(p,0,vt,cls,0) &&
           rdv(p+mr::kListFirst,head) && !head && rdv(p+mr::kListLast,tail) && !tail;
}
static bool emptyStream275(uintptr_t stream,uintptr_t& nested,uintptr_t owner) {
    uintptr_t x=0;
    return object275(stream,0x70) &&
           mr::expr::classify(mr::expr::Native{},stream)==mr::expr::Kind::Stream &&
           rdv(stream+mr::kOwner,x) && x==owner && rdv(stream+mr::kPrev,x) && !x &&
           rdv(stream+mr::kNext,x) && !x && rdv(stream+0x68,nested) &&
           emptyList275(nested,mr::expr::nxpVt252,mr::expr::nxp252);
}
// Inspect one exact host macro. Reused on the original result, on the
// aggregate-owned object and by the last pre-Submit validation.
static const char* inspect275(Scaffold& s) {
    if (!children275(s.macro,s.first,&s.second)) return "expression_scaffold_expected_two_commands";
    uintptr_t target=0,owner=0,stream=0;
    if (!pair275(s.first,0x428c378u,0x428c488u,".?AVMSetArticulationNodeCommand@Steinberg@@") ||
        !rdv(s.first+0x20,s.setFlags) || !rdv(s.first+0x28,target) || target!=s.note-32 ||
        !rdv(s.first+0x30,owner) || owner!=s.data || !rdv(s.first+0x38,s.provider))
        return "expression_scaffold_set_node_target_or_part_differs";
    if (!emptyList275(s.provider,mr::expr::providerVt252,mr::expr::provider252))
        return "expression_scaffold_provider_not_detached_and_empty";
    if (!pair275(s.second,0x4205cd8u,0x4205de8u,".?AVMInsertCommand@Steinberg@@") ||
        !rdv(s.second+0x20,s.insertFlags) || s.insertFlags!=1 ||
        !rdv(s.second+0x30,owner) || owner!=s.provider || !rdv(s.second+0x28,stream))
        return "expression_scaffold_insert_owner_or_flags_differ";
    if (!emptyStream275(stream,s.nested,0))
        return "expression_scaffold_detached_stream_or_empty_nxp_unverified";
    s.stream=stream+32;
    return nullptr;
}
static bool same275(const Scaffold& a,const Scaffold& b) {
    return a.macro==b.macro && a.first==b.first && a.second==b.second &&
           a.provider==b.provider && a.stream==b.stream && a.nested==b.nested &&
           a.setFlags==b.setFlags && a.insertFlags==b.insertFlags;
}
static bool alias275(const PartFrame& pf,const mr::Rows& rows,const Scaffold& s) {
    for (unsigned i=0;i<pf.count;++i) {
        const auto& r=rows[i];
        if (r.id==s.stream || (r.id!=s.note && r.expressionOwner==s.provider)) return true;
    }
    return false;
}
static bool matches275(const mr::MRow& r,uintptr_t note) {
    return note>32 && r.kind==mr::mt::Note && r.id==note && r.at==note-32;
}
static bool before275(const MidiBoundary& b,const Scaffold& s) {
    if (!b.part.ok || b.part.partId!=s.part || b.part.data!=s.data || b.aggregate!=s.aggregate ||
        s.row>=b.part.count || b.part.count>frameRows[0].size()) return false;
    const auto& r=frameRows[0][s.row];
    uintptr_t top=1;
    return matches275(r,s.note) && !r.expression && !r.expressionOwner &&
           b.current(&r) && rdv(r.at+mr::kNoteExpression,top) && !top;
}
static bool private275(const MidiBoundary& b) {
    uintptr_t macro=1; uint32_t refs=0;
    return !state.hostFault && !state.latched && !state.processLatched &&
           midiAggregate(b.aggregate) && wtarget(b.aggregate,"w.agg.release") &&
           rdv(b.aggregate-wf::kAggPrimaryInIface+wf::kRefCountInPrimary,refs) && refs==1 &&
           rdv(b.aggregate+wf::kAggMacro,macro) && !macro;
}
static bool kept275(const MidiBoundary& b,const char* why) {
    ++run.ledger.unreleasable; run.ledger.unreleasableWhy=why;
    keptObject("acquisition",why);
    return b.refuse(why);
}
static bool queued275(const MidiBoundary& b,const Scaffold& s) {
    uintptr_t outer=0,child=0;
    return s.transferred && s.outer && s.outer!=s.macro && midiAggregate(b.aggregate) &&
           rdv(b.aggregate+wf::kAggMacro,outer) && outer==s.outer &&
           children275(outer,child,nullptr) && child==s.macro;
}
static bool sameScaffold(const MidiBoundary& b,const Scaffold& s) {
    if (!s.observed || !s.unchanged || !s.queued || !queued275(b,s))
        return b.refuse("expression_scaffold_aggregate_plan_changed");
    if (!before275(b,s))
        return run.why ? false : b.refuse("expression_scaffold_note_or_context_changed");
    auto now=s;
    if (const char* why=inspect275(now)) return b.refuse(why);
    return same275(s,now) || b.refuse("expression_scaffold_identity_or_payload_changed");
}
// If the caller is observing only, return false from the staging callback
// after this function. stageAndSubmit then releases the private aggregate
// normally. Never reuse a previous result or issue a second factory call.
static bool scaffold(const MidiBoundary& b,uintptr_t note,Scaffold& s) {
    if (s.note || s.made || s.transferred || s.macro) return b.refuse("expression_scaffold_already_attempted");
    s.note=note; s.part=b.part.partId; s.data=b.part.data; s.aggregate=b.aggregate;
    if (!s.part || !s.data || !b.context || !b.part.ok || b.part.count>frameRows[0].size() || note<=32)
        return b.refuse("expression_scaffold_part_or_note_unavailable");
    s.row=b.part.count;
    for (unsigned i=0;i<b.part.count;++i) if (frameRows[0][i].id==note) {
        if (s.row!=b.part.count) return b.refuse("expression_scaffold_note_id_ambiguous");
        s.row=i;
    }
    if (!before275(b,s)) return run.why ? false : b.refuse("expression_scaffold_requires_note_without_storage");
    const auto append=midiFixed("cmd.append"),make=midiFixed("ne.scaffold");
    if (!append || !make || !private275(b)) return b.refuse("expression_scaffold_factory_or_aggregate_unverified");
    using Build=void*(*)(void*,void*);
    wcall(); ++run.calls;
    s.macro=reinterpret_cast<uintptr_t>(reinterpret_cast<Build>(callAddress(make))(
                       reinterpret_cast<void*>(note-32),reinterpret_cast<void*>(s.data)));
    s.made=s.macro!=0;
    s.unchanged=before275(b,s);
    if (!s.made) return run.why ? false : b.refuse("expression_scaffold_factory_returned_null");
    if (!macro275(s.macro) || !rdv(s.macro+wf::kRefCountInPrimary,s.macroRefs) || s.macroRefs!=1)
        return kept275(b,"expression_scaffold_factory_return_ownership_unverified");
    const char* why=inspect275(s);
    if (!why && alias275(b.part,frameRows[0],s)) why="expression_scaffold_stream_or_provider_not_new";
    s.observed=!why;
    // The known fresh command is transferred even on an observation error,
    // solely so the normal aggregate release disposes of it. No stale
    // command can reach Submit. Never hand anything to a changed aggregate.
    if (!private275(b) || midiFixed("cmd.append")!=append)
        return kept275(b,"expression_scaffold_private_aggregate_changed");
    const bool accepted=queueCommand(append,b.aggregate,s.macro);
    s.transferred=true;
    if (!accepted) return false;
    s.queued=rdv(b.aggregate+wf::kAggMacro,s.outer) && queued275(b,s);
    if (!s.unchanged) return run.why ? false : b.refuse("expression_scaffold_note_changed_during_creation");
    if (why) return b.refuse(why);
    if (!s.queued) return b.refuse("expression_scaffold_aggregate_not_single_original_macro");
    s.unchanged=before275(b,s);
    if (!s.unchanged) return run.why ? false : b.refuse("expression_scaffold_note_changed_while_queued");
    return true;
}
// After Submit and aggregate release: read only from the new PartFrame and
// attached note. The old commands and aggregate have no surviving lifetime.
static bool attached(const Scaffold& s,const PartFrame& pf,const mr::Rows& rows) {
    if (!s.queued || !s.observed || !s.unchanged || !pf.ok || pf.partId!=s.part ||
        pf.data!=s.data || pf.count>rows.size() || s.stream<=32 || !s.nested ||
        alias275(pf,rows,s)) return false;
    const mr::MRow* found=nullptr;
    for (unsigned i=0;i<pf.count;++i) if (rows[i].id==s.note) {
        if (found) return false;
        found=&rows[i];
    }
    uintptr_t top=0,head=0,tail=0,nested=0;
    return found && matches275(*found,s.note) && found->expression && found->expressionOwner==s.provider &&
           midiLocalEvent(*found,pf) && rdv(found->at+mr::kNoteExpression,top) && top==s.provider &&
           object275(top,mr::kListLast+sizeof(uintptr_t)) &&
           mr::vtIs(top,0,mr::expr::providerVt252,mr::expr::provider252,0) &&
           rdv(top+mr::kListFirst,head) && head==s.stream-32 &&
           rdv(top+mr::kListLast,tail) && tail==head &&
           emptyStream275(head,nested,s.provider) && nested==s.nested;
}
} // namespace ne275

// Attach an empty expression tree through Cubase's own command. No imported
// note, dialog, preset, selection or ad-hoc history entry. Only the attached
// stream identity returned here may be used for the subsequent point edit.
namespace ne275 {
static Scaffold sc;
static uintptr_t requestedNote=0;
static bool observeOnly=false,inspected=false;
static const char* parse(const char* args,EditReq& e) {
    static const char* const keys[]={"part","expected_root","note","observe"};
    e={}; sc={}; requestedNote=0; observeOnly=inspected=false;
    if (!args || !wc::onlyKeys(args,keys,4)) return "unknown_note_expression_initialize_section";
    uint64_t part=0,root=0,note=0;
    if (!argHex(args,"part",part) || !part || !argHex(args,"expected_root",root) || !root ||
        !argHex(args,"note",note) || note<=32) return "expected_root_part_and_note_id_required";
    if (strstr(args,"observe")) {
        const char* v=nullptr; size_t n=0; int seen=0;
        if (!wc::sectionValue(args,"observe",v,n,seen) || seen!=1 || n!=1 || *v!='1')
            return "invalid_expression_scaffold_observation";
        observeOnly=true;
    }
    e.part=static_cast<uintptr_t>(part); e.root=static_cast<uintptr_t>(root);
    requestedNote=static_cast<uintptr_t>(note); e.count=1;
    return nullptr;
}
static bool blank(const PartFrame& pf,const mr::Rows& rows) {
    if (!pf.ok || pf.count>rows.size()) return false;
    for (unsigned i=0;i<pf.count;++i) if (rows[i].id==requestedNote)
        return matches275(rows[i],requestedNote) && !rows[i].expression && !rows[i].expressionOwner;
    return false;
}
static bool stage(const MidiBoundary& b,size_t count,bool final) {
    if (count!=1) return b.refuse("expression_initialize_expects_one_note");
    if (final) return !observeOnly && sameScaffold(b,sc);
    if (!scaffold(b,requestedNote,sc)) return false;
    ++run.rowsStaged;
    if (!observeOnly) return true;
    inspected=sameScaffold(b,sc);
    // OD-1. Release the complete private aggregate, never Submit it.
    return false;
}
static bool surrounding(const PartFrame& a,const PartFrame& b,bool initialized) {
    if (a.partId!=b.partId || a.partEvent!=b.partEvent || a.data!=b.data || a.count!=b.count ||
        !a.siblings303.same(b.siblings303) ||
        (a.siblings303.count && a.siblings303.links.h!=b.siblings303.links.h) ||
        !tickBits(a.start,b.start) || !tickBits(a.length,b.length) || !tickBits(a.offset,b.offset)) return false;
    for (unsigned i=0;i<a.count;++i) {
        const auto& actual=frameRows[1][i];
        const auto& prior=frameRows[0][i];
        if (actual.id!=prior.id) return false;
        static mr::MRow expected;
        expected=prior;
        if (initialized && prior.id==requestedNote) {
            if (prior.expression || prior.expressionOwner || !actual.expression || actual.expressionOwner!=sc.provider)
                return false;
            expected.expression=actual.expression; expected.expressionOwner=actual.expressionOwner;
            expected.nested=actual.nested;
        }
        if (!sameContent(expected,actual)) return false;
    }
    return true;
}
static void report(FILE* f,const EditReq& e,const History& old,const wchar_t* label,
                   bool wasRecording,unsigned long long callsBefore) {
    static Registry live;
    static History h;
    const bool project=!state.hostFault && guardedRegistry(live) && live.activeRoot==e.root;
    const bool history=project && guardedHistory(h,e.root);
    const bool oneStep=history && oneNewStep(old,h);
    const bool owned=oneStep && fullLabel(h.top) && sameLabel(h.top,label);
    const bool inTake=history && wasRecording && h.busy;
    const bool read=project && guardedPart(frames[1],frameRows[1],e.part,live,true,true) &&
                    frames[0].data==frames[1].data;
    bool changed=false;
    if (read && run.submitted) {
        auto verify=[&]() {
            NativeRegionCacheScope regions;
            changed=attached(sc,frames[1],frameRows[1]);
        };
        if (!H16_GUARD(verify,"host16_expression_initialized_stream")) changed=false;
    }
    const bool except=read && surrounding(frames[0],frames[1],changed);
    const bool same=except && !changed && blank(frames[1],frameRows[1]);
    const bool accepted=run.submitted && changed && (owned || inTake);
    const bool intact=!run.submitted && same && history && old.token==h.token;
    const bool observation=observeOnly && inspected && intact && run.released && run.ledger.balanced() && !run.why;
    if (run.submitted) {
        ++ws.editsSubmitted;
        const bool ownChange=accepted && owned && except && !inTake;
        fold16::confirmSubmit222(old,h,label,ownChange);
        if (ownChange) noteOwned(h);
    }
    wuse();
    fprintf(f,"\"ok\":%s,\"submitted\":%s,\"executed\":%s,\"project_touched\":%s,"
              "\"part_ref\":\"%llx\",\"project_root\":\"%llx\",\"note_id\":\"%llx\","
              "\"effect_verified\":%s,\"stream_empty\":%s,\"history_ownership\":%s,"
              "\"history_entry_is_ours\":%s,\"one_host_undo_step\":%s,"
              "\"expression_before_after_match_except_collection\":%s,\"changed_count\":%s,",
            jb(accepted || observation),jb(run.submitted),jb(run.submitted),run.submitted?"true":intact?"false":"null",
            static_cast<unsigned long long>(e.part),static_cast<unsigned long long>(e.root),
            static_cast<unsigned long long>(requestedNote),jb(changed),changed?"true":"null",
            jb(owned),jb(owned),jb(oneStep),read?jb(except):"null",changed?"1":same?"0":"null");
    if (changed)
        fprintf(f,"\"provider_id\":\"%llx\",\"stream_id\":\"%llx\",",
                static_cast<unsigned long long>(sc.provider),static_cast<unsigned long long>(sc.stream));
    fprintf(f,"\"expression_commands\":{\"observation_only\":%s,\"factory_result\":%s,"
              "\"macro_refs\":%u,\"set_flags\":%u,\"insert_flags\":%u,\"observed\":%s,"
              "\"unchanged\":%s,\"transferred\":%s,\"queued\":%s,\"matched\":%s},"
              "\"host_calls_this_request\":%llu,\"aggregate_released\":%s",
            jb(observeOnly),jb(sc.made),sc.macroRefs,static_cast<unsigned>(sc.setFlags),
            static_cast<unsigned>(sc.insertFlags),jb(sc.observed),jb(sc.unchanged),jb(sc.transferred),
            jb(sc.queued),jb(observation || (accepted && except)),state.hostCalls-callsBefore,jb(run.released));
    if (intact) fputs(",\"nothing_reached_the_history\":true,\"outcome\":\"not_submitted\"",f);
    if (inTake && run.submitted) takeReply(f,changed,same);
    if (read && !except) fputs(",\"other_changes\":\"other_midi_content_changed\"",f);
    if (!accepted && !observation) {
        fputs(",\"error\":",f);
        js(f,run.why?run.why:!read?"expression_initialization_after_not_read":
             !changed?"expression_stream_attachment_not_confirmed":"expression_history_owner_unconfirmed");
        if (!intact) fputs(",\"result_unknown\":true,\"automatic_retry_allowed\":false",f);
    }
    fputc(',',f); emitLedger(f); fputc(',',f); emitLevelMembers(f); fputc('}',f);
}
static void apply(FILE* f,const char* op) {
    if (!editsConfirmed()) return refuseWrite(f,host16_write_confirm::kEditUnconfirmedReason);
    if (!needLevel(f,4)) return;
    static EditReq e;
    if (const char* why=parse(argsOf(op),e)) return refuseWrite(f,why);
    if (const char* why=hostCallRefusal()) return refuseWrite(f,why);
    gateLogReset();
    static Registry g; static History h; static TransportMemory t;
    if (!guardedRegistry(g) || g.activeRoot!=e.root) return refuseWrite(f,"expected_root_is_not_the_active_project");
    if (!guardedTransportMemory(t,e.root)) return refuseWrite(f,"transport_memory_unavailable");
    tbr::resetTimeBase();
    for (auto& rows:frameRows) rows.restart();
    mr::midiRows().restart(); mr::restartCohorts();
    if (!guardedPart(frames[0],frameRows[0],e.part,g,true,true)) return refuseWrite(f,frames[0].error);
    if (!guardedHistory(h,e.root) || !h.countsComplete) return wbusy(f,"project_history_unavailable");
    if (const char* busy=userBusy(&t,&h,Take::Serve)) return wbusy(f,busy);
    if (const char* gate=editGateRefusal()) return refuseWrite(f,gate,gateResolver(gate));
    if (!blank(frames[0],frameRows[0]))
        return refuseWrite(f,"expression_initialize_needs_note_without_storage");
    if (ws.receiptSerial==~0ull) return refuseWrite(f,"receipt_serial_exhausted");
    e.expectedHistory=h.token;
    e.expectedPart=frames[0].token;
    // The list may have acquired new shared peers. The aggregate is bound
    // to this exact Part and owner data, as in follow-the-current-links.
    e.expectedTarget=mr::targetToken(frames[0].binding,frames[0].clock,frames[0].content);
    wchar_t label[96]={};
    wc::label(label,96,GetCurrentProcessId(),++ws.receiptSerial,e.count);
    const auto callsBefore=state.hostCalls;
    auto body=[&] {
        NativeRegionCacheScope regions;
        stageAndSubmit(e,frames[0],label,e.root,false,false,t,&h,stage);
    };
    if (!H16_GUARD(body,"host16_note_expression_initialize")) {
        state.hostFault=true; latch("w4_expression","read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        fprintf(f,"\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"submitted\":%s,"
                  "\"result_unknown\":true,\"automatic_retry_allowed\":false,\"project_touched\":null,",jb(run.submitted));
        emitLedger(f); fputc('}',f); return;
    }
    if (!run.ledger.balanced()) keptObject("w4_expression","edit_object_ledger_unbalanced");
    report(f,e,h,label,t.recording.value,callsBefore);
}
} // namespace ne275
