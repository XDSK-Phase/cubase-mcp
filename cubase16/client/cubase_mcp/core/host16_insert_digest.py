"""Independent PP1 evidence for a user-requested ordinary insert digest on Cubase 16.
This path cannot make a denied F3 state binding usable by a setter or a preset apply.
"""
from . import host16_insert_identity as identity
from .mailbox import BridgeError


def observation(s, frame, channel, native, index, packet):
    """Retain only the exact denial containing two matching, named Inserts reads."""
    p = s.project
    if (not isinstance(frame, dict)
            or not identity._matches(frame, protocol=1, pid=p.pid, thread=p.thread, active_root=p.root,
                                     ok=True, read_only=True, same_project_verified=True,
                                     two_walks_identical=True, writes_performed=0)
            or not identity._uint(frame.get("id"), 2**63-1, 1)):
        return None
    data = identity.observation(p, native, index, packet, after=frame["id"])
    if data is None:
        return None
    rows = frame.get("channels")
    ix = data["channel_index"]
    # Only a complete census preserves raw child indices. Never identify a channel by index alone.
    if (not isinstance(rows, list) or type(frame.get("channels_total")) is not int
            or ix >= frame["channels_total"] or not 0 <= index < 16
            or channel != f"{p.id}.{native}" or sum(r.get("track_id") == native for r in rows) != 1):
        return None
    if frame.get("complete_channel_census") is True and (ix >= len(rows) or rows[ix].get("track_id") != native):
        return None
    return dict(status="observed", project_id=p.id, action="inspect_preset", section="Inserts",
                slot_index=index, channel_id=channel, read_only=True, slot_observation=data,
                observed_state="insert_observation_only", slot_observation_request_id=packet["id"],
                preset_binding_error=identity.PRESET_DENIED, preset_binding_verified=False,
                state_capture_enabled=False, preset_verified=False, slot_identity_verified=False)


def check(observed, state):
    """The CID comes from the independent, scoped SDK reader, never from the denied slot report."""
    def invalid():
        return BridgeError("Cubase 16 did not verify this insert's SDK digest. No preset action was sent.",
                           outcome="not_submitted", request_id=state.get("id"))
    # host16_presets.snapshot already validates the project, channel, two instance tokens, FUnknown,
    # state coverage, per-chunk size / SHA and absence of serialized data in a digest response.
    if (not identity._uint(state.get("id"), 2**63-1, observed["slot_observation_request_id"]+1)
            or not identity._uint(state.get("plugin_parameter_level"), 2, 1)
            or not identity._uint(state.get("plugin_calls"), low=1)
            or not identity._matches(state, protocol=1, error=None, host_calls_this_request=0,
                                     plugin_fault=None, slot_index=observed["slot_index"],
                                     controller_source="memory_access_getter_0x2068d20_reproduced")
            or not identity._matches(state.get("references"), exact=True, acquired=True, released=True)
            or any(k in state and state[k] is not False and not identity._uint(state[k], 0)
                   for k in ("latched","faulted","submitted","mutation_submitted","executed",
                             "host_writes","selection_changed","result_unknown","setter_calls"))):
        raise invalid()

