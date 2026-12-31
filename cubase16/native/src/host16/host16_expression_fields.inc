// 16.0.5. Existing change events only. No delete/recreate and no selection.
namespace ne274 {
using ne269::items;
using ne269::path;
using ne269::sameValue;
using ne269::evidence;
struct Goal {
    double old=0;
    ne270::Add mapped;
    bool time=false, move=false, set=false, mappedOk=false;
};
static host16_rows::Table<Goal> goals;
static size_t moveCalls274=0;
static bool noChange274=false;
static bool requestedTime(size_t i) { return goals[i].time; }
static bool parseField(const char* s,size_t n,ne269::Item& it,Goal& g) {
    g=Goal{}; it=ne269::Item{};
    const char* end=s+n; const char* tok[7]{}; size_t len[7]{};
    for (unsigned i=0;i<7;++i) {
        tok[i]=s;
        while (s<end && *s!=',') ++s;
        len[i]=size_t(s-tok[i]);
        if (!len[i] || ((s==end)!=(i==6))) return false;
        if (s<end) ++s;
    }
    uint64_t a=0,b=0; long long id=0;
    if (!wc::parseHex64(tok[0],len[0],a) || !a || !wc::parseHex64(tok[1],len[1],b) || !b ||
        !wc::parseInt(tok[2],len[2],0,UINT32_MAX,id) || !ne270::bits(tok[3],len[3],it.expected) ||
        !ne269::unit(it.expected) || !ne270::bits(tok[4],len[4],g.old)) return false;
    it.note=static_cast<uintptr_t>(a); it.point=static_cast<uintptr_t>(b);
    it.parameter=static_cast<uint32_t>(id);
    it.value=it.expected;
    if (!(len[5]==1 && *tok[5]=='-')) {
        if (!ne270::bits(tok[5],len[5],it.value) || !ne269::unit(it.value)) return false;
        g.set=!sameValue(it.value,it.expected);
    }
    g.time=!(len[6]==1 && *tok[6]=='-');
    if (g.time && !ne270::bits(tok[6],len[6],g.mapped.tick)) return false;
    return g.set || g.time;
}
static const char* parse(const char* args,EditReq& e) {
    static const char* const keys[]={"part","expected_root","fields"};
    static wc::IdIndex seen274;
    seen274.clear(); items.restart(); goals.restart(); e={}; moveCalls274=0; noChange274=false;
    if (!args || !wc::onlyKeys(args,keys,3)) return "unknown_note_expression_field_section";
    uint64_t part=0,root=0;
    if (!argHex(args,"part",part) || !part || !argHex(args,"expected_root",root) || !root)
        return "expected_root_and_part_id_required";
    e.part=static_cast<uintptr_t>(part); e.root=static_cast<uintptr_t>(root);
    const char* s=nullptr; size_t n=0; int occurrences=0;
    if (!wc::sectionValue(args,"fields",s,n,occurrences) || occurrences!=1 || !n || s[n-1]==';')
        return "note_expression_fields_required";
    const auto* end=s+n;
    while (s<end) {
        const auto* tok=s;
        while (s<end && *s!=';') ++s;
        if (!items.room(e.count+1) || !goals.room(e.count+1)) return host16_rows::kNoMemory;
        auto& row=items[e.count];
        if (!parseField(tok,size_t(s-tok),row,goals[e.count])) return "invalid_note_expression_field_row";
        if (seen274.at(row.point)>=0) return "duplicate_note_expression_point";
        if (!seen274.add(row.point,static_cast<unsigned>(e.count))) return host16_rows::kNoMemory;
        ++e.count;
        if (s<end) ++s;
    }
    return nullptr;
}
static bool prepare(const PartFrame& pf,mr::Rows& rows,size_t count,const char*& why) {
    if (!ne269::capture(pf,rows,items,count,false,why,requestedTime)) return false;
    for (size_t i=0;i<count;++i)
        if (!sameValue(path(i,false).position,goals[i].old))
            return ne269::fail269(why,"expression_target_position_changed");
    return true;
}
// A real stream context, never the Part's project clock as the leaf's clock.
struct Hold {
    const MidiBoundary& b;
    const ne201::Path& p;
    ProofRef note{ProbeKind::Context},stream{ProbeKind::Context};
    bool current() const {
        if (!b.current()) return false;
        if (!ne269::attached(p,b.part) ||
            (note.held && !ne201::bound(note.p,p.note,p.top)) ||
            (stream.held && !ne201::bound(stream.p,p.stream,p.nested)))
            return b.refuse("expression_point_or_time_context_changed");
        return true;
    }
};
static bool moveOne(const MidiBoundary& b,size_t i) {
    const auto& p=path(i,false);
    auto& g=goals[i];
    Hold h{b,p};
    ProofRef parent{ProbeKind::Context,b.context,true};
    static CallObs moveObs274; rc::resetInPlace(moveObs274);
    auto send=[&]() {
        if (!h.current() || !ne201::child(h.note,parent,p.note,parent.p,moveObs274) || !h.current() ||
            !ne201::child(h.stream,h.note,p.stream,parent.p,moveObs274) || !h.current()) return false;
        if (!ne270::mapTimes(h,&g.mapped,1,&p,false,i)) return false;
        g.mappedOk=true;
        g.move=!sameValue(g.old,g.mapped.native);
        if (!g.move) return h.current();
        run.insideRow=true;
        // Same generic setStart and mode-zero PProjectEdit as note/CC moves.
        if (!h.current() || !callTime(p.point,"d.ne.setStart",reinterpret_cast<void*>(h.stream.p),
                    g.mapped.sec,reinterpret_cast<void*>(b.aggregate))) return false;
        ++moveCalls274;
        return h.current();
    };
    const bool ok=send();
    dropProbe(h.stream,moveObs274); dropProbe(h.note,moveObs274); run.calls+=moveObs274.started;
    return ok && !run.why && moveObs274.nRelease==2 && b.current();
}
static bool planned(const MidiBoundary& b,size_t count) {
    namespace m=host16_part_stretch;
    uintptr_t macro=0,x=0,node=0,tail=0,last=0;
    uint16_t policy=0; int32_t n=0;
    if (!modeIsZero(b.aggregate) || !rdv(b.aggregate+wf::kAggMacro,macro) || !macro ||
        !rdv(macro,x) || x!=state.base+m::kMacroVt ||
        !rdv(macro+0x10,x) || x!=state.base+m::kMacroVt16) return b.refuse("expression_macro_missing");
    const uintptr_t list=macro+m::kMacroList;
    if (!rdv(list,x) || x!=state.base+m::kMacroListVt ||
        !rdv(list+m::kListCount,n) || !rdv(list+0x14,policy) ||
        !rdv(list+m::kListHead,node) || !rdv(list+m::kListTail,tail))
        return b.refuse("expression_command_list_unreadable");
    evidence.count=n; evidence.policy=policy;
    if (n<=0 || size_t(n)!=size_t(evidence.setCalls)+moveCalls274 || policy!=1)
        return b.refuse("expression_field_queue_count_or_policy_differs");
    size_t visited=0;
    for (unsigned pass=0;pass<2;++pass) for (size_t i=0;i<count;++i) {
        const auto& g=goals[i];
        if (!(pass ? g.move : g.set)) continue;
        const auto& p=path(i,false);
        run.failedRow=static_cast<unsigned>(i); run.insideRow=true;
        uintptr_t cmd=0,leaf=0,owner=0;
        uint16_t flags=0; int32_t kind=0; double value=0;
        if (!node || ++visited>size_t(n) || !rdv(node+m::kNodeItem,cmd) || !cmd ||
            !wgate(cmd,pass ? "d.cmd.moveInside.do" : "d.cmd.value.do",false) ||
            !rdv(cmd+0x20,flags) || !rdv(cmd+0x28,leaf) || !rdv(cmd+0x30,owner))
            return b.refuse("expression_field_command_unverified");
        evidence.command=true; evidence.flags=flags;
        if (flags!=1 || leaf!=p.point-32 || owner!=p.nested || !ne269::attached(p,b.part))
            return b.refuse("expression_field_command_owner_changed");
        if (pass) {
            if (!rdv(cmd+0x38,value) || !sameValue(value,g.mapped.native))
                return b.refuse("expression_move_command_local_time_differs");
        } else {
            if (!rdv(cmd+0x38,kind) || !rdv(cmd+0x40,value) || kind!=6 || !sameValue(value,items[i].value))
                return b.refuse("expression_field_value_command_differs");
            evidence.kind=kind;
        }
        last=node;
        if (!rdv(node+m::kNodeNext,node)) return b.refuse("expression_command_next_unreadable");
        run.insideRow=false;
    }
    evidence.plan=!node && last==tail && visited==size_t(n);
    return evidence.plan || b.refuse("expression_command_tail_mismatch");
}
static bool atPositions(size_t count,bool original) {
    for (size_t k=0;k<count;++k) {
        const auto& g=goals[k];
        if (!original && g.time && !g.mappedOk) return false;
        if (!sameValue(path(k,true).position,(original || !g.time)?g.old:g.mapped.native)) return false;
    }
    return true;
}
static bool stage(const MidiBoundary& b,size_t count,bool final) {
    if (final) {
        if (!planned(b,count)) return false;
        const char* why=nullptr;
        if (!ne269::capture(b.part,frameRows[0],items,count,true,why,requestedTime) ||
            !ne269::sameExceptValues(why) || !atPositions(count,true))
            return b.refuse(why?why:"expression_changed_while_staging");
        for (size_t k=0;k<count;++k)
            if (!sameValue(path(k,true).value,items[k].expected)) return b.refuse("expression_changed_while_staging");
        return true;
    }
    uintptr_t initial=1;
    if (!rdv(b.aggregate+wf::kAggMacro,initial) || initial)
        return b.refuse("expression_aggregate_not_empty");
    for (unsigned pass=0;pass<2;++pass) for (size_t i=0;i<count;++i) {
        auto& g=goals[i];
        if (!(pass ? g.time : g.set)) continue;
        run.failedRow=static_cast<unsigned>(i); run.insideRow=true;
        if (!(pass ? moveOne(b,i) : ne269::one(b,items[i],path(i,false)))) {
            run.insideRow=true;
            if (!run.why) run.why="expression_point_or_context_unavailable";
            return false;
        }
        if (!pass || !g.set) ++run.rowsStaged;
        run.insideRow=false;
    }
    if (!evidence.setCalls && !moveCalls274) {
        noChange274=!run.why && b.current() && rdv(b.aggregate+wf::kAggMacro,initial) && !initial;
        return false;  // release without Submit, no native history entry
    }
    return true;
}
static void report(FILE* f,const EditReq& e,const History& old,const wchar_t* label,
                   bool wasRecording,unsigned long long callsBefore) {
    static Registry live;
    static History h;
    const char* why=nullptr;
    const bool project=!state.hostFault && guardedRegistry(live) && live.activeRoot==e.root;
    const bool history=project && guardedHistory(h,e.root);
    const bool oneStep=history && oneNewStep(old,h);
    const bool owned=oneStep && fullLabel(h.top) && sameLabel(h.top,label);
    const bool inTake=history && wasRecording && h.busy;
    const bool read=project && guardedPart(frames[1],frameRows[1],e.part,live,true,true) &&
                    frames[0].data==frames[1].data &&
                    ne269::capture(frames[1],frameRows[1],items,e.count,true,why,requestedTime);
    const bool except=read && ne269::sameExceptValues(why) && ne269::surrounding(frames[0],frames[1]);
    const bool changed=read && ne269::valuesMatch(e,false) && atPositions(e.count,false);
    const bool same=read && ne269::valuesMatch(e,true) && atPositions(e.count,true);
    const bool accepted=run.submitted && changed && (owned || inTake);
    const bool intact=!run.submitted && same && except && history && old.token==h.token;
    const bool equal=noChange274 && intact && changed && !run.why;
    const bool ownChange=accepted && owned && except && !inTake;
    fold16::confirmSubmit222(old,h,label,ownChange);
    if (ownChange) noteOwned(h);
    if (run.submitted) ++ws.editsSubmitted;
    wuse();
    fprintf(f,"\"ok\":%s,\"submitted\":%s,\"executed\":%s,\"project_touched\":%s,"
              "\"part_ref\":\"%llx\",\"project_root\":\"%llx\",\"effect_verified\":%s,"
              "\"history_ownership\":%s,\"history_entry_is_ours\":%s,\"one_host_undo_step\":%s,"
              "\"expression_before_after_match_except_fields\":%s,\"changed_count\":",
            jb(accepted || equal),jb(run.submitted),jb(run.submitted),run.submitted?"true":intact?"false":"null",
            static_cast<unsigned long long>(e.part),static_cast<unsigned long long>(e.root),jb(changed && run.submitted),
            jb(owned),jb(owned),jb(oneStep),read?jb(except):"null");
    if (read) {
        auto altered=[](size_t k) {
            return !sameValue(items[k].expected,path(k,true).value) ||
                   !sameValue(goals[k].old,path(k,true).position);
        };
        size_t count=0;
        for (size_t k=0;k<e.count;++k) if (altered(k)) ++count;
        fprintf(f,"%zu,\"other_expression_notes_incomplete\":%u,\"fields\":[",count,ne269::partialNotes(true));
        for (size_t i=0;i<e.count;++i) {
            const auto& p=path(i,true);
            const auto& g=goals[i];
            if (i) fputc(',',f);
            fprintf(f,"{\"note_id\":\"%llx\",\"event_id\":\"%llx\",\"stream_id\":\"%llx\","
                      "\"parameter_id\":%u,\"normalized_value\":%.17g,\"stored_native_position\":%.17g,"
                      "\"changed\":%s",static_cast<unsigned long long>(p.note),static_cast<unsigned long long>(p.point),
                    static_cast<unsigned long long>(p.stream),p.parameter,p.value,p.position,jb(altered(i)));
            if (g.time && g.mappedOk && sameValue(g.mapped.native,p.position))
                fprintf(f,",\"requested_project_tick\":%.17g,\"project_tick_from_stream_mapping\":%.17g",
                        g.mapped.tick,g.mapped.actualTick);
            fputc('}',f);
        }
        fputc(']',f);
    } else fputs("null,\"fields\":null",f);
    if (inTake && run.submitted) takeReply(f,changed,same);
    if (read && !except) { fputs(",\"other_changes\":",f); js(f,why?why:"other_midi_content_changed"); }
    if (equal) fputs(",\"already_at_target\":true,\"nothing_reached_the_history\":true",f);
    if (!accepted && !equal) {
        fputs(",\"error\":",f);
        js(f,run.why?run.why:why?why:!read?"expression_after_not_read":
             !changed?"expression_fields_did_not_match":"expression_history_owner_unconfirmed");
        if (run.insideRow) fprintf(f,",\"failed_row\":%u",run.failedRow);
        if (intact) fputs(",\"nothing_reached_the_history\":true,\"outcome\":\"not_submitted\"",f);
        else fputs(",\"result_unknown\":true,\"automatic_retry_allowed\":false",f);
    }
    fprintf(f,",\"expression_commands\":{\"move_calls\":%zu,\"get_calls\":%u,\"set_calls\":%u,\"observed\":%s,"
              "\"count\":%d,\"flags\":%d,\"field\":%d,\"list_policy\":%d,\"matched\":%s},"
              "\"host_calls_this_request\":%llu,\"aggregate_released\":%s,",
              moveCalls274,evidence.getCalls,evidence.setCalls,jb(evidence.command),evidence.count,evidence.flags,
              evidence.kind,evidence.policy,jb(evidence.plan),state.hostCalls-callsBefore,jb(run.released));
    emitLedger(f); fputc(',',f); emitLevelMembers(f); fputc('}',f);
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
    const char* issue=nullptr;
    if (!prepare(frames[0],frameRows[0],e.count,issue))
        return refuseWrite(f,issue ? issue : "note_expression_point_not_found");
    if (ws.receiptSerial==~0ull) return refuseWrite(f,"receipt_serial_exhausted");
    e.expectedHistory=h.token;
    e.expectedPart=frames[0].token;
    // The list may have acquired new shared peers. The aggregate is bound
    // to this exact Part and owner data, as in follow-the-current-links.
    e.expectedTarget=mr::targetToken(frames[0].binding,frames[0].clock,frames[0].content);
    evidence={};
    wchar_t label[96]={};
    wc::label(label,96,GetCurrentProcessId(),++ws.receiptSerial,e.count);
    const auto callsBefore=state.hostCalls;
    auto body=[&] {
        NativeRegionCacheScope regions;
        stageAndSubmit(e,frames[0],label,e.root,false,false,t,&h,stage);
    };
    if (!H16_GUARD(body,"host16_note_expression_fields")) {
        state.hostFault=true; latch("w4_expression","read_chain_guarded_fault_during_host_call"); wdrop("host_fault");
        fprintf(f,"\"ok\":false,\"error\":\"read_chain_guarded_fault_during_host_call\",\"submitted\":%s,"
                  "\"result_unknown\":true,\"automatic_retry_allowed\":false,\"project_touched\":null,",jb(run.submitted));
        emitLedger(f); fputc('}',f); return;
    }
    if (!run.ledger.balanced()) keptObject("w4_expression","edit_object_ledger_unbalanced");
    report(f,e,h,label,t.recording.value,callsBefore);
}
} // namespace ne274
