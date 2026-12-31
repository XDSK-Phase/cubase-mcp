"""Opt-in one-shot playback. The audio clock, never a command timestamp, selects PCM."""
import math
import time
from contextlib import contextmanager
from threading import Event
from concurrent.futures import ThreadPoolExecutor

from ..cubase_mcp.core import batch_scope
from ..cubase_mcp.core.host import active_project
from ..cubase_mcp.core.host16_reads import ReadChainOnly
from ..cubase_mcp.adapters.transport_ops import _read_scoped_transport_snapshot, set_transport_seconds
from . import capture as c
from . import listen

def ms(start):
    return round((time.monotonic()-start)*1000, 3)

class Interrupted(Exception):
    pass

@contextmanager
def measured(row, name):
    t = time.monotonic()
    with batch_scope.timing_capture() as timer:
        try:
            yield
        finally:
            detail = timer.summary()
            row[name] = dict(wall_ms=ms(t), **{k:detail[k] for k in
                ('exchanges','round_trip_ms','native_ms','native_measured','max_handler_ms')})

def position(x):
    if type(x) in (float, int):
        return {'project_seconds': x}
    if x is None or isinstance(x, bool):
        raise ValueError("Give both start and end, e.g. '59:2' to '63:4', or seconds.")
    return x

def intervals(studio, session, project, sr, start, end, ranges, start_ppq, end_ppq):
    if start_ppq is not None or end_ppq is not None:
        if (start is not None or end is not None or ranges is not None
                or not all(type(v) in (float,int) and math.isfinite(v) for v in (start_ppq,end_ppq))):
            raise ValueError("Use one start/end pair, ranges, or both start_ppq and end_ppq.")
        start, end = ({'project_tick': q*480} for q in (start_ppq,end_ppq))
    if ranges is not None:
        if start is not None or end is not None or not ranges:
            raise ValueError("Give either a nonempty ranges list or one pair of endpoints.")
    else:
        ranges = [dict(start=start,end=end)]
    coords = []
    for i,pair in enumerate(ranges):
        keys = set(pair) if isinstance(pair,dict) else set()
        if keys == {"start","end"}:
            coords.extend(position(pair[k]) for k in ("start","end"))
            continue
        if keys in ({"start_ppq","end_ppq"},{"start_seconds","end_seconds"}):
            ppq = "start_ppq" in pair
            values = ((pair['start_ppq'],pair['end_ppq']) if ppq else (pair['start_seconds'],pair['end_seconds']))
            if all(type(value) in (float,int) and math.isfinite(value) for value in values):
                coords.extend({"project_tick":value*480} if ppq else position(value) for value in values)
                continue
        raise ValueError(f"ranges[{i}]: use start/end or a numeric start_seconds/end_seconds or start_ppq/end_ppq pair.")
    values = studio._positions_seconds(session, project, coords, None)
    if len(values)!=len(coords) or not all(math.isfinite(t) for t in values):
        raise ValueError("Cubase did not map all requested endpoints.")
    frames = [math.floor(t*sr+.5+1e-9) for t in values]
    work = [(a,b,i) for i,(a,b) in enumerate(zip(frames[::2],frames[1::2]))]
    if any(a>=b for a,b,_ in work):
        raise ValueError('Each phrase must end at least one sample after its start.')
    groups = []
    for a,b,i in sorted(work):
        if not groups or a > groups[-1][1]:
            groups.append([a,b,[]])
        groups[-1][1] = max(groups[-1][1],b)
        groups[-1][2].append((a,b,i))
    return groups

class Buffer:
    """Bounded ring reads with an overlapping witness block at every segment joint."""
    def __init__(self, src, cursor, item):
        self.src, self.cursor = src, cursor
        self.a, self.b, self.index = item
        self.pos, self.parts, self.meta = self.a, [], None

    def collect(self, h):
        if self.pos == self.b or h['end_sample'] <= self.pos:
            return
        end = min(self.b,h['end_sample'])
        # Allow ample space both for ring publication and very small ASIO blocks.
        if end < self.b and end-self.pos < min(h['capacity_frames']//2, c.SLOTS//2):
            return
        sr = self.src['sample_rate']
        start = self.pos - int(self.meta is not None)
        part = c.snapshot(self.src,None,None,False,None,self.cursor,True,
                          start_seconds=start/sr, end_seconds=end/sr)
        if part['status']!='ok':
            raise Interrupted(part['status'])
        raw = part.pop('raw')
        if (part['frames']!=end-start or len(raw)!=8*(end-start)
                or part['spans'][0]['from']['sample']!=start or part['spans'][0]['to']['sample']!=end):
            raise Interrupted('range_mismatch')
        if self.meta is not None:
            old = self.meta
            # Touch the exact same sample in the same published block. Each
            # snapshot already checked every edge inside its own interval.
            if (old['end_block']!=part['start_block'] or self.parts[-1][-8:]!=raw[:8]
                    or old['channels']!=part['channels']):
                raise Interrupted('frame_gap')
            raw = raw[8:]
            part['spans'][0]['from'] = old['spans'][0]['from']
            part['start_block'] = old['start_block']
            part['continuous_clock'] &= old['continuous_clock']
            part['prefetch'] |= old['prefetch']
        self.parts.append(raw)
        self.meta, self.pos = part, end

    def finish(self):
        if self.pos!=self.b or not self.meta:
            raise Interrupted('missing_end')
        sr = self.src['sample_rate']
        data = b''.join(self.parts)
        self.parts.clear()
        meta = dict(self.src, **self.meta)
        meta.update(index=self.index, frames=self.b-self.a,duration_s=round((self.b-self.a)/sr,7),
                    range_seconds=dict(start_seconds=self.a/sr,end_seconds=self.b/sr,unit='project_seconds'),
                    silent=not any(memoryview(data).cast('f')),format='stereo-f32-wav')
        return meta,data

class Ticket:
    """Windows x64, one pass. The D97 UI bridge owns the actual command.
    Each side publishes its body before a single aligned 32-bit signal/state.
    This page contains no audio, project object, callback or command payload.
    """
    terminal = {4:'begin_rejected',5:'source_or_clock_changed',6:'operator_or_project_changed',
                7:'unavailable',8:'abandoned',9:'stop_unconfirmed',10:'host_detached',11:'outcome_unknown',
                12:'no_audio_evidence_stop_not_sent'}

    def __init__(self, project, src, armed, state, located, target, began, first_wanted=0):
        import mmap, os, secrets, struct
        from threading import Lock
        self.lock=Lock()
        self.page = None
        self.pid, self.began = project.pid, began
        self.clock0 = c.now()
        self.zero_ms = (time.monotonic()-began)*1000
        key = secrets.token_hex(16)
        self.wire = 'transport_phrase_begin:'+project.wire+':ticket='+key
        spec = struct.pack('<6IQQ4dq40s',0x37395043,1,self.pid,os.getpid(),src['generation'],0,
                           src['label_version'],armed['serial'],src['sample_rate'],located,
                           state['left_seconds'],state['right_seconds'],target,src['id'].encode('ascii'))
        page = mmap.mmap(-1,256,tagname='Local\\CubasePhrase-'+key)
        try:
            if any(page[:]):
                raise Interrupted('phrase_ticket_collision')
            page[:120] = spec
            struct.pack_into("<q",page,248,first_wanted)  # optional D112 start of requested audio
            self.page = page
        except BaseException:
            page.close()
            raise

    def word(self, offset):
        return int.from_bytes(self.page[offset:offset+4],'little')

    def signal(self, code, head=None):
        import struct
        with self.lock:
            # Withdrawal wins over a late notification from the reader.
            if code!=2 and self.word(120):
                return
            if head is not None:
                struct.pack_into('<IQ',self.page,164,head['epoch'],head['serial'])
            struct.pack_into('<I',self.page,120,code)
        # A wake-up only. The existing periodic tick also checks pending pages.
        try:
            from ..cubase_mcp.core.mailbox import EVENTS
            pair = EVENTS.pair(self.pid)
            if pair:
                EVENTS.signal(pair)
        except Exception:
            pass

    def match_play(self, reply):
        request_id=int.from_bytes(self.page[128:136],'little')
        if not request_id or request_id!=reply.get('id') or self.word(124)==0:
            raise Interrupted('play_ticket_mismatch_no_replay')

    def close(self,row):
        import struct
        try:
            if self.word(124)<3:
                self.signal(2)
            # Preserve what the bridge actually reported even when the primary
            # reply was lost or the audio reader failed. Never imply confirmation.
            status = self.word(124)
            request_id,_,stamp,serial,epoch = struct.unpack_from('<QdqQI',self.page,128)
            observed=self.terminal.get(status,{0:'not_armed',1:'withdraw_requested',
                                   2:'dispatch_pending',3:'submitted'}.get(status,'unknown'))
            row['native_stop'] = dict(state=observed,plan_request_id=str(request_id) if request_id else None,
                play_reply_matched=bool(request_id and row.get('play_request_id')==str(request_id)),
                stop_confirmed=bool(row.get('stopped')))
            if status>=3:
                # D109 native page tail, valid only after terminal publication.
                # All-zero tail on older bridges. Do not read a pending writer.
                first,first_qpc,observed,end,bits,detail,initial=struct.unpack_from('<qqQqIId',self.page,200)
                if bits&1:
                    row['native_stop'].update(first_sample=first,first_qpc=first_qpc,
                        observed_block=observed,observed_end_sample=end,
                        early_audio=bool(bits&4),early_prefetch=bool(bits&2),
                        crossed_start=bool(bits&8),cursor_witness=bool(bits&16),
                        late_preroll=bool(bits&32),first_block_prefetch=bool(bits&2))
                    if bits&16:
                        row['native_stop']['initial_cursor_seconds']=initial
                if detail:
                    row['native_stop']['detail']={1:'owner_changed',2:'tap_discontinuous_or_source_changed',
                        3:'start_not_covered',4:'audio_predates_request',5:'initial_transport_unavailable_or_recording',
                        6:'initial_play_not_observed',7:'initial_cursor_moved',
                        8:'missing_start_witness',9:'operator_moved_back'}.get(detail,'unknown')
            if status in (3,9,11) and stamp>=self.clock0:
                flags=self.word(184)
                row['native_stop'].update(serial=serial,epoch=epoch,early_audio=bool(flags&1),
                    early_prefetch=bool(flags&2),dispatch_ms=round(self.zero_ms+(stamp-self.clock0)*1000/c.freq.value,3))
        finally:
            self.page.close()

    def receipt(self, row, reason):
        import struct
        if not self.word(120):
            if reason not in ('audio_timeout','cancelled','missing_end','frame_gap') and reason is not None:
                raise Interrupted('external_transport_change_or_missing_witness')
            if not reason:
                raise Interrupted('missing_audio_witness')
            self.signal(3)
        deadline = time.monotonic()+1.5
        while self.word(124)<3:
            if time.monotonic()>=deadline:
                raise Interrupted('stop_outcome_unknown_no_replay')
            time.sleep(.004)
        status = self.word(124)
        row['stop_ticket_status'] = self.terminal.get(status,'submitted' if status==3 else 'unknown')
        play_id,pos,stamp,serial,epoch = struct.unpack_from('<QdqQI',self.page,128)
        if not play_id or str(play_id)!=row.get('play_request_id'):
            raise Interrupted('play_ticket_mismatch_no_replay')
        if status!=3 or not math.isfinite(pos) or stamp<self.clock0:
            raise Interrupted('conditional_stop_'+row['stop_ticket_status'])
        if self.word(120)==1:
            witness_epoch,witness_serial = struct.unpack_from('<IQ',self.page,164)
            if witness_epoch!=epoch or serial<witness_serial:
                raise Interrupted('stop_clock_mismatch')
        row['stop_dispatch_ms'] = round(self.zero_ms+(stamp-self.clock0)*1000/c.freq.value,3)
        start = struct.unpack_from('<q',self.page,192)[0]
        if self.clock0<=start<=stamp:
            row['native_play_dispatch_ms']=round(self.zero_ms+(start-self.clock0)*1000/c.freq.value,3)
        if 'audio_ready_ms' in row:
            row['audio_ready_to_stop_dispatch_ms'] = round(row['stop_dispatch_ms']-row['audio_ready_ms'],3)
        row['stop_trigger'] = 'audio_witness' if self.word(120)==1 else 'cleanup'
        return pos,serial,epoch

def confirm_ticket(s,project,original,located,src,row,ticket,reason):
    sr = src['sample_rate']
    with measured(row,'stop'):
        pos,serial,epoch = ticket.receipt(row,reason)
        deadline = time.monotonic()+1.5
        while True:
            state = snapshot(s,project)
            if state['recording'] or signature(state)!=signature(original):
                raise Interrupted('transport_changed')
            if not state['playing']:
                break
            if time.monotonic()>=deadline:
                raise Interrupted('stop_unconfirmed_no_replay')
            time.sleep(.012)
    row['stopped']=True
    row['stop_confirmed_ms']=ms(ticket.began)
    landed=state['position_seconds']
    if abs(landed-located)>1.1/sr and not pos-.1<=landed<=pos+.5:
        raise Interrupted('cursor_changed')
    if serial:
        waiting = False
        until = time.monotonic()+.15
        while True:
            head=c.latest(src)
            if (head.get('status')!='ok' or head.get('serial',0)<serial or head.get('epoch')!=epoch
                    or head.get('state') not in ('playing','stopped')):
                raise Interrupted('capture_ownership_changed')
            if head['state']=='stopped':
                break
            # The audio callback can trail the native stopped flag.
            if time.monotonic()>=until:
                raise Interrupted('tap_stop_not_observed')
            waiting=True
            time.sleep(.008)
        if waiting:
            state=snapshot(s,project)
            check_idle(state,original,landed,sr)
    return state



def watch(src, armed, buffers, start, timeout, cancel, done, ready, row, ticket=None):
    """Run independently from the mailbox. No host calls, even during slow acknowledgements."""
    last = armed['serial']
    previous = None
    until = start+timeout
    ready.set()
    while not done.is_set():
        head = c.latest(src)
        if head['status'] not in ('ok','no_audio'):
            raise Interrupted(head['status'])
        if head.get('serial',0)>last:
            if not previous:
                row['first_new_audio_ms'] = ms(start)
                row['epoch'] = head['epoch']
            elif head['epoch'] != previous['epoch']:
                raise Interrupted('processing_restart')
            elif head['end_sample'] <= previous['end_sample']:
                raise Interrupted('seek_or_cycle')
            last, previous = head['serial'],head
            if not head['deferred_frames']:
                for item in buffers:
                    item.collect(head)
                if all(item.pos==item.b for item in buffers):
                    row['audio_ready_ms'] = ms(start)
                    if ticket and not done.is_set():
                        ticket.signal(1,head)
                    row['tail_frames_at_capture'] = head['end_sample']-max(x.b for x in buffers)
                    return
        if cancel.is_set() or time.monotonic()>=until:
            if ticket and not done.is_set():
                ticket.signal(3)
            raise Interrupted('cancelled' if cancel.is_set() else 'audio_timeout')
        if previous and head.get('state')=='stopped':
            raise Interrupted('transport_stopped')
        done.wait(.012)
    raise Interrupted('not_submitted')

class _Phrase16:
    """The same explicit tap and 15 phrase runner on a project-bound 16 transport."""
    def __init__(self, studio, only, real, src, meta):
        from ..cubase_mcp.core.host16_ladder import TRANSPORT
        from ..cubase_mcp.core.host16_session import Mailbox16, Session16, Turn
        if only.status.get("pid") != src["host_pid"]:
            raise Interrupted("source_host_changed")
        if TRANSPORT not in only.enabled:
            self.unavailable(meta, only.why_off(TRANSPORT))
        # Reuse this mailbox session for the census. Later sessions share the
        # turn (same project, uncertain-write latch), never a cached transport.
        turn = Turn("audio_listen(phrase)")
        self.first = Session16(real, only, turn)
        self.mailbox = Mailbox16(studio.mailbox, only, turn)
        self._convert = studio._positions_seconds

    def _positions_seconds(self, s, project, positions, grid):
        # 16 maps tick coordinates on the meter/tempo pair of this session.
        # Give the 15 positional parser that same grid for bar/beat input.
        # Pure seconds need no map. Do not carry it into any playback pass.
        from ..cubase_mcp.core.music import Position
        from ..cubase_mcp.musical_notation import parse_position
        if grid is None and any(isinstance(parse_position(x,allow_seconds=True), Position) for x in positions):
            grid, _, why = s.time_base()
            if grid is None:
                raise Interrupted(why.get("bbt") or "meter_unavailable")
        return self._convert(s,project,positions,grid)

    @staticmethod
    def unavailable(meta, why):
        meta.update(unavailable_on_build=why, alternative=(
            "Use audio_listen action=get on this tap during manual playback. It does not operate the transport."))
        raise Interrupted("not_available_on_build")

    @staticmethod
    def check_route(session, meta, cycle):
        # project16 advertises all translated names. Check what the actual
        # bridge serves before any cursor or cycle change, including W5.
        from ..cubase_mcp.core.host16_p7 import capability
        table = session.ladder.table()
        if table.refused(5):
            _Phrase16.unavailable(meta, table.refused(5))
        required = ("transport_phrase_begin", "set_transport_playback") + (("set_transport_cycle",) if cycle else ())
        for op in required:
            # available_now=False is normal on cold start. An explicit
            # refusal, unlike a missing current grant, cannot be raised.
            for key, why in (("operation_levels","refused"),("refused_operations","reason")):
                for row in table.raw.get(key) or ():
                    if isinstance(row,dict) and row.get("operation") == op and row.get(why):
                        _Phrase16.unavailable(meta, row[why])
            if op != "set_transport_cycle" and table.level_for(op) != 5:
                _Phrase16.unavailable(meta, op + " is absent from the transport stage")
        if cycle and not capability(table, "absolute_cycle"):
            _Phrase16.unavailable(meta, "set_transport_cycle is not available on this bridge")

    @staticmethod
    def snapshot(s, project):
        from ..cubase_mcp.core.host16_ladder import observed_transport16
        return observed_transport16(s, project, Interrupted)

    @staticmethod
    def before_origin():
        from ..cubase_mcp.core import cooperation
        turn = cooperation.current()
        if not (turn and turn.watch and turn.transport_origin and cooperation.GUARD_OWN_TRANSPORT):
            return None
        if turn.stopped_sample:
            return turn.stopped_sample
        if turn.cursor_exact and turn.cursor_pre is not None:
            return turn.project_id, turn.cursor_pre, turn.cursor_id
        return None

    @staticmethod
    def origin(s, project, prior, meta):
        if prior is None:
            return _Phrase16.snapshot(s,project)
        from ..cubase_mcp.core import cooperation
        turn = cooperation.current()
        if prior[0] and prior[0] != project.id:
            turn.changed_project()
            raise Interrupted("transport_project_changed")
        # The existing scoped read passes through Turn.transport_seen. Late
        # replies cannot promote themselves to a Play, Record or cursor jump.
        floor = max(turn.cursor_id, prior[2])
        original = _Phrase16.snapshot(s,project)
        if turn.cursor_id <= floor:
            raise Interrupted("transport_observation_unavailable")
        if original["recording"] or original["playing"]:
            # No phrase command has run. A previously observed stopped
            # timeline is now running. Preserve any stronger handover.
            reason = "recording_started_during_batch" if original["recording"] else "playback_changed_during_batch"
            turn.takeover = turn.takeover or reason
            turn.refresh = True
            meta["transport_handoff"] = turn.takeover
        elif abs(prior[1]-original["position_seconds"]) > cooperation.STOPPED_JUMP_SECONDS:
            turn.takeover = turn.takeover or "playhead_moved_while_stopped"
            turn.refresh = True
            raise Interrupted("transport_taken_over")
        return original

    def remember_return(self, original, sr):
        # A scoped stop and the final position (including a cycle resume)
        # already succeeded. Do not forget this fresh frame just because
        # the preceding tool moved the cursor itself.
        from ..cubase_mcp.core import cooperation
        turn = cooperation.current()
        floor = getattr(self, "restore_floor", None)
        if (turn and turn.watch and turn.transport_origin and not turn.takeover
                and floor is not None and turn.cursor_id > floor and turn.cursor_exact
                and turn.cursor_stopped and turn.cursor is not None
                and abs(turn.cursor-original["position_seconds"]) <= 1.1/sr):
            turn.cursor_trusted = True
            turn.stopped_sample = None  # this newer verified return supersedes an earlier Stop

    @staticmethod
    def retain():
        from ..cubase_mcp.core import cooperation
        turn = cooperation.current()
        if turn and turn.takeover:
            raise Interrupted("transport_taken_over")

    @staticmethod
    def ready(s):
        _Phrase16.retain()
        s.turn.check_write()
        s.ladder.ensure(5, _just_read=s.ladder.table())

    @staticmethod
    def play(s, project, ticket, row):
        # Single-use ticket. Do not re-enter level acquisition with this
        # wire after dispatch, even on a late or contradictory refusal.
        from ..cubase_mcp.core.host16_ladder import _check_scope
        if ticket is None:
            raise Interrupted("transport_phrase_ticket_required")
        _Phrase16.retain()
        s.turn.check_write()
        try:
            reply = s.ladder.send(ticket.wire, writes=True, checkpoint=_Phrase16.retain, allow_raise=False)
        except Exception as exc:
            if getattr(exc,"request_id",None):
                row["play_attempt_id"] = str(exc.request_id)
            raise
        if isinstance(reply,dict) and type(reply.get("id")) is int:
            row["play_request_id"] = str(reply["id"])
        _check_scope(project,reply,sent=True,project=True)
        if (not isinstance(reply,dict) or reply.get("submitted") is not True
                or reply.get("phrase_armed") is not True or reply.get("state_available") is not True
                or reply.get("phrase_page_id") != reply.get("id") or reply.get("recovered_from_archive")
                or reply.get("result_unknown") or reply.get("recording") is not False):
            if isinstance(reply,dict) and (reply.get("submitted") is True or reply.get("result_unknown")):
                _unsettled(row, "play", row.get("play_request_id"))
            elif (isinstance(reply,dict) and reply.get("submitted") is False
                  and reply.get("accepted") is False and reply.get("project_touched") is False
                  and reply.get("error") == "phrase_play_not_confirmed_no_replay"):
                row.update(play_submitted=False, play_refusal=reply.get("why"))
            raise Interrupted((reply.get("error") if isinstance(reply,dict) else None)
                              or "play_ticket_unconfirmed_no_replay")
        return reply

    @staticmethod
    def flip(s, project, expected, sr):
        from ..cubase_mcp.core import host16_p7
        if s.project.id != project.id or s.project.build_id != project.build_id:
            raise Interrupted("transport_project_changed")
        s.turn.check_write()
        # P7 reads its own fresh sample. Check that very sample at publication,
        # so an operator's toggle cannot be inverted by a later blind toggle.
        def before_send():
            check_idle(s.ladder.transport, expected, expected["position_seconds"], sr)
        result = host16_p7.cycle(s, checkpoint=before_send, phrase_idle=True)
        if result.get("status") == "applied":
            reply = result["receipt"]
            if reply.get("recovered_from_archive") or reply.get("result_unknown"):
                raise Interrupted("cycle_outcome_unknown_no_replay")
            # The receipt's own before-frame can differ from the earlier
            # client observation. Do not claim a later cursor as our own.
            check_idle(reply["before"], expected, expected["position_seconds"], sr)
            check_idle(reply["after"], dict(expected,cycle_enabled=not expected["cycle_enabled"]),
                       expected["position_seconds"], sr)
        return result


def _on16(s):
    return hasattr(type(s), "bound_project16")


def snapshot(session,project):
    if _on16(session):
        return _Phrase16.snapshot(session,project)
    return _read_scoped_transport_snapshot(session,project,require_flag='cycle_enabled')[0]

def signature(s):
    return (s['cycle_enabled'],s.get('left_seconds'),s.get('right_seconds'))

def check_idle(now, initial, seconds, sr):
    if now['playing'] or now['recording'] or signature(now)!=signature(initial) or abs(now['position_seconds']-seconds)>1.1/sr:
        raise Interrupted('transport_changed')

def _unsettled(row, stage, request_id=None):
    # Only a specific uncertain transport write. A read or a lost audio
    # block is not evidence that a write failed. Stop has no mailbox ID.
    row.update(result_unknown=True, unknown_stage=stage, automatic_retry_allowed=False)
    if request_id is not None:
        row["unknown_request_id"] = str(request_id)


def _failed_pass(meta, last):
    if last or "cycle_restored" in meta:
        meta["retryable"] = False  # no replay; by itself, no hold on other edits
    native = last.get("native_stop", {})
    states = (last.get("stop_ticket_status"), native.get("state"))
    stamp = native.get("dispatch_ms")
    if last.get("result_unknown"):
        _unsettled(meta, last["unknown_stage"], last.get("unknown_request_id"))
    elif ("outcome_unknown" in states
          or ("stop_unconfirmed" in states and type(stamp) in (int,float) and math.isfinite(stamp))
          or last.get("cleanup") in ("stop_outcome_unknown_no_replay", "stop_unconfirmed_no_replay")):
        # Status 9 alone can mean command_not_enabled_now before dispatch.
        _unsettled(meta, "conditional_stop")
    # Respect a takeover even when a later stopped cursor looks identical.
    # It affects only this batch's transport actions, never unrelated edits.
    if (any(state in ("operator_or_project_changed", "stop_unconfirmed",
                     "no_audio_evidence_stop_not_sent","source_or_clock_changed") for state in states)
            or last.get("play_refusal") in ("phrase_transport_state_changed","phrase_gate_refused")
            or any(cause in ("transport_changed", "cursor_changed", "transport_taken_over")
                   for cause in (meta.get("reason"), last.get("cleanup")))):
        meta["transport_handoff"] = "transport_precondition_changed"
        from ..cubase_mcp.core import cooperation
        turn = cooperation.current()
        if turn is not None:
            turn.takeover = turn.takeover or meta["transport_handoff"]
            turn.refresh = True


def seek(session,project,seconds,row,name,stopped_at):
    # The native command repeats this check at the actual position write.
    guard = {'stopped_at':stopped_at} if getattr(project,'supports',lambda _:False)('set_transport_playback') else {}
    if _on16(session):
        if not guard:
            raise Interrupted('guarded_positions_required')
        guard['checkpoint'] = _Phrase16.retain
    r = set_transport_seconds(session,project,'set_position',seconds=seconds,**guard)
    row[name+'_request_id'] = r.get('request_id')
    if r.get("result_unknown") or r.get("outcome") == "unknown":
        _unsettled(row, name, r.get("unknown_request_id", r.get("request_id")))
    if r['status'] not in ('applied','unchanged'):
        raise Interrupted(f"{name}_{r['status']}: {r.get('error')}")
    return r['after']

def command(session,project,name,row,ticket=None):
    # A single dispatch. A native pending transition is followed only by reads.
    if _on16(session):
        r = _Phrase16.play(session,project,ticket,row)
    else:
        r = session.call(ticket.wire if ticket else 'transport_'+name,writes=True)
    row[name+'_request_id'] = str(r['id'])
    if (r.get('ok') is not True or type(r.get('id')) is not int or r['id']<=0
            or r.get('build_id') not in (None,project.build_id) or r.get('recording') is True
            or r.get('pid')!=project.pid or r.get('thread')!=project.thread or r.get('same_project') is not True
            or r.get('accepted') is not True):
        raise Interrupted(r.get('error') or (name+'_unconfirmed'))
    if ticket:
        ticket.match_play(r)
    row[name+'_completed_on_dispatch'] = r.get('completed') is True

def restore(studio,project,original,located,began,dispatch,src,armed,row,reason,ticket=None):
    """No speculative transport toggles. An operator's seek/stop wins."""
    sr = src['sample_rate']
    with measured(row,'finish'), studio.mailbox.session() as s:
        guarded = ticket is not None and dispatch=='accepted'
        if guarded:
            if isinstance(studio,_Phrase16):
                from ..cubase_mcp.core import cooperation
                studio.restore_floor = getattr(cooperation.current(),"cursor_id",None)
            state = confirm_ticket(s,project,original,located,src,row,ticket,reason)
        else:
            checking = time.monotonic()
            state = snapshot(s,project)
            row['stop_check_ms'] = ms(checking)
        if state['recording'] or signature(state)!=signature(original):
            raise Interrupted('transport_changed')
        if dispatch == 'unknown':
            if row.get('play_submitted') is False:
                raise Interrupted('play_refused_position_left_as_observed')
            raise Interrupted('play_outcome_unknown_no_replay')
        if dispatch == 'accepted' and not guarded:
            # On cancel just after dispatch Cubase may still be starting.
            if not state['playing'] and not row.get('first_new_audio_ms'):
                while time.monotonic()-began<1 and not state['playing']:
                    if state['recording'] or abs(state['position_seconds']-located)>1.1/sr:
                        raise Interrupted('transport_changed')
                    time.sleep(.03)
                    state = snapshot(s,project)
            if reason in ('seek_or_cycle','seek_or_gap','cycle_changed','cycle_boundary','transport_stopped',
                          'processing_restart','source_changed','capture_unavailable','off','owned_by_another_GPT_session'):
                raise Interrupted('external_transport_change')
            if not state['playing'] or state['recording'] or signature(state)!=signature(original):
                raise Interrupted('transport_changed')
            # Protect an intervening manual seek. This guard is independent of sample selection.
            head = c.latest(src)
            if (head['status'] not in ('ok','no_audio')
                    or ('epoch' in row and (head.get('epoch')!=row['epoch'] or head.get('state')=='stopped'))):
                raise Interrupted('capture_ownership_changed')
            now = time.monotonic()
            pos = state['position_seconds']
            if pos < located-1.1/sr or pos>located+(now-began)+.5:
                raise Interrupted('cursor_changed')
            if head['status']=='ok' and head['serial']>armed['serial'] and head.get('state')=='playing':
                # Allow ASIO prefetch and the age of either observation.
                allowance = max(.5,4*head['n']/sr)+head['age_s']+row.get('stop_check_ms',0)/1000
                if abs(pos-head['end_seconds'])>allowance:
                    raise Interrupted('cursor_changed')
            row['stop_dispatch_ms'] = ms(began)
            with measured(row,'stop'):
                command(s,project,'stop',row)
                limit = time.monotonic()+1.5
                while True:
                    state = snapshot(s,project)
                    if state['recording'] or signature(state)!=signature(original):
                        raise Interrupted('transport_changed')
                    if not state['playing']:
                        break
                    if time.monotonic()>limit:
                        raise Interrupted('stop_unconfirmed_no_replay')
                    time.sleep(.025)
            row['stopped'] = True
            # Return-to-start-on-stop is a Cubase preference. Accept either
            # natural stop position but never chase a newly moved cursor.
            landed = state['position_seconds']
            if (abs(landed-located)>1.1/sr and
                    not pos-.1<=landed<=pos+row['stop']['wall_ms']/1000+.5):
                raise Interrupted('cursor_changed')
        elif not guarded:
            check_idle(state,original,located,sr)
        # A matching audio witness + same transport and confirmed stop prove
        # the clip before we attempt the independent UI position restoration.
        if guarded and not reason and row.get('stop_trigger')=='audio_witness' and row.get('stopped'):
            row['capture_confirmed']=True
        origin = original['position_seconds']
        if abs(state['position_seconds']-origin)>1.1/sr:
            with measured(row,'restore'):
                state = seek(s,project,origin,row,'restore',state['position_seconds'])
        check_idle(state,original,origin,sr)
        row['restored'] = True

def perform(studio,project,original,src,group,preroll,grace,cancel,row,confirmed=None):
    sr = src['sample_rate']
    a,b,items = group
    located = max(0.,a/sr-preroll)
    row.update(start_seconds=a/sr,end_seconds=b/sr,locate_seconds=located,
               indexes=[x[2] for x in items],restored=False)
    ticket = None
    done,ready = Event(),Event()
    dispatch,armed,began,at_target = None,None,None,False
    with ThreadPoolExecutor(max_workers=1,thread_name_prefix="ListenRange") as reader:
        try:
            with studio.mailbox.session() as s:
                with measured(row,'locate'):
                    state = snapshot(s,project)
                    check_idle(state,original,original['position_seconds'],sr)
                    if cancel.is_set():
                        raise Interrupted('cancelled')
                    if _on16(s):
                        _Phrase16.ready(s)
                    if abs(state['position_seconds']-located)>1.1/sr:
                        state = seek(s,project,located,row,'locate',state['position_seconds'])
                    check_idle(state,original,located,sr)
                    at_target = True
                armed = c.latest(src)
                if armed['status'] not in ('ok','no_audio'):
                    raise Interrupted(armed['status'])
                row['after'] = armed['cursor']
                buffers = [Buffer(src,armed['cursor'],item) for item in items]
                began = time.monotonic()
                if getattr(project,'supports',lambda _:False)('transport_phrase_begin'):
                    ticket = Ticket(project,src,armed,original,located,b,began,a)
                    row['stop_mode'] = 'scoped_audio_witness'
                else:
                    row['stop_mode'] = 'legacy_mailbox'
                future = reader.submit(watch,src,armed,buffers,began,b/sr-located+grace,cancel,done,ready,row,ticket)
                ready.wait()
                if future.done():
                    future.result()
                    raise Interrupted('transport_changed')
                with measured(row,'arm'):
                    check_idle(snapshot(s,project),original,located,sr)
                    current = c.latest(src)
                    if (current['status'] not in ('ok','no_audio')
                            or current.get('serial')!=armed['serial']):
                        raise Interrupted('source_advanced_before_play')
                if cancel.is_set():
                    raise Interrupted('cancelled')
                if future.done():
                    future.result()
                    raise Interrupted('transport_changed')
                with measured(row,'play'):
                    row['play_dispatch_ms'] = ms(began)
                    dispatch = 'unknown'
                    try:
                        command(s,project,'play',row,ticket)
                    except BaseException as exc:
                        if getattr(exc,"outcome",None) == "unknown":
                            _unsettled(row, "play", getattr(exc,"request_id",None))
                        if ticket:
                            ticket.signal(2)
                        raise
                    dispatch = 'accepted'
                row['play_reply_ms'] = ms(began)
                row['play_command_ms'] = row['play']['wall_ms']
            # No mailbox lock while audio advances. Capture can finish before the play reply.
            wait_start = time.monotonic()
            try:
                future.result()
            finally:
                row['audio_wait_after_reply_ms'] = ms(wait_start)
        except BaseException as e:
            row['failure'] = str(e)
            raise
        finally:
            done.set()
            if ticket:
                reader.shutdown(wait=True)
            if at_target:
                try:
                    restore(studio,project,original,located,began,dispatch,src,armed,row,row.get('failure'),ticket)
                except Exception as e:
                    row['cleanup'] = str(e)
                    if not row.get('failure'):
                        if (confirmed is not None and row.get('capture_confirmed') and
                                not cancel.is_set() and not isinstance(e,MemoryError)):
                            confirmed.extend([x.finish() for x in buffers])
                        raise
                finally:
                    if ticket:
                        ticket.close(row)
    return [x.finish() for x in buffers]

@contextmanager
def linear_pass(studio,project,original,sr,meta):
    """If cycling, pause cycle once around all passes. Never change either locator."""
    if not original['cycle_enabled']:
        yield original
        return
    from ..cubase_mcp.adapters.transport_ops import extended_transport
    def flip(expected,label):
        with measured(meta['timing'],label),studio.mailbox.session() as session:
            if _on16(session):
                try:
                    r = _Phrase16.flip(session,project,expected,sr)
                except Exception as exc:
                    if getattr(exc,"outcome",None) == "unknown":
                        _unsettled(meta, label, getattr(exc,"request_id",None))
                    raise
                if r.get("result_unknown") or r.get("outcome") == "unknown":
                    _unsettled(meta, label, r.get("unknown_request_id", r.get("request_id")))
                if r.get("phrase_idle_guard"):
                    meta[label+"_guard"] = r["phrase_idle_guard"]
            else:
                check_idle(snapshot(session,project),expected,original['position_seconds'],sr)
                r = extended_transport(session,'toggle_cycle',expected_root=project.root,project=project)
            meta[label+'_request_id'] = r.get('request_id')
            if r['status']!='applied':
                raise Interrupted(label+'_unconfirmed_no_replay')
            after = snapshot(session,project)
            check_idle(after,dict(expected,cycle_enabled=not expected['cycle_enabled']),original['position_seconds'],sr)
            return after
    meta['cycle_restored']=False
    try:
        idle = flip(original,'cycle_pause')
    except Exception:
        meta['cycle_cleanup']='Pause not verified. Check cycle_enabled before any new transport action.'
        raise
    try:
        yield idle
    except BaseException:
        # A coincidentally matching stopped cursor does not authorize a
        # Cycle change after a lost ticket, user Stop or interrupted return.
        if isinstance(studio,_Phrase16) and meta["passes"]:
            last = meta["passes"][-1]
            if not last.get("restored") and (last.get("cleanup") or "play_dispatch_ms" in last
                    or last.get("failure") in ("transport_changed","transport_taken_over")):
                meta["cycle_cleanup"]="Transport ownership changed or was not confirmed. Cycle left as observed."
                raise
        # Preserve the first failure if an operator took over during recovery.
        try:
            flip(idle,'cycle_resume')
            meta['cycle_restored']=True
        except Exception as cleanup:
            meta['cycle_cleanup']=str(cleanup)
        raise
    else:
        try:
            flip(idle,'cycle_resume')
        except Exception as e:
            meta['cycle_cleanup']=str(e)
            raise
        meta['cycle_restored']=True

def run(studio,source,start,end,ranges,start_ppq,end_ppq,preroll,grace,delivery,cancel,clock,stats,
        pin=None,match_loudness=False,pair_delivery="audio"):
    rows,clips = [],[]
    delivering=False
    meta = dict(action='phrase',delivery=delivery,passes=rows,timing=stats)
    try:
        if (delivery in ("pair","pin") and pin not in ("A","B")) or (match_loudness and delivery!="pair"):
            raise ValueError("Use pin=A or B for pin/pair. Loudness matching requires a pair.")
        if studio is None:
            raise Interrupted('studio_unavailable')
        if not all(math.isfinite(v) and v>=0 for v in (preroll,grace)):
            raise ValueError('Use finite nonnegative preroll_seconds and wait_seconds.')
        src = listen.find(c.sources(),source)
        if not src['owned']:
            raise Interrupted('owned_by_another_GPT_session' if src['enabled'] else 'off')
        sr = src['sample_rate']
        if not math.isfinite(sr) or sr<=0:
            raise Interrupted('source_changed')
        prior = _Phrase16.before_origin()
        with batch_scope.fresh_reads():
            with measured(stats,'prepare'), studio.mailbox.session() as session:
                try:
                    project = active_project(session)
                except ReadChainOnly as only:
                    studio = _Phrase16(studio,only,session,src,meta)
                    session = studio.first
                    project = active_project(session)
                if src['host_pid'] != project.pid:
                    raise Interrupted('source_host_changed')
                meta['project_id'] = project.id
                original = (studio.origin(session,project,prior,meta) if isinstance(studio,_Phrase16)
                            else snapshot(session,project))
                if original['recording'] or original['playing']:
                    raise Interrupted('transport_in_use_use_get')
                if isinstance(studio,_Phrase16):
                    studio.check_route(session,meta,original['cycle_enabled'])
                meta['return_seconds'] = original['position_seconds']
                groups = intervals(studio,session,project,sr,start,end,ranges,start_ppq,end_ppq)
            if cancel.is_set() or c.latest(src)['status'] not in ('ok','no_audio'):
                raise Interrupted('source_changed_or_cancelled')
            with linear_pass(studio,project,original,sr,meta) as idle:
                for group in groups:
                    row = {}
                    rows.append(row)
                    clips.extend(perform(studio,project,idle,src,group,preroll,grace,cancel,row,clips))
            if c.latest(src)['status']!='ok' or cancel.is_set():
                raise Interrupted('source_changed_or_cancelled')
        if isinstance(studio,_Phrase16):
            studio.remember_return(original,sr)
        clips.sort(key=lambda pair:pair[0]['index'])
        meta.update(status='ok',clips=[m for m,_ in clips],restored=True)
        stats['before_delivery_ms'] = ms(clock)
        delivering=True
        result=(listen.pin_phrase(meta,clips,src,pin,delivery,match_loudness,pair_delivery,cancel)
                if pin else listen.reply(meta,clips,delivery))
        stats['delivery_ms']=round(ms(clock)-stats['before_delivery_ms'],3)
        stats['server_ms']=ms(clock)
        # CallToolResult may have validated a copy of the structured content.
        if hasattr(result,'structured_content'):
            result.structured_content['timing']=stats
        return result
    except Exception as e:
        stats['before_delivery_ms'] = ms(clock)
        meta.update(status='incomplete' if rows or 'cycle_restored' in meta else 'not_started',
                    reason='memory_pressure' if isinstance(e,MemoryError) else str(e),
                    completed_indexes=sorted(m['index'] for m,_ in clips))
        meta.pop('clips',None)
        if rows:
            meta['restored'] = all(r.get('restored') for r in rows) and meta.get('cycle_restored',True)
            meta['retry'] = 'No automatic replay. Inspect passes and transport first.'
        # Previous verified passes survive a later failure. Never retry a
        # delivery, play, seek or stop. Never deliver an ambiguous current pass.
        safe=False
        if clips and not delivering and not cancel.is_set() and not isinstance(e,MemoryError):
            try:
                safe=c.latest(src)['status']=='ok' and not cancel.is_set()
            except Exception:
                safe=False
        last=rows[-1] if rows else {}
        _failed_pass(meta,last)
        native=last.get('native_stop',{})
        maybe_playing=bool(rows and ('play_dispatch_ms' in last or 'play_request_id' in last)
                           and not last.get('stopped'))
        header=dict(action='phrase',status=meta['status'],reason=meta['reason'],
                    playback_may_be_active=maybe_playing,restored=meta.get('restored',False),
                    stop_state=native.get('state'),stop_detail=native.get('detail'),
                    completed_indexes=meta['completed_indexes'],delivered_indexes=[],
                    audio_collected='audio_ready_ms' in last)
        if 'first_sample' in native: header['first_sample']=native['first_sample']
        info={**header,**meta}
        if pin:
            info.update(pin=pin, pin_committed=bool(meta.get("pinned")))
        if safe and delivery not in ("pin","pair"):
            clips.sort(key=lambda pair:pair[0]['index'])
            info.update(clips=[m for m,_ in clips],delivered_indexes=[m['index'] for m,_ in clips])
            try:
                return listen.reply(info,clips,delivery)
            except Exception as err:
                info.pop('clips',None)
                info.update(delivered_indexes=[],delivery_error=type(err).__name__)
        return listen.reply(info)

