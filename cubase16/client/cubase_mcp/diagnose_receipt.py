"""Read a saved receipt and link its native request, retain, fold and undo IDs. Offline only."""
from __future__ import annotations

import argparse
from contextlib import closing
import json
from pathlib import Path
import sqlite3

from .core.receipt_trace import DIRECTORY, _IDS, _MAX_EVENTS, _tag, decimal, result_rows, summary


def _ids(brief):
    return {ref for key in _IDS if (ref := decimal(brief.get(key)))} | {
        ref for item in brief.get("batch_requests", ()) if (ref := decimal(item))
    } | {ref for val in (brief.get("audition") or {}).values() if (ref := decimal(val))} | (
        {ref} if (ref := decimal((brief.get("undo") or {}).get("request_id"))) else set())


def findings(brief):
    """Diagnostic clues only. Deliberately has no influence on recovery or future writes."""
    alerts = []
    fold, undo, steps = brief.get("history_fold", {}), brief.get("undo", {}), brief.get("undo_steps")
    if fold.get("folded") and fold.get("ok"):
        if type(steps) is int and type(fold.get("undo_steps")) is int and steps != fold["undo_steps"]:
            alerts.append("fold_and_final_steps_disagree")
        if type(steps) is int and "stated_steps" in undo and undo["stated_steps"] != steps:
            alerts.append("undo_advice_uses_different_step_count")
    if brief.get("recording_undo") and steps == 0 and undo.get("scope") == "midi_batch":
        alerts.append("take_advertises_standalone_step")
    unsettled = any(brief.get(k) for k in ("result_unknown", "plan_result_unknown", "receipt_pending"))
    if unsettled and (brief.get("retryable") is True or brief.get("automatic_retry_allowed") is True):
        alerts.append("unsettled_suggests_replay")
    if unsettled and brief.get("status") in ("applied", "completed", "saved", "removed"):
        alerts.append("success_with_unsettled_flag")
    audition = brief.get("audition") or {}
    if audition.get("stopped_here") and not audition.get("stop_request_id"):
        alerts.append("meter_stop_without_request_id")
    if audition.get("started_here") and not audition.get("play_request_id"):
        alerts.append("meter_play_without_request_id")
    if brief.get("receipt_pending") and brief.get("receipt_released"):
        alerts.append("both_pending_and_released")
    return alerts


def _journal(db_path, wanted, result, done):
    if db_path is None or not db_path.is_file():
        return
    try:
        with closing(sqlite3.connect(db_path.resolve().as_uri() + "?mode=ro", uri=True, timeout=1)) as db:
            db.execute("PRAGMA query_only=ON")
            tables = {x[0] for x in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            # The fold alias may not be indexed in older journals. Query it in groups, including
            # older SQLite builds with 999 placeholders. No schema or index changes on the user's DB.
            while pending := sorted(wanted - done):
                for start in range(0, len(pending), 250):
                    ids = pending[start:start+250]
                    done.update(ids)
                    slots = ",".join("?" for _ in ids)
                    if "history_entries" in tables:
                        rows = db.execute("SELECT request_id,retain_id,fold_id,fold_size FROM history_entries "
                                          f"WHERE request_id IN ({slots}) OR retain_id IN ({slots}) "
                                          f"OR fold_id IN ({slots})", ids * 3)
                        for edit, retain, fold, size in rows:
                            edit, retain, fold = map(decimal, (edit, retain, fold))
                            if edit:
                                result["history"][edit] = {"retain": retain, "fold": fold,
                                                           "fold_size": size if type(size) is int else None}
                                wanted.update(x for x in (edit, retain, fold) if x)
                    if "requests" in tables:
                        rows = db.execute("SELECT request_id,operation,publication,outcome FROM requests "
                                          f"WHERE request_id IN ({slots})", ids)
                        for rid, op, pub, state in rows:
                            if (ref := decimal(rid)) in wanted:
                                result["journal"][ref] = {"op": _tag(op), "publication": _tag(pub),
                                                          "outcome": _tag(state)}
                    if "transaction_items" in tables:
                        rows = db.execute("SELECT request_id,item_index,retain_index FROM transaction_items "
                                          f"WHERE request_id IN ({slots})", ids)
                        for rid, item, retain_item in rows:
                            if (ref := decimal(rid)) in wanted:
                                result["journal"].setdefault(ref, {}).update(
                                    (k, v) for k, v in (("item", item), ("retain_item", retain_item))
                                    if type(v) is int)
    except sqlite3.Error:
        result["gaps"].append("journal_unavailable_or_incompatible")


def _history_context(receipt):
    notes = []
    if receipt.get("separate_read_enables"):
        notes.append("automation_read_enabled_separately")
    if receipt.get("recording_undo"):
        notes.append("recording_take")
    if receipt.get("history_save_boundary"):
        notes.append("save_between_edits")
    return notes


def _json_lines(path):
    try:
        with path.open("rb") as f:
            for line in f:
                try:
                    row = json.loads(line)
                except (ValueError, UnicodeError, RecursionError):
                    yield None
                else:
                    yield row if isinstance(row, dict) else None
    except OSError:
        yield None


def _trace_refs(trace):
    ids = set()
    for event in trace["events"] + [trace["result"]]:
        ids.update(_ids(event.get("receipt", {})))
        if ref := decimal(event.get("request_id")):
            ids.add(ref)
    return ids


def _event(raw):
    # Old clients may have extra fields. Only expose the same allowlist as the writer.
    if not isinstance(raw, dict) or not isinstance(raw.get("receipt", {}), dict):
        raise ValueError("bad event")
    event = {"receipt": summary(raw.get("receipt"))}
    for key in ("kind", "tool", "op", "exchange_outcome"):
        if value := _tag(raw.get(key)):
            event[key] = value
    if ref := decimal(raw.get("request_id")):
        event["request_id"] = ref
    for key in ("published", "verified_reply", "failed"):
        if type(raw.get(key)) is bool:
            event[key] = raw[key]
    return event


def _collect_calls(directory, result):
    calls = []
    if directory is not None:
        for path in sorted(directory.glob("receipt-*.jsonl")):
            for row in _json_lines(path):
                try:
                    if row is None or row.get("schema") != 1:
                        raise ValueError
                    if not isinstance(row["events"], list):
                        raise ValueError
                    data = dict(schema=1, started_ns=decimal(row.get("started_ns")) or "",
                                events=[_event(e) for e in row["events"]], result=_event(row["result"]))
                    if type(row.get("omitted_events")) is int:
                        data["omitted_events"] = row["omitted_events"]
                    calls.append((_trace_refs(data), data))
                except (TypeError, AttributeError, KeyError, ValueError):
                    result["skipped_rows"] += 1
    return calls


def _native(box, wanted, result):
    for log in (box / "bridge-publication.jsonl.1", box / "bridge-publication.jsonl"):
        if log.is_file():
            for row in _json_lines(log):
                if row is None:
                    result["skipped_rows"] += 1
                elif (rid := decimal(row.get("id"))) in wanted:
                    result["publication"].append({"request_id": rid, "op": _tag(row.get("op")),
                        **{k: row[k] for k in ("archive_saved", "attempts", "handler_us", "max_stall_us")
                           if type(row.get(k)) in (bool, int)}})
    for path in (box / "bridge-results").glob("p*-t*-r*.json"):
        rid = path.stem.rpartition("-r")[2]
        if rid not in wanted:
            continue
        try:
            row = json.loads(path.read_bytes())
            if not isinstance(row, dict) or decimal(row.get("id")) != rid:
                raise ValueError
            if any(type(row.get(k)) is not int for k in ("pid", "thread")) or (
                    path.name != f"p{row['pid']}-t{row['thread']}-r{rid}.json"):
                raise ValueError
            result["archives"].append({"request_id": rid, "receipt": summary(row)})
        except (OSError, ValueError, RecursionError, MemoryError):
            result["gaps"].append(f"archive_unreadable_or_mismatched:{rid}")


def _is_client_end(data):
    return (isinstance(data.get("tool"), str) and type(data.get("end")) is int
            and "elapsed_ms" in data and "result" in data)


def _unpack(data, *, explicit):
    """Recognize the script journal and saved MCP outputs without following inputs."""
    if _is_client_end(data):
        return data["result"]
    if "out" in data and (explicit or isinstance(data.get("tool"), str)):
        return data["out"]
    if "structuredContent" in data:
        return data["structuredContent"]
    if explicit and not any(key in data for key in ("args", "arguments", "startup_ms")):
        return data


def diagnose(request_id=None, *, db=None, box=None, directory=None, receipt=None):
    result = {"schema": 1, "offline": True, "history": {}, "journal": {}, "calls": [],
              "publication": [], "archives": [], "clues": [], "gaps": [], "skipped_rows": 0}
    wanted = set()
    if request_id is not None:
        if not (rid := decimal(request_id)):
            raise ValueError("Use a positive decimal request ID without rounding.")
        wanted.add(rid)
    if receipt is not None:
        if not isinstance(receipt, dict):
            raise ValueError("Expected one JSON object.")
        data = _unpack(receipt, explicit=True)
        result["provided"] = summary(data)
        wanted.update(_ids(result["provided"]))
        result["clues"].extend(findings(result["provided"]))
        if result["provided"].get("ids_truncated"):
            result["gaps"].append("receipt_ids_truncated")
        for number, (path, item) in enumerate(result_rows(data)):
            if number >= _MAX_EVENTS:
                result["gaps"].append("receipt_ids_truncated")
                break
            if path and any(k in item for k in ("history_fold", "undo", "receipt_pending",
                                                 "result_unknown", "plan_result_unknown", "audition", "recording_undo")):
                clues = findings(summary(item))
                if clues:
                    result.setdefault("locations", []).append({"path": path, "clues": clues})
                    result["clues"].extend(clues)
    calls = _collect_calls(directory, result)
    # A late undo can refer to a child by its fold or retention alias.
    previous, checked = set(), set()
    while previous != wanted:
        previous = set(wanted)
        _journal(db, wanted, result, checked)
        pending = []
        for ids, row in calls:
            if ids & wanted:
                wanted |= ids
                result["calls"].append(row)
                if row.get("omitted_events"):
                    result["gaps"].append("trace_truncated")
                for e in [*row["events"], row["result"]]:
                    if e.get("kind") == "native":
                        if e.get("published") and e.get("verified_reply") is False:
                            result["gaps"].append("native_reply_not_observed")
                    else:
                        result["clues"].extend(findings(e["receipt"]))
                    if e["receipt"].get("ids_truncated"):
                        result["gaps"].append("trace_truncated")
            else:
                pending.append((ids, row))
        calls = pending
    if box is not None and wanted:
        _native(box, wanted, result)
        seen = {item["request_id"] for item in result["archives"]}
        if wanted - seen:
            result["missing_archive_ids"] = sorted(wanted - seen)
    if not result["calls"]:
        result["gaps"].append("no_matching_client_trace")
    if not result["history"] and not result["journal"]:
        result["gaps"].append("no_matching_journal_row")
    notes = set(_history_context(result.get("provided", {})))
    for call in result["calls"]:
        for item in [*call["events"], call["result"]]:
            if item.get("kind") != "native":
                notes.update(_history_context(item["receipt"]))
    if notes:
        result["history_context"] = sorted(notes)
    result["request_ids"] = sorted(wanted, key=int)
    result["calls"].sort(key=lambda row: row.get("started_ns", ""))
    for key in ("gaps", "clues"):
        result[key] = sorted(set(result[key]))
    return result


def recent(directory, count, tool=None):
    """Find a receipt even if its outer tool did not expose any ID."""
    report = {"schema": 1, "offline": True, "skipped_rows": 0, "recent": []}
    rows = _collect_calls(directory, report)
    rows.sort(key=lambda it: int(it[1]["started_ns"] or 0), reverse=True)
    for ids, call in rows:
        event = call["result"]
        if tool and event.get("tool") != tool:
            continue
        receipt = event["receipt"]
        report["recent"].append({"started_ns": call["started_ns"], "tool": event.get("tool"),
            "status": receipt.get("status"), "tool_error": event.get("failed"),
            "request_ids": sorted(ids, key=int), "clues": findings(receipt),
            "history_context": _history_context(receipt),
            "truncated": bool(call.get("omitted_events") or receipt.get("ids_truncated"))})
        if len(report["recent"]) >= count:
            break
    return report


def _survey_candidates(inputs):
    # Sort each explicit directory, do not descend into other folders or
    # follow symlinks. Locators need no filenames or other personal data.
    for n, path in enumerate(inputs, 1):
        path = Path(path)
        if not path.is_symlink() and path.is_dir():
            entries = sorted((p for p in path.iterdir() if p.suffix.lower() in (".json", ".jsonl")
                              and not p.is_symlink() and p.is_file()), key=lambda p: (p.name.lower(), p.name))
            for k, child in enumerate(entries, 1):
                yield n, k, child
        else:
            yield n, 0, path


def _survey_rows(path, skipped):
    bound = 16 * 1024 * 1024
    if path.is_symlink() or not path.is_file():
        skipped["not_a_regular_file"] += 1
        return
    try:
        with path.open("rb") as f:
            lines = path.suffix.lower() == ".jsonl"
            line = 0
            while True:
                raw = f.readline(bound+1) if lines else f.read(bound+1)
                line += 1
                if not raw:
                    if line == 1:
                        skipped["empty"] += 1
                    break
                if len(raw) > bound:
                    skipped["too_large"] += 1
                    while lines and raw and not raw.endswith(b"\n"):
                        raw = f.readline(bound+1)
                else:
                    try:
                        yield line, json.loads(raw)
                    except (ValueError, RecursionError):
                        skipped["invalid_json"] += 1
                if not lines:
                    break
    except OSError:
        skipped["unreadable"] += 1


# A deliberately independent walk looks for request keys not covered by
# receipt_trace. Never treat argument IDs, echoed history or redo heads
# as writes performed by the current call. Unknown keys use ordinal paths.
def _id_fields(data):
    from .core.receipt_trace import _ID_LISTS, _RESULT_ROWS
    skip = {"arguments", "args", "kwargs", "input_schema", "schema", "debug_output",
            "request_status", "history", "history_rows", "undo_top", "redo_top",
            "history_observation", "before", "remaining_args", "retry_args", "observation_args",
            "restore_order", "examples", "example", "next_args", "previous_request_id",
            "expected_request_id", "last_request_id", "latest_request_id"}
    known = set(_IDS) | set(_ID_LISTS) | set(_RESULT_ROWS)
    todo = [(data, "")]
    while todo:
        item, path = todo.pop()
        for index, (key, value) in enumerate(item.items(), 1):
            if key in skip:
                continue
            label = key if key in known else f"field[{index}]"
            where = f"{path}.{label}" if path else label
            if key == "request_id" or key.endswith("_request_id"):
                if ref := decimal(value):
                    yield where, ref
            elif key in _ID_LISTS or key.endswith("_request_ids"):
                if isinstance(value, list):
                    for n, raw in enumerate(value):
                        if ref := decimal(raw):
                            yield f"{where}[{n}]", ref
            elif isinstance(value, dict):
                todo.append((value, where))
            elif isinstance(value, list):
                todo.extend((v, f"{where}[{i}]") for i, v in enumerate(value) if isinstance(v, dict))


def _receipt_rows(file, *, explicit, tool, skipped, starts):
    # Only correlate start and end inside this file. A truncated file or an
    # interrupted client says nothing about whether the host ran the command.
    for line, saved in _survey_rows(file, skipped):
        if explicit and isinstance(saved, list):
            rows = ((f"[{i}]", row) for i, row in enumerate(saved))
        else:
            rows = (("", saved),)
        for prefix, row in rows:
            if not isinstance(row, dict):
                skipped["other"] += 1
                continue
            name = row.get("tool")
            if tool and name != tool:
                skipped["filtered"] += 1
                continue
            if isinstance(name, str) and type(row.get("start")) is int and isinstance(row.get("args"), dict):
                starts.setdefault((name, row["start"]), []).append((line, prefix))
                continue
            if _is_client_end(row):
                key = (name, row["end"])
                if key in starts:
                    starts[key].pop()
                    if not starts[key]:
                        del starts[key]
            data = _unpack(row, explicit=explicit)
            if not isinstance(data, dict):
                skipped["other"] += 1
                continue
            yield line, prefix, name, data


def survey(inputs, *, tool=None, limit=30):
    """Compare existing receipts offline. No journal, bridge, editor or runtime writes."""
    from collections import Counter

    skipped, counts, tools = Counter(), Counter(), set()
    files = reviewed = affected = open_starts = 0
    samples = []

    for source, number, file in _survey_candidates(inputs):
        files += 1
        starts = {}

        def note(alert, path, ref, line):
            counts[alert] += 1
            if len(samples) < limit:
                samples.append(dict(input=source, file=number, line=line, path=path, clue=alert, request_id=ref))

        for line, prefix, name, data in _receipt_rows(
                file, explicit=not number, tool=tool, skipped=skipped, starts=starts):
            reviewed += 1
            if isinstance(name, str):
                tools.add(name)
            brief = summary(data)
            ids = _ids(brief)
            found = False
            if brief.get("ids_truncated"):
                note("correlation_truncated", prefix, None, line)
                found = True
            else:
                for path, ref in _id_fields(data):
                    if ref not in ids:
                        note("unindexed_request_id", f"{prefix}.{path}" if prefix else path, ref, line)
                        found = True
            for path, row in result_rows(data):
                if path and not any(key in row for key in ("history_fold", "undo", "receipt_pending",
                        "result_unknown", "plan_result_unknown", "audition", "recording_undo")):
                    continue
                for alert in findings(summary(row) if path else brief):
                    note(alert, f"{prefix}.{path}" if prefix and path else prefix or path,
                         decimal(row.get("request_id")), line)
                    found = True
            affected += found
        for unmatched in starts.values():
            for line, prefix in unmatched:
                open_starts += 1
                note("client_start_without_end", prefix, None, line)
    return {"schema": 1, "offline": True, "files": files, "reviewed": reviewed, "tools": len(tools),
            "skipped": dict(skipped), "receipts_with_clues": affected, "client_starts_without_end": open_starts,
            "counts": dict(counts), "examples": samples, "omitted_examples": sum(counts.values()) - len(samples)}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("request_id", nargs="?")
    parser.add_argument("--result", type=Path, help="One previously saved structured tool result")
    parser.add_argument("--state-dir", type=Path, help="Recovery journal directory (default: this 16 release).")
    parser.add_argument("--mailbox", type=Path)
    parser.add_argument("--trace-dir", type=Path, default=Path(DIRECTORY) if DIRECTORY else None)
    parser.add_argument("--recent", type=int, help="Last N traced operations, latest first")
    parser.add_argument("--tool", help="Optional exact tool name for --recent or --survey")
    parser.add_argument("--survey", type=Path, nargs="+", help="Check saved JSON/JSONL results or directories offline")
    args = parser.parse_args(argv)
    if args.survey:
        if args.request_id or args.result or args.recent is not None:
            parser.error("Choose --survey, --recent or a single receipt.")
        try:
            print(json.dumps(survey(args.survey, tool=args.tool), indent=2))
        except OSError as exc:
            parser.error(f"Could not scan input (OS error {exc.errno}).")
        return
    if args.recent is not None:
        if not args.trace_dir or args.recent < 1 or args.result or args.request_id:
            parser.error("Use --recent N with a trace directory and no result or request ID.")
        print(json.dumps(recent(args.trace_dir, args.recent, args.tool), indent=2))
        return
    if args.tool:
        parser.error("--tool filters --recent or --survey.")
    if not args.request_id and not args.result:
        parser.error("Provide a request ID or --result.")
    try:
        if args.state_dir is None:
            from .core.release16 import state
            args.state_dir = state()
        result = diagnose(args.request_id, db=args.state_dir / "requests.sqlite3", box=args.mailbox,
                          directory=args.trace_dir,
                          receipt=json.loads(args.result.read_bytes()) if args.result else None)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
