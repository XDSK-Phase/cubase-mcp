"""Build only the Cubase 16 bridge, in a new local directory. This script never installs it."""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile

BASE = Path(__file__).resolve().parent
DLL = 'CodexMultiBridge16.dll'
MANIFEST = 'multi_bridge16.manifest.json'
HOST = '16.0.5.174'
FLAGS = (
    '/nologo /LD /MT /EHsc /bigobj /O2 /Ob1 /fp:precise /GS /W4 /utf-8 /std:c++17 '
    'multi_bridge16.cpp user32.lib winmm.lib /link /OPT:NOICF '
    '/MAP:CodexMultiBridge16.map /OUT:CodexMultiBridge16.dll'
).split()


def require(test, message):
    if not test:
        raise SystemExit(message)


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def check_profile(source):
    profile = (source / 'host16/host16_trial.hpp').read_bytes()
    require(b'#define HOST16_TRIAL' not in profile and b'constexpr bool kOn = false;' in profile
            and b'{nullptr};' in profile, 'Expected the release profile.')


def verify_generated(source):
    metadata = json.loads((source / MANIFEST).read_bytes())
    require(metadata['artifact'] == 'multi_bridge16.manifest' and metadata['variant'] == 16
            and metadata['dll'] == DLL, 'Unexpected bridge variant.')
    inputs = metadata['inputs']
    require('desktop-mailbox.hpp' in inputs and 'host16/host16_trial.hpp' in inputs,
            'Missing mailbox or build profile input.')
    h = hashlib.sha256(b'codex-bridge-variant-16\0')
    for name, short in sorted(inputs.items()):
        path = source / name
        require(path.resolve(strict=True) == path and path.is_relative_to(source), name)
        data = path.read_bytes()
        require(hashlib.sha256(data).hexdigest()[:16] == short, 'Input changed: ' + name)
        h.update(name.encode('utf-8') + b'\0' + data + b'\0')
    require(h.hexdigest()[:16] == metadata['build_id'] == metadata['source_fingerprint']
            and metadata['build_id'] != metadata['build_id15'], 'Inconsistent 16 build identity.')
    for name in ('multi_bridge16.cpp', 'multi_bridge16.inc'):
        require(sha(source / name)[:16] == metadata['generated'][name], 'Generator output changed: ' + name)
    cmd = (source / 'compile16.txt').read_text('utf8').splitlines()
    require([line.split()[1:] for line in cmd if line.startswith('cl ') and ' multi_bridge16.cpp ' in line]
            == [FLAGS], 'The build flags changed. Review the 16 compile command.')
    return metadata


def main():
    api = argparse.ArgumentParser(description=__doc__)
    api.add_argument('--out', type=Path, default=BASE / 'build', help='New directory for the verified result')
    api.add_argument('--check-sources', action='store_true', help='Run generation and integrity checks only')
    args = api.parse_args()
    require(os.name == 'nt' and sys.version_info >= (3, 12) and __debug__,
            'Use 64-bit Python 3.12+ on Windows, without -O.')
    import ctypes
    require(ctypes.sizeof(ctypes.c_void_p) == 8, 'Use a 64-bit Python interpreter.')
    require(ctypes.windll.kernel32.SetPriorityClass(ctypes.c_void_p(-1), 0x40), 'Cannot set build priority.')
    original = BASE / 'src'
    out = args.out.resolve()
    if not args.check_sources:
        require(not out.exists() and not out.is_relative_to(original), 'Choose a new output directory outside src.')
        compiler = shutil.which('cl.exe')
        require(compiler and shutil.which('link.exe') and os.getenv('VSCMD_ARG_TGT_ARCH','').lower() in ('amd64','x64'),
                'Run in the x64 Native Tools Command Prompt for Visual Studio.')
        require(importlib.util.find_spec('capstone'), 'Install requirements-build.txt in this Python environment.')
    check_profile(original)
    for f in (original, *original.rglob('*')):
        require(not f.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT,
                'Unexpected link in the source directory: ' + f.name)
    with tempfile.TemporaryDirectory(prefix='CubaseMCP16-') as directory:
        temp = Path(directory).resolve()
        src = temp / 'src'
        shutil.copytree(original, src, ignore=shutil.ignore_patterns('__pycache__','*.pyc'))
        env = dict(os.environ, TEMP=str(temp), TMP=str(temp), PYTHONDONTWRITEBYTECODE='1', PYTHONUTF8='1')
        for k in ('CL', '_CL_', 'LINK', '_LINK_', 'PYTHONPATH', 'PYTHONOPTIMIZE', 'PYTHONHOME','PYTHONSAFEPATH'):
            env.pop(k, None)

        def run(command):
            subprocess.run(command, cwd=src, env=env, check=True, creationflags=subprocess.IDLE_PRIORITY_CLASS)

        def py(*args):
            run([sys.executable, '-B', '-X', 'utf8', *args])

        py('prepare_multi_bridge.py')
        manifest = verify_generated(src)
        if args.check_sources:
            print('Source checks passed. No binary built.', manifest['build_id'])
            return
        run([compiler, *FLAGS])
        py('check_frames16.py', DLL, 'CodexMultiBridge16.map', '--json', 'frames16.json')
        py('check_inert_paths.py', '--variant', '16', DLL, 'CodexMultiBridge16.map', '--json', 'inert16.json')
        require(manifest == verify_generated(src), 'Manifest changed during compilation.')
        require(manifest['build_id'].encode('ascii') in (src / DLL).read_bytes(), 'Build ID missing from output.')
        receipt = dict(format=1, host=HOST, branch='formal', variant=16, dll=DLL,
                       build_id=manifest['build_id'], dll_sha256=sha(src / DLL),
                       manifest_sha256=sha(src / MANIFEST))
        out.mkdir(parents=True, exist_ok=False)
        for filename in (DLL, MANIFEST, 'frames16.json', 'inert16.json'):
            with (out / filename).open('xb') as f:
                f.write((src / filename).read_bytes())
        require(sha(out / DLL) == receipt['dll_sha256'] and sha(out / MANIFEST) == receipt['manifest_sha256'],
                'Output does not match the completed build.')
        with (out / 'build.json').open('x', encoding='utf8') as f:
            json.dump(receipt, f, indent=2)
        print('Cubase 16 build complete.', receipt['build_id'], out)


if __name__ == '__main__':
    main()
