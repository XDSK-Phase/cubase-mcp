"""Generated routing declarations for Cubase 16."""
from importlib import import_module

_ROUTES = {
    'audio_event_edit': [('core.host16_copy_paste', 'available', 'route')],
    'automation_edit': [('core.host16_automation_rows', 'available', 'route')],
    'channel_strip_edit': [('core.host16_strip', 'available', 'route')],
    'channel_strip_read': [('core.host16_strip', 'available', 'route')],
    'cubase_command': [('core.host16_plugin_load', 'available', 'route'), ('core.host16_timecmd', 'available', 'route')],
    'instrument_preset_load': [('core.host16_kontakt', 'available', 'route'), ('core.host16_plugin_editor', 'available', 'route'), ('core.host16_instrument_state', 'available', 'route')],
    'kontakt_rack': [('core.host16_kontakt', 'available', 'route')],
    'markers_edit': [('core.host16_track_view', 'available', 'route')],
    'midi_add_lane_points': [('core.host16_midi_details', 'add_available', 'add_lane_points')],
    'midi_add_notes': [('core.host16_part_fill', 'available', 'route')],
    'midi_compose': [('core.host16_part_fill', 'available', 'route')],
    'midi_file_io': [('core.host16_part_geometry', 'available', 'route')],
    'midi_routing_set': [('core.host16_signal', 'available', 'route')],
    'note_expression_edit': [('core.host16_expression_values', 'available', 'route')],
    'part_create': [('core.host16_part_create', 'available', 'route')],
    'part_duplicate': [('core.host16_copy_paste', 'available', 'route'), ('core.host16_part_fill', 'available', 'route')],
    'part_edit': [('core.host16_copy_paste', 'available', 'route'), ('core.host16_part_geometry', 'available', 'route')],
    'parts_batch_move': [('core.host16_part_geometry', 'available', 'route')],
    'plugin_load': [('core.host16_plugin_load', 'available', 'route')],
    'plugin_remove': [('core.host16_plugin_load', 'available', 'route')],
    'plugin_slot_control': [('core.host16_strip', 'available', 'route'), ('core.host16_instrument_state', 'slot_available', 'slot_route')],
    'project_copy_paste': [('core.host16_copy_paste', 'available', 'route')],
    'project_select': [('core.host16_part_geometry', 'available', 'route'), ('core.host16_track_view', 'available', 'route')],
    'project_view_range': [('core.host16_timecmd', 'available', 'route')],
    'routing_read': [('core.host16_mixer', 'routing_read_available', 'routing_read_route')],
    'routing_set': [('core.host16_mixer', 'routing_set_available', 'routing_set_route')],
    'sidechain_connect': [('core.host16_signal', 'available', 'route')],
    'synth_patch': [('core.host16_synth_live', 'available', 'route')],
    'tempo_edit': [('core.host16_timecmd', 'available', 'route')],
    'time_signature_edit': [('core.host16_timecmd', 'available', 'route')],
    'track_organize': [('core.host16_copy_paste', 'available', 'route'), ('core.host16_stack_filters', 'available', 'route'), ('core.host16_track_lifecycle', 'available', 'route'), ('core.host16_track_view', 'available', 'route')],
    'track_preset': [('core.host16_track_preset', 'available', 'route')],
    'track_rename': [('core.host16_track_view', 'available', 'route')],
    'tracks_create': [('core.host16_track_lifecycle', 'available', 'route')],
    'tracks_delete': [('core.host16_stack_filters', 'available', 'route'), ('core.host16_track_lifecycle', 'available', 'route')],
    'tracks_group_to_folder': [('core.host16_stack_filters', 'available', 'route'), ('core.host16_track_view', 'available', 'route')],
    'transport_control': [('core.host16_timecmd', 'available', 'route')],
    'undo_edit': [('core.host16_track_lifecycle', 'available', 'route'), ('core.host16_plugin_load', 'available', 'route')],
}


def find(name, only, args, kwargs):
    """The lane handler for this call, or None: then the existing route or refusal runs unchanged."""
    for path, available, handler in _ROUTES.get(name, ()):
        module = import_module("." + path, __package__.rsplit(".", 1)[0])
        if getattr(module, available)(only, name, args, kwargs):
            return getattr(module, handler)
    return None
