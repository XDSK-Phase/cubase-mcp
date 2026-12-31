"""Lazy Codex-only tool. No background collection or Cubase bridge calls."""
import base64, json, math, struct, tempfile, time
from pathlib import Path
from mcp.types import CallToolResult, TextContent, AudioContent
from . import capture as c

from threading import RLock
from functools import wraps

_pins_lock=RLock()

def _guard(fn):
    @wraps(fn)
    def run(*args, **kw):
        with _pins_lock:
            return fn(*args, **kw)
    return run

pins={}
files={}
_releases={}
@_guard
def clear(uid=None,*,keep_release=False):
    if uid is None:_releases.clear()
    elif not keep_release:_releases.pop(uid,None)
    for k in list(pins):
        if uid is None or uid==k[0]:pins.pop(k,None)
    for p,(owner,stamp) in list(files.items()):
        if uid is None or owner==uid or time.monotonic()-stamp>600:
            try:p.unlink(missing_ok=True);files.pop(p,None)
            except OSError:pass
def shutdown():
    try:
        for s in c.sources():
            if s['owned']:
                try:c.switch(s,False,release_owned=True)
                except OSError:continue  # vanished or handed off; still release other owned taps
    finally:clear()


@_guard
def _reconcile(taps):
    """Prune just this process's obsolete clips. Valid A/B pairs never expire."""
    owners={s["id"]:s for s in taps if s["owned"]}
    invalidated=set()
    for s in taps:
        uid=s["id"]
        if uid in _releases and (not s["owned"] or _releases[uid][0]!=s["generation"]):
            _releases.pop(uid,None)
    for uid in {k[0] for k in pins}|{t[0] for t in files.values()}:
        if uid not in owners:clear(uid,keep_release=True)
    for key in list(pins):
        uid=key[0]
        meta=pins[key][0]
        if any(meta[k]!=owners[uid][k] for k in ("generation","label_version","sample_rate")):
            pins.pop(key)
            invalidated.add(uid)
    return invalidated


@_guard
def _memory(sources):
    """Payload counts only. Never add shared ring bytes to private process commit."""
    return dict(owned_shared_ring_bytes=sum(s.get("ring_bytes",0) for s in sources if s["owned"]),
                owned_unmeasured_rings=sum(1 for s in sources if s["owned"] and "ring_bytes" not in s),
                pinned_pcm_bytes=sum(len(raw) for _,raw in pins.values()),
                pinned_clips=len(pins),tracked_wav_files=len(files))

def reply(meta,clips=(),delivery="audio"):
    if meta.get("pin_committed") and meta.get("status") != "ok":
        meta["retryable"]=False  # the pin has already changed; use ab or supply the other take
    created=[]
    try:
        return _deliver(meta,clips,delivery,created)
    except BaseException:
        for p in created:
            try:
                p.unlink(missing_ok=True)
                files.pop(p,None)
            except OSError:pass
        raise


def measure_window(meta, raw):
    """Analyze a captured interleaved stereo float window before gain matching."""
    from ..cubase_mcp.core import loudness as loud
    rate=round(meta["sample_rate"])
    frames=meta["frames"]
    channels=meta["channels"]
    if rate<1 or frames<1 or len(raw)!=frames*8 or channels not in (1,2):
        raise ValueError("invalid_tap_pcm_format")
    # The tap emits dual mono when the host provides a mono input. Count that
    # input once. Never copy more than one analysis chunk at a time.
    words=memoryview(raw).cast("I")
    if channels==1:
        words=words[::2]
    class Chunks:
        pos=0
        def read(self,n):
            first=self.pos
            self.pos+=n//4
            return words[first:self.pos].tobytes()

    m,s=round(.4*rate),3*rate
    tails={n:0. for n in (m,s) if 0<n<=frames}
    lufs,tp,peak=loud._stream(Chunks(),rate,channels,3,4,frames,end_powers=tails)
    def at_end(n):
        p=tails.get(n)
        return round(-.691+10*math.log10(p/n),2) if p else None
    def db(p):
        return round(20*math.log10(p),2) if p else None
    method=f"{loud._OVERSAMPLE}x_oversampled" if loud._np is not None else "sample_peak_only"
    out=dict(basis="raw_tap_window",native_master_meter=False,
             standard="BS.1770-4",channels=channels,frames=frames,sample_rate=rate,
             integrated_lufs=round(float(lufs),2) if lufs is not None else None,
             momentary_lufs=at_end(m),short_term_lufs=at_end(s),
             sample_peak_dbfs=db(peak),true_peak_dbtp=db(tp) if loud._np is not None else None,
             true_peak_method=method,silent=bool(peak==0))
    if lufs is None:
        out["loudness_unavailable"]=("insufficient_duration" if frames<m else
                                     "digital_silence" if peak==0 else "below_absolute_gate")
    return out

def _deliver(meta,clips,delivery,created):
    result=[]
    for m,raw in clips:
        if delivery=="meter":
            try:
                m["tap_meter"]=measure_window(m,raw)
            except (ValueError,ArithmeticError) as exc:
                m["tap_meter"]={"measurement_unavailable":str(exc)}
                if meta.get("status")=="ok":
                    meta.update(status="measurement_unavailable",reason=str(exc))
            continue
        n=len(raw);sr=round(m["sample_rate"])
        # IEEE float32 carries >0 dBFS samples without clipping. Dual mono for mono inserts.
        head=struct.pack("<4sI8sIHHIIHH4sII4sI",b"RIFF",n+48,b"WAVEfmt ",16,3,2,sr,sr*8,8,32,
                         b"fact",4,n//8,b"data",n)
        if delivery=='file':
            f=tempfile.NamedTemporaryFile(prefix="gpt-listen-",suffix=".wav",delete=False)
            try:
                with f:
                    f.write(head);f.write(raw)
                created.append(Path(f.name))
                with _pins_lock:
                    if m.get("owned") and "generation" in m:
                        live=find(c.sources(),m["id"])
                        if not live["owned"] or live["generation"]!=m["generation"]:
                            raise OSError("source_changed")
                    m['wav']=f.name;files[Path(f.name)]=(m['id'],time.monotonic())
            except BaseException:
                try:Path(f.name).unlink(missing_ok=True)
                except OSError:pass
                raise
        else:
            result.append(AudioContent(type="audio",mimeType="audio/wav",data=base64.b64encode(head+raw).decode("ascii")))
    if delivery == "meter" and meta.get("pair_delivery") == "meter" and meta.get("aligned") is True:
        # Never compare unrelated spans, infer a number for silence, or overwrite
        # the pinned measurements with the projected audition levels.
        comparisons=[]
        for i in range(0,len(clips),2):
            a,b=(m.get("tap_meter",{}) for m,_ in clips[i:i+2])
            def delta(field):
                left,right=a.get(field),b.get(field)
                return None if left is None or right is None else round(right-left,2)
            comparisons.append(dict(pair_index=i//2,integrated_lu=delta("integrated_lufs"),
                                    momentary_end_lu=delta("momentary_lufs"),short_term_end_lu=delta("short_term_lufs"),
                                    sample_peak_db=delta("sample_peak_dbfs"),true_peak_db=delta("true_peak_dbtp")))
        meta["raw_b_minus_a"]=comparisons
    return CallToolResult(content=[TextContent(type="text",text=json.dumps(meta,ensure_ascii=False,separators=(',',':'))),*result],
                          structuredContent=meta)
def find(sources,name):
    ids=[s for s in sources if s["id"]==name or s["source"].casefold()==name.casefold()]
    if len(ids)!=1:raise OSError("ambiguous_source_use_id" if ids else "no_matching_insert")
    return ids[0]
def aligned(a,b):
    if not all(a[k]==b[k] for k in ("id","generation","label_version","sample_rate","frames","channels")):
        return False
    if a.get("project_id") and b.get("project_id"):
        if a["project_id"] != b["project_id"] or a.get("index") != b.get("index"):
            return False
        # A real-time pass can have a slightly different PPQ interpolation.
        # Both buffers independently verified every sample, require exact bounds.
        if len(a["spans"])==len(b["spans"])==1:
            spans=[(m["spans"][0]["from"].get("sample"),m["spans"][0]["to"].get("sample")) for m in (a,b)]
            return None not in spans[0] and spans[0]==spans[1] and spans[0][1]-spans[0][0]==a["frames"]
    return a["spans"]==b["spans"]
def handle(action='status',source='Stereo Out',seconds=None,bars=None,cycle=False,after=None,wait_seconds=0.,
           max_age=3.,pin=None,delivery="audio",whole_after=False,start_ppq=None,end_ppq=None,ppq_source=None,start_seconds=None,end_seconds=None,match_loudness=False,pair_delivery='audio',if_owned=None):
    if match_loudness and not (action=="ab" or (action=="get" and pin and delivery=="pair")):
        return reply(dict(status="match_loudness_requires_pair_or_ab"))
    by_time=start_seconds is not None or end_seconds is not None
    by_ppq=start_ppq is not None or end_ppq is not None or by_time
    if by_time and action!="get":return reply(dict(status="seconds_range_requires_get"))
    if by_ppq and action!="get":
        return reply(dict(status="ppq_requires_get"))
    with _pins_lock:
        taps=c.sources()
        invalidated=_reconcile(taps)
    for p,(_,stamp) in list(files.items()):
        if time.monotonic()-stamp>600:
            try:p.unlink(missing_ok=True);files.pop(p,None)
            except OSError:pass
    if action=='status':
        result=[]
        for t in taps:
            try:result.append(c.info(t))
            except OSError:result.append(dict(t,state="changed"))
        with _pins_lock:
            for t in result:
                if t.get("owned"):
                    t["pinned_ranges"]={k:row[0].get("group_size",1) for k in ("A","B")
                                        if (row:=pins.get((t["id"],k))) is not None
                                        and all(row[0][x]==t[x] for x in ("generation","label_version","sample_rate"))}
        return reply(dict(status="ok",sources=result,memory=_memory(result),
                          setup=None if taps else "Insert Cubase Listen on the desired channel, then enable it.",
                          **({"host_filter":c.last_filter} if c.last_filter else {})))
    uid=None
    saved={}
    try:
        s=find(taps,source)
        uid=s['id']
        if action in ('on','off'):
            with _pins_lock:
                if if_owned is not None:
                    if (action!="off" or not s["owned"] or not if_owned
                            or _releases.get(uid)!=(s["generation"],if_owned)):
                        return reply(dict(status="ownership_changed",id=uid))
                    z=c.switch(s,False,release_owned=True)
                else:
                    z=c.switch(s,action=='on')
                if action=='off' or s['generation']!=z['generation']:clear(uid)
                if action=='on' and z.get("acquired_here") and z.get("release_id"):
                    _releases[uid]=(z["generation"],z["release_id"])
            # The writer already confirmed this operation. A secondary
            # ring read can fail independently. Do not lose the release ID,
            # return the old state or guess a cursor in that case.
            try:detail=c.info(z)
            except OSError as exc:
                detail=dict(z,state="unavailable",switch_confirmed=True,
                            info_confirmed=False,info_error=str(exc))
            return reply(dict(status="ok",**detail))
        if not s["owned"]:return reply(dict(status="off" if not s["enabled"] else "owned_by_another_GPT_session",id=uid))
        if by_ppq and ppq_source is not None and ppq_source!=tuple(s[k] for k in ("id","generation","label_version","sample_rate")):
            return reply(dict(status="source_changed",id=uid))
        if action=="get" and delivery in ("pin","pair") and not pin:
            return reply(dict(status="specify_pin_A_or_B"))
        if action=='ab':
            if uid in invalidated:return reply(dict(status="source_changed",id=uid))
            return _read_pair(s, delivery if delivery in ("file","meter") else pair_delivery, match_loudness)
        if (sum([seconds is not None,bars is not None,cycle])>1 or
            (seconds is not None and (not math.isfinite(seconds) or seconds<=0)) or
            (bars is not None and bars<1) or not math.isfinite(wait_seconds) or wait_seconds<0 or
            (max_age is not None and (max_age<0 or not math.isfinite(max_age)))):
            return reply(dict(status="choose_positive_seconds_or_complete_bars_or_cycle"))
        if by_ppq:
            r=c.snapshot(s,seconds,bars,cycle,max_age,after,whole_after,start_ppq=start_ppq,end_ppq=end_ppq,
                         start_seconds=start_seconds,end_seconds=end_seconds)
        else:
            r=c.snapshot(s,seconds if seconds is not None else 4,bars,cycle,max_age,after,whole_after)
        raw=r.pop("raw",None);m={**s,**r}
        if raw is None:return reply(m)
        # Avoid a NumPy dependency and a large per-call allocation for silence detection.
        m["silent"]=not any(memoryview(raw).cast("f"))
        if m["silent"] and m["foreground_at_read"]=="other_app":
            m["diagnostic_hint"]="Captured PCM is digital silence. Cubase is in the background at read time. Compare callback totals across reads."
        m["format"]="stereo-f32-wav"
        if pin:
            m["pin"]=pin
            _store(s,pin,[(m,raw)])
            saved.update(pin=pin,pinned=1,pin_committed=True,id=uid)
            m.update(saved)
            if delivery=="pin":return reply(m)
            if delivery=="pair":
                return _read_pair(s,pair_delivery,match_loudness,saved)
        return reply(m,[(m,raw)],delivery)
    except OSError as e:return reply(dict(saved,status=str(e),sources=taps,**({"host_filter":c.last_filter} if c.last_filter else {})))
    except MemoryError:
        # No replay or format change on failure. An already pinned take is
        # still available; callers can request file delivery explicitly.
        if action not in ("get","ab"):raise
    # Release transient PCM and the exception traceback before formatting.
    raw=None
    return reply(dict(saved,status="memory_pressure",id=uid,pinned_pcm_bytes=sum(len(x[1]) for x in pins.values()),
                      diagnostic_hint="Try delivery=file to avoid base64, or choose a shorter range. Check pins with status."))

def _key(uid, pin, i):
    return (uid, pin) if i == 0 else (uid, pin, i)


def _store(src, pin, clips, cancel=None):
    """Commit one whole pin. No span from an interrupted phrase replaces A or B."""
    if pin not in ("A", "B") or not clips:
        raise OSError("specify_pin_A_or_B")
    uid = src["id"]
    keys = ("id", "generation", "sample_rate", "label_version")
    items = {}
    for i, (m, raw) in enumerate(clips):
        if any(m.get(k) != src[k] for k in keys) or len(raw) != 8*m["frames"]:
            raise OSError("source_or_format_changed")
        items[_key(uid, pin, i)] = (dict(m, pin=pin, group_size=len(clips)), raw)
    with _pins_lock:
        now = find(c.sources(), uid)
        if not now["owned"] or any(src[k] != now[k] for k in keys):
            raise OSError("source_changed")
        if cancel is not None and cancel.is_set():
            raise OSError("cancelled")
        # Construct first, including all dictionary allocations. A failed
        # allocation must not erase the previous good A/B set.
        global pins
        pins = {k:v for k, v in pins.items() if k[:2] != (uid, pin)} | items


def _group(uid, pin):
    row = pins.get((uid, pin))
    if row is None:
        return []
    return [pins.get(_key(uid, pin, i)) for i in range(row[0].get("group_size", 1))]


def _read_pair(source, delivery, match_loudness, header=None):
    uid = source["id"]
    with _pins_lock:
        left, right = _group(uid, "A"), _group(uid, "B")
        if not left or not right or not all(left+right):
            return reply(dict(header or {}, status="pin_A_and_B_first", id=uid))
        if any(m[k] != source[k] for m, _ in left+right for k in ("generation", "label_version", "sample_rate")):
            clear(uid,keep_release=True)
            return reply(dict(header or {}, status="source_changed", id=uid))
    if len(left) != len(right):
        return reply(dict(header or {}, status="ranges_differ", aligned=False, counts=[len(left),len(right)]))
    pairs = list(zip(left, right))
    return _pairs(pairs, delivery, all(aligned(a[0], b[0]) for a, b in pairs), match_loudness, header)


def _pairs(pairs, delivery, aligned_ok, match_loudness=False, header=None):
    clips = []
    measurements = []
    same = all(a[0]["cursor"] == b[0]["cursor"] for a, b in pairs)
    info = dict(header or {}, status="ok" if aligned_ok else "ranges_differ",
                aligned=aligned_ok, same_capture=same, pair_count=len(pairs), pair_delivery=delivery)
    if match_loudness and not aligned_ok:
        return reply(dict(info, loudness_matched=False))
    for i, ((am, a), (bm, b)) in enumerate(pairs):
        if match_loudness:
            from .matching import match
            try:
                if delivery == "meter":
                    a, b, levels = match(a, b, am["sample_rate"], preview=True)
                else:
                    a, b, levels = match(a, b, am["sample_rate"])
            except ValueError as exc:
                return reply(dict(info, status=str(exc), pair_index=i, loudness_matched=False))
            measurements.append(levels)
        clips.extend(((dict(am, pair_index=i, pin="A"), a), (dict(bm, pair_index=i, pin="B"), b)))
    if match_loudness and delivery == "meter":
        for m in measurements:
            m["projected_output"] = m.pop("output")
            m["match_possible"] = m.pop("matched")
        info.update(loudness_plan=measurements, gain_applied=False, gain_basis="stereo_audition_copies_only")
    elif match_loudness:
        info.update(loudness=measurements, loudness_matched=all(m["matched"] for m in measurements))
    info["clips"] = [m for m, _ in clips]
    return reply(info, clips, delivery)


def pin_phrase(meta, clips, src, pin, delivery, match_loudness, pair_delivery, cancel):
    if meta["status"] != "ok" or not meta.get("restored") or cancel.is_set():
        raise OSError("unconfirmed_pass")
    for m, _ in clips:
        m.update(pin=pin, project_id=meta["project_id"])
    _store(src, pin, clips, cancel)
    meta.update(pin=pin, pinned=len(clips), pin_committed=True)
    if delivery == "pin":
        return reply(meta)
    if delivery == "pair":
        return _read_pair(src, pair_delivery, match_loudness, {k:v for k,v in meta.items() if k!="clips"})
    return reply(meta, clips, delivery)


def compare(pair, delivery, ok):
    return _pairs([pair], delivery, ok)
