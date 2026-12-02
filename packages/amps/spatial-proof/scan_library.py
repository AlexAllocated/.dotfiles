#!/usr/bin/env python3
"""Read-only PE screening. GUID presence is a trace candidate, NOT support proof.

Absence is inconclusive (packing, dynamic loading, different APIs/builds). A Steam
manifest is installation metadata, not ownership or completeness verification.
"""
import argparse
import json
import mmap
from pathlib import Path
import re
import uuid

INTERFACES = {
    'ISpatialAudioClient': uuid.UUID('bbf8e066-aaaa-49be-9a4d-fd2a858ea27f').bytes_le,
    'ISpatialAudioObjectRenderStream': uuid.UUID('bab5f473-b423-477b-85f5-b5a332a04153').bytes_le,
}


def scan(audit, steamapps):
    for game in audit['games']:
        app_id = game.get('steam_id')
        if not app_id:
            continue
        manifest = steamapps / f'appmanifest_{app_id}.acf'
        game['local_manifest'] = manifest.is_file()
        game['binary_screen'] = {'meaning': 'Candidate evidence only, not runtime proof', 'hits': []}
        if not manifest.is_file():
            game['binary_screen']['status'] = 'not locally scanned'
            continue
        text = manifest.read_text()
        folder = re.search(r'"installdir"\s+"(.*?)"', text).group(1)
        game['build_id'] = re.search(r'"buildid"\s+"(.*?)"', text).group(1)
        base = steamapps / 'common' / folder
        count = 0
        for file in base.rglob('*'):
            if file.suffix.lower() not in ('.exe', '.dll') or not file.is_file() or not file.stat().st_size:
                continue
            with file.open('rb') as source, mmap.mmap(source.fileno(), 0, access=mmap.ACCESS_READ) as data:
                if data[:2] != b'MZ':
                    continue
                count += 1
                matches = [name for name, raw in INTERFACES.items() if data.find(raw) >= 0]
                if matches:
                    game['binary_screen']['hits'].append({'file': str(file.relative_to(base)), 'interfaces': matches})
        game['binary_screen']['status'] = 'scanned'
        game['binary_screen']['pe_files'] = count
    return audit


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('inventory', type=Path)
    parser.add_argument('steamapps', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = scan(json.loads(args.inventory.read_text()), args.steamapps)
    args.output.write_text(json.dumps(result, indent=2)+'\n')
