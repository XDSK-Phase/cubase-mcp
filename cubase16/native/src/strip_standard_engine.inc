#pragma once
#include <array>
struct StripStandardSnapshotRow{ControllerParameterInfo info={};double value=0;};
struct StripStandardSnapshot{
 StripStandardSnapshotRow rows[256]; int count=0, reported=0; bool complete=false;
 // Preserve an SDK hole mask. 1 unreadable, 2+ID ambiguous. rows[] contains only uniquely verified controls.
 std::array<uint64_t,256> holes{};
};
static bool stripSnapshotShape(const StripStandardSnapshot&a,const StripStandardSnapshot&b) {
 return a.count==b.count && a.reported==b.reported && a.holes==b.holes;
}
static const char* stripMissingID(const StripStandardSnapshot&s,uint32_t id,const char* fallback){
 for(int i=0;i<s.reported;++i)if(s.holes.at(i)==2ull+id)return "duplicate_parameter_id_in_controller";
 return s.reported>s.count?"parameter_not_identifiable_in_partial_controller_table":fallback;
}
static void stripSkipped(FILE*f,const StripStandardSnapshot&s) {
 if(s.reported==s.count)return;
 fprintf(f,"\"skipped_rows\":%d,\"unreadable_parameter_rows\":[",s.reported-s.count);
 bool first=true;
 for(int i=0;i<s.reported;++i)if(s.holes.at(i)){fprintf(f,"%s%d",first?"":",",i);first=false;}
 fputs("],",f);
}
// VST3 labels end at NUL. The plug-in does not own a contract for the remaining bytes.
template <size_t N, size_t M> static bool controllerLabelEqual(const char16_t (&a)[N],const char16_t (&b)[M]) noexcept {
    for (size_t i=0; i<N && i<M; ++i) {
        if (a[i]!=b[i]) return false;
        if (a[i]==0) return true;
    }
    return N==M;
}
static bool stripStandardInfoEqual(const ControllerParameterInfo&a,const ControllerParameterInfo&b){return a.id==b.id&&a.stepCount==b.stepCount&&a.flags==b.flags&&a.unitId==b.unitId&&a.defaultNormalizedValue==b.defaultNormalizedValue&&controllerLabelEqual(a.title,b.title)&&controllerLabelEqual(a.shortTitle,b.shortTitle)&&controllerLabelEqual(a.units,b.units);}
static bool stripStandardSnapshot(void*ctrl,StripStandardSnapshot&out,const char**error){
 out.complete=false;out.count=0;auto fail=[&](const char*e){if(error)*error=e;return false;};int count=slot<int32_t(*)(void*)>(ctrl,8)(ctrl);if(count<0||count>256)return fail("strip_transaction_parameter_count_out_of_bounds");out.reported=count;
 out.holes.fill(0);std::array<bool,256> identified{};
 for(int i=0;i<count;++i){
   auto&r=out.rows[i];r=StripStandardSnapshotRow{};
   if(slot<Result(*)(void*,int32_t,ControllerParameterInfo*)>(ctrl,9)(ctrl,i,&r.info)!=OK){out.holes.at(i)=1;continue;}
   identified.at(i)=true;
   if(r.info.stepCount<0||!std::isfinite(r.info.defaultNormalizedValue))out.holes.at(i)=1;
   for(int j=0;j<i;++j)if(identified.at(j)&&out.rows[j].info.id==r.info.id)out.holes.at(j)=out.holes.at(i)=2ull+r.info.id;
   if(out.holes.at(i))continue;
   r.value=slot<double(*)(void*,uint32_t)>(ctrl,14)(ctrl,r.info.id);
   if(!std::isfinite(r.value)||r.value<0||r.value>1)out.holes.at(i)=1;
 }
 for(int i=0;i<count;++i)if(!out.holes.at(i)){if(i!=out.count)out.rows[out.count]=out.rows[i];++out.count;}
 out.complete=true;if(error)*error=nullptr;return true;
}
static const StripStandardSnapshotRow*stripStandardRow(const StripStandardSnapshot&s,uint32_t id){for(int i=0;i<s.count;++i)if(s.rows[i].info.id==id)return&s.rows[i];return nullptr;}
static bool stripStandardEqual(const StripStandardSnapshot&a,const StripStandardSnapshot&b,uint32_t target=0,bool changed=false,double wanted=0){
 if(!a.complete||!b.complete||!stripSnapshotShape(a,b))return false;for(int i=0;i<a.count;++i){auto&x=a.rows[i];auto*y=stripStandardRow(b,x.info.id);if(!y||!stripStandardInfoEqual(x.info,y->info))return false;int p=stripStandardPolicy(x.info);if(p==1||p==2)continue;double expected=changed&&x.info.id==target?wanted:x.value;if(y->value!=expected)return false;}return true;
}
struct StripStandardEditResult{Result begin=-1,set=-1,perform=-1,end=-1;double accepted=NAN,after=NAN;bool notificationAttempted=false,controllerVerified=false;const char*error=nullptr;};
static StripStandardEditResult stripStandardGesture(void*ctrl,void*handler,uint32_t id,double value){
 StripStandardEditResult r;r.begin=slot<Result(*)(void*,uint32_t)>(handler,3)(handler,id);if(r.begin!=OK){r.error="strip_begin_edit_failed";return r;}
 r.set=slot<Result(*)(void*,uint32_t,double)>(ctrl,15)(ctrl,id,value);r.accepted=slot<double(*)(void*,uint32_t)>(ctrl,14)(ctrl,id);
 if(r.set!=OK)r.error="strip_controller_set_failed";else if(!std::isfinite(r.accepted)||r.accepted<0||r.accepted>1)r.error="strip_accepted_value_invalid";else{r.notificationAttempted=true;r.perform=slot<Result(*)(void*,uint32_t,double)>(handler,4)(handler,id,r.accepted);if(r.perform!=OK)r.error="strip_perform_edit_failed";}
 r.end=slot<Result(*)(void*,uint32_t)>(handler,5)(handler,id);if(r.end!=OK&&!r.error)r.error="strip_end_edit_failed";r.after=slot<double(*)(void*,uint32_t)>(ctrl,14)(ctrl,id);
 r.controllerVerified=r.set==OK&&std::isfinite(r.accepted)&&fabs(r.accepted-value)<=1e-7&&r.after==r.accepted;
 if(!r.controllerVerified&&!r.error)r.error="strip_controller_readback_unverified";return r;
}
static bool stripStandardRestoreBaseline(void*ctrl,void*handler,const StripStandardSnapshot&before,StripStandardSnapshot&after,const char**error){
 if(!before.complete)return false;StripStandardSnapshot current;if(!stripStandardSnapshot(ctrl,current,error)||!stripSnapshotShape(current,before))return false;
 for(int i=0;i<before.count;++i){const auto&x=before.rows[i];const auto*y=stripStandardRow(current,x.info.id);if(!y||!stripStandardInfoEqual(x.info,y->info))return false;if(y->value==x.value)continue;int p=stripStandardPolicy(x.info);if(p==1||p==2)continue;if(p!=0){if(error)*error="strip_nonpersistent_side_effect_cannot_restore";return false;}auto gesture=stripStandardGesture(ctrl,handler,x.info.id,x.value);if(gesture.error){if(error)*error=gesture.error;return false;}}
 if(!stripStandardSnapshot(ctrl,after,error)||!stripStandardEqual(before,after)){if(error)*error="strip_exact_compensation_unverified";return false;}if(error)*error=nullptr;return true;
}
