/* Private-runtime test client: paint sRGB white, or capture the independent
 * Virtual-Moonlight output and report negotiated metadata plus actual pixels. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>
#include "xdg-shell-client-protocol.h"
#include "color-management-v1-client-protocol.h"
#include "zkde-screencast-unstable-v1-client-protocol.h"

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_output *target_output;
static struct zkde_screencast_unstable_v1 *manager;
static uint32_t node_id;
static struct wl_surface *surface;
static int surface_width = 512, surface_height = 512;
static struct pw_main_loop *loop;
static struct pw_stream *capture;
static struct spa_video_info_raw format;
static bool hdr;
static bool received_frame;
static bool paint_hdr;
static bool paint_alpha;
static bool paint_pattern;
static struct wp_color_manager_v1 *color_manager;
static bool image_ready;

static void color_supported(void *d, struct wp_color_manager_v1 *m, uint32_t value) { (void)d; (void)m; (void)value; }
static void color_done(void *d, struct wp_color_manager_v1 *m) { (void)d; (void)m; }
static const struct wp_color_manager_v1_listener color_listener = {
	color_supported, color_supported, color_supported, color_supported, color_done
};
static void image_failed(void *d, struct wp_image_description_v1 *image, uint32_t cause, const char *message)
{
	(void)d; (void)image; fprintf(stderr, "HDR image rejected %u: %s\n", cause, message); exit(6);
}
static void image_available(void *d, struct wp_image_description_v1 *image, uint32_t identity)
{
	(void)d; (void)image; (void)identity; image_ready = true;
}
static const struct wp_image_description_v1_listener image_listener = {.failed = image_failed, .ready = image_available};

static void output_geometry(void *d, struct wl_output *o, int32_t x, int32_t y,
	int32_t pw, int32_t ph, int32_t subpixel, const char *make, const char *model, int32_t transform)
{
	(void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)subpixel; (void)make; (void)model; (void)transform;
}
static void output_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t hz)
{
	(void)d; (void)o; (void)flags; (void)w; (void)h; (void)hz;
}
static void output_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void output_scale(void *d, struct wl_output *o, int32_t factor) { (void)d; (void)o; (void)factor; }
static void output_name(void *d, struct wl_output *o, const char *name)
{
	(void)d;
	if (!strcmp(name, "Virtual-Moonlight")) target_output = o;
}
static void output_description(void *d, struct wl_output *o, const char *name) { (void)d; (void)o; (void)name; }
static const struct wl_output_listener output_listener = {
	output_geometry, output_mode, output_done, output_scale, output_name, output_description
};
static void ping(void *d, struct xdg_wm_base *base, uint32_t serial) { (void)d; xdg_wm_base_pong(base, serial); }
static const struct xdg_wm_base_listener wm_listener = {ping};
static void global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
	(void)data;
	if (!strcmp(interface, "wl_output") && version >= 4) {
		struct wl_output *output = wl_registry_bind(registry, name, &wl_output_interface, 4);
		wl_output_add_listener(output, &output_listener, NULL);
	} else if (!strcmp(interface, "zkde_screencast_unstable_v1")) {
		manager = wl_registry_bind(registry, name, &zkde_screencast_unstable_v1_interface, 4);
	} else if (!strcmp(interface, "wl_compositor")) {
		compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
	} else if (!strcmp(interface, "wl_shm")) {
		shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (!strcmp(interface, "xdg_wm_base")) {
		wm = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(wm, &wm_listener, NULL);
	} else if (!strcmp(interface, "wp_color_manager_v1")) {
		color_manager = wl_registry_bind(registry, name, &wp_color_manager_v1_interface, 1);
		wp_color_manager_v1_add_listener(color_manager, &color_listener, NULL);
	}
}
static void global_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener registry_listener = {global, global_remove};

static void configure(void *data, struct xdg_surface *xdg_surface, uint32_t serial)
{
	(void)data;
	xdg_surface_ack_configure(xdg_surface, serial);
	const size_t size = (size_t)surface_width * surface_height * 4;
	int fd = memfd_create("private-white-surface", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size)) exit(2);
	uint32_t *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (pixels == MAP_FAILED) exit(2);
	// PQ192/255 encodes roughly1000nits, a known highlight above203nitSDRwhite.
	for (size_t i = 0; i < size / 4; ++i) {
		pixels[i] = paint_hdr ? 0xffc0c0c0 : (paint_alpha ? 0x80808080 : 0xffffffff);
		if (paint_pattern) {
			int x = i % surface_width, y = i / surface_width;
			if (x < surface_width / 3 && y < surface_height / 3) pixels[i] = 0xffff0000;
			if (x > surface_width * 2 / 3 && y < surface_height / 3) pixels[i] = 0xff00ff00;
			if (x < surface_width / 3 && y > surface_height * 2 / 3) pixels[i] = 0xff0000ff;
			if (x > surface_width * 2 / 3 && y > surface_height * 2 / 3) pixels[i] = 0xff000000;
		}
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, surface_width, surface_height, surface_width * 4,
		paint_alpha ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	munmap(pixels, size);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, surface_width, surface_height);
	wl_surface_commit(surface);
}
static const struct xdg_surface_listener surface_listener = {configure};
static void toplevel_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states)
{
	(void)d; (void)t; (void)states;
	if (w > 0 && h > 0) { surface_width = w; surface_height = h; }
}
static void toplevel_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; exit(0); }
static const struct xdg_toplevel_listener toplevel_listener = {.configure = toplevel_configure, .close = toplevel_close};

static void stream_closed(void *d, struct zkde_screencast_stream_unstable_v1 *s) { (void)d; (void)s; exit(3); }
static void stream_created(void *d, struct zkde_screencast_stream_unstable_v1 *s, uint32_t node)
{
	(void)d; (void)s; node_id = node;
}
static void stream_failed(void *d, struct zkde_screencast_stream_unstable_v1 *s, const char *error)
{
	(void)d; (void)s; fprintf(stderr, "KWin capture failed: %s\n", error); exit(3);
}
static const struct zkde_screencast_stream_unstable_v1_listener stream_listener = {
	.closed = stream_closed, .created = stream_created, .failed = stream_failed
};

static void state_changed(void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
	(void)data; (void)old;
	fprintf(stderr, "capture state=%s %s\n", pw_stream_state_as_string(state), error ? error : "");
	if (state == PW_STREAM_STATE_ERROR) pw_main_loop_quit(loop);
}

static void param_changed(void *data, uint32_t id, const struct spa_pod *param)
{
	(void)data;
	if (id != SPA_PARAM_Format || !param) return;
	if (spa_format_video_raw_parse(param, &format) < 0) exit(4);
	fprintf(stderr, "format=%u primaries=%u transfer=%u %ux%u\n", format.format, format.color_primaries,
		format.transfer_function, format.size.width, format.size.height);
	if (hdr && (format.format != SPA_VIDEO_FORMAT_xBGR_210LE
		|| format.color_primaries != SPA_VIDEO_COLOR_PRIMARIES_BT2020
		|| format.transfer_function != SPA_VIDEO_TRANSFER_SMPTE2084)) exit(4);
	if (!hdr && (format.format != SPA_VIDEO_FORMAT_BGRA || format.transfer_function == SPA_VIDEO_TRANSFER_SMPTE2084)) exit(4);
	uint8_t buffer[1024];
	struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
	const struct spa_pod *params[] = {
		spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
			SPA_PARAM_BUFFERS_dataType, SPA_POD_Int((1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr)))
	};
	pw_stream_update_params(capture, params, 1);
}

static void read_rgb(const struct spa_data *image, uint32_t x, uint32_t y, unsigned *rgb)
{
	const unsigned char *pixels = (const unsigned char *)image->data + image->chunk->offset;
	uint32_t pixel;
	memcpy(&pixel, pixels + y * image->chunk->stride + x * 4, 4);
	rgb[0] = hdr ? pixel & 1023 : (pixel >> 16) & 255;
	rgb[1] = hdr ? (pixel >> 10) & 1023 : (pixel >> 8) & 255;
	rgb[2] = hdr ? (pixel >> 20) & 1023 : pixel & 255;
}

static void process(void *data)
{
	(void)data;
	struct pw_buffer *buffer = pw_stream_dequeue_buffer(capture);
	if (!buffer) return;
	struct spa_buffer *spa = buffer->buffer;
	if (spa->n_datas && spa->datas[0].data && spa->datas[0].chunk->size && format.size.width && format.size.height) {
		const struct spa_data *image = &spa->datas[0];
		unsigned rgb[3], corners[4][3];
		read_rgb(image, format.size.width / 2, format.size.height / 2, rgb);
		unsigned r = rgb[0], g = rgb[1], b = rgb[2];
		// Ignore a possible first black frame before the fullscreen white client paints.
		if (r > 10 && g > 10 && b > 10) {
			printf("{\"format\":%u,\"primaries\":%u,\"transfer\":%u,\"width\":%u,\"height\":%u,\"r\":%u,\"g\":%u,\"b\":%u,\"data_type\":%u,\"corners\":[",
				format.format, format.color_primaries, format.transfer_function, format.size.width, format.size.height, r, g, b, image->type);
			for (unsigned i = 0; i < 4; ++i) {
				read_rgb(image, format.size.width * (i % 2 ? 5 : 1) / 6,
					format.size.height * (i / 2 ? 5 : 1) / 6, corners[i]);
				printf("%s[%u,%u,%u]", i ? "," : "", corners[i][0], corners[i][1], corners[i][2]);
			}
			printf("]}\n");
			received_frame = true;
			pw_main_loop_quit(loop);
		}
	}
	pw_stream_queue_buffer(capture, buffer);
}
static const struct pw_stream_events events = {
	PW_VERSION_STREAM_EVENTS, .state_changed = state_changed, .param_changed = param_changed, .process = process
};

int main(int argc, char **argv)
{
	if (argc != 2 || (strcmp(argv[1], "hdr") && strcmp(argv[1], "sdr") && strcmp(argv[1], "paint")
		&& strcmp(argv[1], "paint-hdr") && strcmp(argv[1], "paint-alpha") && strcmp(argv[1], "paint-pattern"))) return 2;
	hdr = !strcmp(argv[1], "hdr");
	paint_hdr = !strcmp(argv[1], "paint-hdr");
	paint_alpha = !strcmp(argv[1], "paint-alpha");
	paint_pattern = !strcmp(argv[1], "paint-pattern");
	display = wl_display_connect(NULL);
	if (!display) return 2;
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	if (wl_display_roundtrip(display) < 0 || wl_display_roundtrip(display) < 0 || !target_output) return 2;
	if (!strcmp(argv[1], "paint") || paint_hdr || paint_alpha || paint_pattern) {
		if (!compositor || !shm || !wm) return 2;
		surface = wl_compositor_create_surface(compositor);
		if (paint_hdr) {
			if (!color_manager) return 6;
			struct wp_image_description_creator_params_v1 *creator = wp_color_manager_v1_create_parametric_creator(color_manager);
			wp_image_description_creator_params_v1_set_tf_named(creator, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ);
			wp_image_description_creator_params_v1_set_primaries_named(creator, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020);
			wp_image_description_creator_params_v1_set_luminances(creator, 0, 10000, 203);
			wp_image_description_creator_params_v1_set_mastering_luminance(creator, 0, 1000);
			struct wp_image_description_v1 *image = wp_image_description_creator_params_v1_create(creator);
			wp_image_description_v1_add_listener(image, &image_listener, NULL);
			while (!image_ready) if (wl_display_dispatch(display) < 0) return 6;
			struct wp_color_management_surface_v1 *color_surface = wp_color_manager_v1_get_surface(color_manager, surface);
			wp_color_management_surface_v1_set_image_description(color_surface, image, WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL);
		}
		struct xdg_surface *xdg_surface = xdg_wm_base_get_xdg_surface(wm, surface);
		xdg_surface_add_listener(xdg_surface, &surface_listener, NULL);
		struct xdg_toplevel *toplevel = xdg_surface_get_toplevel(xdg_surface);
		xdg_toplevel_add_listener(toplevel, &toplevel_listener, NULL);
		xdg_toplevel_set_app_id(toplevel, "org.local.plasma-hdr-test-white");
		xdg_toplevel_set_title(toplevel, "Private HDR test white");
		xdg_toplevel_set_fullscreen(toplevel, target_output);
		wl_surface_commit(surface);
		while (wl_display_dispatch(display) >= 0) {}
		return 0;
	}
	if (!manager) return 2;
	struct zkde_screencast_stream_unstable_v1 *stream = zkde_screencast_unstable_v1_stream_output(manager, target_output, ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_HIDDEN);
	zkde_screencast_stream_unstable_v1_add_listener(stream, &stream_listener, NULL);
	while (!node_id) if (wl_display_dispatch(display) < 0) return 3;
	pw_init(&argc, &argv);
	loop = pw_main_loop_new(NULL);
	capture = pw_stream_new_simple(pw_main_loop_get_loop(loop), "private-hdr-capture-probe",
		pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen", NULL), &events, NULL);
	uint8_t storage[1024];
	struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage, sizeof(storage));
	struct spa_pod_frame frame;
	spa_pod_builder_push_object(&builder, &frame, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
	spa_pod_builder_add(&builder,
		SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
		SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
		SPA_FORMAT_VIDEO_format, SPA_POD_Id(hdr ? SPA_VIDEO_FORMAT_xBGR_210LE : SPA_VIDEO_FORMAT_BGRA), 0);
	if (hdr) spa_pod_builder_add(&builder,
		SPA_FORMAT_VIDEO_colorPrimaries, SPA_POD_Id(SPA_VIDEO_COLOR_PRIMARIES_BT2020),
		SPA_FORMAT_VIDEO_transferFunction, SPA_POD_Id(SPA_VIDEO_TRANSFER_SMPTE2084), 0);
	const struct spa_pod *params[] = {spa_pod_builder_pop(&builder, &frame)};
	if (pw_stream_connect(capture, PW_DIRECTION_INPUT, node_id, PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS, params, 1) < 0) return 4;
	pw_main_loop_run(loop);
	pw_stream_destroy(capture);
	pw_main_loop_destroy(loop);
	zkde_screencast_stream_unstable_v1_close(stream);
	wl_display_roundtrip(display);
	wl_display_disconnect(display);
	return received_frame ? 0 : 5;
}
