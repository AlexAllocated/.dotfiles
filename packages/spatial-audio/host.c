/* SPDX-License-Identifier: LGPL-2.1-or-later */
#define _GNU_SOURCE
#include "transport.h"
#include "filter.h"
#include "tracking.h"
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HOST_STREAMS 16
#define PCM_BLOCKS 16
struct pcm_block
{
    uint32_t frames;
    float samples[SP_MAX_FRAMES * 2];
};
struct stream
{
    struct host *host;
    struct sp_connection *connection;
    struct sp_renderer *renderer;
    struct pw_stream *output;
    struct sp_bridge *bridge;
    struct sp_filter *filter;
    pthread_t worker;
    _Atomic int stop, failed, started;
    _Atomic uint64_t written, read, underruns;
    struct pcm_block blocks[PCM_BLOCKS];
    uint32_t offset;
    int published_active;
    _Atomic int tracking_state;
    int published_tracking;
};
struct host
{
    struct pw_main_loop *loop;
    struct stream *streams[HOST_STREAMS];
    int aligned;
    _Atomic(struct sp_tracker *) tracker;
};

static uint64_t now_ns(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}
static void *render_worker(void *arg)
{
    struct stream *s = arg;
    struct sp_packet *packet = malloc(sizeof(*packet));
    struct sp_object objects[SP_MAX_OBJECTS];
    float raw[SP_MAX_FRAMES * SP_CHANNELS];
    uint64_t expected = 0;
    int first = 1;
    unsigned recenter = 0;
    if (!packet)
    {
        atomic_store(&s->failed, 1);
        return NULL;
    }
    while (!atomic_load(&s->stop))
    {
        uint64_t write = atomic_load_explicit(&s->written, memory_order_relaxed);
        uint64_t read = atomic_load_explicit(&s->read, memory_order_acquire);
        int result;
        if (s->bridge)
        {
            struct sp_pose pose = { .orientation = { 0, 0, 0, 1 } };
            struct sp_tracker *tracker = atomic_load(&s->host->tracker);
            int state = -1;
            if (sp_filter_tracking(s->filter))
                state = tracker ? sp_tracker_snapshot(tracker, &pose) : SP_TRACKING_UNAVAILABLE;
            sp_bridge_pose(s->bridge, &pose);
            if (recenter != sp_filter_recenter(s->filter))
            {
                recenter = sp_filter_recenter(s->filter);
                sp_bridge_recenter(s->bridge);
            }
            atomic_store(&s->tracking_state, state);
            result = sp_consume(s->connection, packet);
            if (result < 0 || (result > 0 && sp_bridge_submit(s->bridge, packet, now_ns())))
            {
                atomic_store(&s->failed, 1);
                break;
            }
            if (!sp_bridge_service(s->bridge) && !result)
                usleep(500);
            continue;
        }
        if (write - read == PCM_BLOCKS)
        {
            usleep(500);
            continue;
        }
        result = sp_consume(s->connection, packet);
        if (!result)
        {
            usleep(500);
            continue;
        }
        if (result < 0 || (!first && packet->frame != expected))
        {
            atomic_store(&s->failed, 1);
            break;
        }
        first = 0;
        expected = packet->frame + packet->frames;
        for (unsigned i = 0; i < packet->count; ++i)
        {
            const struct sp_record *record = &packet->objects[i];
            objects[i] = (struct sp_object) { .id = record->id,
                .samples = record->samples,
                .frames = record->frames,
                .bed = record->bed,
                .gain = record->gain,
                .emitter = record->emitter };
            memcpy(objects[i].position, record->position, sizeof(record->position));
        }
        struct pcm_block *block = &s->blocks[write % PCM_BLOCKS];
        if (sp_render(s->renderer, objects, packet->count, packet->frames, now_ns(), raw, block->samples))
        {
            atomic_store(&s->failed, 1);
            break;
        }
        block->frames = packet->frames;
        atomic_store_explicit(&s->written, write + 1, memory_order_release);
    }
    free(packet);
    return NULL;
}
/* PipeWire's real-time callback only copies bounded, pre-rendered PCM. */
static void process(void *arg)
{
    struct stream *s = arg;
    struct pw_buffer *buffer = pw_stream_dequeue_buffer(s->output);
    if (!buffer)
        return;
    if (!buffer->buffer->n_datas || !buffer->buffer->datas[0].data)
    {
        pw_stream_queue_buffer(s->output, buffer);
        return;
    }
    struct spa_data *data = &buffer->buffer->datas[0];
    float *out = data->data;
    uint32_t frames = data->maxsize / (2 * sizeof(float)), done = 0;
    if (buffer->requested && buffer->requested < frames)
        frames = buffer->requested;
    memset(out, 0, frames * 2 * sizeof(float));
    uint64_t read = atomic_load_explicit(&s->read, memory_order_relaxed);
    uint64_t write = atomic_load_explicit(&s->written, memory_order_acquire);
    /* Cover a whole device quantum plus one application update, even when
     * PipeWire and the Windows application use different block sizes. */
    if (!atomic_load(&s->started) && read != write)
    {
        uint32_t buffered = 0;
        for (uint64_t cursor = read; cursor != write; ++cursor)
            buffered += s->blocks[cursor % PCM_BLOCKS].frames;
        if (buffered >= frames + s->blocks[read % PCM_BLOCKS].frames)
            atomic_store(&s->started, 1);
    }
    if (frames > SP_MAX_FRAMES * (PCM_BLOCKS - 1))
        atomic_store(&s->failed, 1);
    if (atomic_load(&s->started) && !atomic_load(&s->failed))
        while (done < frames)
        {
            write = atomic_load_explicit(&s->written, memory_order_acquire);
            if (read == write)
            {
                atomic_fetch_add(&s->underruns, 1);
                break;
            }
            struct pcm_block *block = &s->blocks[read % PCM_BLOCKS];
            uint32_t count = block->frames - s->offset;
            if (count > frames - done)
                count = frames - done;
            memcpy(out + done * 2, block->samples + s->offset * 2, count * 2 * sizeof(float));
            done += count;
            s->offset += count;
            if (s->offset == block->frames)
            {
                s->offset = 0;
                ++read;
                atomic_store_explicit(&s->read, read, memory_order_release);
            }
        }
    data->chunk->offset = 0;
    data->chunk->stride = 2 * sizeof(float);
    data->chunk->size = frames * 2 * sizeof(float);
    pw_stream_queue_buffer(s->output, buffer);
}
static const struct pw_stream_events stream_events = { PW_VERSION_STREAM_EVENTS, .process = process };
static void destroy_stream(struct stream *s)
{
    atomic_store(&s->stop, 1);
    pthread_join(s->worker, NULL);
    if (s->output)
        pw_stream_destroy(s->output);
    sp_filter_destroy(s->filter);
    sp_bridge_destroy(s->bridge);
    sp_destroy(s->renderer);
    sp_disconnect(s->connection);
    free(s);
}
static void accept_stream(void *arg, int fd, uint32_t mask)
{
    struct host *host = arg;
    struct sp_connection *connection = sp_accept(fd);
    struct stream *s;
    unsigned slot;
    char identity[32], name[64], generation[17];
    uint8_t pod_buffer[1024];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(pod_buffer, sizeof(pod_buffer));
    const struct spa_pod *format;
    (void)mask;
    if (!connection)
        return;
    for (slot = 0; slot < HOST_STREAMS && host->streams[slot]; ++slot)
    {
    }
    if (slot == HOST_STREAMS)
    {
        sp_disconnect(connection);
        return;
    }
    s = calloc(1, sizeof(*s));
    if (!s)
    {
        sp_disconnect(connection);
        return;
    }
    s->connection = connection;
    s->host = host;
    if (host->aligned)
        s->bridge = sp_bridge_create();
    else
        s->renderer = sp_create(48000);
    atomic_init(&s->stop, 0);
    atomic_init(&s->failed, 0);
    atomic_init(&s->started, 0);
    atomic_init(&s->written, 0);
    atomic_init(&s->read, 0);
    atomic_init(&s->underruns, 0);
    atomic_init(&s->tracking_state, -1);
    s->published_tracking = -2;
    snprintf(identity, sizeof(identity), "%016" PRIx64, sp_stream_id(connection));
    snprintf(name, sizeof(name), "spatial.%s", identity);
    snprintf(generation, sizeof(generation), "%016" PRIx64, sp_generation(connection));
    if (host->aligned)
    {
        if (!s->bridge
            || !(s->filter = sp_filter_create(pw_main_loop_get_loop(host->loop), identity, s->bridge)))
            goto fail;
        goto start_worker;
    }
    s->output = pw_stream_new_simple(pw_main_loop_get_loop(host->loop), name,
        pw_properties_new(PW_KEY_NODE_NAME, name, PW_KEY_NODE_DESCRIPTION, "Spatial object listening",
            PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_ROLE, "Game",
            PW_KEY_MEDIA_CLASS, "Stream/Output/Audio", PW_KEY_NODE_AUTOCONNECT, "false",
            PW_KEY_AUDIO_CHANNELS, "2", "audio.position", "[ FL FR ]", PW_KEY_NODE_RATE, "1/48000",
            "node.virtual", "true", "node.always-process", "true", "node.want-driver", "true",
            "adapter.auto-port-config", "{ mode = dsp monitor = false position = preserve }",
            "spatial.stream", identity, "spatial.generation", generation, "spatial.kind", "objects", "spatial.active", "false", NULL),
        &stream_events, s);
    if (!s->renderer || !s->output)
        goto fail;
    format = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat,
        &SPA_AUDIO_INFO_RAW_INIT(.format = SPA_AUDIO_FORMAT_F32, .rate = 48000, .channels = 2,
            .position = { SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR }));
    if (pw_stream_connect(s->output, PW_DIRECTION_OUTPUT, PW_ID_ANY,
            PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS, &format, 1)
        < 0)
        goto fail;
start_worker:
    if (pthread_create(&s->worker, NULL, render_worker, s))
        goto fail;
    host->streams[slot] = s;
    fprintf(stderr, "Connected spatial stream %s from pid %d\n", identity, sp_peer_pid(connection));
    return;
fail:
    if (s->output)
        pw_stream_destroy(s->output);
    sp_filter_destroy(s->filter);
    sp_bridge_destroy(s->bridge);
    sp_destroy(s->renderer);
    sp_disconnect(connection);
    free(s);
}
static void tick(void *arg, uint64_t expirations)
{
    struct host *host = arg;
    (void)expirations;
    for (unsigned i = 0; i < HOST_STREAMS; ++i)
    {
        struct stream *s = host->streams[i];
        if (!s)
            continue;
        const char *error = NULL;
        if (!sp_connection_alive(s->connection) || atomic_load(&s->failed)
            || (s->output && pw_stream_get_state(s->output, &error) == PW_STREAM_STATE_ERROR)
            || (s->filter && sp_filter_failed(s->filter)))
        {
            fprintf(stderr, "Closed spatial stream %016" PRIx64 ", underruns=%" PRIu64 "\n",
                sp_stream_id(s->connection), atomic_load(&s->underruns));
            destroy_stream(s);
            host->streams[i] = NULL;
            continue;
        }
        int active = s->bridge ? sp_bridge_matched(s->bridge)
                               : atomic_load(&s->started) && !atomic_load(&s->underruns);
        if (active != s->published_active)
        {
            struct spa_dict_item item = { "spatial.active", active ? "true" : "false" };
            struct spa_dict props = SPA_DICT_INIT(&item, 1);
            if (s->filter)
                sp_filter_publish_state(s->filter, active);
            else
                pw_stream_update_properties(s->output, &props);
            s->published_active = active;
        }
        if (s->filter)
        {
            int tracking = atomic_load(&s->tracking_state);
            if (sp_filter_tracking(s->filter) && !atomic_load(&host->tracker))
                atomic_store(&host->tracker, sp_tracker_start());
            if (tracking != s->published_tracking)
            {
                sp_filter_publish_tracking(s->filter,
                    tracking < 0                         ? "off"
                        : tracking == SP_TRACKING_ACTIVE ? "active"
                        : tracking == SP_TRACKING_LOST   ? "lost"
                                                         : "unavailable");
                s->published_tracking = tracking;
            }
        }
    }
}
static void quit(void *arg, int signal_number)
{
    (void)signal_number;
    pw_main_loop_quit(((struct host *)arg)->loop);
}
int main(int argc, char **argv)
{
    struct host host = { 0 };
    atomic_init(&host.tracker, NULL);
    struct timespec interval = { .tv_nsec = 50000000 };
    int listener;
    if (argc == 3 && !strcmp(argv[2], "--aligned"))
        host.aligned = 1;
    else if (argc != 2)
    {
        fprintf(stderr, "Usage: spatial-host /private/directory/socket [--aligned]\n");
        return 2;
    }
    listener = sp_listen(argv[1]);
    if (listener < 0)
    {
        perror("spatial listener");
        return 1;
    }
    pw_init(&argc, &argv);
    host.loop = pw_main_loop_new(NULL);
    struct pw_loop *loop = pw_main_loop_get_loop(host.loop);
    pw_loop_add_io(loop, listener, SPA_IO_IN, false, accept_stream, &host);
    pw_loop_add_signal(loop, SIGINT, quit, &host);
    pw_loop_add_signal(loop, SIGTERM, quit, &host);
    struct spa_source *timer = pw_loop_add_timer(loop, tick, &host);
    pw_loop_update_timer(loop, timer, &interval, &interval, false);
    int result = pw_main_loop_run(host.loop);
    for (unsigned i = 0; i < HOST_STREAMS; ++i)
        if (host.streams[i])
            destroy_stream(host.streams[i]);
    sp_tracker_stop(atomic_load(&host.tracker));
    pw_main_loop_destroy(host.loop);
    pw_deinit();
    close(listener);
    unlink(argv[1]);
    return result < 0;
}
