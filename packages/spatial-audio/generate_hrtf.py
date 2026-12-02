#!/usr/bin/env python3
"""Sample libmysofa at 48 kHz. Generated data stays in the selected build directory.

Windows coordinates: right/up/back. SOFA coordinates: front/left/up.
Keep all FIR taps and incorporate the SOFA delays, in seconds, without truncation.
Dataset licensing remains that of the supplied SOFA file.
"""
import argparse
import ctypes as C
import hashlib
import json
import math
from pathlib import Path


def generate(library, sofa, output):
    expected = "2768ac841213a7ae11d1ea7fd0f25a69b39216102dc5dd913ea6ba0f0dc57e28"
    if hashlib.sha256(sofa.read_bytes()).hexdigest() != expected:
        raise ValueError("SOFA differs from the pinned, attributed KEMAR dataset")
    lib = C.CDLL(library)
    fptr = C.POINTER(C.c_float)
    lib.mysofa_open.argtypes = [C.c_char_p, C.c_float, C.POINTER(C.c_int), C.POINTER(C.c_int)]
    lib.mysofa_open.restype = C.c_void_p
    lib.mysofa_getfilter_float.argtypes = [C.c_void_p, C.c_float, C.c_float, C.c_float, fptr, fptr, fptr, fptr]
    lib.mysofa_close.argtypes = [C.c_void_p]
    length, error = C.c_int(), C.c_int()
    easy = lib.mysofa_open(str(sofa).encode(), 48000, C.byref(length), C.byref(error))
    if not easy:
        raise RuntimeError(f"SOFA load failed: {error.value}")
    entries = []
    try:
        for elevation in range(-90, 91, 15):
            for azimuth in (range(0, 360, 15) if abs(elevation) != 90 else [0]):
                az, el = math.radians(azimuth), math.radians(elevation)
                front, left, up = math.cos(el)*math.cos(az), math.cos(el)*math.sin(az), math.sin(el)
                l, r = (C.c_float*length.value)(), (C.c_float*length.value)()
                dl, dr = C.c_float(), C.c_float()
                lib.mysofa_getfilter_float(easy, front, left, up, l, r, C.byref(dl), C.byref(dr))
                filters = []
                for ir, delay in [(l, dl.value), (r, dr.value)]:
                    samples = delay * 48000
                    if samples < 0 or samples > 48000:
                        raise ValueError(f"Invalid SOFA delay: {delay}")
                    whole, fraction = int(samples), samples % 1
                    taps = [0.] * (length.value + whole + 1)
                    for i, sample in enumerate(ir):
                        taps[i+whole] += sample * (1-fraction)
                        taps[i+whole+1] += sample * fraction
                    filters.append(taps)
                entries.append(([-left, up, -front], filters))
    finally:
        lib.mysofa_close(easy)
    count = max(len(f) for _, fs in entries for f in fs)
    def floats(items):
        return ','.join(f'{v:.9e}f' for v in items)
    with output.open('w') as out:
        out.write(f'/* Generated from SOFA SHA256 {hashlib.sha256(sofa.read_bytes()).hexdigest()} */\n')
        out.write(f'#define HRTF_TAPS {count}\n#define HRTF_DIRECTIONS {len(entries)}\n')
        out.write('static const struct { float p[3]; float ir[2][HRTF_TAPS]; } hrtf_table[] = {\n')
        for pos, filters in entries:
            out.write('{{'+floats(pos)+'},{'+','.join('{'+floats(f)+'}' for f in filters)+'}},\n')
        out.write('};\n')
    print(json.dumps({'taps': count, 'directions': len(entries), 'rate': 48000, 'sofa_sha256': hashlib.sha256(sofa.read_bytes()).hexdigest()}))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('library')
    parser.add_argument('sofa', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    generate(args.library, args.sofa, args.output)
