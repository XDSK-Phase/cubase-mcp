"""Read projection on current Cubase 16 inventory and exact single-event detail. No mailbox calls."""
import math


def targets(clips, project, ids):
    """Order full current-project IDs before geometry paging. No label/selection fallback."""
    if not isinstance(ids,(list,tuple)) or not ids or not all(isinstance(x,str) and x.strip() for x in ids):
        raise ValueError("event_ids needs one or more full clip IDs from arrangement_read.")
    requested=list(dict.fromkeys(ids))
    by_id={}
    pending=set(requested)
    for kind,n in clips:
        key=f"{project.id}.{n['event_ref']}"
        if key in pending:
            if key in by_id:
                raise ValueError("A requested clip ID is not unique in the current inventory.")
            by_id[key]=(kind,n)
    return [by_id[k] for k in requested if k in by_id],[k for k in requested if k not in by_id]


def fields(columns):
    if columns is None:
        return None
    if not isinstance(columns,(list,tuple)) or not columns or not all(isinstance(x,str) and x.strip() for x in columns):
        raise ValueError("columns needs field names, for example ['source_clip','project_start_seconds','source_offset_seconds'].")
    return list(dict.fromkeys(["id",*(s.strip() for s in columns)]))


def _row(row,keys):
    # Raw source units are deliberately independent of the project's sample rate and stretch.
    raw=row.get("native_geometry_raw") or {}
    unit=row.get("native_length_offset_unit")
    frames=raw.get("offset") if unit=="source_frames" else None
    rate=row.get("source_sample_rate")
    derived={"native_offset_raw":raw.get("offset"),"native_length_raw":raw.get("length"),
             "source_offset_frames":frames}
    if (type(frames) in (float,int) and math.isfinite(frames)
            and type(rate) in (float,int) and math.isfinite(rate) and rate>0):
        derived["source_offset_seconds"]=frames/rate
    out={}
    for key in keys:
        val=row
        for item in key.split("."):
            if not isinstance(val,dict) or item not in val:
                val=derived.get(key)
                break
            val=val[item]
        out[key]=val
    for k in ("timing_issue","details_issue","details_reason","source_files_issue","error"):
        if row.get(k):
            out[k]=row[k]
    if row.get("timing_status") not in (None,"verified"):
        out["timing_status"]=row["timing_status"]
    if "source_clip" in keys and "clip_identity_verified" in row:
        out["clip_identity_verified"]=row["clip_identity_verified"]
    if any(k in keys for k in ("native_offset_raw","native_length_raw")):
        out["native_length_offset_unit"]=unit
    if "source_path" in keys or "source_files" in keys:
        if "source_files_status" in row:
            out["source_files_status"]=row["source_files_status"]
    return out


def project_page(page,keys):
    if keys is None or not isinstance(page,dict) or not isinstance(page.get("items"),list):
        return page
    projected=[_row(row,keys) for row in page["items"]]
    out=dict(page,items=projected,columns=keys)
    if projected:
        absent=[k for k in keys if all(r.get(k) is None for r in projected)]
        if absent:out["columns_without_values"]=absent
        if "source_path" in absent or "source_files" in absent:
            out["source_hint"]="This inventory provides source_clip, not a WAV path. Use audio_event_read(event=<id>, columns=['source_path']) on one representative per verified clip."
            by_clip={}
            for original in page["items"]:
                clip=original.get("source_clip")
                if (original.get("kind")=="audio_event" and original.get("clip_identity_verified") is True
                        and isinstance(clip,str) and clip not in ("","0") and original.get("id")):
                    by_clip.setdefault(clip,[]).append(original["id"])
            if by_clip:
                out["source_groups"]=[dict(source_clip=clip,representative_id=ids[0],event_ids=ids)
                                      for clip,ids in by_clip.items()]
    if "source_offset_seconds" in keys:
        out["source_offset_seconds_basis"]="native offset in source_frames / source_sample_rate"
    return out


def project_detail(row,keys):
    if (keys is None or not isinstance(row,dict) or row.get("error") or not row.get("id")
            or row.get("result_unknown") or row.get("busy") or row.get("receipt_pending")
            or row.get("status") in ("incomplete","failed","partial","unknown")):
        return row
    return _row(row,keys)
