// Included after PP1 state reads. Instruments, stand-in controllers, slot
// replacement, and general host calls are out of scope.
// The one host call below is R20-F F.handler2.dirty, on this effect only.
namespace pp {
namespace fxfile {
namespace ips=instrument_preset_state;
namespace abi=host16_preset;
namespace lc=host16_plugin_load_core;
using Text=std::string_view;
using Session=sdkval::Session;
using Capture=preset::Capture;
constexpr char prepareOp[]="inspect_insert_preset_targets";
constexpr char applyOp[]="apply_insert_preset";
static constexpr calls::CallTarget notifyTarget={
    "F.handler2.dirty",calls::Role::Call,".?AVVstCtrlInternalEffect@Steinberg@@",1160,0x437db18,3,
    0x2079ee0,"10:0a2b0b0e1e4dbb78de7a45ef007045cf2378865bbed306c826c3aa6e2399db1b",0x2079ee0,39,0xa91ab321d221c856ull,
    host16::Confidence::High,true,nullptr,0x2c189a0,"R20-F-handler2"};
static_assert(pl::facts::handler2Vt==0x437db18,"handler2 observation changed");
// The same body on the strip EQ, whose view at +488h has its own table (r20-map xmap/vt_map.json, VstCtrlEQ @1160). The gate checks both on the live object.
static constexpr calls::CallTarget eqNotifyTarget={
    "F.handler2.eq.dirty",calls::Role::Call,".?AVVstCtrlEQ@Steinberg@@",1160,0x4541b90,3,
    0x2079ee0,"10:0a2b0b0e1e4dbb78de7a45ef007045cf2378865bbed306c826c3aa6e2399db1b",0x2079ee0,39,0xa91ab321d221c856ull,
    host16::Confidence::High,true,nullptr,0x2c189a0,"R20-F-handler2"};
struct File {
    std::wstring path;
    std::string sha;
    ips::Preset data;
    HANDLE handle=INVALID_HANDLE_VALUE;
    File()=default;
    File(const File&)=delete;
    File& operator=(const File&)=delete;
    ~File(){if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle);}
    static bool local(const std::wstring& p) {
        if (p.size()<14 || p.size()>32760 || p[1]!=L':' || p[2]!=L'\\' ||
            !((p[0]>=L'A' && p[0]<=L'Z') || (p[0]>=L'a' && p[0]<=L'z')) ||
            _wcsicmp(p.c_str()+p.size()-10,L".vstpreset")) return false;
        size_t begin=3;
        for (size_t i=3;i<=p.size();i++) {
            if (i==p.size() || p[i]==L'\\') {
                if (i==begin || p[i-1]==L'.' || p[i-1]==L' ') return false;
                auto item=p.substr(begin,i-begin);
                item.resize((std::min)(item.size(),item.find(L'.')));
                while (!item.empty() && item.back()==L' ') item.pop_back();
                for (wchar_t& c:item) if (c>=L'a' && c<=L'z') c-=L'a'-L'A';
                if (item==L"CON" || item==L"NUL" || item==L"PRN" || item==L"AUX" ||
                    item==L"CONIN$" || item==L"CONOUT$" ||
                    (item.size()==4 && (!item.compare(0,3,L"COM") || !item.compare(0,3,L"LPT")) &&
                     ((item[3]>=L'0' && item[3]<=L'9') || item[3]==0xb9 || item[3]==0xb2 || item[3]==0xb3))) return false;
                begin=i+1;
            } else if (p[i]<32 || wcschr(L"/:*?\"<>|",p[i])) return false;
        }
        return true;
    }
    bool parse(Text hex,Text digest) {
        if (hex.empty() || hex.size()>32760*4 || hex.size()%4 || digest.size()!=64 ||
            digest.find_first_not_of("0123456789abcdef")!=Text::npos) return false;
        sha.assign(digest);
        for (size_t i=0;i<hex.size();i+=4) {
            int a=lc::ClassID::digit(hex[i]), b=lc::ClassID::digit(hex[i+1]);
            int c=lc::ClassID::digit(hex[i+2]), d=lc::ClassID::digit(hex[i+3]);
            if (a<0 || b<0 || c<0 || d<0) return false;
            path.push_back(wchar_t((a<<4)|b|(c<<12)|(d<<8)));
        }
        return local(path);
    }
    // Lock both explicit inputs through readback. No output or implicit path lookup.
    const char* read(const std::string& cid) {
        const UINT drive=GetDriveTypeW(path.substr(0,3).c_str());
        if (drive!=DRIVE_FIXED && drive!=DRIVE_REMOVABLE && drive!=DRIVE_RAMDISK)
            return "preset_path_requires_local_disk";
        for (size_t i=path.find(L'\\',3);i!=path.npos;i=path.find(L'\\',i+1)) {
            const DWORD a=GetFileAttributesW(path.substr(0,i).c_str());
            if (a==INVALID_FILE_ATTRIBUTES || !(a&FILE_ATTRIBUTE_DIRECTORY) ||
                (a&FILE_ATTRIBUTE_REPARSE_POINT)) return "preset_directory_unavailable_or_link";
        }
        handle=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        if (handle==INVALID_HANDLE_VALUE || GetFileType(handle)!=FILE_TYPE_DISK ||
            !GetFileInformationByHandle(handle,&info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE)) ||
            info.nFileSizeHigh || info.nFileSizeLow<48 || info.nFileSizeLow>64u*1024u*1024u)
            return "bounded_local_vstpreset_file_not_available";
        ips::Bytes bytes(info.nFileSizeLow);
        DWORD got=0;char observed[65]{};
        if (!ReadFile(handle,bytes.data(),info.nFileSizeLow,&got,nullptr) || got!=info.nFileSizeLow ||
            !abi::digest(bytes,observed) || sha!=observed) return "preset_requested_file_changed";
        std::string why;
        if (!ips::parseContainer(bytes,data,why) || !data.hasComp || data.comp.empty())
            return "invalid_or_empty_vstpreset_component";
        if (data.processorFuid!=cid) return "preset_processor_class_id_changed";
        return nullptr;
    }
};
struct Request {
    pv::Query q{};
    File source,archive;
    std::string body,cid;
    uint64_t nonce=0;
    const char* parse(const char* op,bool apply) {
        const char* prefix=apply?applyOp:prepareOp;
        const size_t n=strlen(prefix);
        if (!op || strncmp(op,prefix,n) || op[n]!=':' || strlen(op)>=bridge_ceiling::kWireBytes ||
            strlen(op)>300000) return "invalid_insert_preset_wire";
        Text raw=op+n+1;
        const auto offset=raw.find(":cid=");
        if (raw.empty() || raw.back()==':' || offset==Text::npos) return "insert_preset_identity_required";
        const auto target=std::string(raw.substr(0,offset));
        if (const char* why=pv::parse(target.c_str(),q.wire,true)) return why;
        const auto& w=q.wire;
        if ((w.section!="Inserts" && w.section!="Strips" && w.section!="Modulators") || w.child!=0 || w.offset || w.limitSeen || w.listSeen ||
            !w.guard.node || !w.guard.controller || !w.guard.root) return "insert_preset_exact_live_instance_required";
        if (const char* why=pv::target(q)) return why;
        if (::host16_slot_kind::parametersClosed(q.slot,true)) return ::host16_slot_kind::kModulatorParametersClosed;
        Text fields=raw.substr(offset+1),c,path,sha,backup,prior;
        using p0_insert_preset::consume;
        lc::ClassID id;
        if (!consume(fields,"cid=",c) || !id.parse(c) ||
            !consume(fields,"path_hex=",path) || !consume(fields,"file_sha256=",sha) ||
            !consume(fields,"archive_hex=",backup) || !consume(fields,"archive_sha256=",prior) ||
            !source.parse(path,sha) || !archive.parse(backup,prior)) return "invalid_insert_preset_file_or_class_fields";
        char formal[33]{};id.print(formal);cid=formal;
        if (!_wcsicmp(source.path.c_str(),archive.path.c_str())) return "distinct_preset_archive_required";
        if (apply) {
            Text value;
            if (!consume(fields,"ticket=",value) || value.size()!=16 ||
                value.find_first_not_of("0123456789abcdef")!=Text::npos ||
                !lc::number(value,nonce,16) || !nonce) return "invalid_insert_preset_ticket";
            raw=raw.substr(0,raw.rfind(":ticket="));
        }
        if (!fields.empty()) return "unexpected_insert_preset_field";
        body.assign(raw);
        return nullptr;
    }
};

// An independent, ephemeral ticket. It never issues, consumes or approves a
// probe-level nonce, a parameter-level report or any other write operation.
struct Ticket {
    std::string body;
    Node node{};
    TransportMemory transport{};
    wr::History history{};
    uint64_t nonce=0,epoch=0,pluginDrops=0,writeDrops=0,readDrops=0;
    bool issued=false;
    const char* live(const Request& r,bool checkTicket=true) const {
        pcheck();
        if (ps.level!=2 || ps.faulted || !wr::granted(1) || !wr::ws.stepHistory ||
            state.latched || state.hostFault || state.processLatched || hostCallRefusal())
            return "insert_preset_pp2_and_verified_history_required";
        const auto& q=r.q;
        if (const char* why=pv::guard(q,GetCurrentProcessId(),mx::handlesRoot,mx::epoch)) return why;
        if (!currentRoot(q.wire.guard.root)) return plugin_target_guard::projectChanged;
        if (checkTicket && (epoch!=state.scopeEpoch || pluginDrops!=ps.drops || writeDrops!=wr::ws.w1Drops ||
            readDrops!=state.drops)) return "insert_preset_ticket_expired_or_scope_changed";
        return nullptr;
    }
    const char* pin(const Request& r,Node& fresh) const {
        const auto& q=r.q;
        bool pinned=false;
        const char* why=nullptr;
        auto resolve=[&] {
            NativeRegionCacheScope regions;
            if (!resolveNode(q.serial,q.slot,fresh)) {why=fresh.why ? fresh.why : "plugin_target_instance_changed";return;}
            if (!(fresh.thirdParty || ownController) || fresh.node!=q.wire.guard.node || fresh.controller!=q.wire.guard.controller ||
                (node.node && !sameNode(fresh,node))) {why=plugin_target_guard::instanceChanged;return;}
            if (!gateNode(fresh,true)) {why="plugin_call_gate_refused";return;}
            lc::Binding b{}; b.channel=fresh.channel;
            if ((why=fresh.eq?pl::strip::eqBinding(fresh.channel,fresh.slot,fresh.node,fresh.controller,fresh.wrapper,b):pl::insertBinding(fresh.channel,q.slot,b))) return;
            // Recheck the actual slot role here too. The slot number by itself is not a binding.
            if (::host16_slot_kind::isModulator(q.slot) && !::host16_slot_kind::modulator(b.mode,b.category)) {
                why="modulator_preset_slot_role_changed";return;
            }
            if (!b.occupied() || b.node!=fresh.node || b.slot!=fresh.slot || b.controller!=fresh.controller ||
                b.controllerWrapper!=fresh.wrapper || !b.hasCid || !b.editRestrictionKnown || b.editRestricted) {
                why="insert_preset_occupied_editable_slot_required";return;
            }
            char cid[33]{};b.cid.print(cid);
            if (r.cid!=cid) {why="insert_preset_plugin_class_changed";return;}
            const uintptr_t object=fresh.node+0x488;
            const auto& target=fresh.eq?eqNotifyTarget:notifyTarget;
            ++gateLog.checked;
            if (objectAddressOk(object)) {
                const auto g=cg::check(state.report.image,state.base,object,&target,true,Reader{});
                pinned=g.ok;
                if (!pinned && !gateLog.id) {gateLog.id=target.id;gateLog.object=object;gateLog.why=g.why;}
            }
            if (!pinned) why="insert_preset_dirty_handler_gate_refused";
        };
        if (!H16_GUARD(resolve,"host16_insert_preset_instance")) return "read_chain_guarded_read_fault";
        if (fresh.mismatch || (why && !strcmp(why,"plugin_call_gate_refused"))) {
            latch("plugin_param",why?why:"plugin_identity_mismatch");pdrop("plugin_call_gate_refused");
        }
        // A failure of this additional, non-shared row cannot authorize any
        // write and does not invalidate unrelated PP2 parameter operations.
        return why ? why : pinned ? nullptr : "insert_preset_identity_incomplete";
    }
    const char* current(const Request& r) const {
        if (const char* why=live(r)) return why;
        static wr::History now;
        if (!wr::beforeEditSubmit(1,transport,history,now,wr::Take::Refuse))   // 15 p0_insert_preset_native.inc:207-208
            return "insert_preset_transport_history_or_user_changed";
        Node fresh;
        return pin(r,fresh);
    }
    // The start of one request, 15 Session::open (p0_insert_preset_native.inc:177-200). A save, another edit or a window
    // click between prepare and apply is no reason: node, class and the archived state are compared again.
    const char* renew(const Request& r) {
        if (const char* why=live(r,false)) return why;
        const auto root=r.q.wire.guard.root;
        epoch=state.scopeEpoch;pluginDrops=ps.drops;writeDrops=wr::ws.w1Drops;readDrops=state.drops;
        rc::resetInPlace(transport);rc::resetInPlace(history);
        if (!guardedTransportMemory(transport,root) || !wr::guardedHistory(history,root) ||
            wr::userBusy(&transport,&history,wr::Take::Refuse)) return "insert_preset_history_transport_unavailable_or_busy";   // 15 :194-195
        return nullptr;
    }
    const char* inspect(const Request& r) {
        if (const char* why=renew(r)) return why;
        Node fresh;
        if (const char* why=pin(r,fresh)) return why;
        node=fresh;
        if (const char* why=current(r)) return why;
        uintptr_t vt=0,qi=0;
        if (!sdkval::slotAddress(node.controller,pc::kQi,vt,qi)) return "controller_query_target_unverified";
        body=r.body;
        static uint64_t generation=0;
        LARGE_INTEGER ticks{}; QueryPerformanceCounter(&ticks);
        nonce=mix64(++generation^mix64(uint64_t(ticks.QuadPart))^mix64(uint64_t(GetCurrentProcessId())<<32)) |
              (1ull<<63);
        issued=true;
        return nullptr;
    }
};
static Ticket& activeTicket() { static Ticket value; return value; }
struct Call {
    bool invoked=false,returned=false;
    int32_t result=-1;
    void emit(FILE* f) const {
        fprintf(f,"{\"invoked\":%s,\"returned\":%s,\"result\":",jb(invoked),jb(returned));
        if (returned) fprintf(f,"%d",result); else fputs("null",f);
        fputc('}',f);
    }
};
static bool exact(const Capture& x,const ips::Preset& p,bool full) {
    return x.comp.available && x.comp.bytes==p.comp &&
        (p.hasCont?(x.cont.available && x.cont.bytes==p.cont):(!full || x.cont.unsupported));
}
struct Change {
    Request& r;
    const Ticket& proof;
    uint64_t id=0;
    Call component{},controllerComponent{},controller{},dirty{};
    bool componentOnly=false,ignoreNotImplemented=false,ready=false,unchanged=false;
    bool finalRead=false,afterStable=false,afterTarget=false,afterOriginal=false;
    bool journalOpened=false,journalFinal=false,refsReleased=false;
    Capture immediate{},after{};
    bool observedImmediate=false,sameAfterDirty=false;
    uintptr_t separate=0;   // the slot's own component, when the controller is another object
    FILE* journal=nullptr;
    ~Change(){if (journal) fclose(journal);}
    bool journalEntry(const char* phase,const char* why=nullptr) {
        if (!journal) {
            const wchar_t* path=pjournal();
            if (!path || _wfopen_s(&journal,path,L"ab") || !journal) return false;
        }
        const auto& q=r.q;
        if (fprintf(journal,"{\"request\":%llu,\"kind\":\"insert_plugin_preset_state\","
             "\"phase\":\"%s\",\"pid\":%lu,\"project_root\":\"%llx\",\"channel_epoch\":\"%llx\","
             "\"channel_serial\":%u,\"slot\":%d,\"node\":\"%llx\",\"controller\":\"%llx\","
             "\"class_id\":\"%s\",\"archive_sha256\":\"%s\",\"file_sha256\":\"%s\","
             "\"submitted\":%s,\"dirty_called\":%s,\"exact_target_observed\":%s,\"error\":",
             id,phase,GetCurrentProcessId(),proof.history.root,q.epoch,q.serial,q.slot,
             proof.node.node,proof.node.controller,r.cid.c_str(),r.archive.sha.c_str(),
             r.source.sha.c_str(),jb(component.invoked),jb(dirty.invoked),jb(afterTarget))<0) return false;
        js(journal,why);
        if (fputs("}\n",journal)<0 || ferror(journal)) return false;
        if (!mw::journalCommit(journal)) return false;
        journalOpened=true;
        return true;
    }
    const char* checkpoint(Session& s) const {
        if (pcalls.fault || s.failure) return "insert_preset_sdk_fault_no_replay";
        if (const char* why=s.checkpoint()) return why;
        if (separate && preset::slotComponent(proof.node)!=separate) return plugin_target_guard::instanceChanged;
        return proof.current(r);
    }
    const char* read(Session& s,Session& processor,Capture& c) const {
        if (const char* why=checkpoint(s)) return why;
        if (const char* why=c.comp.get(s,processor,true)) return why;
        if (!c.comp.available) return "insert_preset_processor_state_unavailable";
        if (const char* why=checkpoint(s)) return why;
        if (const char* why=c.cont.get(s,s,false)) return why;
        return checkpoint(s);
    }
    const char* observe(Session& s,Session& processor) {
        Capture b;
        if (const char* why=read(s,processor,after)) return why;
        if (const char* why=read(s,processor,b)) return why;
        finalRead=true;
        afterStable=after.comp==b.comp && after.cont==b.cont;
        sameAfterDirty=afterStable && observedImmediate && immediate.comp==after.comp && immediate.cont==after.cont;
        afterTarget=afterStable && exact(after,r.source.data,false);
        afterOriginal=afterStable && exact(after,r.archive.data,true);
        if (!afterStable) return "insert_preset_readback_unstable_no_replay";
        if (!sameAfterDirty) return "insert_preset_state_changed_during_notification_no_replay";
        // 15 p0_insert_preset_native.inc:584-590: setters accepted, but the plug-in kept its old state, which is not the file's.
        if (afterOriginal && !afterTarget) return "preset_accepted_but_serialized_effect_state_unchanged";
        return nullptr;   // otherwise afterTarget is reported: a plug-in may store the same sound in its own encoding
    }
    const char* submit(Session& s,Session& owner,unsigned index,Call& c,const ips::Bytes& bytes,
                       const char* method,const char* failed) {
        abi::Sink sink;
        int32_t written=-1;
        if (sink.stream->write(const_cast<unsigned char*>(bytes.data()),int32_t(bytes.size()),&written) ||
            size_t(written)!=bytes.size() || sink.stream->seek(0,0,nullptr))
            return "insert_preset_cannot_stage_input";
        if (const char* why=checkpoint(s)) return why;
        // checkpoint(s) above pins the instance, project and receipt. No UI or foreground access.
        using Fn=int32_t(*)(void*,void*);
        if (!owner.call<Fn>(index,method,[&](Fn fn,void* object){
            c.invoked=true;
            if (&c==&component) ++ps.writes;
            c.result=fn(object,sink.stream);
            c.returned=true;
        })) return owner.failure?owner.failure:"insert_preset_sdk_fault_no_replay";
        bool pristine=false;abi::Bytes retained;
        if (!sink.stream->take(retained,pristine) || retained!=bytes)
            return "insert_preset_stream_modified_retained_or_invalid";
        if (const char* why=checkpoint(s)) return why;
        if (&c==&controllerComponent && componentOnly && c.result==abi::notImplemented)
            ignoreNotImplemented=true;
        else if (c.result!=0) return failed;
        return nullptr;
    }
    const char* write(Session& s,Session& processor) {
        const auto& target=r.source.data;
        if (const char* why=submit(s,processor,12,component,target.comp,"IComponent::setState",
                                   "IComponent_setState_failed_no_replay")) return why;
        if (!journalEntry("controller_component_attempt")) return "insert_preset_journal_failed_no_replay";
        if (const char* why=submit(s,s,5,controllerComponent,target.comp,"IEditController::setComponentState",
                                   "IEditController_setComponentState_failed_no_replay")) return why;
        if (target.hasCont) {
            if (!journalEntry("controller_attempt")) return "insert_preset_journal_failed_no_replay";
            if (const char* why=submit(s,s,6,controller,target.cont,"IEditController::setState",
                                       "IEditController_setState_failed_no_replay")) return why;
        }
        return nullptr;
    }
    const char* notify(Session& s) {
        if (!journalEntry("notify_attempt")) return "insert_preset_journal_failed_no_replay";
        if (const char* why=checkpoint(s)) return why;
        using Fn=int32_t(*)(void*,uint8_t);
        auto invoke=[&] {
            ++state.hostCalls;++ps.hostCalls;
            dirty.invoked=true;
            const uintptr_t targetAddress=callAddress(state.base+notifyTarget.targetRva);
            dirty.result=reinterpret_cast<Fn>(targetAddress)(reinterpret_cast<void*>(proof.node.node+0x488),uint8_t(1));
            dirty.returned=true;
        };
        if (!H16_GUARD(invoke,"host16_insert_preset_dirty")) {
            state.hostFault=true;latch("plugin_param","read_chain_guarded_fault_during_host_call");pdrop("host_fault");
            return "insert_preset_dirty_host_fault_no_replay";
        }
        if (dirty.result!=0) return "insert_preset_dirty_notification_declined_no_replay";
        return checkpoint(s);
    }
    const char* perform(Session& s) {
        preset::Ref componentRef(s),slotRef(s),controllerId(s),componentId(s);
        if (const char* why=componentRef.query(s,abi::componentIid,"queryInterface(IComponent)",true)) return why;
        if (!componentRef.c.owned) {
            const uintptr_t part=preset::slotComponent(proof.node);
            if (!part) return "split_processor_not_accessible_via_verified_sdk";
            if (const char* why=preset::queryPart(s,part,slotRef,false)) return why;
            separate=part;
        }
        Session& processor=separate?slotRef.sdk:componentRef.sdk;
        if (const char* why=controllerId.query(s,abi::unknownIid,"controller.queryInterface(FUnknown)",false)) return why;
        if (!separate) {
            if (const char* why=componentId.query(processor,abi::unknownIid,"component.queryInterface(FUnknown)",false))
                return why;
            if (controllerId.c.ec!=componentId.c.ec) return "component_identity_does_not_match_controller";
        }
        // A controller QI can return a different interface pointer. Compare
        // COM identity with the bound source too, without owning the source.
        if (s.c.ec!=proof.node.controller) {
            Controller source{};
            source.ec=proof.node.controller;
            Session raw{s.q,s.start,source};
            preset::Ref sourceId(s);
            if (const char* why=sourceId.query(raw,abi::unknownIid,"source.queryInterface(FUnknown)",false))
                return why;
            if (sourceId.c.ec!=controllerId.c.ec) return "controller_identity_changed_during_query";
        }
        if (const char* why=checkpoint(s)) return why;
        // Public SDK signatures only: IComponent::setState, IEditController::
        // setComponentState, then optional setState. Pin the getters as well.
        if (!processor.bind(12) || !processor.bind(13) || !s.bind(5) || !s.bind(7) ||
            (r.source.data.hasCont && !s.bind(6))) return "insert_preset_sdk_methods_not_bound";
        {
            Capture a;
            if (const char* why=read(s,processor,a)) return why;
            if (!exact(a,r.archive.data,true)) return "insert_preset_before_archive_differs";
            componentOnly=a.cont.unsupported;
            if (componentOnly && r.source.data.hasCont) return "component_only_instance_cannot_apply_controller_chunk";
            unchanged=exact(a,r.source.data,false);
        }
        if (!unchanged && !journalEntry("component_attempt")) return "insert_preset_before_journal_unavailable";
        {
            // Re-read after the durable journal flush. No setter runs if the
            // supplied archive has ceased to be the exact live state.
            Capture b;
            if (const char* why=read(s,processor,b)) return why;
            if (!exact(b,r.archive.data,true)) return "insert_preset_before_changed_before_submit";
            ready=true;
            if (unchanged) {
                after=std::move(b);afterStable=afterTarget=afterOriginal=finalRead=true;
                return nullptr;
            }
        }
        const char* setter=write(s,processor);
        if (!component.invoked) return setter ? setter : "insert_preset_no_sdk_submission";
        // As on 15, a controller rejection can follow a real processor edit.
        // Preserve that error. Only notify on a known effect on our own instance.
        const char* first=read(s,processor,immediate);
        if (first) return setter?setter:first;
        {
            Capture second;
            if (const char* why=read(s,processor,second)) return setter?setter:why;
            if (!(immediate.comp==second.comp && immediate.cont==second.cont))
                return setter?setter:"insert_preset_immediate_state_unstable_no_replay";
        }
        observedImmediate=true;
        const char* notification=notify(s);
        const char* readback=observe(s,processor);
        return setter ? setter : notification ? notification : readback;
    }
    const char* run() {
        if (const char* why=proof.current(r)) return why;
        if (const char* why=r.archive.read(r.cid)) return why;
        if (const char* why=r.source.read(r.cid)) return why;
        if (const char* why=proof.current(r)) return why;
        uintptr_t vt=0,qi=0;
        if (!sdkval::slotAddress(proof.node.controller,pc::kQi,vt,qi)) return "controller_query_target_unverified";
        Controller c{};
        if (!acquire(proof.node,c)) return "controller_unavailable";
        Session s{r.q,proof.node,c};
        const char* why=nullptr;
        try {
            if (!s.begin()) why="controller_sdk_target_unverified";
            else if (!(why=checkpoint(s))) why=perform(s);
        } catch (...) { why="insert_preset_state_exception_no_replay"; }
        s.finish();
        refsReleased=c.released && !pcalls.fault && !s.failure;
        if (!refsReleased && !why) return "insert_preset_reference_or_sdk_error_no_replay";
        return why;
    }
    void reply(FILE* f,const char* why,bool current) const {
        const bool attempted=component.invoked;
        const bool success=!why && current && refsReleased && (unchanged ||
            (sameAfterDirty && dirty.returned && dirty.result==0 && journalFinal));
        const bool unknown=attempted && (!current || !finalRead || !afterStable || !refsReleased ||
            !journalFinal || (dirty.invoked && !sameAfterDirty));
        fprintf(f,"\"ok\":%s,\"operation\":\"%s\",\"read_only\":false,\"error\":",
                jb(success),applyOp); js(f,why?why:(success?nullptr:"insert_preset_not_confirmed"));
        emitSlot(f,r.q.serial,r.q.slot);emitNodeMembers(f,proof.node,false);
        emitVerification(f,proof.history.root,current);
        fprintf(f,",\"channel_epoch\":\"%llx\",\"section\":\"%s\",\"class_id\":\"%s\","
            "\"insert_slot_token\":\"%llx\",\"file_sha256\":\"%s\",\"archive_sha256\":\"%s\","
            "\"before_stable\":%s,\"state_receipt_id\":\"%llu\",\"write_attempted\":%s,"
            "\"setter_called\":%s,\"mutation_submitted\":%s,\"writes_performed\":%s,"
            "\"result_unknown\":%s,\"outcome\":\"%s\",\"already_at_target\":%s,"
            "\"component_only\":%s,\"component_sync_not_implemented_accepted\":%s,"
            "\"state_pair_stable\":%s,\"verified_target\":%s,\"audio_verified\":false,"
            "\"independent_read_required\":%s,\"retry_automatically\":false,"
            "\"host_calls_this_request\":%u,\"project_touched\":%s,\"project_saved\":false,"
            "\"native_undo_step_claimed\":false,\"journal_final\":%s,\"references_released\":%s",
            r.q.epoch,r.q.wire.section.c_str(),r.cid.c_str(),proof.node.slot,r.source.sha.c_str(),r.archive.sha.c_str(),jb(ready),id,
            jb(attempted),jb(attempted),jb(attempted),jb(attempted),jb(unknown),
            success?(attempted?"submitted_pending_independent_read":"unchanged"):
                unknown?"unknown":attempted?"submitted_incomplete":"not_submitted",
            jb(unchanged && ready),jb(componentOnly),jb(ignoreNotImplemented),jb(afterStable),jb(success),
            jb(attempted),dirty.invoked?1u:0u,jb(attempted),jb(journalFinal),jb(refsReleased));
        fprintf(f,",\"separate_component\":%s",jb(separate!=0));
        fputs(",\"steps\":{\"component\":",f);component.emit(f);
        fputs(",\"controller_component\":",f);controllerComponent.emit(f);
        fputs(",\"controller\":",f);controller.emit(f);
        fputs(",\"set_dirty\":",f);dirty.emit(f);fputc('}',f);
        fputs(",\"immediate\":",f);if (observedImmediate) immediate.emit(f,false);else fputs("null",f);
        fputs(",\"after\":",f);if (finalRead) after.emit(f,false);else fputs("null",f);
        fprintf(f,",\"matches_file\":%s,\"matches_archive\":%s,\"stable_through_notification\":%s",
            afterStable?jb(afterTarget):"null",afterStable?jb(afterOriginal):"null",
            dirty.invoked && finalRead?jb(sameAfterDirty):"null");
        emitCalls(f);fputc(',',f);emitPLevel(f);
        fputs(",\"host_verified_on_build\":false}",f);
    }
};
static void dispatch(FILE* f,const char* op,bool apply,uint64_t request) {
    const bool issued=activeTicket().issued;
    activeTicket().issued=false; // consume before parsing, authorization or a possible failure
    if (apply && ps.level<2) return prefuse(f,"insert_preset_ticket_expired_or_scope_changed");
    if (!needPLevel(f,2)) return;
    gateLogReset();rc::resetInPlace(pcalls);
    Request r;
    try {
        if (const char* why=r.parse(op,apply)) return prefuse(f,why);
        if (::host16_slot_kind::isStrip(r.q.slot) && !mw::stripPresetOpen()) return prefuse(f,host16::strip::kNotObserved,host16::strip::kPresetResolver);
        if (!apply) {
            activeTicket().body.clear();activeTicket().node=Node{};
            rc::resetInPlace(activeTicket().transport);rc::resetInPlace(activeTicket().history);
            if (const char* why=activeTicket().inspect(r)) return prefuse(f,why);
            puse();
            fprintf(f,"\"ok\":true,\"operation\":\"%s\",\"read_only\":true,\"single_use\":true,"
                "\"ticket\":\"%016llx\",\"expires_in_ms\":null,\"channel_epoch\":\"%llx\","
                "\"insert_slot_token\":\"%llx\",\"section\":\"%s\",\"class_id\":\"%s\","
                "\"file_sha256\":\"%s\",\"archive_sha256\":\"%s\",\"dirty_handler_pinned\":true,"
                "\"files_checked\":false,\"sdk_checked\":false,\"setter_called\":false,"
                "\"write_attempted\":false,\"host_calls_this_request\":0,\"project_touched\":false",
                prepareOp,activeTicket().nonce,r.q.epoch,activeTicket().node.slot,r.q.wire.section.c_str(),r.cid.c_str(),
                r.source.sha.c_str(),r.archive.sha.c_str());
            emitSlot(f,r.q.serial,r.q.slot);emitNodeMembers(f,activeTicket().node,false);
            emitVerification(f,activeTicket().history.root,true);fputc(',',f);emitPLevel(f);fputc('}',f);
            return;
        }
        if (!issued || activeTicket().nonce!=r.nonce || activeTicket().body!=r.body)
            return prefuse(f,"insert_preset_ticket_stale_or_mismatched");
        if (const char* why=activeTicket().renew(r)) return prefuse(f,why);
    } catch (...) {activeTicket().issued=false;return prefuse(f,"insert_preset_request_preflight_failed");}
    Change tx{r,activeTicket(),request};
    const char* why=nullptr;
    bool current=false;
    try {
        why=tx.run();
        if (tx.journalOpened) {
            tx.journalFinal=tx.journalEntry("finished",why);
            if (!tx.journalFinal && !why) why="insert_preset_journal_finalize_failed_no_replay";
        }
        if (!pcalls.fault) {
            const char* drift=activeTicket().current(r);
            current=!drift;
            if (!why) why=drift;
        }
    } catch (...) {why="insert_preset_outcome_unconfirmed_no_replay";}
    if (!why) {puse();if (tx.component.invoked) ++ps.verified;}
    tx.reply(f,why,current);
}
} // namespace fxfile
static void opInsertPreset(FILE* f,const char* op,bool apply,uint64_t id) {
    fxfile::dispatch(f,op,apply,id);
}
} // namespace pp
