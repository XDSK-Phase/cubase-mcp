"""Controller metadata holes, ambiguous IDs and parameter-name resolution (offline)."""
from types import SimpleNamespace
from unittest import TestCase
from unittest.mock import patch

from cubase_mcp.core import param_display
from cubase_mcp.core.host import Project
from cubase_mcp.adapters import plugin_ops as p
from cubase_mcp.facade import _resolve_parameter_refs, resolve_parameter_name

P = Project(19,21,"ab",capabilities=frozenset({"inspect_insert_rack_instances","reconcile_insert_slot_move",
         "plugin_target_identity_v1", "set_instrument_parameter"}))
C = P.id+".b-5"
PLUG = C+".insert.1.ac.ef"
class Session:
    def __init__(self,*returns):
        self.calls=[]
        self.responses=list(returns)

    def call(self,wire,**kwargs):
        self.calls.append(wire)
        row=self.responses.pop(0)
        if isinstance(row,Exception):
            raise row
        return dict(row)


def metadata(count=42, offset=0, limit=40, broken=(13,), duplicate=False):
    rows=[]
    for i in range(offset,min(offset+limit,count)):
        row=dict(sdk_index=i,published_parameter_readable=i not in broken)
        if i not in broken:
            row.update(parameter_id=0 if duplicate and i in (1,256) else i,
                       normalized=0.125,step_count=0,title_complete=True,title=f"Knob{i}",
                       read_only=False,can_automate=True,hidden=False)
        rows.append(row)
    ctx=dict(node_identity_token="ac",controller_identity_token="ef",reported_parameter_count=count,
             pid=P.pid,project_root_token=P.root,track_id="b-5",section="Inserts",slot=1,child=0)
    return dict(id=431,ok=True,context=ctx,offset=offset,reported_parameter_count=count,parameters=rows,
                has_more=offset+limit<count,read_only_project=True,metadata_only=True,section="Inserts",slot=1,child=0,
                controlled_page_state_unchanged=True,project_root_unchanged=True)
