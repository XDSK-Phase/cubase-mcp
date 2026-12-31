"""Cubase 16 Instrument Stacks: recognition in the track tree and the client half of creation / organisation (R1-C2).

Documented host behaviour (Steinberg Cubase Pro 16.0 help, "Instrument Stacks"): a stack layers up to 8 instrument /
sampler / drum tracks; Move Selected Tracks > To New Instrument Stack puts the selected tracks into a new stack; tracks are
added or removed by dragging them in or out. Cubase keeps no "parent layer" (static map stack-r1, 2): the first selected
track only gives the place and the MIDI that moves to the stack's MIDI track. Nothing here has been seen on a host.

Native contract this module sends (handoff/notes/R1-C2-client-features.md section 4; no bridge implements it yet):
  * track tree rows: a stack row has native_class_family == STACK_FAMILY (or a class RVA listed in
    host_caps.<build>.instrument_stack_rvas); its layers are rows whose parent_event_ref is the stack.
  * create_tracks:...:kind=instrument_stack:count=N:name_hex=... -> the create_tracks reply shape, kind echoed.
  * move_tracks_to_instrument_stack:<project wire>:track_refs=a|b:stack_ref=<ref>|new[:before_ref=<ref>]
    -> the move_tracks_to_folder reply shape (ok, submitted, effect_verified, mutation_request_id = request id,
    destination_ref = the stack, new or existing, staged_moves); receipt released with
    retain_project_track_move (one History entry; Cubase's own undo restores it).
Until a bridge enables these on a build, it answers `not_available_on_build`, which the client passes through.

On a host without Instrument Stacks (Cubase 15 and earlier) the client writes nothing (the stack write is never sent)
and answers needs_16_text(): the host fact plus the way the same layering is done there.
"""
from __future__ import annotations

from . import host_caps
from .mailbox import BridgeError

STACK_FAMILY = "native_instrument_stack_track"
STACK_KIND = "instrument_stack"
MOVE_OP = "move_tracks_to_instrument_stack"
CODE = "instrument_stack_needs_cubase_16"

ALTERNATIVE = (
    "On this Cubase the same layering is done with ordinary tracks: put the instrument tracks into one Folder track "
    "(track_organize(action='move_to_folder', tracks=[...], target_folder=...) or tracks_group_to_folder) and let one "
    "MIDI track play them all with midi_routing_set(track=<MIDI track>, destinations=[<instrument tracks>]); or load "
    "one multi-timbral instrument (e.g. HALion or Kontakt) with the layered programs on the same MIDI channel.")


class StackUnavailable(BridgeError):
    """The bound host has no Instrument Stacks (a host fact, not a client limit). Nothing was sent."""

    code = CODE
    no_rerun = True


def host_lacks_stacks(caps: host_caps.HostCaps | None = None) -> bool:
    """True only for a known host before Cubase 16. An unknown build is asked (the bridge answers)."""
    caps = caps or host_caps.active()
    return caps.known and caps.major is not None and caps.major < 16


def needs_16_text(caps: host_caps.HostCaps | None = None, what: str = "Instrument Stacks") -> str:
    caps = caps or host_caps.active()
    return (f"{what} need Cubase 16: this session's host is {caps.label}, which has no Instrument Stack "
            f"(added in Cubase 16.0). Nothing was written. {ALTERNATIVE}")


def require_stack_host(what: str = "Instrument Stacks") -> None:
    caps = host_caps.active()
    if host_lacks_stacks(caps):
        raise StackUnavailable(needs_16_text(caps, what), outcome="not_submitted")


def is_stack(node: dict, caps: host_caps.HostCaps | None = None) -> bool:
    if not isinstance(node, dict):
        return False
    family = node.get("native_class_family")
    if isinstance(family, str) and (family == STACK_FAMILY or family.startswith(STACK_FAMILY + "_")):
        return True
    rvas = (caps or host_caps.active()).instrument_stack_rvas or {}
    return bool(rvas) and (node.get("native_class_rva") or "") in rvas


def track_kind(node: dict, caps: host_caps.HostCaps | None = None):
    """The kind a track tree row is reported as: STACK_FAMILY for a recognised stack, else the native family."""
    return STACK_FAMILY if is_stack(node, caps) else node.get("native_class_family")


def annotate(entries: list[dict], nodes_by_ref: dict[str, dict], project_id: str) -> None:
    """Track list entries ({id, kind, parent_track_id?}): give a stack its layer count and each layer its number."""
    caps = host_caps.active()
    prefix = f"{project_id}."
    stacks = {e["id"] for e in entries if is_stack(nodes_by_ref.get(e["id"].removeprefix(prefix)) or {}, caps)}
    if not stacks:
        return
    layers: dict[str, list[dict]] = {}
    for entry in entries:
        if entry.get("id") in stacks:
            entry["kind"] = STACK_FAMILY
        parent = entry.get("parent_track_id")
        if parent in stacks:
            layers.setdefault(parent, []).append(entry)
    for entry in entries:
        if entry.get("id") in stacks:
            entry["stack_layers"] = len(layers.get(entry["id"], []))
    for stack_id, rows in layers.items():
        for i, entry in enumerate(rows):
            entry["stack_layer_number"] = i + 1


def move_wire(project_wire: str, track_refs: list[str], stack_ref: str | None, before_ref: str | None = None) -> str:
    """stack_ref None = a new stack from these tracks (Move Selected Tracks > To New Instrument Stack)."""
    wire = f"{MOVE_OP}:{project_wire}:track_refs={'|'.join(track_refs)}:stack_ref={stack_ref or 'new'}"
    if before_ref is not None:
        wire += f":before_ref={before_ref}"
    return wire


__all__ = ["STACK_FAMILY", "STACK_KIND", "MOVE_OP", "CODE", "ALTERNATIVE", "StackUnavailable", "host_lacks_stacks",
           "needs_16_text", "require_stack_host", "is_stack", "track_kind", "annotate", "move_wire"]
