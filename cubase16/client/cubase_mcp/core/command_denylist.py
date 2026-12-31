"""Cubase 15 command policy. Run sync_denylist.py after changing the native tables.

The reviewed MixConsole exceptions in D156 are intentionally absent from DENIED.
Only the finite DIALOGS set joins ui_command. Never turn a wildcard or a
legacy watchdog/cancel permission into unattended dialog execution.
"""

EDITS = (
    'Audio|Close Gaps',
    'Audio|Close Gaps (Crossfade)',
    'Audio|Remove Fade In',
    'Audio|Remove Fade Out',
    'Audio|Remove Fades',
    'Edit|Delete',
    'Edit|Duplicate',
    'MIDI|Delete Doubles',
    'MIDI|Legato',
    'Project|Folding: Tracks To Folder',
)

DIALOGS = (
    'Project|Setup',
    'Project|Auto Fades Settings',
    'Project|Track Controls Settings',
    'Project|Colors',
    'Project|Set Timecode',
    'Project|Set Track/Event Color',
    'MIDI|Apply Logical Preset',
    'MIDI|Velocity',
    'MIDI|Transpose',
    'MIDI|Merge MIDI',
    'MIDI|Bounce',
    'MIDI|Dissolve Part',
    'MIDI|Fixed Lengths',
    'MIDI|Restrict Polyphony',
    'MIDI|ONote Conversion',
    'MIDI|Open CC Automation Setup Dialog',
    'MIDI|Open Insert Velocities Dialog',
    'MIDI|Drummap Setup',
    'MIDI|InstrumentMap Setup',
    'MIDI|Project Input Transformer',
    'Transport|Metronome Setup',
    'Audio|Open Fade Editors',
    'Quantize Category|Quantize Setup',
    'Edit|Project Logical Editor',
    'MIDI|Logical Editor',
)

DISK = (
    'Audio|Audio Mixdown',
    'Audio|Bounce',
    'Audio|Convert Tracks: Mono to Multi-Channel',
    'Audio|Convert Tracks: Multi-Channel to Mono',
    'Audio|Make Extension from Selected Events Permanent',
    'Audio|Minimize File',
    'Edit|Create Audio Click Track',
    'Edit|Freeze/Unfreeze Selected Tracks',
    'Edit|Freeze/Unfreeze Selected Tracks (with Current Settings)',
    'Edit|Save as Default',
    'Export|Export Audio Mixdown',
    'File|Close',
    'File|Export',
    'File|Import',
    'File|Open',
    'File|Quit',
    'File|Save',
    'File|Save As',
    'Game Audio Connect|Trigger Export to Game Audio Engine',
    'Import|Import Audio File',
    'Import|Import MIDI File',
    'Project|Create Project Preview',
    'Project|Remove Project Preview',
    'Windows|Close All',
    'Workspaces|Update Workspace',
)

UNVERIFIED = (
    'AddTrack|Arranger',
    'Audio Realtime Processing|Create Warp Tabs from Hitpoints',
    'Audio|Create Sampler Track',
    'Audio|Delete Overlaps',
    'Audio|Remove Event Volume Curve',
    'Audio|Remove Extension from Selected Events',
    'Audio|Set Definition From Tempo',
    'Audio|Set Tempo From Event',
    'Devices|Control Room Mixer',
    'Devices|MIDI Device Manager',
    'Devices|MIDI Remote Manager',
    'Devices|Plug-in Manager',
    'Devices|Setup',
    'Editors|Edit Inplace',
    'Editors|Track Display Settings: Toggle Modes',
    'Edit|Apply Project Logical Preset',
    'Edit|Audio Settings',
    'Edit|Click Pattern to Default',
    'Edit|Create MIDI Click Track',
    'Edit|Create Tracks from Lanes',
    'Edit|Delete Time',
    'Edit|Edit Channel Settings',
    'Edit|History',
    'Edit|Key Commands',
    'Edit|Open',
    'Edit|Open Device Panel',
    'Edit|Preferences',
    'Edit|ProfileManager',
    'Edit|Reset to Default',
    'Help|Help',
    'Hub|Hub',
    'MIDI|Delete Continuous Controllers',
    'MIDI|Delete Controllers',
    'MIDI|Delete Notes',
    'MIDI|Delete Overlaps (mono)',
    'MIDI|Delete Overlaps (poly)',
    'MIDI|Extract MIDI',
    'MIDI|Freeze Length',
    'MIDI|Freeze Track Params',
    'MIDI|Mirror',
    'MIDI|Reset',
    'MIDI|Reverse',
    'MIDI|Thin Out',
    'MIDI|Transpose Notes',
    'Preferences|Preferences',
    'Project|Bring To Front',
    'Project|Divide Track List',
    'Project|Duplicate Tracks',
    'Project|Notepad',
    'Project|Open Markers',
    'Project|Open Pool',
    'Project|Remove Empty Tracks',
    'Project|Remove Selected Tracks',
    'Project|Set Project Preview Start Position',
    'Project|Tap Tempo',
    'Project|Tempo Detection',
    'Sample Editor|VariAudio - Extract MIDI (no Dialog)',
    'Sample Editor|VariAudio - Reset Formant Shift Changes',
    'Sample Editor|VariAudio - Reset Pitch + Warp Changes',
    'Sample Editor|VariAudio - Reset Pitch Changes',
    'Sample Editor|VariAudio - Reset Pitch Curve Changes',
    'Sample Editor|VariAudio - Reset Volume Changes',
    'Sample Editor|VariAudio - Reset Warp Changes',
    'Score Editor|Add Layout',
    'Score Editor|Open Font Styles',
    'Score Editor|Open Instrument Settings',
    'Score Editor|Open Layout Settings',
    'Score Editor|Open Notation Options',
    'Score Editor|Open Paragraph Styles',
    'Score Editor|Open Score Settings',
    'Score Editor|Remove Layout',
    'Tool|Color Tool',
    'Tool|Delete Tool',
    'Transport|Project Synchronization Setup',
    'Windows|Close All Plug-in Windows',
    'Windows|Minimize All',
    'Windows|Restore All',
    'Windows|Show/Hide Desktop',
    'Workspaces|New',
    'Workspaces|Organize',
)

PREFIXES = (
    ('Editors', 'Open '),
    ('Editors', 'Open/'),
    ('Process Project Logical Editor', 'Open '),
    ('File', ''),
    ('Hub', ''),
    ('Help', ''),
    ('Import', ''),
    ('Audio Export', ''),
    ('Macro', 'Export '),
    ('Media', ''),
    ('Export', ''),
    ('Stem Separation', ''),
    ('Render in Place', ''),
    ('MediaList', ''),
    ('MediaInspector', ''),
)

EXCEPTIONS = (
    ('Media', 'Preview Start'),
    ('Media', 'Preview Stop'),
)

LEGACY_MODAL_PREFIX = (
    ('Editors', 'Open '),
    ('Editors', 'Open/'),
    ('Process Project Logical Editor', 'Open '),
)

DISK_CATEGORIES = ("File", "Import", "Export", "Audio Export", "Render in Place", "Stem Separation")
DENIED = frozenset(DIALOGS + DISK + UNVERIFIED)
LEGACY_MODAL = DIALOGS + ("File|Import Audio File",)


def classify(category, command):
    pair = f"{category}|{command}"
    if pair in EDITS:
        return "native_edit"
    if pair in DIALOGS:
        return "dialog"
    if category in DISK_CATEGORIES or pair in DISK or (category == "Macro" and command.startswith("Export ")):
        return "disk_or_lifecycle"
    if pair in UNVERIFIED or ((category, command) not in EXCEPTIONS and
                              any(cat == category and command.startswith(prefix) for cat, prefix in PREFIXES)):
        return "effect_unverified"
    return None
