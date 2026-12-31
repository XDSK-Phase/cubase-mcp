"""Compatibility facts from an actual native identity. No process reads or launches."""
from __future__ import annotations
import re
from .host_catalog import DIGESTS

def facts(status):
    if not isinstance(status, dict):
        return {}
    block = status["host"] if isinstance(status.get("host"), dict) else {}
    conflicts = []
    def one(key, values, *, digest=0, boolean=False):
        out = []
        for raw in values:
            if raw is None or raw == "":
                continue
            if boolean:
                if type(raw) is not bool:
                    conflicts.append(key)
                    continue
                out.append(raw)
            elif not isinstance(raw,str) or (digest and
                    (len(raw)!=digest or not re.fullmatch("[a-fA-F0-9]+",raw))):
                conflicts.append(key)
            else:
                out.append(raw.lower() if digest else raw)
        if len(set(out))>1:
            conflicts.append(key)
        return out[0] if out else None
    version = one("version",(block.get("version"), block.get("file_version"),status.get("host_version"),
                               status.get("host_file_version")))
    profile = one("profile",(block.get("profile"),block.get("profile_id"),status.get("host_profile")))
    known = one("known",(block.get("known"),status.get("host_known")),boolean=True)
    full = one("digest",(block.get("sha256"),block.get("exe_sha256"),status.get("host_sha256")),digest=64)
    prefix = one("digest prefix",(block.get("sha256_16"),block.get("sha256_prefix"),status.get("host_sha256_16")),digest=16)
    expected = DIGESTS.get(version)
    if full and prefix and not full.startswith(prefix):
        conflicts.append("digest prefix")
    if expected and profile and re.fullmatch(r"c(?:\d+_){3}\d+",profile) and profile!="c"+version.replace(".","_"):
        conflicts.append("profile/version")
    if version and not re.fullmatch(r"[0-9]+(?:\.[0-9]+){3}",version):
        conflicts.append("version")
    if not version and (known is not None or full or prefix or profile):
        conflicts.append("absent version")
    reason = code = None
    if conflicts:
        code, reason = "conflicting_identity", "Missing, malformed or conflicting host fields: "+", ".join(dict.fromkeys(conflicts))
    elif expected and ((full and expected != full) or (prefix and expected[:16]!=prefix)):
        code, reason = "image_mismatch", "The file version matches, but the running image SHA-256 or its prefix differs"
    elif version and not expected:
        code, reason = "unmapped_version", "This client does not know this Cubase build"
    elif known is False or (isinstance(profile, str) and profile.startswith("unknown_")):
        code, reason = "unrecognized_image", "The native bridge did not identify this Cubase image"
    if not code:
        return {}
    table = status.get("availability")
    ops = table.get("enabled_operations") if isinstance(table, dict) else None
    # Some newer bridges explicitly serve portable reads even if the client lacks layout data.
    portable = (code == "unmapped_version" and isinstance(ops, list) and "inspect_project" in ops
                and "inspect_native_project_activation_gate" not in ops
                and not isinstance(status.get("diagnostic_operations"),list)
                and isinstance(status.get("read_chain"), dict) and bool(status["read_chain"]))
    return {"reason": code, "description": reason,
            "native_reason": block.get("unknown_reason") or block.get("reason") or status.get("host_reason"),
            "detected_version": version, "image_sha256": full, "image_sha256_prefix": full[:16] if full else prefix,
            "expected_sha256": expected, "known_versions": list(DIGESTS), "mode": "advertised_reads" if portable else "identity_only",
            "write_available": False}

def message(info):
    what = info.get("detected_version") or "(unreadable version)"
    native = info.get("native_reason")
    host_detail = f" Report from Cubase: {native}." if native else ""
    scope = ("Only the read operations advertised by the bridge are available. No writes."
             if info.get("mode") == "advertised_reads" else "Identity only. No project reads or writes.")
    return (f"Cubase {what}: {info['description']}. {scope}"
            f"{host_detail} This bridge recognizes {', '.join(info['known_versions'])}. "
            "Use the matching bridge and client for this build.")

def diagnostic(raw, info, root):
    return {"connected": True, "cubase_pid": raw.get("pid"), "bridge_thread": raw.get("thread"),
            "build_id": raw.get("build_id"), "mailbox": str(root), "project_id": None,
            "active_project": None, "document_status": "not_observed", "document_path": None,
            "open_projects": None, "open_project_count": None, "pending_receipts": None,
            "project_reads": "not_available_on_build", "capabilities": {}, "host_compatibility": info,
            "host_availability": {"mode": "identity_only", "enabled_operations": ["status"]},
            "actionable_hint": message(info)}
