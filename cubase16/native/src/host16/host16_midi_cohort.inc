#pragma once
// Shared copies use one event list. Only name all the affected parts if the
// directory walk already completed. No extra host call or track-tree pass.
struct Cohort {
    bool complete = false;
    const char* why = nullptr;
    unsigned count = 0;
    unsigned first = 0;   // its ids: cohortIds[first .. first + count], kept until the next request
};
static host16_rows::Table<uintptr_t> cohortIds; static unsigned cohortUsed = 0;
static void restartCohorts() { cohortUsed = 0; cohortIds.restart(); }
// The first directory walk records raw tokens. Recheck each candidate before
// advertising a definitive positive OR negative result. An unknown peer
// makes the cohort unknown, never an empty/unshared list.
static void validateCohortData(Directory& d) {
    if (!d.ok || d.partCount > kMaxDirParts) return;   // validate visible members even if some folders are opaque
    for (unsigned i = 0; i < d.partCount; ++i) {
        auto& p = d.parts[i];
        uintptr_t now = 0;
        if (!p.data || !rdv(p.pe + kPeData, now) || now != p.data || !heapObject(now) ||
            !vtIs(now, 0, kMidiPartVt, kMidiPartClassName, 0)) {
            p.data = 0;   // continue: another visible member can also have moved
        }
    }
    // Classify a changed topology as a torn read, not as an unshared part.
    // Unknown/opaque layouts keep their existing partial-read semantics.
    if (directoryCoversMidi(d) && !dirStillBound(d)) d.torn = true;
}
static void getCohort(Cohort& c, uintptr_t data, const Directory& d) {
    c.why = nullptr;
    c.count = 0; c.first = cohortUsed;
    c.complete = data && directoryCoversMidi(d);
    if (!c.complete) return;
    for (unsigned i = 0; i < d.partCount; ++i) {
        if (!d.parts[i].data) { c.why = "cohort_candidate_data_unreadable_or_changed"; c.complete = false; c.count = 0; return; }
        if (d.parts[i].data != data) continue;
        if (!cohortIds.room(cohortUsed + c.count + 1ull)) { c.why = host16_rows::kNoMemory; c.complete = false; c.count = 0; return; }
        cohortIds[c.first + c.count++] = d.parts[i].pe + 0x20;
    }
    cohortUsed += c.count;
    if (!c.count) c.complete = false;
}
static void emitCohort(FILE* f, const Cohort& c, uintptr_t data, const char* name="shared_copy") {
    fprintf(f,",\"%s\":",name);
    if (!data) fputs("{\"scanned\":false,\"error\":\"formal_Part_data_getter_profile_or_data_unreadable\"}", f);
    else if (!c.complete && c.why) {
        fputs("{\"scanned\":false,\"error\":", f); js(f, c.why); fputc('}', f);
    }
    else if (!c.complete)
        fputs("{\"scanned\":false,\"error\":\"complete_native_Part_tree_unavailable_on_build_folder_or_unlisted_tracks\"}", f);
    else {
        fprintf(f, "{\"scanned\":true,\"data_token\":\"%llx\",\"cohort_part_ids\":[", static_cast<unsigned long long>(data));
        for (unsigned i = 0; i < c.count; ++i)
            fprintf(f, "%s\"%llx\"", i ? "," : "", static_cast<unsigned long long>(cohortIds[c.first + i]));
        fprintf(f, "],\"cohort_size\":%u,\"is_shared\":%s,\"semantics\":\"same_formal_Part_data_token = Shared Copies (one event list; an edit in one Part is an edit in all)\"}",
                c.count, jb(c.count > 1));
    }
}
