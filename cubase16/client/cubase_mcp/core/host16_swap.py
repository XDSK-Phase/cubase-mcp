"""Return an explicitly replaced instrument via the shared private snapshot protocol."""
from __future__ import annotations

from ..adapters import synth_restore as common
from . import host16_instrument_state as state, host16_plugin_load as loader
from .host16_synth_live import Live


class Swap(common._Swap):
    def before16(self, target, before, track, checkpoint):
        """Use the slot just selected for SetFx. The actual mutation also pins its node and controller."""
        if not track or before.get("empty") is not False:
            raise ValueError("No confirmed occupied instrument track to replace.")
        ref = track[0]
        self.track, self.channel = f"{target.p.id}.{ref}", target.id
        slot = self.before_slot = dict(plugin_id=target.plugin_id(before), class_id=before["class_id"],
                                       device=before["node_identity_token"])
        if self.binding:
            if (self.track != self.binding["track"] or self.channel != self.binding["channel"]
                    or slot != self.binding["replacement"]):
                raise ValueError("The replacement instance on the original track changed. Nothing was written.")
        else:
            from . import host16_return_lanes as lanes
            if slot["class_id"] in common.STATE_APPLY_UNSUPPORTED:
                raise ValueError("This instrument cannot reload its VST3 snapshot.")
            self.automation = lanes.capture(target.s, slot["plugin_id"], checkpoint)
            owner, problem = state.owner_for(target.s, target.id, target.native, slot["plugin_id"])
            if problem:
                raise ValueError(problem["error"])
            self.capture(state.Wire(target.s, target.native, owner), target.p, state._REF,
                         state.archives(target.s), checkpoint)
            self.saved.update(track_ref=ref, channel_id=target.id)
        self.started = True

    def settled(self, result):
        # 16's _finish checks native journal_complete + no pending receipt in the same reply.
        # It does not send 15's separate retain. Never report a receipt release we did not issue.
        return (result.get("effect_verified") is True and result.get("submitted") is True
                and result.get("result_unknown") is False and not result.get("receipt_pending")
                and result.get("replaced_plugin_id") == self.before_slot["plugin_id"])


class View(Live):
    page = None

    def _plugin_load(self, kind, channel, plugin, *, checkpoint, synth_guard):
        return loader._plugin_load(self._studio, self._only, kind, channel, plugin, checkpoint=checkpoint,
                                   synth_guard=synth_guard, with_parameters=self.page)

    def _instrument_preset_file_load(self, track, preset_path, *, checkpoint, expected_state):
        from .. import facade16 as F16
        return F16._with_session(self._studio, self._only, "instrument_preset_load",
            lambda s: state.run(s, track, preset_path, checkpoint, expected_state=expected_state,
                                expected_instance=expected_state["return_plugin_id"], _rack_studio=self._studio))

    def automation_edit(self, target="plugin_parameter", action=None, **kwargs):
        from .. import facade as F
        from . import host16_automation_rows as rows
        pid = kwargs.get("plugin_id")
        if target != "plugin_parameter" or not pid or F._PLUGIN_ID_ALIAS.get(pid, pid) != pid:
            raise ValueError("The destination instrument changed before automation could be restored.")
        if not rows.available(self._only, "automation_edit", (target, action), kwargs):
            raise ValueError("This bridge did not offer plug-in automation point editing.")
        return rows.route("automation_edit", self._studio, self._only, (target, action), kwargs)


def preserve(studio, only, channel, plugin, checkpoint, page):
    if not state._state_available(only):
        raise ValueError("Instrument snapshots are unavailable on this bridge. Nothing was replaced.")
    studio._close_cached_browsers()
    view = View(studio, only)
    view.page = page
    return common.preserve(view, channel, plugin, checkpoint, swap_type=Swap)


def restore(studio, only, track=None, preset_path=None, *, checkpoint=None, sound_id=None,
            name=None, keep_browser_open=False, **_):
    from . import host16_return_lanes as lanes
    if not track or not preset_path or sound_id or name or keep_browser_open:
        raise ValueError("Use the track and preset_path returned by plugin_load(keep_previous=True).")
    if not state._state_available(only) or not loader.available(only, "plugin_load", (), {}):
        raise ValueError("This bridge cannot return an instrument snapshot. Nothing was sent.")
    studio._close_cached_browsers()
    return common.restore(View(studio, only), track, preset_path, checkpoint, swap_type=Swap, lane_api=lanes)
