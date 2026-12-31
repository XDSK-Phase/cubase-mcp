"""Agent-first MCP server for Cubase, with version-specific 15 and 16 adapters."""

def _client_version():
    from importlib.metadata import PackageNotFoundError, distribution
    from pathlib import Path
    import tomllib

    package = Path(__file__)
    root = package.parent.parent
    descriptor = root.parent / "pyproject.toml"
    try:
        if root.name.casefold() == "client" and descriptor.is_file():
            with descriptor.open("rb") as file:
                project = tomllib.load(file)["project"]
            value = project["version"] if project["name"] == "cubase-mcp16" else None
        else:
            installed = distribution("cubase-mcp16")
            owner = Path(installed.locate_file("cubase_mcp/__init__.py"))
            value = installed.version if owner.resolve() == package.resolve() else None
        if isinstance(value, str) and value.strip():
            return value.strip()
    except (PackageNotFoundError, OSError, ValueError, TypeError, KeyError, RuntimeError):
        pass
    return "0+unpackaged"


__version__ = _client_version()
__all__ = ["__version__"]
