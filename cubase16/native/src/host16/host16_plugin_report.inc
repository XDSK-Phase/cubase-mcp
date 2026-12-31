#pragma once
// Serialized only after both bounded walks and the project signature agree.
static void token(FILE* f,uintptr_t p) {
    if(p) fprintf(f,"\"%llx\"",static_cast<unsigned long long>(p)); else fputs("null",f);
}
static void emitUnread(FILE* f,const lc::Page& page) {   // which descriptors the walk skipped, by class
    fprintf(f,",\"unread_descriptors\":%u,\"unread_classes\":[",page.unread);
    for(unsigned i=0;i<page.unreadKinds;++i) {
        const auto& k=page.kinds[i];
        const auto info=vtableAddressOk(k.vtable)?rc::rttiOfVtable(state.report.image,k.vtable,Reader{}):decltype(rc::rttiOfVtable(state.report.image,k.vtable,Reader{})){};
        fputs(i?",{\"class\":":"{\"class\":",f); js(f,info.ok?info.name:nullptr);
        fputs(",\"class_rva\":",f); token(f,rvaOf(k.vtable)); fputs(",\"interface_rva\":",f); token(f,rvaOf(k.view));
        fputs(",\"why\":",f); js(f,k.why); fprintf(f,",\"count\":%u}",k.count);
    }
    fputc(']',f);
}
static void emitRegistry(FILE* f,const lc::Query& q,const lc::Page& page,uintptr_t root) {
    fputs("\"ok\":true,\"operation\":\"inspect_plugin_registry\",\"read_only\":true,\"report_only\":true,"
          "\"source\":\"in_memory_component_registry\",\"commands_executed\":false,\"scan_started\":false,"
          "\"complete_walk\":true,\"two_reads_match\":true,\"active_root\":",f); token(f,root);
    fprintf(f,",\"registry_observation\":\"%016llx\"",static_cast<unsigned long long>(page.hash.h));
    fprintf(f,",\"registry_layout_verified_on_host\":%s,\"load_enabled\":false,\"nodes\":%u,\"descriptors\":%u,"
              "\"total_matches\":%u,\"offset\":%u,\"limit\":%u,\"returned\":%u,\"next_offset\":",
              jb(lc::kRegistryVerified),page.nodes,page.total,page.matches,q.offset,q.limit,page.returned);
    if(q.offset+page.returned<page.matches) fprintf(f,"%u",q.offset+page.returned); else fputs("null",f);
    emitUnread(f,page);
    fputs(",\"class_id_filter\":",f);
    char cid[33]{};
    if(q.filter) {q.cid.print(cid);js(f,cid);} else fputs("null",f);
    if(q.filter) {
        fputs(",\"class_lookup\":",f);
        js(f,page.matches==0?"not_observed":page.matches==1?"unique_descriptor":"multiple_descriptors");
    }
    fputs(",\"items\":[",f);
    static char buf[lc::kMaxUnits*3+1];
    for(unsigned i=0;i<page.returned;++i) {
        const auto& d=page.items[i]; if(i) fputc(',',f);
        d.cid.print(cid); fputs("{\"class_id\":",f); js(f,d.cid.present()?cid:nullptr);
        fprintf(f,",\"enabled_byte\":%u,\"enabled\":%s,\"max_instances\":%d,\"subcategories\":",
                  static_cast<unsigned>(d.enabled),d.enabled<=1?jb(d.enabled==1):"null",static_cast<int>(d.maxInstances));
        js(f,lc::utf8(d,buf)?buf:nullptr);
        fprintf(f,",\"has_instrument_category\":%s,\"has_fx_category\":%s}",
                 jb(lc::hasCategory(d,u"Instrument")),jb(lc::hasCategory(d,u"Fx")));
    }
    fputs("],\"host_calls_this_request\":0,\"plugin_calls\":0,\"project_touched\":false}",f);
}
static void emitState(FILE* f,const Channel& row) {
    const auto& b=row.value;
    fputs(",\"state_binding\":{\"wrapper_class_rva\":",f); token(f,row.view.wrapperRva);
    fputs(",\"wrapper_rtti\":",f); js(f,row.view.wrapperRtti[0]?row.view.wrapperRtti:nullptr);
    fprintf(f,",\"candidate_component_observed\":%s,\"handler2_view_observed\":%s,"
              "\"component_interface_verified\":false,\"sdk_state_read\":false,\"setter_called\":false,"
              "\"host_dirty_notification_called\":false,\"write_enabled\":false,\"why\":",
              jb(row.view.observed),jb(b.handlerTwo));
    js(f,row.why?row.why:b.empty?"slot_empty":row.view.why); fputc('}',f);
}
static void emitChannel(FILE* f,const Channel& row,const lc::Context& c,int index,bool verbose) {
    const auto& b=row.value;
    const bool loaded=!row.why && b.occupied(), blank=!row.why && b.blank();
    const bool known=loaded || blank;
    char cid[33]{}; b.cid.print(cid);
    fprintf(f,"{\"channel_index\":%u,\"serial\":%u,\"channel_serial\":%u,\"track_id\":\"%llx-%u\","
              "\"active_root\":\"%llx\",\"kind\":",row.index,row.serial,row.serial,static_cast<unsigned long long>(c.epoch),
              row.serial,static_cast<unsigned long long>(c.project));
    js(f,row.kind.ok?row.kind.text:nullptr);
    const auto identity=row.vt>=state.base?row.vt-state.base:0;
    const char* role=identity==mx::inst::kInstrumentClass?"instrument":
                     identity==mx::inst::kSamplerClass?"sampler":
                     identity==mx::inst::kDrumClass?"drum":
                     identity==mx::inst::kRackClass?"rack":"other";
    fputs(",\"channel_class\":",f);js(f,role);
    fputs(",\"plugin_kind\":",f); js(f,index>=0?"insert":row.instrument?"instrument":nullptr);
    fputs(",\"slot_index\":",f); if(index>=0) fprintf(f,"%d",index); else fputs("null",f);
    if(index<0) {
        fprintf(f,",\"instrument_key\":\"effectType\",\"key_resolved\":null,\"slot_member_present\":%s,\"parameter_class_is_the_selection_class\":null,"
                  "\"selection_service_available\":null,\"selection_result\":null,\"current_raw\":null,"
                  "\"current_raw_finite\":null",jb(b.rolePresent));
    }
    fprintf(f,",\"slot_audit\":true,\"slot_binding_verified\":%s,\"enabled_in_build\":%s,\"slot_is_empty\":%s,"
              "\"same_instance_verified\":%s,\"class_id\":",jb(known),jb(known && b.verified),known?jb(blank):"null",jb(loaded));
    js(f,loaded?cid:nullptr);
    fprintf(f,",\"device_child_agreement\":%s,\"controller_bound\":%s,\"lookup_only\":true",
            known?"true":"null",jb(loaded && b.hasControl));
    fputs(",\"current_uid\":",f); js(f,loaded?cid:nullptr);
    fputs(",\"current_display\":",f); js(f,loaded && row.title.ok?row.title.text:nullptr);
    fprintf(f,",\"current_display_whole\":%s,\"why\":",jb(loaded && row.title.ok && !row.title.truncated));js(f,row.why);
    if(loaded) {
        fputs(",\"node_identity_token\":",f); token(f,b.node);
        fputs(",\"controller_identity_token\":",f); token(f,b.controller);
        fputs(",\"controller_source\":\"memory_access_getter_0x2068d20_reproduced\","
              "\"controller_wrapper\":\"VstEditController\"",f);
    }
    if(b.rolePresent && b.slot && !row.why) {
        fprintf(f,",\"category\":%u,\"mode\":%u,\"current_index\":",b.category,b.mode);
        if(b.hasIndices) fprintf(f,"%d",static_cast<int32_t>(b.currentRaw)); else fputs("null",f);
        fputs(",\"selector_low32_observation\":",f);
        if(b.hasIndices) fprintf(f,"\"%08x\"",b.selectedRaw); else fputs("null",f);
        fputs(",\"edit_restricted\":",f); fputs(b.editRestrictionKnown?jb(b.editRestricted):"null",f);
    }
    if(!verbose && index<0 && identity==mx::inst::kInstrumentClass && loaded)
        fprintf(f,",\"slot_power_on\":%s",row.inventoryPower<0?"null":jb(row.inventoryPower!=0));
    if(verbose && b.rolePresent && !row.why) {
        const auto& evidence=row.slotObservation;
        fputs(",\"slot_identity_token\":",f); token(f,b.slot);
        fprintf(f,",\"slot_on_observed\":%s,\"editor_switch_observed\":%s,\"editor_window_verified\":false,"
                   "\"selector_shape_observed\":%s,\"selector_service_called\":false",
                evidence.on<0?"null":jb(evidence.on!=0),evidence.edit<0?"null":jb(evidence.edit!=0),
                jb(evidence.selectorTyped));
    }
    if(verbose) emitState(f,row);
    fputc('}',f);
}
static void emitInventory(FILE* f,const Inventory& frame,const lc::Context& c,lc::Kind kind,int index,unsigned depth) {
    const bool binding=kind==lc::Kind::Binding;
    const char* name=binding?"inspect_plugin_state_binding":kind==lc::Kind::InstrumentSlot?"inspect_instrument_slot":"inspect_instrument_load";
    fputs("\"ok\":true,\"read_only\":true,\"report_only\":true,\"commands_executed\":false,\"operation\":",f); js(f,name);
    fputs(",\"active_root\":",f); token(f,c.project);
    fputs(",\"slot_index\":",f); if(index<0) fputs("null",f); else fprintf(f,"%d",index);
    fputs(",\"report_cap\":null,\"two_reads_match\":true,\"slot_source\":\"validated_mixer_members\","
          "\"selection_service_called\":false,\"load_enabled\":false,\"clear_enabled\":false,\"state_capture_enabled\":false",f);
    if(kind==lc::Kind::InstrumentSlot)
        fprintf(f,",\"requested_depth\":%u,\"legacy_parameter_walk\":false,\"locator_route\":\"channel_member_only\"",depth);
    if(binding) {
        fputs(",\"slot\":",f); emitChannel(f,frame.rows[0],c,index,true);
    } else {
        fputs(",\"channels\":[",f);
        for(unsigned i=0;i<frame.reported;++i) {
            if(i) fputc(',',f);
            emitChannel(f,frame.rows[i],c,index,false);
        }
        fprintf(f,"],\"channels_reported\":%u,\"channels_total\":%u,\"instrument_channels\":%u,"
                  "\"identified_instrument_slots\":%u,\"loadable_channels\":0",frame.reported,frame.total,frame.relevant,frame.identified);
    }
    fputs(",\"host_calls_this_request\":0,\"plugin_calls\":0,\"writes_performed\":0,\"project_touched\":false}",f);
}
static void deny(FILE* f,const char* reason,const char* resolver=nullptr,const char* detail=nullptr) {
    fputs("\"ok\":false,\"error\":\"operation_not_wired_on_16\",\"reason\":",f); js(f,reason);
    if(detail) {fputs(",\"preflight_error\":",f); js(f,detail);}
    fputs(",\"live_observation_that_resolves_it\":",f);
    js(f,resolver?resolver:"independent static qualification before any host mutation");
    fputs(",\"mutation_submitted\":false,\"submitted\":false,\"write_attempted\":false,\"setter_calls\":0,"
          "\"effect_verified\":false,\"state_setter_called\":false,\"host_dirty_notification_called\":false,"
          "\"after\":null,\"receipt_id\":null,\"receipt_released\":false,\"result_unknown\":false,"
          "\"slot_power_on_submitted\":false,\"replaced\":false,\"retain_operation\":null,\"undo_operation\":null,"
          "\"undo_route\":null,\"host_preferences_unchanged_observed\":null,"
          "\"host_preferences_reason\":\"no_preference_store_read_on_16\","
          "\"executed\":false,\"project_touched\":false,\"host_calls_this_request\":0,\"plugin_calls\":0}",f);
}
static void lifecycleStatus(FILE* f) {
    fputs(",\"plugin_lifecycle\":{\"report_only\":true,\"registry_audit\":true,\"instrument_audit\":true,"
          "\"state_binding_audit\":true,\"setfx_observation_v1\":true,",f);
    const char* on=jb(host16_plugin_select::open()); const char* direct=jb(host16_plugin_select::setFxOpen());   // the tools load and clear by SetFx
    fprintf(f,"\"selection_service_observation_v1\":true,\"selection_service_used\":%s,\"load\":%s,\"clear\":%s,",on,direct,direct);
    fprintf(f,"\"setfx_occupied_insert_v1\":%s,",jb(host16_plugin_select::setFxOccupiedInsert()));
    if(!host16_plugin_select::enabled() && host16_plugin_select::admitted())   // observed in this process, not in the build
        fprintf(f,"\"observation_ticket\":\"%016llx\",\"instrument_observed\":%s,",host16_plugin_select::ticket,
                jb((host16_plugin_select::evidence&host16_plugin_select::InstrumentSlot)!=0));
    const bool instState=host16_instrument_state::enabled();
    fprintf(f,"\"capture\":%s,\"preset_apply\":%s,\"preset_scope\":",jb(instState),jb(instState));
    js(f,instState?"instrument_preset_state":nullptr);
    fputs(",\"native_undo_verified\":false,\"insert_reason\":",f);
    js(f,host16_plugin_select::setFxOpen()?nullptr:lc::kLoadBarrier);
    fputs(",\"instrument_reason\":",f); js(f,host16_plugin_select::setFxOpen()?nullptr:lc::kSynthBarrier);
    fputs(",\"state_read_reason\":",f); js(f,instState?nullptr:lc::kStateReadBarrier);
    fputs(",\"state_write_reason\":",f); js(f,instState?nullptr:lc::kStateWriteBarrier);
    fputs(",\"registry_layout_verified\":false,\"host_verified_on_build\":false}",f);
}
