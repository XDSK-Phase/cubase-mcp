"""Per-user locations for this release. No process enumeration or 15 mailbox fallback."""
from pathlib import Path

from .host_caps import C16
from ..system_paths import folder


def version(requested=None):
    value = str(requested).strip().removeprefix("Cubase").strip() if requested is not None else "16"
    if value not in ("16", C16.version):
        raise ValueError(f"This package targets Cubase {C16.version}. Use --host 16 or --host {C16.version}.")
    return C16.version


def home():
    return folder("LOCALAPPDATA") / "Cubase MCP"


def mailbox():
    return home() / "cubase-internals" / "hosts" / C16.profile


def state():
    return home() / "requests16" / C16.profile


def mailbox_path(box):
    """Check only the endpoint. Do not create it, claim it or contact a host."""
    box = Path(box)
    if box.is_absolute():
        destination = box.resolve()
        if tuple(v.casefold() for v in destination.parts[-2:]) == ("hosts", C16.profile.casefold()):
            return destination
    raise ValueError(f"Expected an absolute 16 mailbox ending in hosts/{C16.profile}")


def prepare(box, journal):
    box = mailbox_path(mailbox() if box is None else box)
    journal = state() if journal is None else Path(journal)
    if journal.resolve() == (home() / "requests").resolve():
        raise ValueError("Use the separate Cubase 16 recovery journal.")
    box.mkdir(exist_ok=True, parents=True)
    return box, journal
