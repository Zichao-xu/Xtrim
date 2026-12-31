# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
"""Run in the stage directory after compile.cmd. Only the two native folders vary."""
from pathlib import Path
import hashlib
import struct
import subprocess
import re
import os

machines = {'amd64': 0x8664, 'arm64': 0xaa64}
root = Path('root')
common = ['Xtrim.exe', 'Microsoft.Web.WebView2.Core.dll', 'Microsoft.Web.WebView2.WinForms.dll',
          'LICENSE', 'NOTICE', 'LICENSING.md']
for folder in ('ui', 'notices'):
    common.extend(p.relative_to(root).as_posix() for p in (root / folder).rglob('*') if p.is_file())
for required in ('ui/index.html', 'ui/main.dart.js', 'ui/assets/fonts/NotoSansSC.ttf',
                 'ui/canvaskit/canvaskit.wasm', 'ui/assets/NOTICES', 'notices/Wintun.txt',
                 'notices/WebView2.txt', 'notices/NotoSansSC.txt'):
    assert required in common and (root / required).stat().st_size, required

def machine(path):
    data = path.read_bytes()
    off, = struct.unpack_from('<I', data, 60)
    assert data[:2] == b'MZ' and data[off:off+4] == b'PE\0\0', path
    return struct.unpack_from('<H', data, off+4)[0]

native = {}
for arch, expected in machines.items():
    native[arch] = [arch + '/' + n for n in ('xtrim.exe', 'wintun.dll', 'WebView2Loader.dll')]
    for item in native[arch]:
        assert machine(root / item) == expected, item
# Only delete files explicitly shipped by this build. Never recursively
# remove an installation directory or the user's network identity.
for folder in ('ui', 'notices'):
    entries = sorted((root / folder).rglob('*'), key=lambda p: len(p.parts), reverse=True)
    with open('remove-' + folder + '.nsh', 'w', encoding='utf-8') as out:
        for p in entries + [root / folder]:
            rel = p.relative_to(root).as_posix().replace('/', '\\')
            assert not any(c in rel for c in '"$*\n')
            print(('RMDir' if p.is_dir() else 'Delete') + ' "$INSTDIR\\' + rel + '"', file=out)
version = re.search(r'Version="(\d+)"', Path('Release.cs').read_text())[1]
sums = []
for target in ('amd64', 'arm64', 'universal'):
    cmd = ['makensis', '-V2', '-INPUTCHARSET', 'UTF8', '-DVERSION=' + version, '-DTARGET=' + target, 'setup.nsi']
    if os.name == 'nt':
        cmd = [v.replace('-', '/', 1) if v.startswith('-') else v for v in cmd]
    subprocess.run(cmd, check=True)
    dest = Path('Xtrim-Windows-' + target + '-Setup.exe')
    assert dest.read_bytes()[:2] == b'MZ'
    sums.append(hashlib.sha256(dest.read_bytes()).hexdigest() + '  ' + dest.name)
    print(dest, dest.stat().st_size, 'bytes')
Path('SHA256SUMS').write_text('\n'.join(sums) + '\n', encoding='ascii')
