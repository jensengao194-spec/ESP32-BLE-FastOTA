# Build on the target OS. Keep Qt shared libraries replaceable in a directory.
import sys
from pathlib import Path
from PyInstaller.utils.hooks import copy_metadata

root = Path(SPECPATH)
for gui in (False, True):
    name = 'FastOTA' if gui else 'fastota-cli'
    entry = 'desktop_entry.py' if gui else 'cli_entry.py'
    packages = ['bleak']
    if gui:
        packages.extend(['PySide6-Essentials', 'shiboken6'])
    data = [item for package in packages for item in copy_metadata(package, recursive=True)]
    if gui:
        data.append((str(root / 'licenses'), 'licenses'))
        data.append((str(root / 'fastota' / 'fonts'), 'fastota/fonts'))
    a = Analysis([str(root / entry)], pathex=[str(root)], datas=data,
                 excludes=[] if gui else ['PySide6'])
    pyz = PYZ(a.pure)
    exe = EXE(pyz, a.scripts, [], exclude_binaries=True, name=name,
              console=not gui, upx=False)
    dist = COLLECT(exe, a.binaries, a.datas, name=name, upx=False)
    if gui and sys.platform == 'darwin':
        app = BUNDLE(dist, name='FastOTA.app', bundle_identifier='org.fastota.desktop',
                     info_plist={
                         'NSBluetoothAlwaysUsageDescription': 'Discover and update your selected FastOTA device.',
                         'NSBluetoothPeripheralUsageDescription': 'Connect to your selected FastOTA device.',
                     })
