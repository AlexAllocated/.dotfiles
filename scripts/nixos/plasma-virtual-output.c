/* Keep a KWin virtual output alive independently of Sunshine's capture stream.
 * The output has no VNC listener and this process never consumes video frames.
 * KScreen owns subsequent mode, scaling, placement, and HDR configuration. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wayland-client.h>

#include "zkde-screencast-unstable-v1-client-protocol.h"

static volatile sig_atomic_t stopping;
static struct zkde_screencast_unstable_v1 *manager;
static bool failed;

static void stop(int signal_number)
{
	(void)signal_number;
	stopping = 1;
}

static void global(void *data, struct wl_registry *registry, uint32_t name,
	const char *interface, uint32_t version)
{
	(void)data;
	if (strcmp(interface, zkde_screencast_unstable_v1_interface.name) == 0 && version >= 4) {
		manager = wl_registry_bind(registry, name, &zkde_screencast_unstable_v1_interface, 4);
	}
}

static void global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static void stream_closed(void *data, struct zkde_screencast_stream_unstable_v1 *stream)
{
	(void)data;
	(void)stream;
	fprintf(stderr, "KWin closed the Moonlight virtual output\n");
	failed = true;
	stopping = 1;
}

static void stream_created(void *data, struct zkde_screencast_stream_unstable_v1 *stream, uint32_t node)
{
	(void)data;
	(void)stream;
	fprintf(stderr, "Created Virtual-Moonlight (PipeWire node %u)\n", node);
}

static void stream_failed(void *data, struct zkde_screencast_stream_unstable_v1 *stream, const char *error)
{
	(void)data;
	(void)stream;
	fprintf(stderr, "KWin cannot create Moonlight virtual output: %s\n", error);
	failed = true;
	stopping = 1;
}

int main(int argc, char **argv)
{
	if (argc != 1) {
		fprintf(stderr, "Usage: %s\nCreates Virtual-Moonlight; configure it with kscreen-doctor.\n", argv[0]);
		return argc == 2 && strcmp(argv[1], "--help") == 0 ? 0 : 2;
	}
	struct sigaction action = {.sa_handler = stop};
	sigemptyset(&action.sa_mask);
	sigaction(SIGINT, &action, NULL);
	sigaction(SIGTERM, &action, NULL);
	struct wl_display *display = wl_display_connect(NULL);
	if (!display) {
		fprintf(stderr, "Cannot connect to the session Wayland display\n");
		return 1;
	}
	struct wl_registry *registry = wl_display_get_registry(display);
	const struct wl_registry_listener registry_listener = {global, global_remove};
	wl_registry_add_listener(registry, &registry_listener, NULL);
	if (wl_display_roundtrip(display) < 0 || !manager) {
		fprintf(stderr, "KWin screencast protocol v4 unavailable; check the installed desktop permission entry\n");
		wl_registry_destroy(registry);
		wl_display_disconnect(display);
		return 1;
	}
	struct zkde_screencast_stream_unstable_v1 *stream =
		zkde_screencast_unstable_v1_stream_virtual_output_with_description(manager,
			"Moonlight", "Moonlight iPad", 1920, 1080, wl_fixed_from_double(1.75),
			ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_HIDDEN);
	const struct zkde_screencast_stream_unstable_v1_listener stream_listener = {
		.closed = stream_closed,
		.created = stream_created,
		.failed = stream_failed,
	};
	zkde_screencast_stream_unstable_v1_add_listener(stream, &stream_listener, NULL);
	struct pollfd socket = {.fd = wl_display_get_fd(display), .events = POLLIN};
	while (!stopping) {
		if (wl_display_dispatch_pending(display) < 0 || wl_display_flush(display) < 0) {
			failed = true;
			break;
		}
		int result = poll(&socket, 1, 1000);
		if (result < 0) {
			if (errno == EINTR) {
				continue;
			}
			failed = true;
			break;
		}
		if (socket.revents & (POLLERR | POLLHUP | POLLNVAL)) {
			failed = true;
			break;
		}
		if ((socket.revents & POLLIN) && wl_display_dispatch(display) < 0) {
			failed = true;
			break;
		}
	}
	zkde_screencast_stream_unstable_v1_close(stream);
	zkde_screencast_unstable_v1_destroy(manager);
	wl_registry_destroy(registry);
	wl_display_flush(display);
	wl_display_disconnect(display);
	return failed ? 1 : 0;
}
