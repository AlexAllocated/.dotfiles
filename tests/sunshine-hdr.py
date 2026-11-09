#!/usr/bin/env python3
"""Exercise the actual HDR metadata callback without a display or encoder."""
from pathlib import Path
import os
import runpy
import shlex
import subprocess
import sys
import tempfile

helper = sys.argv[2] if len(sys.argv) > 2 else str(Path(__file__).with_name('sunshine-patch.py'))
block = runpy.run_path(helper)['block']
source = (Path(sys.argv[1]) / 'src/platform/linux/wlgrab.cpp').read_text()
callback = block(source, '[](void *data, niri_hdr_capture_manager_v1 *, zwlr_screencopy_manager_v1 *,')
program = r'''
#include <cassert>
#include <cstdint>
struct niri_hdr_capture_manager_v1 {};
struct zwlr_screencopy_manager_v1 {};
struct Coordinates { uint16_t x, y; };
struct Metadata {
  Coordinates displayPrimaries[3], whitePoint;
  uint16_t maxDisplayLuminance, minDisplayLuminance;
  uint16_t maxContentLightLevel, maxFrameAverageLightLevel;
};
struct wlr_t { Metadata hdr_metadata {}; bool hdr_enabled = false; };
int main() {
  auto configure = CALLBACK;
  wlr_t display;
  configure(&display, nullptr, nullptr, 203, 1000, 50, 400);
  assert(display.hdr_enabled);
  auto m = display.hdr_metadata;
  assert(m.maxDisplayLuminance == 1000 && m.maxContentLightLevel == 1000);
  assert(m.minDisplayLuminance == 50 && m.maxFrameAverageLightLevel == 400);
  assert(m.displayPrimaries[0].x == 35400 && m.displayPrimaries[0].y == 14600);
  assert(m.displayPrimaries[1].x == 8500 && m.displayPrimaries[1].y == 39850);
  assert(m.displayPrimaries[2].x == 6550 && m.displayPrimaries[2].y == 2300);
  assert(m.whitePoint.x == 15635 && m.whitePoint.y == 16450);
  const uint32_t invalid[][4] = {
    {0,1000,0,400}, {1001,1000,0,400}, {203,10001,0,400},
    {203,1000,65536,400}, {203,1000,0,1001}, {203,0,0,0}
  };
  for (auto &args : invalid) {
    display = {};
    configure(&display, nullptr, nullptr, args[0], args[1], args[2], args[3]);
    assert(!display.hdr_enabled);
    assert(display.hdr_metadata.maxDisplayLuminance == 0);
  }
}
'''.replace('CALLBACK', callback)
with tempfile.TemporaryDirectory(prefix='sunshine-hdr-test-') as directory:
    cpp = Path(directory) / 'check.cpp'
    binary = Path(directory) / 'check'
    cpp.write_text(program)
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    subprocess.run([*compiler, '-std=c++23', '-Wall', '-Wextra', str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('Sunshine HDR metadata checks passed')
