// Query only: command service +0x40, Cubase 0x46f5810. 0=true, 1=false.
// The MixConsole handler in Cubase 15 does not honor "test only".
static bool isMixerHistoryCategory(const char* category){
    return category && _stricmp(category,"MixConsole History")==0;
}
static void inspectCommandStates(FILE* f){
    using Lookup=Result(*)(void*,const unsigned char*,void**);
    using State=Result(*)(void*,const char*,const char*);
    BridgeUnknown* service=nullptr;
    Result r=slot<Lookup>(liveBroker,3)(liveBroker,commandServiceID,reinterpret_cast<void**>(&service));
    if(r!=OK||!service){if(service)service->release();controlError(f,"command_service_unavailable");return;}
    static const char* queries[][2]={{"Transport","Start"},{"Transport","Stop"},{"Transport","Record"},{"Transport","Cycle"},{"Edit","Undo"},{"Edit","Redo"},{"MixConsole History","Undo MixConsole Step"},{"MixConsole History","Redo MixConsole Step"}};
    fputs("\"ok\":true,\"read_only\":true,\"commands_executed\":false,\"state_kind\":\"enabled_check_not_toggle_or_playback_state\",\"states\":[",f);
    for(int i=0;i<8;++i){
        if(isMixerHistoryCategory(queries[i][0])){
            if(i)fputc(',',f);
            fputs("{\"category\":\"MixConsole History\",\"command\":",f);jsonString(f,queries[i][1]);
            fputs(",\"enabled\":null,\"raw_tresult\":null,\"reason\":\"state_query_can_execute_the_step\"}",f);continue;
        }
        r=slot<State>(service,8)(service,queries[i][0],queries[i][1]);
        if(i)fputc(',',f);fputs("{\"category\":",f);jsonString(f,queries[i][0]);fputs(",\"command\":",f);jsonString(f,queries[i][1]);
        fprintf(f,",\"raw_tresult\":%d,\"enabled\":",r);
        if(r==0||r==1)fputs(r==0?"true":"false",f);else fputs("null",f);
        fputc('}',f);
    }
    fputs("]}",f);service->release();
}
