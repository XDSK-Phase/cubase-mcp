#pragma once
// W2e c-02/result-06-timecmd.json. The simulator independently tests an unavailable command.
#include "host16_trial.hpp"
namespace host16_timecmd {
constexpr bool kTempoWriteObserved = true;
constexpr bool kSignatureWriteObserved = true;
constexpr bool kCommandDispatchObserved = true;
#ifdef HOST16_TIMECMD_TEST_TEMPO
static inline bool tempoOpen() { return HOST16_TIMECMD_TEST_TEMPO(); }
static inline bool signatureOpen() { return HOST16_TIMECMD_TEST_SIGNATURE(); }
static inline bool dispatchOpen() { return HOST16_TIMECMD_TEST_DISPATCH(); }
#else
static inline bool tempoOpen() { return kTempoWriteObserved; }
static inline bool signatureOpen() { return kSignatureWriteObserved; }
static inline bool dispatchOpen() { return kCommandDispatchObserved; }
#endif
static constexpr const char kTempoBlock[] = "tempo_edit_unconfirmed_on_live_host(static match only)";
static constexpr const char kSignatureBlock[] = "time_signature_edit_unconfirmed_on_live_host(static match only)";
static constexpr const char kDispatchBlock[] = "command_dispatch_unconfirmed_on_live_host(deferred run not yet seen on 16)";
static constexpr const char kTempoObservation[] = "TC-T1..T6 on a sandbox copy: one history entry per edit, exact map after, exact map back after undo_tempo_edit";
static constexpr const char kSignatureObservation[] = "TC-S1..S3 on a sandbox copy: one history entry per edit, exact map after, exact map back after undo_time_signature_edit";
static constexpr const char kDispatchObservation[] = "TC-C1..C4 on a sandbox copy: Transport and Zoom commands run after the reply, the bridge answers while a dialog is open";
}
