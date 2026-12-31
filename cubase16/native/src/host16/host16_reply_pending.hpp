#pragma once
#include <windows.h>
// One finished reply of the 16 service that is not published yet. As 15 (pending_reply.h, crud_bridge.inc bridgeTick): the
// bytes stay in the private .tmp file, the rename is tried again on every tick, the handler never runs again, and the lane
// takes no new request until the reply is out. 15 has no limit on the attempts, so there is none here.
// Used by the one UI thread of identity_service only.
namespace host16_reply_pending {
class Reply {
    unsigned long long id_ = 0, reportId_ = 0;
    unsigned attempts_ = 0, report_ = 0;
    DWORD error_ = 0;
public:
    bool pending() const { return id_ != 0; }
    unsigned long long id() const { return id_; }
    unsigned attempts() const { return attempts_; }
    DWORD error() const { return error_; }
    void hold(unsigned long long id) { id_ = id; attempts_ = 0; error_ = 0; }   // after the last byte was written and the file closed
    bool publish(const wchar_t* temp, const wchar_t* output) {
        if (!pending()) return true;
        ++attempts_;
        if (!MoveFileExW(temp, output, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { error_ = GetLastError(); return false; }
        if (attempts_ > 1) { reportId_ = id_; report_ = attempts_ - 1; }
        id_ = 0; error_ = 0;
        return true;
    }
    void discard() { id_ = 0; attempts_ = 0; error_ = 0; }   // the end of a session gives up the delivery, never the execution floor
    // For the next reply of the lane, once: how often the earlier one had to be tried again.
    bool takeReport(unsigned long long& id, unsigned& retries) {
        if (!report_) return false;
        id = reportId_; retries = report_; report_ = 0;
        return true;
    }
};
}  // namespace host16_reply_pending
