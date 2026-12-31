"""Strictly read-only query over Steinberg MediaBay Server's local SQLite cache (`mediabay3.db`).

IMPORTANT SCOPE BOUNDARY (per RE-P1-06):
- Opens `mediabay3.db` strictly read-only (`?mode=ro`); never modifies, locks for write, or imports assets.
- Returns an offline local cache snapshot (audio loops, VST3 presets, MIDI loops, track/strip/FX presets).
- Does NOT represent live Cubase F5 MediaBay window state and does NOT bypass Steinberg licensing or
  extract protected `vstsound://` archive payloads.
"""

from __future__ import annotations

import math
import os
from pathlib import Path
import sqlite3
from typing import Any


def default_mediabay_db_path() -> Path:
    local_app = os.environ.get("LOCALAPPDATA")
    if local_app:
        return Path(local_app) / "Steinberg" / "Steinberg MediaBay Server" / "mediabay3.db"
    return Path.home() / "AppData" / "Local" / "Steinberg" / "Steinberg MediaBay Server" / "mediabay3.db"


def _connect_readonly(db_path: Path) -> sqlite3.Connection:
    if not db_path.is_file():
        raise ValueError(f"Steinberg MediaBay local SQLite cache was not found at: {db_path}")
    # Escape literal #, % and non-ASCII path components before attaching the SQLite option.
    uri = db_path.resolve().as_uri() + "?mode=ro"
    conn = sqlite3.connect(uri, uri=True, timeout=2.0)
    conn.row_factory = sqlite3.Row
    return conn


def search_mediabay_cache(
    *,
    query: str = "",
    media_type: str | None = None,
    plugin_name: str | None = None,
    category: str | None = None,
    style: str | None = None,
    min_bpm: float | None = None,
    max_bpm: float | None = None,
    offset: int = 0,
    limit: int = 25,
    db_path: Path | None = None,
) -> dict[str, Any]:
    """Read-only parameterized search over Steinberg's local `mediabay3.db` catalog snapshot."""
    if offset < 0 or not 1 <= limit <= 100:
        raise ValueError("Use offset >= 0 and 1 <= limit <= 100.")
    if min_bpm is not None and (not math.isfinite(min_bpm) or min_bpm <= 0):
        raise ValueError("min_bpm must be finite and positive.")
    if max_bpm is not None and (not math.isfinite(max_bpm) or max_bpm <= 0):
        raise ValueError("max_bpm must be finite and positive.")
    if min_bpm is not None and max_bpm is not None and min_bpm > max_bpm:
        raise ValueError("min_bpm cannot exceed max_bpm.")

    target_db = db_path if db_path is not None else default_mediabay_db_path()
    conn = _connect_readonly(target_db)
    try:
        cur = conn.cursor()
        # Inspect available columns dynamically so different Cubase versions don't crash.
        # SQLite identifiers are case-insensitive, even when the source schema preserves their spelling.
        existing_cols = {row[1].casefold() for row in cur.execute('PRAGMA table_info("media")')}
        missing = [name for name, requested, column in (
            ("plugin_name", bool(plugin_name), "PlugInName"),
            ("category", bool(category), "MusicalCategory"),
            ("style", bool(style), "MusicalStyle"),
            ("min_bpm", min_bpm is not None, "MusicalTempo"),
            ("max_bpm", max_bpm is not None, "MusicalTempo"),
        ) if requested and column.casefold() not in existing_cols]
        if missing:
            # An unknown filter is not a wildcard. Keep a normal page shape, identify the
            # unevaluable fields and distinguish unknown totals from a search with zero hits.
            return {
                "source": "offline_mediabay_sqlite_cache_readonly",
                "database_path": str(target_db),
                "status": "incomplete",
                "unavailable_filters": missing,
                "note": "This MediaBay cache has no fields for: " + ", ".join(missing)
                        + ". No unfiltered rows were returned. Omit those filters for a broader search.",
                "total_matches": None,
                "offset": offset,
                "limit": limit,
                "next_offset": None,
                "items": [],
            }
        where: list[str] = ["COALESCE(m.MediaType, '') != 'Folder'"]
        params: list[Any] = []

        if media_type:
            where.append("LOWER(m.MediaType) = LOWER(?)")
            params.append(media_type.strip())
        if plugin_name:
            where.append("LOWER(COALESCE(m.PlugInName, '')) LIKE LOWER(?)")
            params.append(f"%{plugin_name.strip()}%")
        if category:
            where.append("LOWER(COALESCE(m.MusicalCategory, '')) LIKE LOWER(?)")
            params.append(f"%{category.strip()}%")
        if style:
            where.append("LOWER(COALESCE(m.MusicalStyle, '')) LIKE LOWER(?)")
            params.append(f"%{style.strip()}%")
        if min_bpm is not None:
            where.append("m.MusicalTempo >= ?")
            params.append(float(min_bpm))
        if max_bpm is not None:
            where.append("m.MusicalTempo <= ?")
            params.append(float(max_bpm))

        for token in query.strip().split():
            like = f"%{token}%"
            searchable = ["COALESCE(m.FileName, '')", "COALESCE(m.url, '')"]
            for opt_col in (
                "MusicalCategory",
                "MusicalStyle",
                "MusicalSubStyle",
                "MusicalCharacter",
                "MusicalInstrument",
                "PlugInName",
                "MediaLibraryName",
                "MediaKeywords",
            ):
                if opt_col.casefold() in existing_cols:
                    searchable.append(f"COALESCE(m.{opt_col}, '')")
            clause = " OR ".join(f"LOWER({expr}) LIKE LOWER(?)" for expr in searchable)
            where.append(f"({clause})")
            params.extend([like] * len(searchable))

        where_sql = " AND ".join(where)
        total = int(cur.execute(f"SELECT COUNT(*) FROM media m WHERE {where_sql}", params).fetchone()[0])

        select_fields = [
            "m.id AS id",
            "m.MediaType AS media_type",
            "m.FileName AS file_name",
            "m.url AS url",
            "v.root AS volume_root",
        ]
        optional_map = {
            "PlugInName": "plugin_name",
            "VST3UniqueID": "vst3_class_id",
            "MusicalCategory": "category",
            "MusicalStyle": "style",
            "MusicalInstrument": "instrument",
            "MusicalCharacter": "character",
            "MusicalTempo": "bpm",
            "MusicalRootKey": "root_key_midi",
            "AudioSampleRate": "sample_rate",
            "AudioChannels": "channels",
            "MediaDuration": "duration_seconds",
            "MediaLibraryName": "library_name",
            "MediaRating": "rating",
        }
        for col, alias in optional_map.items():
            if col.casefold() in existing_cols:
                select_fields.append(f"m.{col} AS {alias}")

        sql = (
            f"SELECT {', '.join(select_fields)} "
            f"FROM media m LEFT JOIN volumes v ON m.volume_id = v.id "
            f"WHERE {where_sql} "
            f"ORDER BY COALESCE(m.FileName, m.url) ASC, m.id ASC "
            f"LIMIT ? OFFSET ?"
        )
        rows = cur.execute(sql, [*params, limit, offset]).fetchall()
        items: list[dict[str, Any]] = []
        for row in rows:
            item: dict[str, Any] = {}
            for key in row.keys():
                val = row[key]
                if val is not None and val != "":
                    item[key] = val
            url = item.get("url")
            if isinstance(url, str):
                item["is_vstsound_archive"] = url.lower().startswith("vstsound://")
            items.append(item)
        return {
            "source": "offline_mediabay_sqlite_cache_readonly",
            "database_path": str(target_db),
            "note": "Read-only local MediaBay cache snapshot (not live F5 MediaBay window; vstsound:// entries require Cubase MediaBay/plugin access).",
            "total_matches": total,
            "offset": offset,
            "limit": limit,
            "next_offset": offset + len(items) if offset + len(items) < total else None,
            "items": items,
        }
    finally:
        conn.close()
