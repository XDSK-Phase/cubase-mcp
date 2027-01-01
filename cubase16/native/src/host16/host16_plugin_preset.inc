// Included after PP1 and the verified F1 ClassID reader. No candidate processor
// pointer, factory, host function, handler, file operation or SDK setter is used.
namespace pp {
namespace preset {
namespace abi=host16_preset;
using Session=sdkval::Session;
constexpr char programsOp[]="inspect_plugin_program_lists";
constexpr char snapshotOp[]="inspect_plugin_state_snapshot";

static const char* request(const char* op,pv::Query& q,bool programs,bool& payload) {
    const char* name=programs ? programsOp : snapshotOp;
    const size_t prefix=strlen(name);
    if (!op || strncmp(op,name,prefix) || op[prefix]!=':' || strlen(op)>=bridge_ceiling::kWireBytes)
        return "invalid_plugin_preset_read_wire";
    std::string body=op+prefix+1;
    constexpr char marker[]=":payload=1";
    if (!programs && body.size()>=sizeof(marker)-1 &&
        body.compare(body.size()-(sizeof(marker)-1),sizeof(marker)-1,marker)==0) {
        payload=true;body.resize(body.size()-(sizeof(marker)-1));
    }
    auto& w=q.wire;
    if (const char* why=pv::parse(body.c_str(),w,true)) return why;
    if (!programs && w.listSeen) return "snapshot_does_not_take_a_program_list";
    return pv::target(q);
}

// Pin QI and each public method on the same vtable; reference ownership belongs
// solely to successful SDK queries. Never query the 16 component wrapper.
struct Ref {
    Controller c;
    Session& main;
    Session sdk;
    explicit Ref(Session& root):main(root),sdk{root.q,root.start,c} {}
    Ref(const Ref&)=delete;
    Ref& operator=(const Ref&)=delete;
    ~Ref(){
        sdk.finish();
        if (sdk.failure) main.failure=sdk.failure;
        if (c.ec && !c.released && !main.failure) main.failure="nested_reference_not_released";
    }
    const char* query(Session& owner,const abi::Iid& id,const char* name,bool optional) {
        if (const char* why=main.checkpoint()) return why;
        if (!owner.methods[pc::kQi] && !owner.bind(pc::kQi)) return "sdk_query_target_unverified";
        using Fn=int32_t(*)(void*,const unsigned char*,void**);
        void* out=nullptr;
        if (!owner.call<Fn>(pc::kQi,name,[&](Fn fn,void* p){c.qiResult=fn(p,id.b,&out);}))
            return owner.failure ? owner.failure : "sdk_query_fault";
        if (c.qiResult!=0) {
            if (out) return "failed_sdk_query_returned_unowned_pointer";
            if (!optional) return "required_sdk_interface_unavailable";
            if (c.qiResult!=abi::noInterface && c.qiResult!=1 && c.qiResult!=abi::notImplemented)
                return "unexpected_sdk_interface_query_result";
        } else {
            if (!out) return "sdk_query_succeeded_without_interface";
            c.ec=reinterpret_cast<uintptr_t>(out); c.owned=true;
            if (!sdk.bind(pc::kRelease)) return "sdk_release_target_unverified";
        }
        return main.checkpoint();
    }
};
// The component the slot itself holds, borrowed; 0: not there, or another wrapper class. 15 asks every insert and strip module this way
// (p0_insert_preset_native.inc:31-45). One reader for both lanes: host16_strip_eq.inc.
static uintptr_t slotComponent(const Node& n) { return eqsync::held(n); }
static const char* queryPart(Session& s,uintptr_t part,Ref& out,bool optional) {
    Controller held{};held.ec=part;   // asked for its interface, never released
    Session raw{s.q,s.start,held};
    return out.query(raw,abi::componentIid,"component.queryInterface(IComponent)",optional);
}
struct Unit {
    int result=-1;abi::UnitInfo info{};std::string text;
};
struct List {
    int result=-1;abi::ProgramListInfo info{};std::string text;
};
struct Name {
    int index=0,result=-1;std::string text;
};
struct Parameter {
    uint32_t id=0;int32_t step=0,unit=0;
    std::string title;
    double normalized=0;
    pv::Label display;
};
struct Programs {
    int unitQuery=-1,midiQuery=-1,total=0,selected=-1;
    bool known=false,complete=true;
    std::vector<Unit> units;
    std::vector<List> lists;
    std::vector<Name> names;
    std::vector<Parameter> params;
    int32_t results[16]{};
    uint32_t mapped[16]{};
    const char* unitsAndNames(Session& s) {
        Ref obj(s);
        if (const char* why=obj.query(s,abi::unitInfoIid,"queryInterface(IUnitInfo)",true)) return why;
        unitQuery=obj.c.qiResult;
        if (!obj.c.owned) return nullptr;
        auto& u=obj.sdk;
        for (auto slot:{3u,4u,5u,6u,11u}) if (!u.bind(slot)) return "unit_info_method_unverified";
        using Count=int32_t(*)(void*);
        using GetUnit=int32_t(*)(void*,int32_t,abi::UnitInfo*);
        using GetList=int32_t(*)(void*,int32_t,abi::ProgramListInfo*);
        using GetName=int32_t(*)(void*,int32_t,int32_t,char16_t*);
        auto count=[&](unsigned slot,const char* field,int& value){
            return u.call<Count>(slot,field,[&](Count fn,void* p){value=fn(p);});
        };
        int n=0,m=0;
        if (!count(3,"getUnitCount",n) || !count(5,"getProgramListCount",m) ||
            !count(11,"getSelectedUnit",selected)) return "unit_counts_unavailable";
        // 15 loops were truncated to 256 without disclosure. Above the same
        // parameter-table memory ceiling reject, never claim an incomplete list.
        if (n<0 || n>pc::kMaxParameterCount || m<0 || m>pc::kMaxParameterCount)
            return "unit_or_program_list_count_out_of_bounds";
        units.resize(size_t(n)); lists.resize(size_t(m));
        std::unordered_map<int32_t,int> unitIds,listIds;
        for (int i=0;i<n;i++) {
            if (!(i%128)) if (const char* why=s.checkpoint()) return why;
            auto& x=units[i];
            if (!u.call<GetUnit>(4,"getUnitInfo",[&](GetUnit fn,void* p){x.result=fn(p,i,&x.info);}))
                return "unit_read_failed";
            if (x.result!=0) {complete=false;continue;}
            if (!pv::utf8(x.info.name,128,x.text)) return "malformed_unit_name";
            if (!unitIds.emplace(x.info.id,i).second) return "duplicate_unit_id";
        }
        for (int i=0;i<m;i++) {
            if (!(i%128)) if (const char* why=s.checkpoint()) return why;
            auto& x=lists[i];
            if (!u.call<GetList>(6,"getProgramListInfo",[&](GetList fn,void* p){x.result=fn(p,i,&x.info);}))
                return "program_list_read_failed";
            if (x.result!=0) {complete=false;continue;}
            if (!pv::utf8(x.info.name,128,x.text) || x.info.programCount<0)
                return "malformed_program_list";
            if (!listIds.emplace(x.info.id,i).second) return "duplicate_program_list_id";
        }
        const auto& w=s.q.wire;
        auto it=listIds.find(w.list);
        if (w.listSeen && it!=listIds.end()) {
            known=true;
            const auto& list=lists[it->second].info;
            if (!u.bind(7)) return "program_name_method_unverified";
            for (int i=w.offset;i<list.programCount && i-w.offset<w.limit;++i) {
                if (!((i-w.offset)%64)) if (const char* why=s.checkpoint()) return why;
                Name x; x.index=i;
                std::vector<char16_t> nameStorage(4096);
                auto* name=nameStorage.data();
                if (!u.call<GetName>(7,"getProgramName",[&](GetName fn,void* p){x.result=fn(p,w.list,i,name);}))
                    return "program_name_read_failed";
                if (x.result!=0) complete=false;
                else if (!pv::utf8(name,128,x.text)) return "malformed_program_name";
                names.emplace_back(std::move(x));
            }
            abi::ProgramListInfo again{};
            int32_t result=-1;
            if (!u.call<GetList>(6,"getProgramListInfo",[&](GetList fn,void* p){result=fn(p,it->second,&again);}) ||
                result!=0 || again.id!=list.id || again.programCount!=list.programCount)
                return "program_list_changed_during_read";
        }
        int a=0,b=0,y=0;
        if (!count(3,"getUnitCount",a) || !count(5,"getProgramListCount",b) ||
            !count(11,"getSelectedUnit",y) || a!=n || b!=m || y!=selected)
            return "unit_layout_changed_during_read";
        return nullptr;
    }
    const char* assignments(Session& s) {
        Ref obj(s);
        if (const char* why=obj.query(s,abi::midiMappingIid,"queryInterface(IMidiMapping)",true)) return why;
        midiQuery=obj.c.qiResult;
        if (!obj.c.owned) return nullptr;
        if (!obj.sdk.bind(3)) return "midi_mapping_method_unverified";
        using Assign=int32_t(*)(void*,int32_t,int16_t,int16_t,uint32_t*);
        for (int16_t ch=0;ch<16;ch++) {
            if (!obj.sdk.call<Assign>(3,"getMidiControllerAssignment",[&](Assign fn,void* p){
                results[ch]=fn(p,0,ch,130 /*kCtrlProgramChange*/,&mapped[ch]);
            })) return "midi_program_mapping_read_failed";
            if (results[ch]!=0 && results[ch]!=1) complete=false;
        }
        return nullptr;
    }
    const char* collect(Session& s) {
        if (const char* why=unitsAndNames(s)) return why;
        if (s.failure || pcalls.fault) return "sdk_unit_release_failed";
        if (const char* why=s.checkpoint()) return why;
        if (!s.count(total) || total<0 || total>pc::kMaxParameterCount) return "parameter_count_out_of_bounds";
        std::unordered_map<uint32_t,bool> seen;
        for (int i=0;i<total;++i) {
            if (!(i%128)) if (const char* why=s.checkpoint()) return why;
            pc::ParameterInfo p{};
            if (!s.info(i,p)) return "program_parameter_info_unavailable";
            const bool isProgram=(p.flags & (1<<15))!=0;
            const auto entry=seen.emplace(p.id,isProgram);
            if (!entry.second && (isProgram || entry.first->second)) return "ambiguous_program_parameter";
            if (!isProgram) continue;
            Parameter x;
            x.id=p.id;x.step=p.stepCount;x.unit=p.unitId;
            if (!pv::utf8(p.title,128,x.title) || !s.normalized(x.id,x.normalized) ||
                !pc::normalizedOk(x.normalized) || !pv::label(s,x.id,x.normalized,x.display))
                return "program_parameter_read_failed";
            params.emplace_back(std::move(x));
        }
        int32_t count=0;
        if (!s.count(count) || count!=total) return "program_parameter_count_changed";
        if (const char* why=assignments(s)) return why;
        return s.failure;
    }
    void emit(FILE* f,const pv::Wire& w) const;
};

void Programs::emit(FILE* f,const pv::Wire& w) const {
    fprintf(f,",\"value_source\":\"VST3_program_metadata\",\"IUnitInfo_query_result\":%d,\"unit_info\":",unitQuery);
    if (unitQuery!=0) fputs("null",f);
    else {
        fprintf(f,"{\"unit_count\":%zu,\"selected_unit\":%d,\"units\":[",units.size(),selected);
        for (size_t i=0;i<units.size();i++) {
            const auto& x=units[i];
            fprintf(f,"%s{\"index\":%zu,\"result\":%d",i?",":"",i,x.result);
            if (x.result==0) {
                fprintf(f,",\"id\":%d,\"parent\":%d,\"program_list_id\":%d,\"name\":",
                        x.info.id,x.info.parentUnitId,x.info.programListId);
                js(f,x.text.c_str());
            }
            fputc('}',f);
        }
        fprintf(f,"],\"program_list_count\":%zu,\"program_lists\":[",lists.size());
        for (size_t i=0;i<lists.size();i++) {
            const auto& x=lists[i];
            fprintf(f,"%s{\"index\":%zu,\"result\":%d",i?",":"",i,x.result);
            if (x.result==0) {
                fprintf(f,",\"id\":%d,\"program_count\":%d,\"name\":",x.info.id,x.info.programCount);js(f,x.text.c_str());
            }
            fputc('}',f);
        }
        fputc(']',f);
        if (w.listSeen) {
            fprintf(f,",\"names\":{\"list_id\":%d,\"known\":%s,\"offset\":%d,\"programs\":[",w.list,jb(known),w.offset);
            for (size_t i=0;i<names.size();i++) {
                const auto& x=names[i];
                fprintf(f,"%s{\"index\":%d,\"result\":%d,\"name\":",i?",":"",x.index,x.result);
                js(f,x.result==0 ? x.text.c_str() : nullptr); fputc('}',f);
            }
            fputs("]}",f);
        }
        fputc('}',f);
    }
    fprintf(f,",\"parameter_count\":%d,\"program_change_parameters\":[",total);
    for (size_t i=0;i<params.size();i++) {
        const auto& x=params[i];
        fprintf(f,"%s{\"id\":%u,\"title\":",i?",":"",x.id);js(f,x.title.c_str());
        fprintf(f,",\"step_count\":%d,\"unit_id\":%d,\"normalized\":",x.step,x.unit);
        sdkval::number(f,x.normalized);sdkval::display(f,"display",x.display); fputc('}',f);
    }
    fprintf(f,"],\"IMidiMapping_query_result\":%d,\"midi_program_change_assignment\":[",midiQuery);
    bool first=true;
    if (midiQuery==0) for (int i=0;i<16;++i) if (results[i]==0) {
        fprintf(f,"%s{\"bus\":0,\"channel\":%d,\"parameter_id\":%u}",first?"":",",i,mapped[i]);first=false;
    }
    fputs("],\"midi_bus_zero_channel_results\":[",f);
    if (midiQuery==0) for (int i=0;i<16;++i) fprintf(f,"%s%d",i?",":"",results[i]);
    fprintf(f,"],\"rows_complete\":%s,\"program_list_available\":%s,\"midi_mapping_available\":%s,"
        "\"selected_unit_is_program\":false,\"program_changed\":false",jb(complete),jb(unitQuery==0),jb(midiQuery==0));
}
struct Chunk {
    bool attempted=false,available=false,unsupported=false;
    int32_t result=-1;
    abi::Bytes bytes;
    char sha[65]{};
    const char* get(Session& root,Session& object,bool processor) {
        const unsigned index=processor?13u:7u; // IComponent / IEditController::getState
        if (!object.methods[index] && !object.bind(index)) return "sdk_get_state_method_unverified";
        if (const char* why=root.checkpoint()) return why;
        abi::Sink sink;
        attempted=true;
        using Fn=int32_t(*)(void*,void*);
        if (!object.call<Fn>(index,processor?"IComponent::getState":"IEditController::getState",
                             [&](Fn fn,void* p){result=fn(p,sink.stream);})) return "sdk_get_state_fault";
        bool pristine=false;
        if (!sink.stream->take(bytes,pristine)) return "state_stream_invalid_overflow_or_reference_retained";
        if (result==0) {
            if (!abi::digest(bytes,sha)) return "sdk_state_hash_failed";
            available=true;
        } else if (result==abi::notImplemented && pristine) unsupported=true;
        else return processor ? "component_get_state_declined_or_incomplete" : "controller_get_state_declined_or_incomplete";
        return root.checkpoint();
    }
    bool operator==(const Chunk& b) const {
        return attempted==b.attempted && result==b.result && available==b.available && unsupported==b.unsupported &&
            bytes==b.bytes;
    }
    void emit(FILE* f,bool payload) const {
        fprintf(f,"{\"attempted\":%s,\"result\":",jb(attempted));
        if (attempted) fprintf(f,"%d",result); else fputs("null",f);
        fprintf(f,",\"available\":%s,\"unsupported_clean\":%s,\"size\":",jb(available),jb(unsupported));
        if (available) fprintf(f,"%zu",bytes.size()); else fputs("null",f);
        fputs(",\"sha256\":",f);js(f,available?sha:nullptr);
        if (payload && available) {fputs(",\"base64\":",f);abi::emitPayload(f,bytes);}
        fputc('}',f);
    }
};
struct Capture {
    Chunk comp,cont;
    void emit(FILE* f,bool payload) const {
        fputs("{\"Comp\":",f);comp.emit(f,payload);
        fputs(",\"Cont\":",f);cont.emit(f,payload);fputc('}',f);
    }
};
struct Snapshot {
    Capture a,b;
    int32_t componentQuery=-1;
    bool payload=false,shared=false,split=false,repeated=false,stable=false,displayCopy=false;
    char classId[33]{};
    static const char* getCid(Session& s,pl::lc::ClassID& id) {
        const char* why=nullptr;
        auto read=[&]{
            NativeRegionCacheScope regions;
            why=s.start.eq?pl::strip::eqClass(s.start.slot,id):pl::lc::readCid(pl::Live{},s.start.node,id);
        };
        if (!H16_GUARD(read,"host16_preset_class_id")) return "read_chain_guarded_read_fault";
        return why;
    }
    const char* collect(Session& s) {
        pl::lc::ClassID id,end;
        if (const char* why=getCid(s,id)) return why;
        id.print(classId);
        Ref component(s),own(s),eid(s),cid(s);uintptr_t part=0;
        if (const char* why=component.query(s,abi::componentIid,"queryInterface(IComponent)",true)) return why;
        componentQuery=component.c.qiResult;
        if (component.c.owned) {
            if (const char* why=eid.query(s,abi::unknownIid,"controller.queryInterface(FUnknown)",false)) return why;
            if (const char* why=cid.query(component.sdk,abi::unknownIid,"component.queryInterface(FUnknown)",false))
                return why;
            if (eid.c.ec!=cid.c.ec) return "component_identity_does_not_match_controller";
            shared=true;
        } else if ((part=slotComponent(s.start))!=0) {
            if (const char* why=queryPart(s,part,own,true)) return why;
            split=own.c.owned;
        }
        auto capture=[&](Capture& x)->const char* {
            if (shared || split) if (const char* why=x.comp.get(s,split?own.sdk:component.sdk,true)) return why;
            return x.cont.get(s,s,false);
        };
        if (const char* why=capture(a)) return why;
        if (payload && (a.comp.available || a.cont.available)) {
            if (const char* why=capture(b)) return why;
            repeated=true;stable=a.comp==b.comp && a.cont==b.cont;
        }
        if (const char* why=getCid(s,end)) return why;
        if (!(id==end)) return "plugin_class_id_changed_during_snapshot";
        if (split && slotComponent(s.start)!=part) return plugin_target_guard::instanceChanged;
        return nullptr;
    }
    void emit(FILE* f) const {
        // One instance-bound read supplies a throwaway display formatter. Live
        // instruments can legitimately serialize different bytes each time.
        // This mode is never exportable and does not loosen the preset path.
        const bool raw=displayCopy ? a.comp.available && !a.comp.bytes.empty() : payload && repeated && stable;
        if (displayCopy) fputs(",\"display_copy\":true",f);
        const bool presetCapable=a.comp.available && !a.comp.bytes.empty() && (a.cont.available || a.cont.unsupported);
        const char* extent=a.comp.available ? (a.cont.available?"component_and_controller":"component_only") :
                           a.cont.available ? "controller_only" : "no_serialized_state";
        fprintf(f,",\"value_source\":\"VST3_getState\",\"class_id\":\"%s\",\"IComponent_query_result\":%d,"
            "\"shared_funknown\":%s,\"component_source\":",classId,componentQuery,jb(shared));
        js(f,shared?"IEditController.queryInterface(IComponent)":split?"slot_component":nullptr);
        fprintf(f,",\"state_scope\":\"%s\",\"state_chunks\":",extent);a.emit(f,raw);
        fprintf(f,",\"raw_requested\":%s,\"raw_included\":%s,\"repeat_checked\":%s,\"byte_stable\":%s,"
            "\"preset_exportable\":%s,\"second_read\":",jb(payload),jb(raw),jb(repeated),
            repeated?jb(stable):"null",jb(!displayCopy && raw && presetCapable));
        if (repeated) b.emit(f,false); else fputs("null",f);
        fputs(",\"audio_verified\":false,\"file_created\":false,\"restorable_verified\":false",f);
    }
};
struct Reader {
    bool programs=false;
    Programs lists;
    Snapshot snapshot;
    const char* operation() const {return programs?programsOp:snapshotOp;}
    const char* parse(const char* op,pv::Query& q){return request(op,q,programs,snapshot.payload);}
    uintptr_t stripSlot222=0, stripNode222=0;
    const char* collect(Session& s) {
        if (programs) return lists.collect(s);
        if (::host16_slot_kind::isStrip(s.q.slot)) {
            stripSlot222=s.start.slot;
            stripNode222=s.start.node;
        }
        return snapshot.collect(s);
    }
    void emit(FILE* f,const pv::Wire& w) const {
        if (programs) { lists.emit(f,w); return; }
        if (stripSlot222 && stripNode222 && w.section=="Strips") {
            pl::lc::Binding bound222{};
            bound222.strip=true;
            bound222.slot=stripSlot222;
            bound222.node=stripNode222;
            const int power222=pl::select::guardedSwitch(bound222,pl::select::powerOf);
            const int editor222=pl::select::guardedSwitch(bound222,pl::select::editorOf);
            fprintf(f,",\"strip_switches\":{\"slot_identity_token\":\"%llx\",\"slot_power_on\":%s,"
                      "\"editor_switch_on\":%s}",static_cast<unsigned long long>(stripSlot222),
                      power222<0?"null":jb(power222!=0),editor222<0?"null":jb(editor222!=0));
        }
        snapshot.emit(f);
    }
};
// Reuse the PP1 instrument binding and the existing SDK snapshot/program readers.
// No loading or transaction. Ordinary instruments can supply private, non-exportable display data.
// Only the sampler's bound component can return repeat-checked chunks for a file.
inline bool ordinaryRead() { return synth_observation::tableServed() && !mx::inst::kInstrumentVerified; }
struct InstrumentScope : synth_observation::Frame {
    Reader& reader;
    pv::Result noParameters;
    explicit InstrumentScope(Reader& r) : reader(r) {}
    const char* parse(const char* op,pv::Query& q) {
        // Accepted only within this scoped primary-instrument reader.
        // Both owner tokens, the project and the physical slot are checked
        // before and after exactly as for the existing state digest.
        constexpr char suffix[]=":display_copy=1";
        constexpr size_t n=sizeof(suffix)-1;
        std::string plain;
        if (!reader.programs && op && strlen(op)>n && strlen(op)<bridge_ceiling::kWireBytes &&
                !strcmp(op+strlen(op)-n,suffix)) {
            plain.assign(op,strlen(op)-n);
            reader.snapshot.displayCopy=true;
            op=plain.c_str();
        }
        if (const char* why=reader.parse(op,q)) return why;
        if (reader.snapshot.displayCopy && reader.snapshot.payload) return "separate_display_copy_required";
        if (q.slot!=pc::kInstrument || q.wire.slot || q.wire.child)
            return "primary_instrument_inspection_only";
        if (!reader.programs && !reader.snapshot.displayCopy) primary325=reader.snapshot.payload ?
            PrimaryRead325::SamplerPayload : PrimaryRead325::ValuesOrDigest;
        guard=q.wire.guard; serial=q.serial; sdk=&noParameters;
        return nullptr;
    }
};
} // namespace preset
static void opPreset(FILE* f,const char* op,bool programs) {
    preset::Reader reader{};reader.programs=programs;
    if (preset::ordinaryRead() && op && strstr(op,":section=Instrument:")) {
        preset::InstrumentScope scope(reader);
        return sdkval::read(f,op,reader,&scope);
    }
    sdkval::read(f,op,reader);
}
} // namespace pp

// Official VST3 instrument Note Expression types. An explicit bus/channel
// query is not a determination of how Cubase routes a particular note.
namespace pp {
namespace ne_catalog {
namespace ne = ::note_expression_sdk;
// cluster199a/054#0: Retrologue, 5 descriptors on bus 0/channel 1, independent two-pass read.
constexpr bool kCatalogObserved = true;
inline bool served() { return kCatalogObserved && synth_observation::tableServed(); }
constexpr char catalogOp[]="inspect_instrument_note_expression_types";
struct Reader : synth_observation::Frame {
    using synth_observation::Frame::emit;
    pv::Result noParameters;
    ne::Page page;
    int bus=0,midi=0,offset=0,limit=0,queryResult=-1;
    bool supported=false;
    const char* operation() const { return catalogOp; }

    const char* parse(const char* op,pv::Query& q) {
        if (!served()) return "instrument_expression_catalog_unavailable";
        if (!op || strncmp(op,catalogOp,sizeof(catalogOp)-1) || op[sizeof(catalogOp)-1]!=':' ||
            strlen(op)>=bridge_ceiling::kWireBytes) return "invalid_expression_catalog_wire";
        const std::string body(op+sizeof(catalogOp));
        const auto start=body.find(":bus_index="), end=body.find(":expected_pid=");
        if (start==std::string::npos || end==std::string::npos || end<=start)
            return "explicit_bus_channel_page_required";
        const auto options=pv::split(body.substr(start+1,end-start-1),':');
        auto field=[&](size_t index,const char* name,int maxValue,int& dest){
            unsigned long long value=0;
            if (options[index].compare(0,strlen(name),name)!=0 ||
                !pv::uintField(options[index].substr(strlen(name)),maxValue,value)) return false;
            dest=static_cast<int>(value);return true;
        };
        if (options.size()!=4 || !field(0,"bus_index=",63,bus) || !field(1,"channel=",15,midi) ||
            !field(2,"offset=",4096,offset) || !field(3,"limit=",16,limit) || !limit)
            return "bounded_explicit_bus_channel_page_required";
        if (const char* why=pv::parse((body.substr(0,start)+body.substr(end)).c_str(),q.wire,true)) return why;
        if (const char* why=pv::target(q)) return why;
        if (q.slot!=pc::kInstrument || q.wire.listSeen || q.wire.slot || q.wire.child)
            return "primary_instrument_only";
        guard=q.wire.guard; serial=q.serial; sdk=&noParameters;
        return nullptr;
    }
    const char* collect(sdkval::Session& s) {
        preset::abi::Iid iid{};
        memcpy(iid.b,ne::iid,sizeof(iid.b));
        preset::Ref expression(s);
        if (const char* why=expression.query(s,iid,"queryInterface(INoteExpressionController)",true)) return why;
        queryResult=expression.c.qiResult;
        if (!expression.c.owned) return nullptr;  // only the defined negative QI replies
        auto& u=expression.sdk;
        preset::Ref editOwner(s), expressionOwner(s);
        if (const char* why=editOwner.query(s,preset::abi::unknownIid,"controller.queryInterface(FUnknown)",false)) return why;
        if (const char* why=expressionOwner.query(u,preset::abi::unknownIid,"expression.queryInterface(FUnknown)",false)) return why;
        if (editOwner.c.ec!=expressionOwner.c.ec) return "official_NE_and_EditController_owner_identity_mismatch";
        if (!u.bind(3) || !u.bind(4)) return "expression_methods_unverified";
        using Count=int32_t(*)(void*,int32_t,int16_t);
        using Info=int32_t(*)(void*,int32_t,int16_t,int32_t,ne::TypeInfo&);
        // PP1 checks method targets on every call. Recheck the slot before
        // each descriptor pass, and again after the final release.
        const char* invalid=nullptr;
        page=ne::read(bus,midi,offset,limit,[&](int b,int16_t ch){
            int32_t result=-1;
            invalid=s.checkpoint();
            if (!invalid) u.call<Count>(3,"getNoteExpressionCount",[&](Count fn,void* p){result=fn(p,b,ch);});
            return result;
        },[&](int b,int16_t ch,int index,ne::TypeInfo& row){
            int32_t result=-1;
            u.call<Info>(4,"getNoteExpressionInfo",[&](Info fn,void* p){result=fn(p,b,ch,index,row);});
            return result;
        });
        if (invalid) return invalid;
        if (!page.complete) return page.error ? page.error : "expression_catalog_unconfirmed";
        for (const auto& record:page.rows) {
            std::string label;
            const auto& item=record.info;
            if (!pv::utf8(item.title,128,label) || !pv::utf8(item.shortTitle,128,label) ||
                !pv::utf8(item.units,128,label)) return "invalid_expression_type_label";
        }
        supported=true;
        return nullptr;
    }
    void emit(FILE* f,const pv::Wire&) const {
        fprintf(f,",\"supported\":%s,\"bus_index\":%d,\"channel\":%d,\"offset\":%d,\"limit\":%d,"
            "\"SDK_QI_result\":%d,\"SDK_callback_count\":%u,\"type_count\":",jb(supported),
            bus,midi,offset,limit,queryResult,page.callbacks);
        if (supported) fprintf(f,"%d",page.count);
        else fputs("null,\"catalog_error\":\"official_INoteExpressionController_unsupported\"",f);
        fputs(",\"types\":[",f);
        for(size_t index=0;index<page.rows.size();++index){auto&r=page.rows[index];auto&i=r.info;if(index)fputc(',',f);fprintf(f,"{\"sdk_index\":%d,\"sdk_type_id\":%u,\"type_id_category\":\"%s\",\"title\":",r.index,i.typeId,note_expression_sdk::category(i.typeId));emitString16(f,i.title);fputs(",\"short_title\":",f);emitString16(f,i.shortTitle);fputs(",\"units\":",f);emitString16(f,i.units);fprintf(f,",\"unit_id\":%d,\"default_normalized\":%.17g,\"minimum_normalized\":%.17g,\"maximum_normalized\":%.17g,\"step_count\":%d,\"flags_raw\":%d,\"is_bipolar\":%s,\"is_one_shot\":%s,\"is_absolute\":%s,\"associated_parameter_id_valid\":%s,\"associated_parameter_id\":",i.unitId,i.valueDesc.defaultValue,i.valueDesc.minimum,i.valueDesc.maximum,i.valueDesc.stepCount,i.flags,i.flags&1?"true":"false",i.flags&2?"true":"false",i.flags&4?"true":"false",i.flags&8?"true":"false");if(i.flags&8)fprintf(f,"%u",i.associatedParameterId);else fputs("null",f);fputc('}',f);}
        fprintf(f,"],\"has_more\":%s,\"complete_catalog\":%s,\"two_descriptor_passes_identical\":%s,"
            "\"target_unchanged\":true,\"project_root_unchanged\":true,"
            "\"bus_channel_is_explicit_query_not_inferred_route\":true,\"native_storage_type_join_proven\":false,"
            "\"current_note_value_observed\":false,\"lane_created\":false,\"history_mutation_requested\":false",
            jb(supported && offset+int(page.rows.size())<page.count),
            jb(supported && !offset && int(page.rows.size())==page.count),jb(page.complete));
    }
};
} // ne_catalog
static void opNoteCatalog(FILE* f,const char* op) {
    ne_catalog::Reader reader;
    sdkval::read(f,op,reader,&reader);
}
} // pp

#include "host16_insert_apply.inc"
