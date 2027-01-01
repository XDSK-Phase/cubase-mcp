"""Native Arranger chains, one direct operation per receipt. No hidden clear or retry."""
from __future__ import annotations
import math

from .host16_arranger import _id, _arranger_track
from .host16_chords import _ref
from .host16_context import _bound
from .host16_contract import executed
from .host16_outcomes import uncertain
from .mailbox import BridgeError, ModalDialogUp
from .prewrite_refusals import PreWriteRefusal

WRITE = "edit_arranger_chain"
APPEND, REPEATS = True, True


def _chain(p, name):
    prefix = p.id + ".order."
    if not isinstance(name, str) or not name.startswith(prefix) or not _ref(name[len(prefix):]):
        raise ValueError("Use a chain_id from this project's Arranger order.")
    return name[len(prefix):]


def _entry442(p, token):
    prefix=p.id+".order."
    fields=token[len(prefix):].split(".") if isinstance(token,str) and token.startswith(prefix) else []
    if (len(fields)!=4 or fields[1]!="item" or
            not all(_ref(fields[i]) for i in (0,2,3))):
        raise ValueError("Specify an entry_id from this project's Arranger chain.")
    return fields[0],fields[2],fields[3]


def _plan(p, action, marker):
    if action=="delete":
        rows=marker if isinstance(marker,list) else [marker]
        if not rows:
            raise ValueError("Specify at least one entry_id from the active Arranger chain.")
        seen=set()
        out=[]
        for i,item in enumerate(rows):
            token=item["entry_id"] if isinstance(item,dict) and set(item)=={"entry_id"} else item
            try:
                chain,entry,section=_entry442(p,token)
            except ValueError as exc:
                raise ValueError(f"marker[{i}]: {exc}") from None
            if (chain,entry) in seen:
                raise ValueError(f"marker[{i}]: this entry is already listed for deletion.")
            seen.add((chain,entry))
            out.append((i,1,("drop",chain,section,entry,None)))
        return out
    if action!="edit":
        raise ValueError("Use read to inspect the order, edit to append or move and delete to remove whole entries.")
    rows = [] if marker is None else marker if isinstance(marker,list) else [marker]
    if not rows:
        raise ValueError("Supply at least one change to an existing Arranger chain.")
    out = []
    for i, row in enumerate(rows):
        try:
            if isinstance(row,dict) and ("entry_id" in row or "before_entry_id" in row):
                if set(row)!={"entry_id","before_entry_id"}:
                    raise ValueError("Use entry_id with before_entry_id to move a whole item, or entry_id with repeats to change repeat count.")
                chain,item,section=_entry442(p,row["entry_id"])
                other,anchor,destination=_entry442(p,row["before_entry_id"])
                if chain!=other:
                    raise ValueError("Both entry IDs must belong to the same active Arranger chain.")
                out.append((i,1,("move_before",chain,section,item,(anchor,destination))))
                continue
            if isinstance(row,str):
                row = {"section_id":row}
            if not isinstance(row,dict) or row.keys()-{"chain_id","section_id","entry","repeats","append_count"}:
                raise ValueError("Use a section ID, a unique name, {section_id or name, chain_id?, append_count?} or {copy_entry_id}.")
            chain = _chain(p,row["chain_id"]) if "chain_id" in row else None
            section = _id(p,row["section_id"],"section_id") if "section_id" in row else None
            count = row.get("append_count", 1)
            if type(count) is not int or count < 1:
                raise ValueError("append_count must be a positive integer.")
            if "entry" in row or "repeats" in row:
                if "append_count" in row:
                    raise ValueError("append_count adds copies at the end. Do not combine it with entry or repeats.")
                if not REPEATS:
                    raise ValueError("Cannot set an existing entry’s repeat count. To append copies use section_id and append_count.")
                entry, repeat = row.get("entry"), row.get("repeats")
                if type(entry) is not int or not 1 <= entry < 2**32:
                    raise ValueError("Use a one-based entry index to set repeats.")
                if (type(repeat) not in (float,int) or not 0 <= repeat < 2**31 or not math.isfinite(repeat)):
                    raise ValueError("Repeats must fit the host's nonnegative count plus fractional part.")
                out.append((i,1,("repeats",chain,section,entry,repeat)))
            elif section is not None:
                if not APPEND:
                    raise ValueError("Appending is unavailable on this build.")
                out.append((i,count,("append",chain,section,None,None)))
            else:
                raise ValueError("Specify section_id to append.")
        except ValueError as exc:
            raise ValueError(f"marker[{i}]: {exc}") from None
    return out


def _args(op,chain,section,entry,repeat):
    if op=="move_before":
        anchor,destination=repeat
        return f"move_before={chain},{entry},{section},{anchor},{destination}"
    if op=="drop":
        return f"drop={chain},{entry},{section}"
    if op == "append":
        return f"append={chain or '0'},{section}"
    return f"repeats={chain or '0'},{entry},{section or '0'},{repeat:.17g}"


def _readback(p,raw,track,op,chain,section,entry,repeat):
    if (uncertain(raw) or not _bound(p,raw) or raw.get("expected_pid")!=p.pid or
            raw.get("active_root")!=p.root or raw.get("host_fault") or
            raw.get("reply_complete", True) is not True or raw.get("independent_readback") is not True):
        return None
    tr=raw.get("track_ref")
    ref=raw.get("chain_ref")
    active=raw.get("active_chain_ref")
    if (not _ref(tr) or track and tr!=track or active is not None and not _ref(active) or
            ref is not None and not _ref(ref) or chain and ref!=chain):
        return None
    ok=raw.get("ok")
    changed=raw.get("changed")
    sent=raw.get("submitted")
    if (any(type(b) is not bool for b in (ok,changed,sent)) or changed and not sent or
            type(raw.get("submit_count")) is not int or raw["submit_count"]!=int(sent)):
        return None
    if ok is False:
        if changed or not sent or raw.get("error")!="arranger_chain_change_not_observed":
            return None
        return dict(status="incomplete", outcome="not_observed", submitted=True,
                    changed=False, error=raw["error"], do_not_replay=True)
    if not _ref(ref) or changed!=sent or (not changed and op not in ("repeats","move_before")):
        return None
    count=raw.get("entry_count")
    if type(count) is not int or count<0:
        return None
    out=dict(status="applied" if changed else "unchanged", changed=changed,
             submitted=sent, chain_id=f"{p.id}.order.{ref}", track_id=f"{p.id}.{tr}",
             active_chain_id=f"{p.id}.order.{active}" if active else None, entry_count=count,
             one_history_step=raw.get("one_history_step"))
    source=raw.get("section_ref")
    n=raw.get("entry")
    before=raw.get("previous_entry_count")
    if op=="drop":
        old=raw.get("previous_entry")
        prior=raw.get("previous_repeats")
        others=raw.get("other_chain_changes")
        if (not changed or raw.get("removed") is not True or source!=section or raw.get("item_ref")!=entry or
                type(old) is not int or type(before) is not int or not 1<=old<=before or
                type(prior) not in (int,float) or not 0<=prior<=2**31 or type(others) is not bool or
                (not others and count!=before-1)):
            return None
        out.update(removed_entry_id=f"{p.id}.order.{ref}.item.{entry}.{source}",
                   section_id=f"{p.id}.{source}",previous_entry=old,previous_entry_count=before,
                   previous_repeats=prior,history_ownership=raw.get("history_ownership") is True)
        if out["history_ownership"]:
            out["undo_steps"]=1
        if others:
            out["other_chain_changes"]=True
        return out
    actual=raw.get("repeats")
    merged=raw.get("merged")
    if (not _ref(source) or section and source!=section or type(n) is not int or
            type(before) is not int or before<0 or not 1<=n<=count or
            type(actual) not in (int,float) or not 0<=actual<=2**31 or type(merged) is not bool):
        return None
    out.update(entry=n,section_id=f"{p.id}.{source}",repeats=actual)
    if op=="move_before":
        anchor,destination=repeat
        old=raw.get("previous_entry")
        others=raw.get("other_chain_changes")
        prior=raw.get("previous_repeats")
        if (type(others) is not bool or merged or type(old) is not int or not 1<=old<=before or
                type(prior) not in (int,float) or not 0<=prior<=2**31 or
                (not others and (count!=before or (n!=old)!=changed or prior!=actual)) or
                raw.get("item_ref")!=entry or
                raw.get("before_item_ref")!=anchor or raw.get("before_section_ref")!=destination):
            return None
        out.update(previous_entry=old,entry_id=f"{p.id}.order.{ref}.item.{entry}.{source}",
                   before_entry_id=f"{p.id}.order.{ref}.item.{anchor}.{destination}",
                   history_ownership=raw.get("history_ownership") is True)
        if others:
            out.update(other_chain_changes=True,previous_entry_count=before,previous_repeats=prior)
        if not sent or out["history_ownership"]:
            out["undo_steps"]=int(sent)
        return out
    previous=raw.get("previous_repeats")
    if op=="repeats" or merged:
        if type(previous) not in (int,float) or not 0<=previous<=2**31:
            return None
        out["previous_repeats"]=previous
    if op=="append":
        if n!=count or count!=before+int(not merged) or (merged and not actual>previous):
            return None
        out["merged"]=merged
        item=raw.get("item_ref")
        if _ref(item):
            out["entry_id"]=f"{p.id}.order.{ref}.item.{item}.{source}"
    else:
        if merged or n!=entry or changed!=(previous!=actual) or not changed and actual!=repeat:
            return None
        item=raw.get("item_ref")
        if _ref(item):
            out["entry_id"]=f"{p.id}.order.{ref}.item.{item}.{source}"
        out.update(requested_repeats=repeat, exact=actual==repeat)
    return out


def _chain_read435(s, target, checkpoint):
    """One existing P423 sections request with P394 on its own track snapshot."""
    from . import host16_arranger as sections
    from .host16_reads import _arranger394

    p = s.project
    s.ladder.ensure(5)
    raw = s.real.call(f"{sections.READ}:{p.wire}:order=1", writes=False,
                      checkpoint=checkpoint, defer=False)
    view = sections._view(p, raw, target)
    if not view:
        why = raw.get("error") if isinstance(raw,dict) else None
        raise BridgeError(why or "The current Arranger track was not available.",
                          outcome="not_submitted")
    result = dict(view[0], action="read", marker_type="arranger_chain", project_id=p.id,
                  status="ok", read_only=True, can_set_repeats=REPEATS, request_id=str(raw.get("id")))
    ref = raw["track_ref"]
    if not ref:
        return dict(result, chains=[], active_chain_id=None, entry_count=0)
    order = _arranger394(raw,p,ref,{ref})
    sections_by_id = {r["id"]:r for r in result["sections"]}
    if order.get("status")!="order_only" or set(order["section_ids"])!=set(sections_by_id):
        return dict(result, status="incomplete", error=order.get("reason") or
                    "The Arranger order and sections no longer agree.")
    for chain in order["chains"]:
        for row in chain["entries"]:
            section = sections_by_id[row["section_id"]]
            for field in ("name","start_seconds","end_seconds","length_seconds","name_issue"):
                if field in section:
                    row[field] = section[field]
    return dict(result, chains=order["chains"], active_chain_id=order["active_chain_id"],
                entry_count=order["entry_count"])


def _resolve435(s, target, marker, checkpoint):
    """Bind requested names/copies once, before invoking the existing append planner.
    All-ID plans go directly to the original fast path. Copying uses the state at
    the start of the request even when a later append merges with that item.
    """
    import re
    from . import host16_arranger as sections
    p = s.project
    if marker is None:
        return None, target, None
    rows = marker if isinstance(marker,list) else [marker]
    copies = names = entry_repeats = has_move = has_repeats = False
    normal = []
    for i, raw in enumerate(rows):
        if isinstance(raw, dict) and "repeat_count" in raw:
            if "repeats" in raw:
                raise ValueError(f"marker[{i}]: pass repeats (not both repeats and repeat_count).")
            raw = {**{k: v for k, v in raw.items() if k != "repeat_count"}, "repeats": raw["repeat_count"]}
        if not REPEATS and isinstance(raw, dict) and "repeats" in raw:
            raise ValueError(f"marker[{i}]: repeats is read-only here. Set an existing entry’s count in the "
                             "Cubase Arranger Editor. append_count only adds plays at the end.")
        # Never interpret another project's ID (or a chain/item ID) as a name.
        if isinstance(raw,str) and not re.match(r"^[0-9]+\.[0-9]+\.",raw):
            raw = {"name":raw}
        if isinstance(raw,dict):
            copies |= "copy_entry_id" in raw
            names |= "name" in raw
            has_move |= "before_entry_id" in raw
            has_repeats |= ("repeats" in raw or "entry" in raw)
            entry_repeats |= ("entry_id" in raw and "repeats" in raw)
        normal.append(raw)
    if has_move and has_repeats:
        raise ValueError("Do not combine move_before with repeats edits in one marker batch; "
                         "run move_before and repeats in separate calls so entry positions remain exact.")
    if not (names or copies or entry_repeats):
        return normal,target,None

    current = None
    entries = {}
    entry_index = {}
    if copies or entry_repeats:
        view = _chain_read435(s,target,checkpoint)
        if view["status"]!="ok":
            raise BridgeError(view["error"], outcome="not_submitted")
        if copies and view["active_chain_id"] is None:
            raise ValueError("There is no active Arranger chain to append to.")
        if view["active_chain_id"] is not None:
            current = _chain(p,view["active_chain_id"])
        for chain in view["chains"]:
            cid = chain.get("id") or chain.get("chain_id")
            for idx_e, row in enumerate(chain["entries"], 1):
                if "entry_id" in row:
                    entries[row["entry_id"]] = row
                    entry_index[row["entry_id"]] = (cid, idx_e, row["section_id"])
    else:
        view = sections.handle(s,"read",track=f"{p.id}.{target}" if target else None,
                               checkpoint=checkpoint)
    if not view["track_id"]:
        raise ValueError("Create an Arranger track before appending.")
    target = _id(p,view["track_id"],"track")
    names_by_id = {row["id"]:row["name"] for row in view["sections"]}
    lookup = {}
    for ref,name in names_by_id.items():
        if isinstance(name,str):
            lookup.setdefault(name,[]).append(ref)

    plan = []
    for i,row in enumerate(normal):
        def bad(why):
            raise ValueError(f"marker[{i}]: {why}")
        if isinstance(row,str):
            row = {"section_id":row}
        if isinstance(row,dict):
            if "entry_id" in row and "repeats" in row:
                if row.keys() - {"entry_id", "repeats"}:
                    bad("Use {entry_id, repeats} without append_count, before_entry_id or other fields.")
                key = row["entry_id"]
                found = entry_index.get(key) if isinstance(key, str) else None
                if found is None:
                    bad("Use a current entry_id from markers_edit(action='read',marker_type='arranger_chain').")
                cid, ord_idx, sec_id = found
                row = {"chain_id": cid, "entry": ord_idx, "section_id": sec_id, "repeats": row["repeats"]}
            if "copy_entry_id" in row:
                if row.keys()-{"copy_entry_id","chain_id"}:
                    bad("copy_entry_id keeps that entry's repeat count. Use section_id and append_count for a different count.")
                key = row["copy_entry_id"]
                entry = entries.get(key) if isinstance(key,str) else None
                if entry is None:
                    bad("Use a current entry_id from markers_edit(action='read',marker_type='arranger_chain').")
                n = entry["repeats"]
                if n<=0 or int(n)!=n:
                    bad("Appending cannot copy zero or fractional repeats. Use the section ID to append a whole play.")
                row = dict(row,section_id=entry["section_id"],append_count=int(n))
                del row["copy_entry_id"]
            if "name" in row:
                if row.keys()-{"name","append_count","chain_id"}:
                    bad("Use one section selector, name or section_id.")
                name = row["name"]
                matches = lookup.get(name,[]) if isinstance(name,str) else []
                if len(matches)>1:
                    choices=[(item["id"],item.get("start_seconds"),item.get("end_seconds"))
                             for item in view["sections"] if item["id"] in matches]
                    bad(f"Several sections are named {name!r}. Pick by (section_id, start_seconds, end_seconds) from {choices}.")
                if not matches:
                    bad(f"No section named {name!r}. Read the chain for section IDs and exact names.")
                row = dict(row,section_id=matches[0])
                del row["name"]
            if "section_id" in row and (not isinstance(row["section_id"],str) or
                                        row["section_id"] not in names_by_id):
                bad("The section ID is not on this Arranger track.")
        plan.append(row)
    return plan,target,current


def _steps454(p, plan, explicit, results):
    """Yield actual calls. A whole +1 observed at this tail authorizes only
    an attempt against the very same still-active item and old whole count.
    Unavailable or ambiguous evidence leaves the original append loop intact.
    """
    for source, count, op in plan:
        fast = source in explicit and op[0] == "append" and count >= 3
        first_id = None
        for number in range(1, count + 1):
            yield source, number, op, None
            remain = count - number
            if not fast or remain < 2:
                continue
            row = results[-1]
            if (row.get("status") != "applied" or not row.get("entry_id") or
                    row.get("active_chain_id") != row.get("chain_id") or
                    row.get("entry") != row.get("entry_count")):
                fast = False
                continue
            value = row["repeats"]
            if not row.get("merged"):
                if number == 1 and value == 1 and row.get("whole_tail_v1") == "new":
                    first_id = row["entry_id"]
                else:
                    fast = False
                continue
            prior = row.get("previous_repeats")
            if (row.get("whole_tail_v1") != "merged" or
                    (first_id is not None and first_id != row["entry_id"]) or
                    type(prior) not in (int,float) or prior < 1 or int(prior) != prior or
                    value != prior + 1 or int(value) + remain >= 2**31):
                fast = False
                continue
            chain, item, section = _entry442(p, row["entry_id"])
            if section != op[2] or (op[1] and chain != op[1]):
                fast = False
                continue
            tail = (item, int(value), remain, row["entry_id"])
            yield source, number + 1, ("repeats", chain, section, row["entry"], int(value) + remain), tail
            break


def handle(s, action, *, track=None, marker=None, marker_type=None, start=None, end=None,
           description=None, checkpoint=None):
    if any(v is not None for v in (start,end,description)):
        raise ValueError("Set section ranges and names with marker_type='arranger'.")
    p=s.project
    target=_arranger_track(s,p,track)
    if action=="read":
        if marker is not None:
            raise ValueError("Read the Arranger order without an edit list.")
        return _chain_read435(s,target,checkpoint)
    current=None
    explicit=set()
    if action=="edit":
        original=marker if isinstance(marker,list) else [marker]
        explicit={i for i,row in enumerate(original) if isinstance(row,dict)
                  and "append_count" in row and "copy_entry_id" not in row}
        marker,target,current=_resolve435(s,target,marker,checkpoint)
    plan=_plan(p,action,marker)
    results=[]
    s.turn.check_write()
    s.ladder.ensure(12)
    total = sum(count for _,count,_ in plan)
    accounted=0
    for source,copy,(op,selector,section,entry,repeat),tail in _steps454(p,plan,explicit,results):
        index=accounted
        accounted+=tail[2] if tail else 1
        chain=selector or current
        body=(_args(op,chain,section,entry,repeat) if not tail else
              f"extend_tail={chain},{tail[0]},{section},{entry},{tail[1]},{tail[2]}")
        wire=f"{WRITE}:{p.wire}:track_ref={target or '0'}:{body}"
        try:
            raw=s.real.call(wire,writes=True,checkpoint=checkpoint,defer=False)
        except PreWriteRefusal as exc:
            if not results:
                raise
            raw = dict(exc.reply)
            raw.setdefault("error",exc.code)
            raw.setdefault("id",exc.request_id)
            if not executed(raw) and not uncertain(raw):
                raw.update(ok=False,submitted=False)
        except (BridgeError,ModalDialogUp) as exc:
            if exc.outcome=="not_submitted" and not results:
                raise
            raw={"error":str(exc),"id":exc.request_id,"ok":False,
                 "submitted":False if exc.outcome=="not_submitted" else None,
                 "result_unknown":exc.outcome!="not_submitted"}
        if not isinstance(raw,dict):
            raw={"error":"Missing Arranger chain receipt."}
        if raw.get("submitted") is not False:
            s.turn.mutated=True
        if (raw.get("ok") is False and raw.get("submitted") is False and
                not uncertain(raw) and not executed(raw)):
            row=dict(status="incomplete",outcome="not_submitted",submitted=False,
                     error=raw.get("error") or "Arranger chain operation refused.")
        else:
            row=_readback(p,raw,target,op,chain,section,entry,repeat)
            if row and tail and row["status"]!="incomplete":
                if (row.get("entry_id")!=tail[3] or row.get("active_chain_id")!=row.get("chain_id")
                        or row.get("entry_count")!=entry or raw.get("previous_entry_count")!=entry
                        or row.get("previous_repeats")!=tail[1] or not row.get("changed")
                        or type(raw.get("exact_extension_v1")) is not bool):
                    row=None
                elif not row.get("exact") or not raw["exact_extension_v1"]:
                    row.update(status="incomplete",outcome="observed_mismatch",exact=False,
                               error="The observed tail repeat count differs from the requested extension.",
                               do_not_replay=True)
            if row is None:
                s.turn.hold(WRITE,raw)
                row=dict(status="incomplete",outcome="unknown",result_unknown=True,
                         do_not_replay=True, submitted=raw.get("submitted"),
                         error=raw.get("error") or "Arranger chain result unknown.",native_reply=raw)
        row.update(operation=op, request_id=str(raw["id"]) if raw.get("id") is not None else None)
        row["marker_index"]=source
        if op=="append":
            row["append_number"]=copy
            if source in explicit and raw.get("whole_tail_v1") in ("merged","new"):
                row["whole_tail_v1"]=raw["whole_tail_v1"]
        if tail:
            row.update(requested_operation="append",append_number=copy,
                       append_through=copy+tail[2]-1,requested_plays=tail[2])
            if row["status"]=="applied":
                row["confirmed_plays"]=tail[2]
        results.append(row)
        if row["status"]=="incomplete":
            break
        current=raw["chain_ref"]
        target=raw["track_ref"]
    changed=sum(1 for row in results if row.get("changed"))
    last=results[-1]
    out=dict(action=action, project_id=p.id, request_id=last.get("request_id"), marker_type="arranger_chain",
             status="applied" if changed else "unchanged", changed_count=changed,
             results=results, history_ownership=False, operation_count=total,
             submitted_count=sum(1 for row in results if row.get("submitted") is True))
    if accounted!=len(results):
        # operation_count remains the logical number of requested operations.
        # Never fabricate intermediate receipts, entry IDs or undo ownership.
        out.update(native_operation_count=len(results),confirmed_operations=sum(
            r.get("confirmed_plays",1) for r in results if r.get("status") in ("applied","unchanged")))
    if current:
        out.update(chain_id=f"{p.id}.order.{current}",track_id=f"{p.id}.{target}")
    if last["status"]!="incomplete" and all(row["operation"] in ("move_before","drop") for row in results):
        out["history_ownership"]=bool(changed) and all(
            row.get("history_ownership") for row in results if row["changed"])
        if not changed or out["history_ownership"]:
            out["undo_steps"]=changed
    if last["status"]=="incomplete":
        unknown=last.get("result_unknown") is True
        out.update(status="incomplete",outcome="unknown" if unknown else "partially_applied" if changed else last["outcome"],
                   error=last["error"], result_unknown=unknown, failed_operation=index,
                   remaining_count=total-accounted, automatic_retry_allowed=False,do_not_replay=True)
        out["failed_index"]=source
        if op=="append" or tail:
            out["failed_append_number"]=copy
        if tail:
            out["failed_append_through"]=copy+tail[2]-1
    return out
