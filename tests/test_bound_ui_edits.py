"""Offline only. Exercise the actual methods, policy, binding and retry code without importing Cubase."""
from __future__ import annotations

import ast
from contextlib import contextmanager
from contextvars import ContextVar
from dataclasses import dataclass
from types import ModuleType, SimpleNamespace as NS
from urllib.parse import quote
import re
import sys
import unittest

from pathlib import Path
import cubase_mcp

PKG = Path(cubase_mcp.__file__).resolve().parent
NATIVE = PKG.parent.parent / "native"
if (PKG.parent / "native" / "src").is_dir():
    NATIVE = PKG.parent / "native" / "src"



def module(name, **attrs):
    mod = ModuleType(name)
    mod.__package__ = name.rpartition(".")[0]
    mod.__dict__.update(attrs)
    sys.modules[name] = mod
    if "." in name:
        parent, leaf = name.rsplit(".", 1)
        setattr(sys.modules[parent], leaf, mod)
    return mod


def read(name):
    return (PKG / name).read_text(encoding="utf-8-sig")


def selected(text, names):
    body = []
    for node in ast.parse(text).body:
        if getattr(node, "name", "") in names:
            body.append(node)
        if isinstance(node, ast.Assign) and getattr(node.targets[0], "id", "") in names:
            body.append(node)
    return ast.unparse(ast.Module(body=body, type_ignores=[]))


def load(mod, source):
    exec(compile(source, mod.__name__, "exec"), vars(mod))


class BridgeError(Exception):
    outcome = "unknown"
    pending_batch = False
    request_id = 501


module("_ui_sandbox_testbench")
module("_ui_sandbox_testbench.core")
module("_ui_sandbox_testbench.adapters")
scope = module("_ui_sandbox_testbench.core.batch_scope")
load(scope, read("core/batch_scope.py"))
errors = module("_ui_sandbox_testbench.core.aci_errors")
load(errors, read("core/aci_errors.py"))
policy = module("_ui_sandbox_testbench.core.command_denylist")
load(policy, read("core/command_denylist.py"))
ops = module("_ui_sandbox_testbench.adapters.ui_ops", quote=quote)
load(ops, selected(read("adapters/ui_ops.py"), {"SAFE_EXACT","SAFE_CATEGORIES","LIFECYCLE","UI_THREAD",
                                              "command_policy","command_wire","runs_on_ui_thread"}))
coop = module("_ui_sandbox_testbench.core.cooperation", current=lambda: None)
writes = []
module("_ui_sandbox_testbench.core.prewrite_refusals", current_tool_writes=lambda: writes)
host = module("_ui_sandbox_testbench.core.host", re=re, dataclass=dataclass, batch_scope=scope, BridgeError=BridgeError,
              BUILD="mock", forget_active_project=lambda: None, CACHED_PROJECT_USED=ContextVar("cached"),
              stale_project_error=lambda text: True)  # exercise the stale-project retry condition
load(host, selected(read("core/host.py"), {"HEX_HANDLE","Project","_bound_project"}))
server = module("_ui_sandbox_testbench.server", _receipt=errors.receipt, _batch_scope=scope, BridgeError=BridgeError,
                _coop=coop, _stale_snapshot_code=lambda err: None)
load(server, selected(read("server.py"), {"_call_with_fresh_project_retry"}))
clock = NS(t=0)
clock.monotonic = lambda: clock.t
clock.sleep = lambda t: setattr(clock, "t", clock.t + t)
facade = module("_ui_sandbox_testbench.facade", time=clock, Project=host.Project, HEX_HANDLE=host.HEX_HANDLE,
                checked=lambda sess, wire, **kw: sess.call(wire), _batch_scope=scope, _cooperation=coop,
                BridgeError=BridgeError, _txn=NS(note_history=lambda *args: None), ui_ops=ops)
facade_src = read("facade.py")
studio = next(n for n in ast.parse(facade_src).body if isinstance(n, ast.ClassDef) and n.name=="CubaseStudio")
studio.bases = []
studio.body = [n for n in studio.body if getattr(n, "name", "") in {
    "cubase_command", "_command_history_snapshot", "_command_history_result"}]
load(facade, ast.unparse(studio))

PID, THREAD, ROOT, ALT = 44, 87, "aabb", "ccdd"
UID = f"{PID}.{THREAD}.{ROOT}"
OTHER = f"{PID}.{THREAD}.{ALT}"
hist = dict(ok=True, pid=PID, thread=THREAD, root=ROOT, undo_entry="101", redo_entry="0",
            inhibited_or_active_group=False)


class Rig(facade.CubaseStudio):
    """Mailbox and UI queue model. Native-only constraints are checked separately below."""
    def __init__(self, **options):
        self.mailbox = self
        self.expected_project_id = None
        self.history = [hist.copy(), dict(hist, undo_entry="102")]
        self.status = dict(ok=True, project_bound_ui_edits=True, pid=PID, thread=THREAD)
        self.queue = dict(ok=True, id=501, queued=True, pid=PID, thread=THREAD)
        self.poll = dict(ok=True, pid=PID, thread=THREAD, deferred_command=dict(request=501,state="returned",result=0))
        self.main, self.ui, self.executions = [], [], []
        self.queue_uid = self.dispatch_uid = UID
        self.__dict__.update(options)

    @contextmanager
    def session(self):
        yield self

    def call(self, wire):
        self.main.append(wire)
        if wire == "inspect_project_history_tops":
            assert scope.needs_fresh_reads()
            host.CACHED_PROJECT_USED.set(True)
            return self.value(self.history.pop(0))
        if wire.startswith("query_command_state:"):
            return {"enabled":True}
        if wire == "list_native_commands":
            return {"categories":[{"name":"Edit","commands":["Delete","Copy"]}]}
        if wire.startswith("dispatch_command:"):
            return dict(queued=True)
        raise AssertionError(wire)

    @staticmethod
    def value(x):
        if isinstance(x, Exception):
            raise x
        return x

    def _command_readback(self, category):
        return None

    def _ui_status_quiet(self):
        return self.status

    def _ui_lane(self):
        return NS(call=self.dispatch)

    def dispatch(self, wire):
        self.ui.append(wire)
        if wire == "ui_status":
            return self.value(self.poll)
        assert wire.startswith("ui_command:")
        if wire.startswith("ui_command:project="):
            assert len(writes)==1
            if not wire.startswith("ui_command:project="+self.queue_uid+":"):
                return dict(self.queue, ok=False, queued=False, error="project_context_changed_before_queue")
            if self.dispatch_uid != self.queue_uid:
                self.poll["deferred_command"].update(state="refused",result=-1,executed=False,
                    error="project_context_changed_before_dispatch")
                return self.queue
        if isinstance(self.queue, dict) and self.queue.get("queued"):
            self.executions.append(wire)
        return self.value(self.queue)

    def run(self, pair="Edit|Delete", action="run"):
        writes.clear()
        category, command = pair.split("|")
        # The real stale-project wrapper must never turn a failed dispatch into a second edit.
        return server._call_with_fresh_project_retry(self.cubase_command, writes, action,
                                                      category=category,command=command)


class UiEdit(unittest.TestCase):
    def setUp(self):
        coop.current = lambda: None
        clock.t = 0

    def refused(self, rig, queued=False):
        result = rig.run()
        self.assertEqual((result["status"],result["outcome"],result["executed"]),
                         ("refused","not_submitted",False))
        self.assertFalse(result["automatic_retry_allowed"])
        self.assertFalse(rig.executions)
        self.assertEqual(len([s for s in rig.ui if s.startswith("ui_command:")]), int(queued))
        self.assertEqual(len(writes), int(queued))
        return result

    def unknown(self, rig):
        result = rig.run()
        self.assertEqual((result["status"],result["outcome"]), ("incomplete","unknown"))
        self.assertTrue(result["result_unknown"])
        self.assertFalse(result["automatic_retry_allowed"])
        self.assertFalse(result["effect_verified"])
        self.assertTrue(errors.receipt(result).no_retry)
        self.assertNotIn("executed",result)
        self.assertEqual(sum(s.startswith("ui_command:") for s in rig.ui),1)
        return result

    def test_all_ten_exact_edits_and_encoded_names(self):
        self.assertEqual(len(policy.EDITS),10)
        for pair in policy.EDITS:
            with self.subTest(pair=pair), scope.batch() as batch:
                rig = Rig(expected_project_id=UID)
                batch.project = host.Project(PID,THREAD,ROOT)
                result = rig.run(pair)
                self.assertEqual(result["status"],"applied")
                self.assertTrue(result["history_changed"])
                self.assertFalse(result["effect_verified"])
                self.assertEqual(result["project_id"],UID)
                self.assertEqual(rig.main, ["inspect_project_history_tops"]*2)
                self.assertEqual(rig.executions, ["ui_command:project="+UID+":"+ops.command_wire(*pair.split("|"))])
                self.assertIsNone(batch.project)
                self.assertEqual(writes,["ui_command"])

    def test_attachment(self):
        for other in (OTHER, "45.87.aabb", "44.88.aabb"):
            with self.subTest(other=other):
                self.refused(Rig(expected_project_id=other))

    def test_bad_history(self):
        for first in (None, {}, BridgeError(), OSError(), dict(hist, ok=False),dict(hist,pid=False),
                      dict(hist,thread=0),dict(hist,root="0"),dict(hist,root="abc:Edit|Delete"),
                      dict(hist,undo_entry=None), {k:v for k,v in hist.items() if k!="redo_entry"}):
            with self.subTest(first=first):
                self.refused(Rig(history=[first]))

    def test_batch_resume_and_marker(self):
        for opts in (dict(project=host.Project(PID,THREAD,ALT)),dict(resume_project_id=OTHER),
                     dict(marker_binding=[dict(project_id=OTHER)])):
            with self.subTest(opts=opts), scope.batch() as batch:
                vars(batch).update(opts)
                self.refused(Rig())

    def test_prior_turn(self):
        turn = NS(project_id=OTHER, write=True,refresh=False,refreshes=0,unknown=False,
                  probe_stop=False,changed_project=lambda: setattr(turn,"refresh",True))
        coop.current=lambda:turn
        self.refused(Rig())
        self.assertTrue(turn.refresh)

    def test_old_bridge_no_unbound_retry(self):
        rig = Rig(status=dict(ok=True,pid=PID,thread=THREAD))
        self.refused(rig)
        self.assertFalse(rig.main)
        self.assertFalse(Rig(status=None).run()["executed"])

    def test_ui_lane_different_host(self):
        rig = Rig()
        rig.status["thread"] += 1
        self.refused(rig)

    def test_switched_before_queue(self):
        self.assertEqual(self.refused(Rig(queue_uid=OTHER),True)["error"],"project_context_changed_before_queue")

    def test_switched_during_deferred_message(self):
        rig=Rig(dispatch_uid=OTHER)
        self.assertEqual(self.refused(rig,True)["error"],"project_context_changed_before_dispatch")
        self.assertEqual(rig.ui[-1],"ui_status")
        self.assertEqual(len(rig.main),1)
        self.assertEqual(clock.t,0)

    def test_lost_or_foreign_history_after_dispatch(self):
        for after in (None,BridgeError(),dict(hist,root=ALT),dict(hist,pid=45),dict(hist,thread=88)):
            with self.subTest(after=after):
                result=self.unknown(Rig(history=[hist,after]))
                self.assertIsNone(result["after"])
                self.assertEqual(result["project_id"],UID)

    def test_lost_receipt_no_second_command(self):
        for where in ("poll","queue"):
            for failure in (BridgeError(), OSError()):
                with self.subTest(where=where):
                    rig=Rig(**{where:failure})
                    self.unknown(rig)
                    self.assertEqual(len(rig.main),1)
        for override in (dict(pid=45),dict(thread=99),dict(queued=False),dict(ok=False,error="ui_handler_exception")):
            rig=Rig()
            rig.queue.update(override)
            self.unknown(rig)

    def test_deferred_missing_or_wrong_request(self):
        for state in (None,{},{"request":502,"state":"returned"},{"request":501,"state":"refused"},
                      {"request":501,"state":"queued"}):
            rig=Rig()
            rig.poll["deferred_command"]=state
            self.unknown(rig)
        rig=Rig()
        rig.poll["pid"]+=1
        self.unknown(rig)

    def test_no_history_step_is_unverified(self):
        self.assertEqual(Rig(history=[hist,hist]).run()["status"], "dispatched_unverified")
        rig=Rig()
        rig.history[0].update(inhibited_or_active_group=True)
        self.assertEqual(rig.run()["status"], "dispatched_unverified")

    def test_queries_and_unrelated_commands(self):
        rig = Rig(status={})
        self.assertTrue(rig.run(action="state")["enabled"])
        self.assertEqual(rig.run(action="list")["total_commands"],2)
        self.assertFalse(rig.ui)
        for pair in ("Edit|Copy","Edit|Cut","Edit|Paste","Transport|Start","Edit|Unmute All"):
            r=Rig(status={})
            r.run(pair)
            self.assertEqual(r.main,["dispatch_command:"+ops.command_wire(*pair.split("|"))])
            self.assertFalse(r.ui)
        for pair in ("Window Zones|Show/Hide Right Zone", "Devices|Mixer", "AddTrack|Tempo") + policy.DIALOGS:
            with self.subTest(pair=pair):
                r=Rig(status={})
                r.run(pair)
                self.assertEqual(r.executions,["ui_command:"+ops.command_wire(*pair.split("|"))])



@unittest.skipUnless((NATIVE / "command_dispatch.inc").is_file(), "native sources outside the wheel")
class NativeSourceContract(unittest.TestCase):
    """These are source-order checks, not a live DLL invocation."""
    def test_worker_and_dedicated_action(self):
        src=(NATIVE / "command_dispatch.inc").read_text(encoding="utf-8-sig")
        edits = src.split("commandOrdinaryEdit[]={",1)[1].split("};",1)[0]
        self.assertEqual(tuple(re.findall(r'"([^"]+)"', edits)), policy.EDITS)
        arm=src.split("static int armPendingDispatch(",1)[1].split("static void dispatchMixer",1)[0]
        self.assertLess(arm.index("commandIsOrdinaryEdit("),arm.index("compare_exchange_strong("))
        direct=src.split("static void dispatchCommand(",1)[1]
        self.assertLess(direct.index("commandIsOrdinaryEdit("),direct.index("armPendingDispatch("))
        denied=src.split("static bool commandIsDenied(",1)[1].split("\n}",1)[0]
        self.assertNotIn("commandIsOrdinaryEdit",denied)
    def test_queue_check_and_real_dispatch_order(self):
        src=(NATIVE / "p2_ui_layer_native.inc").read_text(encoding="utf-8-sig")
        queued=src.split("static void command(FILE*",1)[1].split("static void status(",1)[0]
        self.assertIn("if(scoped&&!sep)",queued)
        self.assertIn("if(!scoped&&tagged)",queued)
        checks=["parseCommandPayload(", "commandIsOrdinaryEdit(", "currentEditProject(expected)",
                "strncmp(payload,prefix", "slot<State>(", "deferred.project=expected", "PostMessageW("]
        positions=[queued.index(token) for token in checks]
        self.assertEqual(positions,sorted(positions))
        proc=src.split("static LRESULT CALLBACK commandProc(",1)[1].split("static bool ensureCommandWindow",1)[0]
        checks=["deferred.state==1","deferred.state=2", "slot<Lookup>(", "!editProjectMatches(deferred.project)",
                "service->release()", "project_context_changed_before_dispatch", "deferred.state=4;return 0;",
                "slot<Command>(service,7)"]
        positions=[proc.index(token) for token in checks]
        self.assertEqual(positions,sorted(positions))
        self.assertEqual(proc.count("slot<Command>("),1)
        self.assertIn(r'\"executed\":false',src.split("static void status(",1)[1])
        for token in ("a.busy","a.blocked","!a.activeRoot","!a.activeObject","!runtime.brokerMatches(a.activeRoot)",
                      "nativeActivationSameRegistry(a,runtime.snapshot())", "now.root==expected.root",
                      "now.object==expected.object","now.pid==expected.pid","now.thread==expected.thread"):
            self.assertIn(token,src)


if __name__ == "__main__":
    unittest.main(verbosity=2)
