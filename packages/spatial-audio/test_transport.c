/* SPDX-License-Identifier: LGPL-2.1-or-later */
#define _GNU_SOURCE
#include "transport.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void)
{
    struct sp_ring *r = malloc(sizeof(*r));
    struct sp_packet *p = calloc(1, sizeof(*p)), *out = malloc(sizeof(*out));
    unsigned i;
    alarm(15); /* Broken peer/queue must fail instead of hanging CI. */
    assert(r && p && out && !sp_ring_init(r, 123));
    p->generation = 123;
    p->frames = 480;
    p->count = 1;
    p->objects[0].id = 77;
    p->objects[0].frames = 480;
    p->objects[0].bed = -1;
    p->objects[0].gain = .5f;
    p->objects[0].position[2] = -1;
    p->objects[0].samples[31] = .42f;
    for (i = 0; i < SP_RING_CAPACITY; ++i)
    {
        p->frame = i * 480;
        assert(sp_ring_push(r, p) == 1);
    }
    assert(sp_ring_push(r, p) == 0);
    for (i = 0; i < SP_RING_CAPACITY; ++i)
    {
        assert(sp_ring_pop(r, out) == 1);
        assert(out->frame == i * 480 && out->objects[0].samples[31] == .42f);
    }
    assert(sp_ring_pop(r, out) == 0);
    p->generation = 124;
    assert(sp_ring_push(r, p) == -1);
    p->generation = 123;
    p->objects[0].gain = NAN;
    assert(sp_ring_push(r, p) == -1);
    p->objects[0].gain = .5f;
    p->objects[0].emitter = sp_emitter_default();
    p->objects[0].emitter.directivity = SP_CARDIOID;
    p->objects[0].emitter.scaling = .75f;
    assert(sp_ring_push(r, p) == 1);
    assert(sp_ring_pop(r, out) == 1);
    assert(out->objects[0].emitter.directivity == SP_CARDIOID && out->objects[0].emitter.scaling == .75f);
    p->objects[0].emitter.orientation[0] = NAN;
    assert(sp_ring_push(r, p) == -1);
    p->objects[0].emitter = (struct sp_emitter) { 0 };
    p->count = SP_MAX_OBJECTS + 1;
    assert(sp_ring_push(r, p) == -1);
    p->count = 1;
    atomic_store(&r->read, UINT64_MAX - 1);
    atomic_store(&r->written, UINT64_MAX - 1);
    for (i = 0; i < 20; ++i)
    {
        assert(sp_ring_push(r, p) == 1);
        assert(sp_ring_pop(r, out) == 1);
    }
    atomic_store(&r->written, atomic_load(&r->read) + SP_RING_CAPACITY + 1);
    assert(sp_ring_pop(r, out) == -1);
    /* A malformed peer cannot overflow the fixed receiving allocation. */
    assert(!sp_ring_init(r, 123));
    assert(sp_ring_push(r, p) == 1);
    r->packets[0].count = UINT32_MAX;
    assert(sp_ring_pop(r, out) == -1);
    assert(atomic_load(&r->rejected) == 1);
    {
        char directory[] = "/tmp/spatial-transport-XXXXXX", path[108];
        struct sp_connection *server;
        int listener, status;
        pid_t child;
        assert(mkdtemp(directory));
        snprintf(path, sizeof(path), "%s/socket", directory);
        listener = sp_listen(path);
        assert(listener >= 0);
        assert(sp_listen(path) < 0); /* active listener is never removed */
        child = fork();
        assert(child >= 0);
        if (!child)
        {
            struct sp_connection *client = sp_connect(path);
            assert(client);
            p->generation = sp_generation(client);
            for (i = 0; i < 1000; ++i)
            {
                p->frame = i * 480;
                while (sp_publish(client, p) == 0)
                    usleep(100);
            }
            usleep(100000);
            sp_disconnect(client);
            _exit(0);
        }
        do
        {
            server = sp_accept(listener);
            if (!server)
                usleep(1000);
        } while (!server);
        assert(sp_peer_pid(server) == child);
        for (i = 0; i < 1000; ++i)
        {
            int result;
            do
            {
                result = sp_consume(server, out);
                if (!result)
                    usleep(100);
            } while (!result);
            assert(result == 1 && out->frame == i * 480 && out->objects[0].samples[31] == .42f);
        }
        waitpid(child, &status, 0);
        assert(WIFEXITED(status) && !WEXITSTATUS(status));
        assert(!sp_connection_alive(server));
        sp_disconnect(server);
        close(listener);
        unlink(path);
        rmdir(directory);
    }
    free(r);
    free(p);
    free(out);
    puts("PASS: queue bounds/wrap, malformed records, fd transfer, credentials, cross-process ordering, "
         "disconnect");
    return 0;
}
