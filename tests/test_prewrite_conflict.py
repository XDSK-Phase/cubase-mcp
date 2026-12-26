"""A stale cache read and a live comparison failure need different recovery."""
from unittest import TestCase

from cubase_mcp import server
from cubase_mcp.core import batch_scope, host
from cubase_mcp.core.mailbox import BridgeError, MailboxSession
from cubase_mcp.core.prewrite_refusals import load_registry, PreWriteRefusal, tool_call_scope


class Freshness(TestCase):
    def test_native_comparisons_never_overwrite_an_intervening_edit(self):
        for code in ("mixer_volume_expected_raw_or_display_changed",
                     "track_or_history_changed_before_rename",
                     "routing_assignment_CAS_tree_or_recoverable_current_option_changed_no_setter",
                     "insert_plugin_or_expected_bypass_changed_no_setter"):
            op = next(k for k, codes in load_registry().items() if code in codes)
            for as_result in (False, True):
                calls = []
                def change():
                    calls.append(op)
                    if len(calls) > 1:
                        return {"status": "applied"}
                    if not as_result:
                        MailboxSession._raise_prewrite_refusal(op, 7, dict(id=7, ok=False, error=code, pid=1, thread=2))
                    return {"status": "refused", "error": code}
                with self.subTest(code=code, returned=as_result), tool_call_scope() as writes:
                    if as_result:
                        self.assertEqual("refused", server._call_with_fresh_project_retry(change, writes)["status"])
                    else:
                        with self.assertRaises(PreWriteRefusal):
                            server._call_with_fresh_project_retry(change, writes)
                    self.assertEqual([op], calls)

    def test_only_cache_only_miss_is_refreshable(self):
        for as_result in (False, True):
            for mode in ("cached", "live", "write", "marker", "resume", "explicit", "uncertain", "uncached"):
                with (self.subTest(mode=mode, returned=as_result), batch_scope.tool_call() as scope,
                      tool_call_scope() as writes):
                    calls = []
                    def invoke():
                        calls.append(1)
                        if len(calls) > 1:
                            return {"status": "applied"}
                        host.CACHED_PROJECT_USED.set(mode != "uncached")
                        if mode == "live":
                            scope.live_context = True
                            batch_scope.note_failure()
                        elif mode == "write":
                            writes.append("prior_write")
                        elif mode == "marker":
                            scope.marker_binding = ("project", "cursor")
                        elif mode == "resume":
                            scope.resume_project_id = "1.2.ab"
                        code = "expected_active_root_mismatch"
                        if as_result:
                            return dict(status="refused", error=code, no_rerun=mode == "explicit",
                                        result_unknown=mode == "uncertain")
                        exc = BridgeError(code, outcome="unknown" if mode == "uncertain" else "not_submitted")
                        exc.no_rerun = mode == "explicit"
                        raise exc
                    if not as_result and mode != "cached":
                        with self.assertRaises(BridgeError):
                            server._call_with_fresh_project_retry(invoke, writes)
                    else:
                        result = server._call_with_fresh_project_retry(invoke, writes)
                        self.assertEqual("applied" if mode == "cached" else "refused", result["status"])
                    self.assertEqual(2 if mode == "cached" else 1, len(calls))

    def test_read_plan_can_still_refresh_once(self):
        for code in ("fresh_formal_track_and_name_snapshot_required",
                     "preview_token_or_owner_conflict_repreview_required_zero_factory"):
            with self.subTest(code=code), batch_scope.tool_call(), tool_call_scope() as writes:
                calls = []
                def prepare():
                    calls.append(1)
                    if len(calls) == 1:
                        raise BridgeError(code)
                    return {"status": "ready"}
                self.assertEqual("ready", server._call_with_fresh_project_retry(prepare, writes)["status"])
                self.assertEqual(2, len(calls))


class AutomationUndo(TestCase):
    def test_last_qualified_step_even_with_a_retained_automation_point(self):
        from types import SimpleNamespace
        scope = SimpleNamespace(entries=["step"], entry_txns={"step": [812]},
                                separate_steps=0, separate_steps_known=True, unfoldable=False, in_take=False)
        reply = dict(status="applied", outcome="applied", parameter_id=66, request_id="812",
                     retain_request_id="812", receipt_id="1", point={"id": "abc", "normalized": .4121})
        actual = server._undo_hint("automation_edit", reply, scope, True)
        self.assertEqual(dict(tool="undo_edit", scope="midi_batch", request_id="812"), actual["undo"])
        self.assertEqual(1, actual["undo_steps"])
        for flag in ("result_unknown", "receipt_pending", "applied_pending"):
            self.assertNotIn("undo", server._undo_hint("automation_edit", {**reply, flag: True}, scope, True))
        scope.entry_txns.clear()
        self.assertNotIn("tool", server._undo_hint("automation_edit", reply, scope, True).get("undo", {}))
