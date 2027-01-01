"""Provenance for project-rate WAV copies. Loaded only for a verified rate plan."""
from __future__ import annotations

from collections import OrderedDict
from contextlib import closing
from hashlib import file_digest, sha256
import json
import os
from pathlib import Path
import sqlite3
from stat import S_ISDIR, S_ISREG
from threading import Lock

from ..system_paths import folder as system_folder
from .host16_clip_rate462 import _identity

_LAST = {}
_RECENT = OrderedDict()
_LOCK = Lock()
# Hard cap for incidental entries, independent of the single complete last batch.
_RECENT_LIMIT = 24
_DISK_LIMIT = 512


def _hash(parts):
    return sha256(json.dumps(parts,ensure_ascii=True,separators=(',',':')).encode('ascii')).hexdigest()


def _cache_file():
    # No files or attributes in the project/Audio/source directories. This is
    # not the write journal: a cache miss never authorizes sending a host edit.
    try:
        base=system_folder("LOCALAPPDATA")
        if base and Path(base).is_absolute():
            return Path(base)/"Cubase MCP"/"audio-cache16"/"rate-copies-v1.sqlite3"
    except (OSError,RuntimeError,ValueError):
        pass
    return None


def _read(dbfile, keys):
    rows={}
    if not keys or dbfile is None:
        return rows
    try:
        if not dbfile.is_file() or dbfile.is_symlink():
            return rows
        with closing(sqlite3.connect(dbfile.as_uri()+'?mode=ro',uri=True,timeout=.08)) as db:
            for i in range(0,len(keys),256):
                group=keys[i:i+256]
                placeholders=','.join('?' for _ in group)
                rows.update(db.execute(f"SELECT k, record FROM copies WHERE k IN ({placeholders})",group))
    except (OSError,ValueError,sqlite3.Error):
        pass
    return rows


def _save(dbfile, records):
    if dbfile is None or not records:
        return
    try:
        dbfile.parent.mkdir(parents=True,exist_ok=True)
        if dbfile.is_symlink():
            return
        with closing(sqlite3.connect(dbfile,timeout=.1)) as db, db:
            db.execute("CREATE TABLE IF NOT EXISTS copies(k TEXT PRIMARY KEY, record TEXT NOT NULL)")
            db.executemany("INSERT OR REPLACE INTO copies(k,record) VALUES (?,?)",records.items())
            db.execute("DELETE FROM copies WHERE rowid IN "
                       "(SELECT rowid FROM copies ORDER BY rowid DESC LIMIT -1 OFFSET ?)",
                       (max(_DISK_LIMIT,len(records)),))
    except (OSError,ValueError,sqlite3.Error):
        # File conversion and the complete process-local batch do not depend on disk cache availability.
        pass


def _fingerprint(path, start):
    # Verify actual bytes even when file size, times and ID appear unchanged.
    # Reject substitution while reading. Never trust an Audio filename alone.
    with open(path,'rb') as stream:
        stat=os.fstat(stream.fileno())
        if not S_ISREG(stat.st_mode) or (stat.st_dev,stat.st_ino,stat.st_size)!=(start[0],start[1],start[2]):
            raise ValueError("WAV identity changed before reading.")
        digest=file_digest(stream,'sha256').hexdigest()
    if _identity(path)!=start:
        raise ValueError("WAV identity changed during reading.")
    return _hash([start,digest])


def _output(folder,path,identity):
    # This binding survives client and Cubase restarts. The path is already
    # in the lookup key; also require the very same directory, not a new one
    # created at that path. Folder mtime changes on legitimate Audio additions.
    t=folder.stat(follow_symlinks=False)
    if not S_ISDIR(t.st_mode) or not t.st_ino or folder.is_junction():
        return None
    return _hash([t.st_dev,t.st_ino,getattr(t,"st_birthtime_ns",None),_fingerprint(path,identity)])


def _record(key,input_sig,output_sig,details):
    # Serialize only the result file leaf, never full project/source paths or samples.
    info=dict(details,file=Path(details["file"]).name)
    body=[key,input_sig,output_sig,info]
    return json.dumps([*body,_hash(body)],ensure_ascii=True,separators=(',',':'),allow_nan=False)


def _match(raw,key,signature,folder):
    try:
        k,src,dst,info,check=json.loads(raw)
        if k!=key or src!=signature or check!=_hash([k,src,dst,info]):
            return None
        name=info['file']
        if (not isinstance(name,str) or not name.lower().endswith('.wav') or ':' in name
                or '/' in name or '\\' in name or Path(name).name!=name):
            return None
        path=folder/name
        identity=_identity(path)
        if not dst or path.is_symlink() or _output(folder,path,identity)!=dst:
            return None
        info['file']=str(path)
        return info,identity
    except (KeyError,TypeError,ValueError,OSError,RecursionError):
        return None


class Conversions:
    def __init__(self,folder,rate,names,groups):
        self.folder=folder
        self.db=_cache_file()
        # Host PID and project handle are transient. The plan and final write
        # already validate them independently for the current active project.
        self.keys={i:_hash(['wav_convert/wide/v1',os.path.normcase(folder),
                            rate,os.path.normcase(names[i]),src_rate]) for i,(src_rate,_) in groups.items()}
        with _LOCK:
            self.prior={k:_LAST.get(k) or _RECENT.get(k) for k in self.keys.values()}
        self.prior.update(_read(self.db,[k for k,v in self.prior.items() if not v]))
        self.records={}
        self.checked=[]
        self.fresh=False

    def lookup(self,index,src,before):
        key=self.keys[index]
        self.before=before
        self.signature=_fingerprint(src,before)
        raw=self.prior[key]
        hit=_match(raw,key,self.signature,self.folder) if raw else None
        if hit:
            info,self.dest_identity=hit
            return info
        return None

    def keep(self,index,src,info,reused):
        key=self.keys[index]
        dest=info['file']
        if reused:
            out=self.dest_identity
            self.records[key]=self.prior[key]
        else:
            out=_identity(dest)
            stamp=_output(self.folder,dest,out)
            if stamp:
                self.records[key]=_record(key,self.signature,stamp,info)
                self.fresh=True
        self.checked.extend(((src,self.before),(dest,out)))

    def complete(self):
        global _LAST
        for path,previous in self.checked:
            if _identity(path)!=previous:
                raise ValueError("A source or converted WAV changed while preparing this batch.")
        # Rotate as a unit only after every entry succeeded. Lookups are from
        # an immutable snapshot: misses cannot evict later hits in this request.
        with _LOCK:
            _LAST=self.records
            for key,record in self.records.items():
                _RECENT[key]=record
                _RECENT.move_to_end(key)
                if len(_RECENT)>_RECENT_LIMIT:
                    _RECENT.popitem(last=False)
        if self.fresh:
            _save(self.db,self.records)
