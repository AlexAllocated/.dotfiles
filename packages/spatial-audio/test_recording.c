/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "recording.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
int main(void)
{
    struct sp_packet *p = calloc(1, sizeof(*p)), *out = malloc(sizeof(*out));
    uint64_t time, stream;
    FILE *file = tmpfile();
    assert(p && out && file);
    p->generation = 4;
    p->frame = 960;
    p->frames = 480;
    p->count = 2;
    for (unsigned i = 0; i < 2; ++i)
    {
        p->objects[i] = (struct sp_record) {
            .id = i + 1, .frames = 480, .bed = -1, .position = { 1, 2, 3 }, .gain = .5f
        };
        p->objects[i].emitter = sp_emitter_default();
        p->objects[i].samples[17] = .123f;
    }
    assert(!sp_record_header(file));
    assert(!sp_record_packet(file, 12345678, 42, p));
    rewind(file);
    assert(!sp_read_header(file));
    assert(sp_read_packet(file, &time, &stream, out) == 1);
    assert(time == 12345678 && stream == 42 && !memcmp(p, out, sizeof(*p)));
    assert(sp_read_packet(file, &time, &stream, out) == 0);
    {
        FILE *summary = tmpfile();
        char json[2048] = { 0 };
        assert(summary);
        /* Only a continuous, same-generation dynamic object's position change
         * is evidence of movement. Static beds and recycled IDs do not count. */
        assert(!fseek(file, 0, SEEK_END));
        p->frame += p->frames;
        p->objects[0].position[0] += 1;
        p->objects[1].bed = 6;
        assert(!sp_record_packet(file, 20000000, 42, p));
        p->generation++;
        p->frame = 0;
        p->objects[0].position[0] += 1;
        assert(!sp_record_packet(file, 30000000, 42, p));
        p->frame = 960;
        p->objects[0].position[0] += 1;
        assert(!sp_record_packet(file, 40000000, 42, p));
        p->frame += p->frames;
        p->objects[0].position[0] += 1;
        p->objects[0].samples[17] = 0;
        assert(!sp_record_packet(file, 50000000, 42, p));
        rewind(file);
        assert(!sp_inspect_recording(file, summary));
        rewind(summary);
        assert(fread(json, 1, sizeof(json) - 1, summary) > 0);
        assert(strstr(json, "\"updates\":5"));
        assert(strstr(json, "\"generations\":2"));
        assert(strstr(json, "\"frame_gaps\":1"));
        assert(strstr(json, "\"dynamic_peak\":2"));
        assert(strstr(json, "\"static_bed_mask\":64"));
        assert(strstr(json, "\"moving_dynamic_updates\":2"));
        assert(strstr(json, "\"moving_dynamic_pcm_updates\":1"));
        assert(strstr(json, "\"nonzero_dynamic_samples\":5"));
        assert(strstr(json, "\"nonzero_static_samples\":4"));
        fclose(summary);
    }
    /* Payload corruption and truncated records cannot produce partial scenes. */
    assert(!fseek(file, 100, SEEK_SET));
    fputc(0xff, file);
    rewind(file);
    assert(!sp_read_header(file));
    assert(sp_read_packet(file, &time, &stream, out) == -1);
    {
        FILE *summary = tmpfile();
        assert(summary);
        rewind(file);
        assert(sp_inspect_recording(file, summary) == -1);
        assert(ftell(summary) == 0); /* Never report a partial corrupted recording. */
        fclose(summary);
    }
    fclose(file);
    file = tmpfile();
    assert(file);
    assert(!sp_record_header(file));
    fputc(1, file);
    rewind(file);
    assert(!sp_read_header(file));
    assert(sp_read_packet(file, &time, &stream, out) == -1);
    fclose(file);
    file = tmpfile();
    assert(file);
    assert(!sp_record_header(file));
    for (unsigned i = 0; i < 8; ++i)
        fputc(255, file);
    rewind(file);
    assert(!sp_read_header(file));
    assert(sp_read_packet(file, &time, &stream, out) == -1);
    fclose(file);
    free(p);
    free(out);
    puts("PASS: scene PCM/metadata round trip, CRC, truncation and allocation bounds");
}
