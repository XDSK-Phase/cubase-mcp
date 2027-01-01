// Inserts retain the 15 wire. An explicit instrument section selects the
// corresponding single Synth slot and its On switch, never an insert or bypass.
// Inside mw. One cold observation of an occupied Modulators slot, never a bypass or route flag.
namespace on461 {
static void inspect(FILE* f, const mc::InsertSwitch& ask, TrackMixScope& source) {
    const auto epoch = state.scopeEpoch;
    if (!wr::freshProject(ask.s.root,epoch)) return mrefuse(f,"mixer_field_active_project_changed");
    static mx::MixRoot root;
    Target first{}, last{};
    Obs before{}, after{};
    SlotIdentity initial{}, current{};
    const char* why=nullptr;
    const auto capture=[&](Target& t, Obs& v, SlotIdentity& id) -> const char* {
        // insertSlotOf requires the Modulators folder and native type 2/category 10.
        // resolveInsert then requires this slot's On to point to its own effect's On.
        if (!resolve(&kModulatorOnField,ask.slot,ask.s.serial,t,root))
            return t.why ? t.why : "modulator_power_binding_unavailable";
        if (mx::mismatch || !t.effect || t.strip || t.proxyCount || t.value!=t.effect+mf::kEffectOnValue)
            return "modulator_power_owner_mismatch";
        if (const char* error=readSlotIdentity(t,false,id)) return error;
        if (!id.modulator || id.hardware || !id.controller || !id.cid.present()) return "modulator_controller_unavailable";
        if (!observeParameter313(t,&kModulatorOnField,v) || v.owner!=t.effect || v.tag!=mf::kSlotOnTag ||
            (v.raw!=0.0f && v.raw!=1.0f))
            return "modulator_power_value_unavailable";
        return nullptr;
    };
    auto body=[&] {
        NativeRegionCacheScope regions;
        why=capture(first,before,initial);
        if (why) return;
        if (source.depth && !source.readScope(root,first.channel)) {
            why="mixer_source_track_changed_no_setter";
            return;
        }
        why=capture(last,after,current);
        if (!why && (!sameSwitchTarget(first,last) || !initial.same(current) ||
                     before.raw!=after.raw || before.owner!=after.owner || before.tag!=after.tag))
            why="modulator_power_or_slot_changed_during_read";
    };
    if (!H16_GUARD(body,"host16_modulator_power_read")) return mrefuse(f,"read_chain_guarded_read_fault");
    if (!wr::freshProject(ask.s.root,epoch) || ask.s.root!=mx::handlesRoot || ask.s.epoch!=mx::epoch)
        return mrefuse(f,"slot_or_project_changed_during_read");
    if (why) return mrefuse(f,why);
    fputs("\"ok\":true,\"read_only\":true,\"operation\":\"inspect_insert_slot_controls\"",f);
    source.emit(f,true);
    fprintf(f,",\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"slot\":%d,"
              "\"plugin_instance\":\"%llx\",\"slot_identity_verified\":true,\"power\":%s,"
              "\"power_source\":\"slot_on_bound_to_effect_on\",\"power_why\":null,"
              "\"bypassed\":null,\"bypass_why\":\"modulator_power_only\","
              "\"activation_verified\":false,\"host_calls_this_request\":0,"
              "\"setter_calls\":0,\"writes_performed\":0,\"project_touched\":false",
              ask.s.root,ask.s.epoch,ask.s.serial,::host16_slot_kind::shown(ask.slot),
              static_cast<unsigned long long>(current.node),jb(after.raw==1.0f));
    emitSwitchIdentity(f,current);
    fputc(',',f);
    emitLevel(f);
    fputc('}',f);
}
} // namespace on461


static void opInsert(FILE* f, const char* op, unsigned long long requestId) {
    // Keep mc::parseInsertSwitch's original grammar, including the slot and
    // controller tokens. Only an explicitly scoped request carries a path.
    static Spec sp;rc::resetInPlace(sp);
    const char* scopeSuffix=strstr(op,":source_track=");
    char baseOp[513];
    if (!sp.source.split(op,baseOp)) return mrefuse(f,"invalid_mixer_source_track_scope");
    static mc::InsertSwitch is; rc::resetInPlace(is);
    if (const char* why=mc::parseInsertSwitch(op,is)) return mrefuse(f,why);
    if (sp.source.depth && sp.source.root!=is.s.root) return mrefuse(f,"mixer_source_track_changed_no_setter");
    if (is.s.pid!=GetCurrentProcessId() || is.s.epoch!=mx::epoch || is.s.root!=mx::handlesRoot)
        return mrefuse(f,"mixer_field_session_changed");
    const bool mod461=::host16_slot_kind::isModulator(is.slot);
    if (mod461) {
        if (is.instrument || is.strips) return mrefuse(f,"modulator_slot_role_changed");
        if (is.inspect) return on461::inspect(f,is,sp.source);
        if (!is.power || !is.checkController || !is.controller || !is.slotToken || !is.instance)
            return mrefuse(f,"modulator_slot_power_requires_exact_instance");
    }
    if (is.strips) {   // 15 p0_insert_power_core.hpp: section=Strips, slot 0..5
        if (is.slot>=::host16_slot_kind::kStripSlots) return mrefuse(f,"strip_slot_out_of_bounds");
        if (!is.inspect && !channelStripOpen()) return mrefuse(f,host16::strip::kNotObserved,host16::strip::kResolver);
        is.slot+=::host16_slot_kind::kStripBase;
    }
    const auto* on=mod461?&kModulatorOnField:is.instrument?&kInstrumentOnField:&kInsertOnField;
    if (is.inspect) {
        if (!wr::freshProject(is.s.root,state.scopeEpoch)) return mrefuse(f,"mixer_field_active_project_changed");
        static Target a,b; static mx::MixRoot root; static Obs oa,ob;
        static mx::MixName nm;
        rc::resetInPlace(a); rc::resetInPlace(b);
        bool okA=false,okB=false,named=false,consistent=true,fromTrack=true;
        SlotIdentity id;const char* why=nullptr;
        auto body=[&]{
            NativeRegionCacheScope regions;
            okA=!is.instrument && resolve(&kInsertBypassField,is.slot,is.s.serial,a,root) && observe(a,&kInsertBypassField,oa);
            okB=resolve(on,is.slot,is.s.serial,b,root) && observe(b,on,ob);
            if (!okA && !okB) return;
            if (okA && okB && (a.effect!=b.effect || a.slotNode!=b.slotNode || a.channel!=b.channel)) {
                consistent=false;return;
            }
            const auto& live=okB?b:a;
            why=readSlotIdentity(live,is.instrument,id);
            named=mx::readName(live.effect,nm);
            static Target current;
            SlotIdentity other;
            const auto* field=okB?on:&kInsertBypassField;
            if (!resolve(field,is.slot,is.s.serial,current,root) || !sameSwitchTarget(live,current)) {
                consistent=false;return;
            }
            if (!why && (readSlotIdentity(current,is.instrument,other) || !id.same(other))) consistent=false;
            if (consistent && sp.source.depth) fromTrack=sp.source.readScope(root,current.channel);
        };
        const auto epoch=state.scopeEpoch;
        if (!H16_GUARD(body,"host16_mixer_write_insert_read")) return mrefuse(f,"read_chain_guarded_read_fault");
        if (!okA && !okB) {
            const auto& missing=is.instrument?b:a;
            return mrefuse(f,missing.why?missing.why:"insert_slot_unavailable",missing.resolver);
        }
        if (!consistent || is.s.root!=mx::handlesRoot || is.s.epoch!=mx::epoch || !wr::freshProject(is.s.root,epoch))
            return mrefuse(f,"slot_or_project_changed_during_read");
        if (!fromTrack) return mrefuse(f,"mixer_source_track_changed_no_setter");
        fputs("\"ok\":true,\"read_only\":true,\"operation\":\"inspect_insert_slot_controls\"",f);
        sp.source.emit(f,true);
        fprintf(f,",\"slot\":%d,\"bypassed\":",::host16_slot_kind::shown(is.slot));
        if (okA) fputs(jb(oa.raw==1.0f),f);else fputs("null",f);
        fputs(",\"power\":",f);
        if (okB) fputs(jb(ob.raw==1.0f),f);else fputs("null",f);
        emitSwitchIdentity(f,id,why);
        fprintf(f,",\"plugin_instance\":\"%llx\",\"plugin_name\":",static_cast<unsigned long long>(id.node));
        js(f,named?nm.text:nullptr);
        fputs(",\"bypass_why\":",f);js(f,is.instrument?"instrument_power_only":okA?nullptr:a.why);
        fputs(",\"power_why\":",f);js(f,okB?nullptr:b.why);
        fprintf(f,",\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"slot_identity_verified\":%s,"
            "\"host_calls_this_request\":0,",is.s.root,is.s.epoch,is.s.serial,jb(!why));
        emitInsertBinding(f,okA?a:b,okB?&b:nullptr);
        emitLevel(f);fputs("}",f);return;
    }
    if (!needMixerLevel(f)) return;
    auto& r=sp.r;
    r.pid=is.s.pid;r.root=is.s.root;r.epoch=is.s.epoch;r.serial=is.s.serial;
    r.definition=is.power?on:&kInsertBypassField;
    r.slot=is.slot;r.expected=static_cast<float>(is.expected);r.value=static_cast<float>(is.value);
    snprintf(r.field,sizeof(r.field),"%s",r.definition->name);
    sp.kind=mod461?"modulator_power":is.instrument?"instrument_power":is.power?"insert_power":"insert_bypass";
    sp.automationGuard=false;sp.expectedInstance=is.instance;sp.expectedCid=is.cid;
    sp.instrument=is.instrument;sp.checkController=is.checkController;sp.expectedController=is.controller;
    sp.expectedSlotToken=is.slotToken;
    if (!performWrite(f,sp,requestId)) return;
    const char* what=is.power?"power":"bypass";
    fprintf(f,"\"ok\":%s,\"operation\":\"set_insert_slot_%s\",\"mutation_submitted\":true,\"setter_calls\":1,\"slot\":%d,\"before\":%s,\"requested\":%s,\"after\":",
            jb(out.good),what,::host16_slot_kind::shown(is.slot),jb(out.before.raw==1.0f),jb(r.value==1.0f));
    if (out.slotConfirmed && std::isfinite(out.after.raw)) fputs(jb(out.after.raw==1.0f),f);else fputs("null",f);
    fprintf(f,",\"plugin_instance\":\"%llx\",\"expected_cid\":\"%s\",\"class_id_compared\":%s,"
        "\"expected_controller_compared\":%s,\"same_instance_verified\":%s",
        static_cast<unsigned long long>(out.identity.node),is.cid,jb(!out.identity.hardware),
        jb(is.checkController),jb(out.slotConfirmed));
    emitSwitchIdentity(f,out.identity);
    fprintf(f,",\"active_root\":\"%llx\",\"track_id\":\"%llx-%u\",\"expected_slot_compared\":%s",
            r.root,r.epoch,r.serial,jb(sp.expectedSlotToken!=0));
    fprintf(f,",\"effect_verified\":%s,\"result_unknown\":%s,\"journal_complete\":%s,\"compensation\":",
            jb(out.accepted),jb(!out.good),jb(out.journalComplete));
    if (out.good) {
        fprintf(f,"{\"kind\":\"conditional_parameter_restore\",\"operations\":[\"set_insert_slot_%s:expected_pid=%u:expected_root=%llx:track_id=%llx-%u%s:slot=%d:expected_cid=%s:expected_instance=%llx:expected_%s=%u:%s=%u",
               what,r.pid,r.root,r.epoch,r.serial,mod461?":section=Modulators":is.instrument?":section=Instrument":is.strips?":section=Strips":"",::host16_slot_kind::shown(is.slot),is.cid,
               static_cast<unsigned long long>(out.identity.node),what,is.value,what,is.expected);
        if (out.identity.controller) fprintf(f,":expected_controller=%llx",static_cast<unsigned long long>(out.identity.controller));
        fprintf(f,":expected_slot_token=%llx%s\"]}",static_cast<unsigned long long>(out.identity.slot),scopeSuffix?scopeSuffix:"");
    } else fputs("null",f);
    fputs(",\"error\":",f);js(f,out.good?nullptr:mod461?"modulator_power_not_verified_preserve_receipt":"insert_slot_switch_not_verified_preserve_receipt");
    emitWriteMembers(f,sp);
    fputc(',',f);emitLevel(f);fputs(",\"project_touched\":true,\"host_verified_on_build\":false}",f);
}
