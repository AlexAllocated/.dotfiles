#!/usr/bin/env python3
"""Exercise patched KWin selection and negotiated HDR metadata without hardware.

Compile the actual Sunshine function bodies with Wayland/PipeWire dependencies
stubbed. Cover removal/reappearance of the headless output and rejection before
any capture request, plus SDR and physical-display metadata isolation.
"""
from pathlib import Path
import os
import runpy
import shlex
import subprocess
import sys
import tempfile


helper = sys.argv[2] if len(sys.argv) > 2 else str(Path(__file__).with_name("sunshine-patch.py"))
block = runpy.run_path(helper)["block"]
source = Path(sys.argv[1])
kwin = (source / "src/platform/linux/kwingrab.cpp").read_text()
pipewire = (source / "src/platform/linux/pipewire.cpp").read_text()
video = (source / "src/video.cpp").read_text()

program = r'''
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
using namespace std::literals;
std::ostringstream test_log;
#define BOOST_LOG(level) test_log
constexpr uint32_t PW_ID_ANY = UINT32_MAX;
constexpr uint32_t SPA_ID_INVALID = UINT32_MAX;
constexpr int SPA_VIDEO_COLOR_PRIMARIES_BT2020 = 7;
constexpr int SPA_VIDEO_TRANSFER_SMPTE2084 = 14;
constexpr int ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED = 2;
struct wl_output {};
wl_output *captured = nullptr;
int requests = 0;
void *zkde_screencast_unstable_v1_stream_output(void *, wl_output *output, int) {
  captured = output;
  ++requests;
  return output;
}
void zkde_screencast_stream_unstable_v1_add_listener(void *, int *, void *) {}
struct screencast_permission_helper_t {
  static bool is_newly_initialized() { return false; }
};
struct output_parameter_t {
  std::string name;
  int pos_x = 0, pos_y = 0, width = 2560, height = 1440;
};
struct screencast_t {
  std::map<wl_output *, std::shared_ptr<output_parameter_t>> outputs;
  std::shared_ptr<output_parameter_t> out_params;
  void *kde_screencast_v1_ = this, *kde_screencast_stream_v1_ = nullptr;
  int stream_listener = 0;
  bool stream_failed = false;
  std::string stream_error_msg;
  uint32_t out_node_id = 123;
  uint64_t out_objectserial = SPA_ID_INVALID;
  int wait_for_stream() { return 0; }
  START
};
struct Coordinates { uint16_t x, y; };
struct SS_HDR_METADATA {
  Coordinates displayPrimaries[3], whitePoint;
  uint16_t maxDisplayLuminance, minDisplayLuminance;
  uint16_t maxContentLightLevel, maxFrameAverageLightLevel, maxFullFrameLuminance;
};
struct shared_state_t {
  std::atomic<int> color_primaries {0}, transfer_function {0};
  std::atomic<bool> stream_dead {false};
};
struct display_t {
  virtual bool is_hdr() = 0;
  virtual bool get_hdr_metadata(SS_HDR_METADATA &) = 0;
  virtual ~display_t() = default;
};
namespace pipewire {
struct pipewire_display_t : display_t {
  std::shared_ptr<shared_state_t> shared_state = std::make_shared<shared_state_t>();
  IS_HDR
  BASE_METADATA
};
}
struct kwin_t : pipewire::pipewire_display_t {
  std::unique_ptr<screencast_t> screencast = std::make_unique<screencast_t>();
  KWIN_METADATA
};
namespace config {
struct { std::string output_name, capture; } video;
}
namespace display_device {
std::string map_output_name(const std::string &s) { return s; }
}
namespace platf {
enum class mem_type_e { cuda };
std::vector<std::string> available;
std::vector<std::string> display_names(mem_type_e) { return available; }
}
REFRESH

enum {
  SPA_VIDEO_FORMAT_xBGR_210LE, SPA_VIDEO_FORMAT_ARGB_210LE,
  SPA_VIDEO_FORMAT_ABGR_210LE, SPA_VIDEO_FORMAT_RGBA_102LE,
  SPA_VIDEO_FORMAT_BGRA_102LE, SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_BGRx,
  SPA_VIDEO_FORMAT_NV12,
  DRM_FORMAT_XBGR2101010, DRM_FORMAT_BGRA1010102, DRM_FORMAT_RGBA1010102,
  DRM_FORMAT_ABGR2101010, DRM_FORMAT_ARGB2101010, DRM_FORMAT_ARGB8888, DRM_FORMAT_XRGB8888
};
struct format_map_t { uint64_t fourcc; int32_t pw_format; };
FORMAT_MAP;
struct spa_pod { int format; bool dmabuf; };
struct spa_pod_builder {};
struct AVRational { int num, den; };
std::vector<spa_pod> offered;
spa_pod *build_format_parameter(spa_pod_builder *, uint32_t, uint32_t, AVRational, int format, uint64_t *, int modifiers) {
  offered.push_back({format, modifiers > 0});
  return &offered.back();
}
struct dmabuf_format_info_t { int format; uint64_t *modifiers; int n_modifiers; };
std::vector<spa_pod> negotiate_formats(bool allow_hdr, bool use_dmabuf) {
  offered.clear(); offered.reserve(32);
  spa_pod_builder pod_builder;
  int width = 2560, height = 1440, n_params = 0;
  AVRational target_framerate {60, 1};
  std::array<const spa_pod *, 32> params;
  uint64_t modifier = 123;
  std::vector<dmabuf_format_info_t> dmabuf_infos;
  for (auto fmt : format_map) dmabuf_infos.push_back({fmt.pw_format, &modifier, 1});
  const int n_dmabuf_infos = dmabuf_infos.size();
  APPEND_FORMAT;
  DMABUF_FORMATS
  MEMORY_FORMATS
  assert(n_params == static_cast<int>(offered.size()));
  return offered;
}
struct spa_rectangle { uint32_t width, height; };
struct spa_video_info_raw {
  spa_rectangle size;
  int color_primaries, transfer_function, format = SPA_VIDEO_FORMAT_BGRA;
};
FORMAT_CHANGED
namespace platf {
struct img_t { int width, height; uint8_t *data = nullptr; int row_pitch = 0, pixel_pitch = 0; };
}
namespace egl { struct img_descriptor_t : platf::img_t {}; }
struct img_descriptor_t : egl::img_descriptor_t { bool data_owned = false; };
struct chunk_t { unsigned size = 0; };
struct data_t { chunk_t *chunk = nullptr; int type = 0; };
struct spa_buffer { data_t *datas = nullptr; };
struct pw_buffer { spa_buffer *buffer = nullptr; };
constexpr int SPA_DATA_DmaBuf = 1;
int loop_locks = 0;
void pw_thread_loop_lock(int) { ++loop_locks; }
void pw_thread_loop_unlock(int) { --loop_locks; }
struct receiver_t {
  int loop = 0;
  struct {
    std::mutex frame_mutex;
    struct { struct { spa_video_info_raw raw {}; } info; } format;
    std::shared_ptr<shared_state_t> shared = std::make_shared<shared_state_t>();
    pw_buffer *current_buffer = nullptr;
    std::vector<uint8_t> *front_buffer = nullptr;
    int local_stride = 0;
  } stream_data;
  void close_img_fds(egl::img_descriptor_t *) {}
  void fill_img_metadata(img_descriptor_t *, spa_buffer *) {}
  template<class T> void fill_img_dmabuf(img_descriptor_t *, spa_buffer *, T &) {}
  FILL_IMG
};

void check_exact_selection() {
  wl_output lg, virtual_output;
  auto lg_params = std::make_shared<output_parameter_t>();
  lg_params->name = "DP-1";
  auto virtual_params = std::make_shared<output_parameter_t>();
  virtual_params->name = "Virtual-Moonlight";
  screencast_t screen;
  screen.outputs = {{&lg, lg_params}};
  assert(screen.start("Virtual-Moonlight") == -1);
  assert(requests == 0 && captured == nullptr);
  // Empty-name automatic capture retains upstream behavior.
  assert(screen.start("") == 0 && captured == &lg);
  screen.outputs.emplace(&virtual_output, virtual_params);
  assert(screen.start("Virtual-Moonlight") == 0 && captured == &virtual_output);
  const int before = requests;
  screen.outputs.erase(&virtual_output);
  // Even stale out_params from an earlier capture cannot defeat exact lookup.
  assert(screen.start("Virtual-Moonlight") == -1 && requests == before);
  assert(screen.start("1") == -1 && requests == before);
  screen.outputs.clear();
  assert(screen.start("") == -1 && requests == before);
}

void check_reenumeration() {
  using platf::mem_type_e;
  config::video = {"Virtual-Moonlight", "kwin"};
  std::vector<std::string> names {"DP-1"};
  int index = 0;
  platf::available = {"DP-1", "Virtual-Moonlight"};
  refresh_displays(mem_type_e::cuda, names, index);
  assert(names.at(index) == "Virtual-Moonlight");
  platf::available = {"DP-1"};
  refresh_displays(mem_type_e::cuda, names, index);
  assert(names.size() == 1 && names.at(index) == "Virtual-Moonlight");
  platf::available.clear();
  refresh_displays(mem_type_e::cuda, names, index);
  assert(names.at(index) == "Virtual-Moonlight");
  platf::available = {"HDMI-A-1", "Virtual-Moonlight", "DP-1"};
  refresh_displays(mem_type_e::cuda, names, index);
  assert(names.at(index) == "Virtual-Moonlight");
  // Physical explicit KWin names also fail through to the exact backend.
  config::video.output_name = "DP-2";
  refresh_displays(mem_type_e::cuda, names, index);
  assert(names.size() == 1 && names.at(index) == "DP-2");
  // Preserve ordinary defaults and other capture backends.
  config::video.output_name.clear();
  names.clear(); index = -1;
  platf::available = {"DP-1", "HDMI-A-1"};
  refresh_displays(mem_type_e::cuda, names, index);
  assert(names.at(index) == "DP-1");
  config::video = {"unavailable", "wlr"};
  refresh_displays(mem_type_e::cuda, names, index);
  assert(names.at(index) == "DP-1");
}

void check_metadata() {
  kwin_t display;
  display.screencast->out_params = std::make_shared<output_parameter_t>();
  display.screencast->out_params->name = "Virtual-Moonlight";
  SS_HDR_METADATA metadata {};
  assert(!display.is_hdr());
  assert(!display.get_hdr_metadata(metadata));
  assert(metadata.maxDisplayLuminance == 0);
  display.shared_state->color_primaries = SPA_VIDEO_COLOR_PRIMARIES_BT2020;
  assert(!display.is_hdr() && !display.get_hdr_metadata(metadata));
  display.shared_state->color_primaries = 0;
  display.shared_state->transfer_function = SPA_VIDEO_TRANSFER_SMPTE2084;
  assert(!display.is_hdr() && !display.get_hdr_metadata(metadata));
  display.shared_state->color_primaries = SPA_VIDEO_COLOR_PRIMARIES_BT2020;
  assert(display.is_hdr() && display.get_hdr_metadata(metadata));
  assert(metadata.maxDisplayLuminance == 1000 && metadata.minDisplayLuminance == 0);
  assert(metadata.maxContentLightLevel == 0 && metadata.maxFrameAverageLightLevel == 0);
  assert(metadata.maxFullFrameLuminance == 0);
  assert(metadata.displayPrimaries[0].x == 35400 && metadata.displayPrimaries[0].y == 14600);
  assert(metadata.displayPrimaries[1].x == 8500 && metadata.displayPrimaries[1].y == 39850);
  assert(metadata.displayPrimaries[2].x == 6550 && metadata.displayPrimaries[2].y == 2300);
  assert(metadata.whitePoint.x == 15635 && metadata.whitePoint.y == 16450);
  display.screencast->out_params->name = "DP-1";
  assert(display.get_hdr_metadata(metadata) && metadata.maxDisplayLuminance == 4000);
  assert(metadata.minDisplayLuminance == 1);
  display.screencast.reset();
  assert(display.get_hdr_metadata(metadata) && metadata.maxDisplayLuminance == 4000);
}
void check_capture_negotiation() {
  for (bool dmabuf : {false, true}) {
    auto sdr = negotiate_formats(false, dmabuf);
    assert(sdr.size() == (dmabuf ? 4 : 2));
    for (auto format : sdr) {
      assert(format.format == SPA_VIDEO_FORMAT_BGRA || format.format == SPA_VIDEO_FORMAT_BGRx);
    }
    auto hdr = negotiate_formats(true, dmabuf);
    assert(hdr.size() == (dmabuf ? 14 : 7));
    assert(hdr.front().format == SPA_VIDEO_FORMAT_xBGR_210LE);
    assert(hdr.front().dmabuf == dmabuf);
    assert(hdr.back().format == SPA_VIDEO_FORMAT_BGRx); // Preserve SDR fallback.
  }
}
void check_capture_reinit() {
  receiver_t receiver;
  auto &format = receiver.stream_data.format.info.raw;
  format = {{2560,1440}, SPA_VIDEO_COLOR_PRIMARIES_BT2020, SPA_VIDEO_TRANSFER_SMPTE2084};
  img_descriptor_t image;
  image.width = 2560; image.height = 1440;
  const int primaries = format.color_primaries, transfer = format.transfer_function;
  assert(receiver.fill_img(&image, primaries, transfer));
  format.size.width = 1920;
  assert(!receiver.fill_img(&image, primaries, transfer));
  format.size = {2560,1080};
  assert(!receiver.fill_img(&image, primaries, transfer));
  format.size = {0,0};
  assert(receiver.fill_img(&image, primaries, transfer)); // Transient unset size is not a restart loop.
  format.size = {2560,1440};
  format.color_primaries = 0;
  assert(!receiver.fill_img(&image, primaries, transfer));
  format.color_primaries = primaries;
  format.transfer_function = 0;
  assert(!receiver.fill_img(&image, primaries, transfer));
  assert(receiver.fill_img(&image, primaries, 0)); // Recreated encoder accepts new SDR transfer.
  assert(loop_locks == 0); // Every early return releases PipeWire's loop lock.
}
int main() {
  check_exact_selection();
  check_reenumeration();
  check_metadata();
  check_capture_negotiation();
  check_capture_reinit();
}
'''
for token, body in {
    "START": block(kwin, "int start(const std::string_view &output_name)"),
    "IS_HDR": block(pipewire, "bool is_hdr() override"),
    "BASE_METADATA": block(pipewire, "bool get_hdr_metadata(SS_HDR_METADATA &metadata) override"),
    "KWIN_METADATA": block(kwin, "bool get_hdr_metadata(SS_HDR_METADATA &metadata) override"),
    "REFRESH": block(video, "void refresh_displays("),
    "FORMAT_MAP": block(pipewire, "static constexpr std::array<format_map_t, 7> format_map ="),
    "APPEND_FORMAT": block(pipewire, "auto append_format ="),
    "DMABUF_FORMATS": block(block(pipewire, "int ensure_stream("), "if (use_dmabuf)"),
    "MEMORY_FORMATS": block(block(pipewire, "int ensure_stream("), "for (const auto &fmt : format_map)"),
    "FORMAT_CHANGED": block(pipewire, "static bool capture_format_changed("),
    "FILL_IMG": block(pipewire, "bool fill_img("),
}.items():
    program = program.replace(token, body)

with tempfile.TemporaryDirectory(prefix="sunshine-kwin-test-") as directory:
    cpp = Path(directory) / "check.cpp"
    binary = Path(directory) / "check"
    cpp.write_text(program)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    subprocess.run([*compiler, "-std=c++23", "-Wall", "-Wextra", str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("Sunshine KWin selection, HDR/SDR negotiation, metadata, and capture reinit checks passed")
