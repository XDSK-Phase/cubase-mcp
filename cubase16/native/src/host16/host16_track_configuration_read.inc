// P6: registry choices for creation (not the configuration of an existing channel).
// Include inside wr::mgmt. No creation, menu preparation, global preferences or host calls.
static tm6::Catalog catalogA,catalogB;
static void config(FILE* f,const char* op) {
    tm6::ScopeRoot id{}; const char* type=nullptr;
    if (!tm6::kind(argsOf(op),id,type) || id.pid!=GetCurrentProcessId())
        return refuse15(f,"fresh_PID_root_Audio_Group_or_FX_configuration_catalog_required");
    const auto epoch=state.scopeEpoch;
    if (!freshProject(id.root,epoch)) return refuse15(f,"active_project_changed_before_configuration_read");
    bool ok=false;
    auto work=[&] {
        NativeRegionCacheScope regions;
        // d.speakers occupies one contiguous registry in the pinned module's data segment.
        if (rc::imageClass(state.report.image,state.base+tm6::kSpeakerStart)!=rc::AddressClass::ImageData ||
            rc::imageClass(state.report.image,state.base+tm6::kSpeakerEnd-1)!=rc::AddressClass::ImageData) return;
        ok=tm6::catalog(state.base,Reader{},catalogA) && tm6::catalog(state.base,Reader{},catalogB) &&
           tm6::sameCatalog(catalogA,catalogB);
    };
    if (!H16_GUARD(work,"p6_configurations_read")) ok=false;
    if (!ok || !freshProject(id.root,epoch)) return refuse15(f,"speaker_registry_incomplete_changed_or_project_changed");
    fprintf(f,"\"ok\":true,\"read_only\":true,\"complete_registered_catalog\":true,\"two_reads_stable\":true,"
              "\"native_mutation_calls\":0,\"host_calls_this_request\":0,\"global_AddTrack_settings_changed\":false,"
              "\"kind\":\"%s\",\"configuration_token\":\"%016llx\",\"choices\":[",
        type,static_cast<unsigned long long>(tm6::configurationToken(catalogB,id)));
    const bool audio=!strcmp(type,"audio");
    for (unsigned i=0;i<tm6::kLayouts;++i) {
        const auto& s=catalogB.rows[i];
        fprintf(f,"%s{\"speaker_arrangement_id\":%d,\"registered_native_label\":\"",i?",":"",s.id);
        for (unsigned j=0;j<s.length;++j) {
            const unsigned ch=s.label[j];
            if (ch>=32 && ch<127 && ch!='"' && ch!='\\') fputc(static_cast<int>(ch),f);
            else fprintf(f,"\\u%04x",ch);
        }
        fprintf(f,"\",\"selectable\":%s,\"channel_count\":%u,\"native_speaker_position_codes\":[",
            jb(tm6::choice(catalogB,i,audio)),s.count);
        for (unsigned j=0;j<s.count;++j) fprintf(f,"%s%d",j?",":"",s.codes[j]);
        fputs("]}",f);
    }
    fputs("],\"scope\":\"native_registered_speaker_ID_not_SDK_bitmask\","
          "\"host_verified_on_build\":false,\"track_factory_enabled\":false}",f);
}
