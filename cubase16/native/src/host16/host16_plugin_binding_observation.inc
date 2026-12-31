// P2 R31/R32. Exact SDK values on one attached ordinary instrument. A read: any plug-in level from 1 up, as for inserts.
// The plain forms stay refused by name until ap::Confirm::instrumentIds / instrumentOwnerLane are set from a recorded
// observation. A trailing :audit=1 is that observation: same checks, same level, the reply says observation_only.
// The original ID and lane forms are unchanged. Separate scoped table form. No global slot grant.
// The optional single-parameter join additionally rechecks the native key on both sides of the SDK.
namespace synth_observation {
namespace ov = host16_plugin_values;
constexpr char readSuffix[]=":instrument_read=1", laneSuffix[]=":instrument_lane=1", auditSuffix[]=":audit=1";
constexpr char tableSuffix[]=":instrument_table=1";
constexpr char metaSuffix[]=":instrument_table=1:metadata_only=1";
inline bool tableServed() { return au::confirm().instrumentIds; }
// Owner-matched scoped writes, incl. R priority. See clip180b/012..019.
inline bool staticServed() { return tableServed() && au::confirm().instrumentOwnerLane; }
inline bool ends(const char* op,const char* suffix) {
    if (!op) return false;
    const size_t length=strlen(op), n=strlen(suffix);
    return length>n && !strcmp(op+length-n,suffix);
}
inline bool scoped(const char* op) {
    if (!op) return false;
    std::string text(op);
    if (ends(op,auditSuffix)) text.resize(text.size()-strlen(auditSuffix));
    return ends(text.c_str(),readSuffix) || ends(text.c_str(),laneSuffix) || ends(text.c_str(),tableSuffix) || ends(text.c_str(),metaSuffix);
}
struct Frame {
    const ov::Result* sdk=nullptr;
    plugin_target_guard::Guard guard{};
    unsigned serial=0;
    uintptr_t slot=0, parameter=0;
    bool lane=false, audit=false, table=false, metadataOnly=false;
    uint32_t id=0, key=0;
    host16_automation_codec::plugin::Range range{};
    host16_plugin_load_core::Binding binding{};
    const char* parse(const char* op,ov::Query& q) {
        if (!op || !sdk) return "instrument_read_request_missing";
        if (strlen(op)>=bridge_ceiling::kWireBytes) return "invalid_instrument_read";
        audit=ends(op,auditSuffix);
        const std::string form(op,strlen(op)-(audit ? strlen(auditSuffix) : 0));
        lane=ends(form.c_str(),laneSuffix);
        metadataOnly=ends(form.c_str(),metaSuffix);
        table=metadataOnly || ends(form.c_str(),tableSuffix);
        const char* suffix=lane ? laneSuffix : metadataOnly ? metaSuffix : table ? tableSuffix : readSuffix;
        if (!ends(form.c_str(),suffix)) return "invalid_instrument_read";
        const std::string original(form,0,form.size()-strlen(suffix));
        if (const char* why=ov::request(original.c_str(),q)) return why;
        const auto& w=q.wire;
        if (table) {
            // Same grammar, bounds, release and getter validation as SDK value reads. No list,
            // child, instrument-like slot or diagnostic bypass. No implicit format/parse targets.
            if (metadataOnly && (!w.all || w.steps || !w.formats.empty() || !w.parses.empty()))
                return "instrument_metadata_mode_for_pages_only";
            if (audit || !tableServed() || !w.guard.complete() || q.slot!=pc::kInstrument ||
                w.slot || w.child || w.listSeen || (!w.all && w.ids.empty()))
                return "instrument_table_request_scope";
            const auto included=[&](uint32_t wanted) {
                for (const auto found:w.ids) if (found==wanted) return true;
                return false;
            };
            for (const auto& x:w.formats) if (!included(x.first)) return "instrument_table_request_scope";
            for (const auto& x:w.parses) if (!included(x.first)) return "instrument_table_request_scope";
            guard=w.guard; serial=q.serial;
            return nullptr;
        }
        if (!w.guard.complete() || w.all || q.slot!=pc::kInstrument || w.slot || w.child || w.ids.empty() ||
            (lane && w.ids.size()!=1) || w.steps || (!lane && !w.formats.empty()) || !w.parses.empty() ||
            w.listSeen || w.offset || w.limitSeen) return "instrument_id_read_scope";
        char head[180]{},tail[180]{};
        const int a=snprintf(head,sizeof(head),
            "inspect_plugin_parameter_values:%llx-%u:section=Instrument:slot=0:child=0:ids=",
            static_cast<unsigned long long>(q.epoch),q.serial);
        const int b=snprintf(tail,sizeof(tail),":expected_pid=%llu:expected_root=%llx:node=%llx:controller=%llx",
            w.guard.pid,w.guard.root,w.guard.node,w.guard.controller);
        if (a<=0 || size_t(a)>=sizeof(head) || b<=0 || size_t(b)>=sizeof(tail)) return "instrument_id_read_scope";
        std::string canonical(head);
        for (size_t i=0;i<w.ids.size();++i) {
            if (i) canonical+=',';
            canonical+=std::to_string(w.ids[i]);
        }
        for (size_t i=0;i<w.formats.size();++i) {   // lane form only: display text of this lane's point values
            if (w.formats[i].first!=w.ids.front()) return "instrument_id_read_scope";
            const float value=float(w.formats[i].second);
            uint32_t bits=0; memcpy(&bits,&value,4);
            char item[32]{}; snprintf(item,sizeof(item),"%s%u@%08x",i ? "," : ":format=",w.formats[i].first,bits);
            canonical+=item;
        }
        if (original!=canonical+tail) return "instrument_id_read_scope";
        guard=w.guard; serial=q.serial;
        if (lane) {
            id=w.ids.front();
            if (!host16_plugin_scope::lookupKey(id,au::aoff::kPluginKeyBias,key))
                return "instrument_lane_native_key_overflow";
        }
        if (!audit && !(lane ? au::ownerLaneServed() : au::confirm().instrumentIds))
            return lane ? "instrument_lane_join_unconfirmed_on_build" : "instrument_id_read_unconfirmed_on_build";
        return nullptr;
    }
    // P332. opValues also verifies one sampler lane. A payload or an ordinary
    // slot lookup cannot opt in to the lane route.
    enum class PrimaryRead325 { Ordinary, ValuesOrDigest, SamplerPayload };
    PrimaryRead325 primary325=PrimaryRead325::Ordinary;
    bool sampler325=false;
    bool class325(uintptr_t kind) const {
        if (slot && sampler325!=(kind==mx::inst::kSamplerClass)) return false;
        if (kind==mx::inst::kInstrumentClass) return primary325!=PrimaryRead325::SamplerPayload;
        return kind==mx::inst::kSamplerClass && primary325!=PrimaryRead325::Ordinary && !audit &&
               (!lane || primary325==PrimaryRead325::ValuesOrDigest);
    }
    bool accepts(unsigned serialId,const mx::inst::Link& link) const {
        return guard.complete() && serial==serialId && class325(link.kind) &&
            link.member && link.occupied && link.bound && link.slot && link.wrapper &&
            link.effect==guard.node && link.controller==guard.controller && (!slot || slot==link.slot);
    }
    const char* bind(const Node& n, bool after) {
        if (!guard.complete() || n.node!=guard.node || n.controller!=guard.controller || !n.slot ||
            (after && slot!=n.slot)) return plugin_target_guard::instanceChanged;
        host16_plugin_load_core::Binding now{};
        now.channel=n.channel;
        uintptr_t kind325=mx::inst::kInstrumentClass;
        if (primary325!=PrimaryRead325::Ordinary) {
            uintptr_t vt325=0;
            if (!rdv(n.channel,vt325) || !class325(vt325-state.base)) return plugin_target_guard::instanceChanged;
            kind325=vt325-state.base;
        }
        if (const char* why=pl::pinsForChannel(n.channel,kind325)) return why;
        if (const char* why=pl::instanceBinding(n.channel,now)) return why;
        if (!now.instrument || !now.occupied() || now.slot!=n.slot || now.node!=n.node ||
            now.controller!=n.controller || now.controllerWrapper!=n.wrapper || (after && !binding.same(now)))
            return plugin_target_guard::instanceChanged;
        if (lane && kind325==mx::inst::kSamplerClass) {
            char cid332[33]{};
            now.cid.print(cid332);
            if (strcmp(cid332,"D1B42E80F1124DFEAFEDE2480EFB4298"))
                return "instrument_read_class_or_instance_not_matched";
        }
        if (!after) { slot=n.slot; binding=now; sampler325=kind325==mx::inst::kSamplerClass; }
        return nullptr;
    }
    const char* capture(const Node& n, bool after) {
        if (const char* why=bind(n,after)) return why;
        if (after) {
            // A missing requested ID is reported per row. Never present a broken getter as a confirmed read.
            for (const auto& item:sdk->rows)
                if (item.second.index>=0 && !pc::normalizedOk(item.second.current))
                    return "instrument_read_current_value_unavailable";
        }
        if (!lane) return nullptr;  // no native parameter search in ordinary ID batches
        static au::LaneRow unit;
        rc::resetInPlace(unit);
        unit.device=n.node; unit.deviceRead=true; unit.key=key;
        au::findParam(unit);
        if (unit.paramWhy) return unit.paramWhy;
        if (!unit.paramTried || !unit.paramFound || !unit.param || !unit.paramOwnerAgrees ||
            !host16_automation_codec::plugin::rangeOk(unit.range))
            return "instrument_lane_native_parameter_unresolved";
        if (!after) { parameter=unit.param; range=unit.range; return nullptr; }
        if (parameter!=unit.param || range.min!=unit.range.min || range.max!=unit.range.max ||
            range.mode!=unit.range.mode) return "instrument_lane_parameter_changed";
        const auto* row=sdk->lookup(id);
        if (!row || row->p.id!=id) return "parameter_id_not_found";
        // Same eligibility and key rule as regular parameter pages, evaluated for this ID only.
        static au::ParamPage page;
        rc::resetInPlace(page);
        page.request(0,row->p.id,row->p.flags);
        page.record(unit.key,unit.param,unit.device);
        const auto& entry=page.entries[0];
        if (entry.why) return entry.why;
        if (!entry.eligible || entry.count!=1 || entry.key!=key) return "instrument_lane_native_key_mismatch";
        return nullptr;
    }
    void emit(FILE* f) const {
        char cid[33]{}; binding.cid.print(cid);
        fputs(",\"instrument_read\":{\"slot_member\":true,\"binding_unchanged\":true,\"class_id\":",f);
        js(f,cid); fputs(",\"slot_identity_token\":",f); au::hex(f,slot);
        // Further objects of this instance. Memory identities, not a lifecycle token: equal values do not prove continuity.
        fputs(",\"instance_tokens\":{\"controller_wrapper\":",f); au::hex(f,binding.controllerWrapper);
        fputs(",\"component_wrapper\":",f); if (binding.hasComponent) au::hex(f,binding.componentWrapper); else fputs("null",f);
        fputs(",\"component\":",f); if (binding.hasComponent) au::hex(f,binding.component); else fputs("null",f);
        fputs("}",f);
        fputs(",\"assignment_verified\":false,\"curve_normalization_verified\":false,\"writes_enabled\":false",f);
        fprintf(f,",\"observation_only\":%s",jb(audit));
        if (sampler325) fputs(",\"channel_class\":\"sampler\"",f);
        if (table) fputs(",\"table_read\":true",f);
        if (metadataOnly) fputs(",\"metadata_only\":true",f);
        if (lane) {
            fprintf(f,",\"parameter\":{\"sdk_id\":%u,\"native_key\":%u,\"parameter_identity_token\":",id,key);
            au::hex(f,parameter);
            fprintf(f,",\"native_min\":%.9g,\"native_max\":%.9g,\"value_mode\":%u,"
                      "\"owner_field_is_device\":true,\"page_key_matched\":true}",
                      double(range.min),double(range.max),range.mode);
        }
        fputc('}',f);
    }
};
} // synth_observation
