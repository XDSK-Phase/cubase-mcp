"""Compare the offline MCP surface with the reviewed development inventory.

Reads a source checkout. Never imports the native generator, opens a host, or calls a tool.
"""
from __future__ import annotations

import argparse
import ast
import asyncio
from collections import Counter, defaultdict
import json
import os
from pathlib import Path
import re
import sys
import tempfile
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]
BASELINE = ROOT / "tests" / "tool_inventory.json"
PROFILES = ("core", "full", "maintenance")
OWNERS = {"project", "transport", "tracks", "parts", "midi", "audio", "mixer",
          "routing", "plugins", "presets", "automation", "media", "client", "ui", "bridge"}


def unique(rows, label):
    repeated = [x for x, count in Counter(rows).items() if count > 1]
    if repeated:
        raise ValueError(f"{label} duplicate {repeated}")
    return sorted(rows)


def object_pairs(pairs):
    unique([k for k, _ in pairs], "JSON key")
    return dict(pairs)


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=object_pairs)


def shape(root):
    """Collect named paths and choices in place, independent of $defs names, prose and order."""
    fields, choices, required = defaultdict(set), defaultdict(set), set()

    def visit(node, path, refs=()):
        if not isinstance(node, dict):
            return
        if "$ref" in node:
            ref = node["$ref"]
            if not ref.startswith("#/") or ref in refs:
                raise ValueError(f"{path} unresolved or recursive ref {ref}")
            target = root
            for part in ref[2:].split("/"):
                target = target[part.replace("~1", "/").replace("~0", "~")]
            visit(target, path, (*refs, ref))
        kind = node.get("type", [])
        for name in kind if isinstance(kind, list) else [kind]:
            if path and name != "null":
                fields[path].add(name)
        values = [node["const"]] if "const" in node else node.get("enum", [])
        for value in values:
            if value is not None:
                choices[path].add(value if isinstance(value, str) else json.dumps(value))
        for key, prop in node.get("properties", {}).items():
            child = f"{path}.{key}" if path else key
            fields[child]  # untyped arguments still have an identity
            if key in node.get("required", []):
                required.add(child)
            visit(prop, child, refs)
        for key, suffix in (("items", "[]"), ("additionalProperties", "{}")):
            if isinstance(node.get(key), dict):
                visit(node[key], path + suffix, refs)
        for key in ("allOf", "oneOf", "anyOf", "prefixItems"):
            for branch in node.get(key, []):
                visit(branch, path + ("[]" if key == "prefixItems" else ""), refs)
    visit(root, "")
    return {
        "fields": {k: ("|".join(sorted(v)) or "any") + ("!" if k in required else "")
                   for k, v in sorted(fields.items())},
        "choices": {k: sorted(v) for k, v in sorted(choices.items())},
    }


def access(hints):
    if hints.get("readOnlyHint") is True:
        if hints.get("destructiveHint") is True:
            raise ValueError("Contradictory read-only and destructive hints")
        return "read"
    if hints.get("destructiveHint") is True:
        return "destructive"
    if hints.get("destructiveHint") is False:
        return "idempotent" if hints.get("idempotentHint") else "write"
    raise ValueError("Missing read or write classification")


def documented(rows):
    """Accept a scripts/catalog.py --json dump, not the whole machine-specific MCP response."""
    unique([row["name"] for row in rows], "catalog")
    return {r["name"]: dict(access=access(r["annotations"]), **shape(r["inputSchema"])) for r in rows}


def full_catalog(current):
    return {name: {k: row[k] for k in ("access", "fields", "choices")}
            for name, row in current["tools"].items() if "full" in row["profiles"]}


def registered(package):
    tree = ast.parse((package / "server.py").read_text(encoding="utf-8-sig"))
    names = []
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            for d in node.decorator_list:
                if isinstance(d, ast.Call) and ast.unparse(d.func) == "server.tool":
                    names.append(next((ast.literal_eval(k.value) for k in d.keywords
                                       if k.arg == "name"), node.name))
    return set(unique(names, "@server.tool"))


def synth_actions(package):
    # jobs is an open object. Cover the dispatcher and Init shorthand separately from JSON Schema.
    actions = set()
    for filename, function, key in (("synth_patch.py", "command", "act"),
                                    ("synth_init.py", "prepare", "action")):
        tree = ast.parse((package / filename).read_text(encoding="utf-8-sig"))
        fn = next(n for n in tree.body if isinstance(n, ast.FunctionDef) and n.name == function)
        # Count early commands plus the dispatcher's explicit allow list, never
        # incidental comparisons made AFTER an unknown command would have failed.
        for stmt in fn.body:
            if not isinstance(stmt, ast.If) or not isinstance(stmt.test, ast.Compare):
                continue
            test = stmt.test
            if not isinstance(test.left, ast.Name) or test.left.id != key:
                continue
            if isinstance(test.ops[0], ast.Eq):
                actions.add(ast.literal_eval(test.comparators[0]))
            elif isinstance(test.ops[0], ast.NotIn) and isinstance(stmt.body[0], ast.Raise):
                actions.update(ast.literal_eval(test.comparators[0]))
                break
    return sorted(actions)


def tool_rows(server, package):
    studio = Mock(name="offline_studio")
    rows = {}
    with patch.object(server, "_STUDIOS", []), asyncio.Runner() as runner:
        for profile in PROFILES:
            for background in (False, True):
                app = server.create_server(studio, profile=profile, background_only=background)
                listed = runner.run(app.list_tools())
                tools = documented([tool.model_dump(by_alias=True, exclude_none=True, mode="json")
                                    for tool in listed])
                for name, advertised in tools.items():
                    raw = shape(app._tool_manager.get_tool(name).parameters)
                    # Keep only the extra accepted fields/branches compacted out of tools/list.
                    details = {**advertised, "batch": name not in server._batch.NOT_BATCHABLE}
                    for kind, values in raw.items():
                        delta = {k: v for k, v in values.items() if advertised[kind].get(k) != v}
                        missing = advertised[kind].keys() - values.keys()
                        if missing:
                            raise ValueError(f"{profile}.{name} advertised but not accepted: {sorted(missing)}")
                        if delta:
                            details["accepted_" + kind] = delta
                    row = rows.setdefault(name, dict(profiles=[], background=[], **details))
                    if details != {k: v for k, v in row.items() if k not in {"profiles", "background"}}:
                        raise ValueError(f"{profile}.{name} inconsistent schema or access across profiles")
                    row["background" if background else "profiles"].append(profile)
    if studio.mock_calls:
        raise ValueError("Listing tools called the studio")
    unused = registered(package) - rows.keys()
    if unused:
        raise ValueError(f"Tools declared but missing from all profiles: {sorted(unused)}")
    rows["synth_patch"]["job_actions"] = synth_actions(package)
    rows["audio_event_edit"]["tool_aliases"] = dict(server._AUDIO_EVENT_ALIASES)
    for name, aliases in server._ARG_ALIASES.items():
        rows[name]["arg_aliases"] = {k: [v, remap] for k, (v, remap) in aliases.items()}
        for alias, (target, remap) in aliases.items():
            if target not in rows[name]["fields"] or alias in rows[name]["fields"]:
                raise ValueError(f"{name} alias {alias} -> {target} no longer resolves")
            if remap and set(remap.values()) - set(rows[name]["choices"].get(target, [])):
                raise ValueError(f"{name} alias {alias} points to an unknown choice")
    for alias, action in server._AUDIO_EVENT_ALIASES.items():
        if alias in rows or action not in rows["audio_event_edit"]["choices"]["action"]:
            raise ValueError(f"audio_event_edit alias {alias} -> {action} no longer resolves")
    return dict(sorted(rows.items()))


def native_declarations(native):
    """Read only declarations. The native generator is intentionally never executed here."""
    program = ast.parse((native / "prepare_multi_bridge.py").read_text(encoding="utf-8-sig"))
    groups = {"operations", "unverified_live_operations", "not_offered_operations"}
    values, feature_json = {}, ""
    for statement in program.body:
        if isinstance(statement, ast.Assign) and isinstance(statement.targets[0], ast.Name):
            key, expr = statement.targets[0].id, statement.value
            if key in groups | {"_batch_a_files", "_ticket2r_ops", "_ticket4_ops", "_ticket5_ops", "_p2_ui_ops"}:
                values[key] = ast.literal_eval(expr)
            elif key == "_batch_a_meters":
                values[key] = [(op,) for file, op, _ in values["_batch_a_files"] if (native / file).is_file()]
            elif key == "_batch_a_wav_enabled":
                file = ast.literal_eval(expr.func.value.right)
                values[key] = (native / file).is_file()
            elif key == "_batch_a_wav_ops":
                values[key] = ast.literal_eval(expr.body if values["_batch_a_wav_enabled"] else expr.orelse)
        elif isinstance(statement, ast.AugAssign) and ast.unparse(statement.target) == "_build_id_placeholder":
            feature_json += ast.literal_eval(statement.value)
        elif isinstance(statement, ast.Expr) and isinstance(statement.value, ast.Call):
            call = statement.value
            if not isinstance(call.func, ast.Attribute) or ast.unparse(call.func.value) not in groups:
                continue
            if call.func.attr != "extend":
                raise ValueError("Review changed native operation builder")
            arg = call.args[0]
            if isinstance(arg, ast.GeneratorExp):
                names = [item[0] for item in values[arg.generators[0].iter.id]]
            else:
                names = values[arg.id] if isinstance(arg, ast.Name) else ast.literal_eval(arg)
            values[call.func.value.id].extend(names)
    flags = json.loads("{" + feature_json.replace('\\"', '"').rstrip(",") + "}", object_pairs_hook=object_pairs)
    ops = unique(values["operations"], "native operations")
    return {"diagnostic_operations": ops, **flags,
            **{k: unique(values[k], k) for k in groups - {"operations"}}}


def emitted_status(path):
    # Match just the status JSON fragment; never serialize build IDs or local paths.
    text = path.read_text(encoding="utf-8-sig")
    token = r'\"diagnostic_operations\":['
    if text.count(token) != 1:
        raise ValueError("Expected a single generated diagnostic_operations array")
    prefix, suffix = text.split(token)
    blob = prefix.rsplit(r'\"bridge_variant\":', 1)[-1] + token + suffix.split("}", 1)[0]
    return json.loads('{"bridge_variant":' + blob.replace('\\"', '"') + "}", object_pairs_hook=object_pairs)


def registry(native, package):
    source = (native / "bridge-read-only-ops.inc").read_text(encoding="utf-8-sig")
    clean = re.sub(r"//[^\n]*|/\*.*?\*/", "", source, flags=re.S)
    rows = re.search(r'\bkReadOnlyOps\s*\[\s*]\s*=\s*\{([^}]*)}', clean)
    if not rows:
        raise ValueError("kReadOnlyOps registry missing")
    names = re.findall(r'"([^"]+)"', rows[1])
    if unique(names, "kReadOnlyOps") != names:
        raise ValueError("kReadOnlyOps must stay sorted for binary search")
    client = unique(load(package / "core/read_only_ops.json")["ops"], "read_only_ops")
    if names != client:
        raise ValueError(f"read_batch native/client disagreement: {sorted(set(names) ^ set(client))}")
    return names


def bridge_rows(native, package, host, transaction, generated=None):
    declared = native_declarations(native)
    if generated:
        emitted = emitted_status(generated)
        for key, expected in declared.items():
            value = emitted.get(key)
            if isinstance(expected, list) and isinstance(value, list):
                value = unique(value, key)
            if value != expected:
                diff = sorted(set(expected) ^ set(value)) if isinstance(value, list) else "missing or different"
                raise ValueError(f"Generated {key}: {diff}")
    ops = declared["diagnostic_operations"]
    reads = registry(native, package)
    with patch.object(transaction, "_READ_ONLY_OPS", None):
        for name in set(ops) | set(reads):
            if transaction.read_batchable(name + ":example") != (name in reads):
                raise ValueError(f"read_batchable mismatch: {name}")
    flags = {k for k, v in declared.items() if v is True}
    enabled = host._bridge_capabilities(declared)
    if enabled != set(ops) | flags:
        raise ValueError(f"Unrecognized native declarations: {sorted((set(ops) | flags) ^ enabled)}")
    # Infer the required operation by testing the actual client predicate. A flag alone is insufficient.
    requirements = defaultdict(list)
    for op in ops:
        partial = dict(declared, diagnostic_operations=[x for x in ops if x != op])
        for flag in flags - host._bridge_capabilities(partial):
            requirements[flag].append(op)
    for flag in flags:
        if len(requirements[flag]) != 1 or flag in host._bridge_capabilities(dict(declared, **{flag: False})):
            raise ValueError(f"Invalid extension guard: {flag}")
    # "other" includes controls and unclassified diagnostics; read_batch is a narrower promise.
    return {"extensions": {f: requirements[f][0] for f in sorted(flags)},
            "read_batch": reads, "ordinary": sorted(set(ops) - set(reads)),
            "implicit_reads": sorted(set(reads) - set(ops)),
            "not_offered": declared["not_offered_operations"],
            "unverified": declared["unverified_live_operations"]}


def collect(root=ROOT, generated=None):
    root = root.resolve()
    client = root / "client" if (root / "client/cubase_mcp").is_dir() else root
    package = client / "cubase_mcp"
    native = root / "native"
    if (native / "src").is_dir():
        native /= "src"
    if not (package / "server.py").is_file():
        raise ValueError("Missing checkout cubase_mcp/server.py")
    with tempfile.TemporaryDirectory(prefix="contracts-") as folder:
        mailbox = Path(folder) / "mailbox"
        mailbox.mkdir()
        with patch.dict(os.environ, LOCALAPPDATA=folder, APPDATA=folder, CUBASE_BRIDGE_ROOT=str(mailbox)), \
                patch.object(sys, "path", [str(client), *sys.path]):
            from cubase_mcp import server
            from cubase_mcp.core import host, transaction
            if Path(server.__file__).resolve() != (package / "server.py").resolve():
                raise ValueError("Wrong client imported. Check a different checkout in a fresh Python process.")
            result = {"tools": tool_rows(server, package),
                      "native": bridge_rows(native, package, host, transaction, generated)}
            if any(mailbox.iterdir()):
                raise ValueError("Tool discovery touched the mailbox")
            return result


def differences(expected, current, path=""):
    if isinstance(expected, dict) and isinstance(current, dict):
        for key in sorted(expected.keys() | current.keys()):
            name = f"{path}.{key}" if path else key
            if key not in expected:
                yield f"{name} missing from inventory"
            elif key not in current:
                yield f"{name} missing from source"
            else:
                yield from differences(expected[key], current[key], name)
    elif isinstance(expected, list) and isinstance(current, list) and all(
            isinstance(v, str) for v in expected + current):
        unique(expected, path)
        for name in sorted(set(expected) - set(current)):
            yield f"{path}.{name} missing from source"
        for name in sorted(set(current) - set(expected)):
            yield f"{path}.{name} missing from inventory"
    elif expected != current:
        yield f"{path} expected {expected!r}, found {current!r}"


def reviewed(inventory, current):
    """Each enumerated path and action inherits the owner and state of its tool."""
    expected = {}
    for key, item in inventory.items():
        entries = item.items() if key == "tools" else [("native", item)]
        group = {}
        for name, row in entries:
            if row.get("owner") not in OWNERS:
                yield f"{name} missing or unknown owner"
            if row.get("status") != "declared":
                yield f"{name} missing or unknown status"
            group[name] = {k: v for k, v in row.items() if k not in {"owner", "status"}}
        expected[key] = group if key == "tools" else group["native"]
    yield from differences(expected, current)


def proposal(previous, current):
    def annotate(row, old):
        return {"owner": old.get("owner"), "status": old.get("status"), **row}
    return {"tools": {k: annotate(row, previous.get("tools", {}).get(k, {}))
                      for k, row in current["tools"].items()},
            "native": annotate(current["native"], previous.get("native", {}))}


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--root", type=Path, default=ROOT, help="Source tree with native and cubase_mcp or client/cubase_mcp")
    cli.add_argument("--inventory", type=Path, default=BASELINE)
    cli.add_argument("--generated", type=Path, help="Also inspect a staged multi_bridge.inc from this build")
    cli.add_argument("--catalog", type=Path, help="Also check a full-profile tools/list JSON dump")
    cli.add_argument("--proposal", type=Path, help="Write a NEW proposal for review. Does not accept the changes.")
    args = cli.parse_args()
    inventory = load(args.inventory)
    current = collect(args.root, args.generated)
    errors = list(reviewed(inventory, current))
    if args.catalog:
        errors.extend(differences(documented(load(args.catalog)), full_catalog(current), "catalog"))
    if args.proposal:
        with args.proposal.open("x", encoding="utf-8", newline="\n") as out:
            json.dump(proposal(inventory, current), out, ensure_ascii=False, indent=2)
            out.write("\n")
    tools = list(current["tools"].values())
    print(" ".join(f"{p}={sum(p in t['profiles'] for t in tools)}" for p in PROFILES),
          f"fields={sum(len(t['fields']) for t in tools)}",
          f"read_batch={len(current['native']['read_batch'])}",
          f"extensions={len(current['native']['extensions'])}", f"issues={len(errors)}")
    for error in errors:
        print(error)
    return int(bool(errors))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, KeyError, ValueError) as error:
        sys.exit(f"Contract check failed: {error}")
