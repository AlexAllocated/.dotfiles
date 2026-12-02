#!/usr/bin/env python3
"""Independent signal checks for the 600-block Windows client capture."""
from array import array
import json
import math
from pathlib import Path
import sys

x = array('f')
x.frombytes(Path(sys.argv[1]).read_bytes())
assert len(x) == 288960 * 2, f"Unexpected frame count {len(x)//2}"
assert all(math.isfinite(v) for v in x)
assert 0 < max(map(abs, x)) < 1
results = {}
for name, start, end in [('left', .1, .9), ('right', 1.1, 1.9),
                         ('above', 2.1, 2.9), ('behind', 3.1, 3.9),
                         ('mute', 4.1, 4.4), ('bed', 4.6, 4.9)]:
    block = x[int(start*48000)*2:int(end*48000)*2]
    energy = [sum(v*v for v in block[ear::2]) for ear in (0, 1)]
    results[name] = energy
assert results['left'][0] > 4*results['left'][1]
assert results['right'][1] > 4*results['right'][0]
assert results['mute'] == [0, 0]
assert min(results['bed']) > 0
assert sum(v*v for v in x[288000*2:288480*2]) > .001, 'Early Release dropped the final impulse'
# Height and rear cannot be distinguished by simple left/right balance.
# Require different impulse shapes, rather than pretending stereo panning is 3D.
above = x[105600*2:106200*2]
behind = x[153600*2:154200*2]
assert sum((a-b)**2 for a, b in zip(above, behind)) > .001
print(json.dumps({'pass': True, 'frames': len(x)//2, 'energy': results}, indent=2))
