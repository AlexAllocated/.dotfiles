/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "filter.h"
#include <pipewire/pipewire.h>
#include <pipewire/filter.h>
#include <spa/param/latency-utils.h>
#include <spa/param/props.h>
#include <spa/pod/iter.h>
#include <stdatomic.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

struct sp_filter
{
    struct pw_filter *filter;
    struct sp_bridge *bridge;
    void *input[SP_CHANNELS], *output[2];
    int verified;
    _Atomic int tracking, head_relative, bypass;
    _Atomic unsigned recenter;
};
static void process(void *arg, struct spa_io_position *position)
{
    struct sp_filter *s = arg;
    const float *input[SP_CHANNELS];
    float *output[2];
    unsigned frames = position->clock.duration;
    for (unsigned c = 0; c < SP_CHANNELS; ++c)
        input[c] = pw_filter_get_dsp_buffer(s->input[c], frames);
    for (unsigned c = 0; c < 2; ++c)
        output[c] = pw_filter_get_dsp_buffer(s->output[c], frames);
    sp_bridge_process(s->bridge, input, output, frames,
        !atomic_load(&s->bypass) && position->clock.rate.num == 1 && position->clock.rate.denom == 48000);
}
static void param_changed(void *arg, void *port, uint32_t id, const struct spa_pod *param)
{
    struct sp_filter *s = arg;
    const struct spa_pod_prop *property;
    struct spa_pod *item;
    const char *key = NULL;
    if (port || id != SPA_PARAM_Props || !param)
        return;
    property = spa_pod_find_prop(param, NULL, SPA_PROP_params);
    if (!property || !spa_pod_is_struct(&property->value))
        return;
    SPA_POD_STRUCT_FOREACH(&property->value, item)
    {
        bool boolean;
        int32_t integer;
        if (!key)
        {
            if (spa_pod_get_string(item, &key))
                return;
            continue;
        }
        if (!strcmp(key, "spatial.tracking") && !spa_pod_get_bool(item, &boolean))
            atomic_store(&s->tracking, boolean);
        else if (!strcmp(key, "spatial.head-relative") && !spa_pod_get_bool(item, &boolean))
            atomic_store(&s->head_relative, boolean);
        else if (!strcmp(key, "spatial.bypass") && !spa_pod_get_bool(item, &boolean))
            atomic_store(&s->bypass, boolean);
        else if (!strcmp(key, "spatial.recenter") && !spa_pod_get_int(item, &integer) && integer > 0)
            atomic_fetch_add(&s->recenter, 1);
        key = NULL;
    }
}
static const struct pw_filter_events events
    = { PW_VERSION_FILTER_EVENTS, .process = process, .param_changed = param_changed };
struct sp_filter *sp_filter_create(struct pw_loop *loop, const char *identity, struct sp_bridge *bridge)
{
    static const char *channels[] = { "FL", "FR", "FC", "LFE", "RL", "RR", "SL", "SR" };
    struct sp_filter *s = calloc(1, sizeof(*s));
    char name[80], buffering[32];
    uint8_t buffer[1024];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    const struct spa_pod *params[2];
    struct spa_pod_frame object, values;
    if (!s)
        return NULL;
    atomic_init(&s->tracking, 0);
    atomic_init(&s->head_relative, 0);
    atomic_init(&s->bypass, 0);
    atomic_init(&s->recenter, 0);
    s->bridge = bridge;
    snprintf(name, sizeof(name), "spatial.%s", identity);
    snprintf(buffering, sizeof(buffering), "%.6f", SP_BRIDGE_DELAY / 48.0);
    s->filter = pw_filter_new_simple(loop, name,
        pw_properties_new(PW_KEY_NODE_NAME, name, PW_KEY_NODE_DESCRIPTION, "Spatial stream listening",
            PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Filter", PW_KEY_MEDIA_ROLE, "DSP",
            PW_KEY_MEDIA_CLASS, "Audio/Filter", PW_KEY_NODE_AUTOCONNECT, "false", PW_KEY_NODE_RATE, "1/48000",
            "node.virtual", "true", "spatial.stream", identity, "spatial.kind", "aligned-objects",
            "spatial.active", "false", "spatial.buffering.ms", buffering, NULL),
        &events, s);
    if (!s->filter)
        goto fail;
    for (unsigned c = 0; c < SP_CHANNELS + 2; ++c)
    {
        int output = c >= SP_CHANNELS;
        unsigned index = output ? c - SP_CHANNELS : c;
        snprintf(name, sizeof(name), "%s_%s", output ? "output" : "input", channels[index]);
        void *port = pw_filter_add_port(s->filter, output ? PW_DIRECTION_OUTPUT : PW_DIRECTION_INPUT,
            PW_FILTER_PORT_FLAG_MAP_BUFFERS, 1,
            pw_properties_new(PW_KEY_FORMAT_DSP, "32 bit float mono audio", PW_KEY_PORT_NAME, name,
                PW_KEY_AUDIO_CHANNEL, channels[index], NULL),
            NULL, 0);
        if (!port)
            goto fail;
        if (output)
            s->output[index] = port;
        else
            s->input[index] = port;
    }
    params[0] = spa_process_latency_build(
        &builder, SPA_PARAM_ProcessLatency, &SPA_PROCESS_LATENCY_INFO_INIT(.rate = SP_BRIDGE_DELAY));
    spa_pod_builder_push_object(&builder, &object, SPA_TYPE_OBJECT_Props, SPA_PARAM_Props);
    spa_pod_builder_prop(&builder, SPA_PROP_params, 0);
    spa_pod_builder_push_struct(&builder, &values);
    spa_pod_builder_add(&builder, SPA_POD_String("spatial.tracking"), SPA_POD_Bool(false),
        SPA_POD_String("spatial.head-relative"), SPA_POD_Bool(false), SPA_POD_String("spatial.bypass"),
        SPA_POD_Bool(false), SPA_POD_String("spatial.recenter"), SPA_POD_Int(0), NULL);
    spa_pod_builder_pop(&builder, &values);
    params[1] = spa_pod_builder_pop(&builder, &object);
    if (pw_filter_connect(s->filter, PW_FILTER_FLAG_RT_PROCESS, params, 2) < 0)
        goto fail;
    return s;
fail:
    sp_filter_destroy(s);
    return NULL;
}
int sp_filter_tracking(struct sp_filter *s)
{
    return atomic_load(&s->tracking) && !atomic_load(&s->head_relative) && !atomic_load(&s->bypass);
}
unsigned sp_filter_recenter(struct sp_filter *s)
{
    return atomic_load(&s->recenter);
}
void sp_filter_publish_tracking(struct sp_filter *s, const char *state)
{
    const struct spa_dict_item items[]
        = { { "spatial.tracking.state", state }, { "spatial.alvr.latency-ms", "unknown" } };
    const struct spa_dict props = SPA_DICT_INIT_ARRAY(items);
    pw_filter_update_properties(s->filter, NULL, &props);
}
void sp_filter_destroy(struct sp_filter *s)
{
    if (!s)
        return;
    if (s->filter)
        pw_filter_destroy(s->filter);
    free(s);
}
int sp_filter_failed(struct sp_filter *s)
{
    const char *error = NULL;
    return pw_filter_get_state(s->filter, &error) == PW_FILTER_STATE_ERROR;
}
void sp_filter_publish_state(struct sp_filter *s, int active)
{
    if (active)
        s->verified = 1;
    const struct spa_dict_item items[] = {
        { "spatial.active", active ? "true" : "false" },
        { "spatial.verified", s->verified ? "true" : "false" },
        { "spatial.fallback", active ? "" : "Awaiting matching conventional audio" },
    };
    const struct spa_dict properties = SPA_DICT_INIT_ARRAY(items);
    pw_filter_update_properties(s->filter, NULL, &properties);
}
