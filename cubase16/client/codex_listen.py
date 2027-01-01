"""Launch only from the dedicated Windows Codex MCP entry. Fail closed to ordinary Cubase MCP."""
import os,sys,ctypes as C,re
def codex_package(pid):
    k=C.WinDLL("kernel32")
    k.OpenProcess.restype=C.c_void_p
    handle=k.OpenProcess(0x1000,False,pid)
    if not handle:return False
    try:
        family=C.create_unicode_buffer(256)
        if k.GetPackageFamilyName(C.c_void_p(handle),C.byref(C.c_ulong(len(family))),family)!=0:return False
        if family.value!="OpenAI.Codex_2p2nqsd0c76g0":return False
        buf=C.create_unicode_buffer(32768)
        if not k.QueryFullProcessImageNameW(C.c_void_p(handle),0,buf,C.byref(C.c_ulong(len(buf)))):return False
        root=os.path.join(os.environ["ProgramFiles"],"WindowsApps")
        return bool(re.fullmatch(re.escape(root)+r"\\OpenAI\.Codex_[^\\]+__2p2nqsd0c76g0\\app\\resources\\codex\.exe",buf.value,re.I))
    finally:k.CloseHandle(C.c_void_p(handle))
def allowed():
    return (sys.platform=="win32" and os.environ.get("CUBASE_CODEX_LISTEN")=="opt-in-v1"
            and codex_package(os.getppid()))

def _marker_dir(package):
    # This is a startup mode, never a path parameter. Use the current user's
    # Windows Known Folder even when APPDATA/TMP are isolated for this trial.
    mode = os.environ.get("CUBASE_CODEX_LISTEN_MARKERS")
    if not mode:
        return None
    if mode != "local-user-temp":
        raise ValueError("CUBASE_CODEX_LISTEN_MARKERS accepts only local-user-temp")
    from importlib import import_module
    paths = import_module(".cubase_mcp.system_paths", package)
    root = paths._shell_folder("LOCALAPPDATA")
    if (root is None or not root.is_absolute() or not re.fullmatch("[A-Za-z]:", root.drive)
            or root.drive.casefold()=="d:" or C.windll.kernel32.GetDriveTypeW(root.anchor) != 3):
        raise ValueError("A local Windows user temp folder is unavailable")
    from stat import FILE_ATTRIBUTE_REPARSE_POINT
    folder = root / "Temp"
    # Walk outward from the drive root without resolving links. Never
    # traverse an ancestor redirected to a different path or volume.
    for current in (*reversed(folder.parents),folder):
        if current.lstat().st_file_attributes & FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError("Windows user temp is redirected")
    return folder


def start():
    # Use one package so the studio and batch state share the same module instances.
    from pathlib import Path
    from importlib import import_module, util
    root = Path(__file__).resolve().parent
    if sys.flags.no_site:
        if not sys.flags.isolated or root.name != "client":
            raise RuntimeError("Use this release's isolated Codex entry with -I -B -S.")
        import site
        # Release and checkout each have exactly one local dependency directory.
        venv = (root.parent.parent / "venv" if root.parent.name == "source"
                else root.parent / ".venv16")
        cfg = dict(line.split(" = ", 1) for line in
                   (venv / "pyvenv.cfg").read_text(encoding="utf-8-sig").splitlines() if " = " in line)
        # A venv created from a venv records its creator shortcut in executable.
        # home identifies the real CPython install in both layouts.
        if (not cfg.get("home") or not Path(cfg["home"]).is_absolute() or
                not (Path(cfg["home"]) / "python.exe").samefile(sys.executable)
                or cfg.get("version", "").split(".")[:2] != list(map(str, sys.version_info[:2]))):
            raise RuntimeError("Start this release with its own base Python executable.")
        site.addsitedir(str((venv / "Lib/site-packages").resolve(strict=True)))
    package = "_cubase16_listen_client"
    spec = util.spec_from_file_location(package, root / "__init__.py")
    client = util.module_from_spec(spec)
    sys.modules[package] = client
    spec.loader.exec_module(client)
    server = import_module(".cubase_mcp.server", package)
    try:
        # Same desktop identity gate. A minimal stdio environment sometimes
        # omits ProgramFiles. Resolve only the system folder in this child.
        if (sys.platform=="win32" and os.environ.get("CUBASE_CODEX_LISTEN")=="opt-in-v1"
                and "ProgramFiles" not in os.environ):
            known = import_module(".cubase_mcp.system_paths", package)._shell_folder("ProgramFiles")
            if known and known.is_absolute():
                os.environ["ProgramFiles"] = str(known)
        qualified = allowed()
    except (OSError, KeyError, AttributeError):
        qualified = False
    if not qualified:
        return server.main()
    instance, studio = server.configure_instance()
    active, workers = set(), set()
    extension = None
    try:
        if instance.profile == "full":
            extension = import_module(".gpt.extension", package)
            import_module(".gpt.capture", package).marker_dir = _marker_dir(package)
            extension.attach(instance, studio, active, workers)
        instance.run(transport="stdio")
    finally:
        for cancel in tuple(active):
            cancel.set()
        try:
            if extension is not None:
                extension.shutdown()
        finally:
            studio.media.close()


if __name__ == "__main__":
    start()
