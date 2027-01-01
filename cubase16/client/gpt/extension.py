"""Registered only by the private Codex entry point, only on the full profile."""
import asyncio,sys,time
from mcp.server import MCPServer
from typing import Literal
from mcp.types import CallToolResult,ToolAnnotations

def _binding(studio):
    """R16-C5: the host this session is bound to, from its host pin (no bridge call): taps are taken from it only."""
    pin=getattr(getattr(studio,"mailbox",None),"host_pin",None)
    bound=getattr(pin,"bound",None)
    version=getattr(bound,"version",None) or getattr(pin,"expected",None)
    return {"pid":getattr(bound,"pid",None),"major":str(version).split(".")[0] if version else None}
def attach(server,studio,active,workers):
    if server.profile!="full":return server
    from . import capture
    capture.set_binding(lambda:_binding(studio))
    # Waiting for a new cycle does not own CubaseAgentServer's mailbox gate.
    from . import preview
    dispatch=server.call_tool
    async def call(name,arguments,context=None):
        if name=="audio_listen":
            mod=sys.modules.get(__package__.rsplit(".",1)[0]+".cubase_mcp.server")
            nested=bool(mod and mod._IN_BATCH.get())
            args=arguments
            # A null reference from a repeated on must not become explicit off.
            if isinstance(args,dict) and "if_owned" in args and args["if_owned"] is None:
                args={**args,"if_owned":""}
            if (nested and isinstance(args,dict) and args.get("action") in ("phrase","ab","get")
                    and args.get("delivery","audio")=="audio"
                    and ("delivery" not in args or not preview.collecting())):
                # Preserve legacy nested file delivery unless audio was requested explicitly.
                args={**args,"delivery":"file"}
            result=await MCPServer.call_tool(server,name,args,context)
            payload=result.structured_content
            if nested and isinstance(payload,dict):
                preview.collect_live(result, payload)
            if isinstance(payload,dict) and (nested or (args or {}).get("action")=="phrase"):
                payload["ok"]=payload.get("status")=="ok"
                if not payload["ok"]:
                    payload.setdefault("error",payload.get("reason") or payload.get("status"))
                import json
                if result.content and result.content[0].type=="text":
                    result.content[0].text=json.dumps(payload,ensure_ascii=False,separators=(",",":"))
            return result
        return await dispatch(name,arguments,context)
    server.call_tool=call
    lock=asyncio.Lock()
    async def guarded_thread(fn,*args):
        # A cancelled task can outlive the request in the default executor.
        # Keep the worker pinned even if its awaiting coroutine has left.
        job=asyncio.create_task(asyncio.to_thread(fn,*args))
        workers.add(job)
        job.add_done_callback(workers.discard)
        return await asyncio.shield(job)
    @server.tool(annotations=ToolAnnotations(readOnlyHint=False,destructiveHint=False,openWorldHint=False))
    async def audio_listen(action: Literal["status","on","off","get","ab","phrase"]="status",source:str="Stereo Out",
            seconds:float|None=None,bars:int|None=None,cycle:bool=False,after:str|None=None,
            whole_after:bool=False,wait_seconds:float=0,max_age:float|None=3,pin:Literal["A","B"]|None=None,
            delivery:Literal["audio","file","pin","pair","meter"]="audio",start_ppq:float|None=None,
            end_ppq:float|None=None,start_seconds:float|None=None,end_seconds:float|None=None,
            start:str|float|dict|None=None,end:str|float|dict|None=None,ranges:list[dict]|None=None,
            preroll_seconds:float|None=None,match_loudness:bool=False,if_owned:str|None=None)->CallToolResult:
        """Codex live tap. In cubase_batch, explicitly request delivery='audio' for audio blocks. Omitted delivery in a batch keeps local files. Insert Cubase Listen once. status lists exact channel names/IDs; on/off per source. If on says acquired_here=true, release with off on that source ID and if_owned=the returned release_id. Repeated on preserves existing capture and grants no release ID. cursor is for audio reads only. An unconditional off can stop another session. get recent seconds (4), last completed bars, cycle=true, or [start_ppq,end_ppq) in VST3 project quarter notes (not ticks), latest uninterrupted pass only. after=cursor waits up to wait_seconds for a newer end (whole_after=true for clean starts after a change); max_age=null allows stopped history. pin=A delivery=pin holds A in RAM. pin=B delivery=pair returns both now. ab recalls both. Audio is stereo float WAV. delivery=meter on get, phrase or ab returns raw tap levels only. ab + meter compares pinned A/B (raw_b_minus_a) without playback or WAV. match_loudness previews stereo audition gains in this mode. tap_meter has integrated LUFS for the requested window, ungated momentary and short-term LUFS at the end (need 0.4 and 3 seconds), sample peak and oversampled true peak when available. This is independent of the native Main meter. delivery=file for clients without audio blocks. get also accepts absolute start_seconds/end_seconds and never changes transport. phrase starts stopped Cubase once per continuous region, stops and returns the cursor. Active cycle is paused then restored. Enable with on first. Use start="59:2",end="63:4" (or seconds, PPQ pair, or ranges=[{"start":12,"end":14}, ...] using any of these pairs per item), preroll_seconds=.25 by default. Replies in input order. wait_seconds adds startup slack (default 5). Use phrase directly for audio, or delivery=file inside cubase_batch. phrase accepts pin=A with delivery=pin, then pin=B with delivery=pair for identical ranges. Pair order A1 B1 A2 B2, batch delivers WAV paths. Optional match_loudness=true with pair or ab attenuates playback copies per aligned pair only. Pins stay raw until off. Check loudness_matched (silence, short clip metric reported)."""
        from .listen import handle,reply
        from ..cubase_mcp.server import _IN_BATCH
        if if_owned is not None and action!="off":
            return reply(dict(status="if_owned_requires_off"))
        if delivery=="meter" and action not in ("get","phrase","ab"):
            return reply(dict(status="meter_requires_get_phrase_or_ab"))
        pair_delivery="file" if _IN_BATCH.get() else "audio"
        if match_loudness and not (action=="ab" or (action in ("get","phrase") and delivery=="pair" and pin)):
            return reply(dict(status="match_loudness_requires_pair_or_ab"))
        if action=="phrase":
            from . import listen, phrase
            from contextlib import nullcontext
            from threading import Event
            clock=time.monotonic()
            if (seconds is not None or bars is not None or cycle or after is not None or whole_after
                    or (delivery in ("pin","pair") and not pin)):
                return listen.reply(dict(status="not_started",reason="Use start/end or ranges. For delivery=pin or pair specify pin=A or B. For history use get."))
            if start_seconds is not None or end_seconds is not None:
                if start is not None or end is not None or start_seconds is None or end_seconds is None:
                    return listen.reply(dict(status="not_started",reason="Use just one start/end or start_seconds/end_seconds pair."))
                start,end=start_seconds,end_seconds
            if active:
                return listen.reply(dict(status="not_started",reason="phrase_in_progress"))
            cancel=Event()
            active.add(cancel)
            async def perform():
                try:
                    async with (nullcontext() if _IN_BATCH.get() else server._call_gate()):
                        queued=phrase.ms(clock)
                        def work():
                            stats={"mcp_gate_wait_ms":queued,"worker_queue_ms":round(phrase.ms(clock)-queued,3)}
                            if cancel.is_set():return listen.reply(dict(status="not_started",reason="cancelled"))
                            return phrase.run(studio,source,start,end,ranges,start_ppq,end_ppq,
                                    .25 if preroll_seconds is None else preroll_seconds,wait_seconds or 5.,
                                    delivery,cancel,clock,stats,pin,match_loudness,pair_delivery)
                        return await guarded_thread(work)
                finally:
                    active.discard(cancel)
            task=asyncio.create_task(perform())
            try:
                return await asyncio.shield(task)
            except asyncio.CancelledError:
                cancel.set()
                raise
        if any(v is not None for v in (start,end,ranges,preroll_seconds)):
            return reply(dict(status="use_phrase_for_playback_or_get_with_start_seconds_end_seconds"))
        until=time.monotonic()+wait_seconds
        ppq_source=None
        if not 0<=wait_seconds<float('inf'):raise ValueError("wait_seconds must be finite and nonnegative")
        while True:
            async with lock:
                result=await guarded_thread(handle,action,source,seconds,bars,cycle,after,0,max_age,pin,delivery,
                                               whole_after,start_ppq,end_ppq,ppq_source,start_seconds,end_seconds,match_loudness,pair_delivery,if_owned)
            if result.structured_content.get('status') not in ('not_enough_contiguous_history','no_audio',
                    'waiting_for_new_audio','waiting_for_next_cycle','stale','stale_selection','frame_gap',
                    'seek_or_gap','processing_restart','cycle_changed','waiting_for_end_ppq','waiting_for_end_seconds',
                    'ppq_discontinuity','cycle_boundary') or time.monotonic()>=until:return result
            source=result.structured_content['id']
            if start_ppq is not None or start_seconds is not None:
                ppq_source=tuple(result.structured_content[k] for k in ("id","generation","label_version","sample_rate"))
            await asyncio.sleep(min(.08,max(0,until-time.monotonic())))
    preview.install(server,studio)
    return server
def shutdown():
    listen=sys.modules.get(__package__+".listen")
    if listen:listen.shutdown()
