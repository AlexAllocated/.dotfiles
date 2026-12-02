/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "transport.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

struct sp_connection
{
    int socket, memory, pid;
    uint64_t generation, stream_id;
    struct sp_ring *ring;
};
struct hello
{
    uint32_t magic, version, bytes, sample_rate;
    uint64_t generation, stream_id;
};

int sp_packet_valid(const struct sp_packet *p, uint64_t generation)
{
    unsigned i, j;
    if (!p || !generation || p->generation != generation || !p->frames || p->frames > SP_MAX_FRAMES
        || p->count > SP_MAX_OBJECTS || UINT64_MAX - p->frame < p->frames)
        return 0;
    for (i = 0; i < p->count; ++i)
    {
        const struct sp_record *o = &p->objects[i];
        if (!o->id || o->frames > p->frames || o->bed < -1 || o->bed > 16 || !isfinite(o->gain) || o->gain < 0
            || o->gain > 1 || !sp_emitter_valid(&o->emitter))
            return 0;
        for (j = 0; j < 3; ++j)
            if (!isfinite(o->position[j]) || fabsf(o->position[j]) > 1e10f)
                return 0;
        for (j = 0; j < i; ++j)
            if (p->objects[j].id == o->id)
                return 0;
    }
    return 1;
}
int sp_ring_init(struct sp_ring *r, uint64_t generation)
{
    if (!r || !generation)
        return -1;
    memset(r, 0, sizeof(*r));
    r->magic = SP_PROTOCOL_MAGIC;
    r->version = SP_PROTOCOL_VERSION;
    r->bytes = sizeof(*r);
    r->sample_rate = 48000;
    r->generation = generation;
    atomic_init(&r->written, 0);
    atomic_init(&r->read, 0);
    atomic_init(&r->rejected, 0);
    return atomic_is_lock_free(&r->written) && atomic_is_lock_free(&r->read) ? 0 : -1;
}
int sp_ring_push(struct sp_ring *r, const struct sp_packet *p)
{
    uint64_t write = atomic_load_explicit(&r->written, memory_order_relaxed);
    uint64_t read = atomic_load_explicit(&r->read, memory_order_acquire);
    if (!sp_packet_valid(p, r->generation) || write - read > SP_RING_CAPACITY)
        return -1;
    if (write - read == SP_RING_CAPACITY)
        return 0;
    memcpy(&r->packets[write % SP_RING_CAPACITY], p, sizeof(*p));
    atomic_store_explicit(&r->written, write + 1, memory_order_release);
    return 1;
}
int sp_ring_pop(struct sp_ring *r, struct sp_packet *p)
{
    uint64_t read = atomic_load_explicit(&r->read, memory_order_relaxed);
    uint64_t write = atomic_load_explicit(&r->written, memory_order_acquire);
    if (write - read > SP_RING_CAPACITY)
        return -1;
    if (write == read)
        return 0;
    memcpy(p, &r->packets[read % SP_RING_CAPACITY], sizeof(*p));
    atomic_store_explicit(&r->read, read + 1, memory_order_release);
    if (!sp_packet_valid(p, r->generation))
    {
        atomic_fetch_add_explicit(&r->rejected, 1, memory_order_relaxed);
        return -1;
    }
    return 1;
}
static int address(const char *path, struct sockaddr_un *out)
{
    struct stat st;
    char parent[sizeof(out->sun_path)], *slash;
    if (!path || path[0] != '/' || strlen(path) >= sizeof(out->sun_path))
    {
        errno = EINVAL;
        return -1;
    }
    strcpy(parent, path);
    if (!(slash = strrchr(parent, '/')) || slash == parent)
    {
        errno = EINVAL;
        return -1;
    }
    *slash = 0;
    if (lstat(parent, &st) || !S_ISDIR(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 0077))
    {
        errno = EACCES;
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->sun_family = AF_UNIX;
    strcpy(out->sun_path, path);
    return 0;
}
int sp_listen(const char *path)
{
    struct sockaddr_un addr;
    int fd;
    if (address(path, &addr))
        return -1;
    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return -1;
    /* Never unlink an existing socket: it may belong to a live host. */
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) || chmod(path, 0600) || listen(fd, 16))
    {
        close(fd);
        return -1;
    }
    return fd;
}
static struct sp_connection *connection(int fd)
{
    struct ucred cred;
    socklen_t len = sizeof(cred);
    struct sp_connection *c;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) || cred.uid != getuid())
    {
        close(fd);
        errno = EACCES;
        return NULL;
    }
    c = calloc(1, sizeof(*c));
    if (!c)
    {
        close(fd);
        return NULL;
    }
    c->socket = fd;
    c->memory = -1;
    c->ring = MAP_FAILED;
    c->pid = cred.pid;
    return c;
}
struct sp_connection *sp_connect_stream(const char *path, uint64_t stream_id)
{
    struct sockaddr_un addr;
    struct sp_connection *c;
    struct hello hello, reply;
    struct iovec iov = { &hello, sizeof(hello) };
    union
    {
        struct cmsghdr align;
        char bytes[CMSG_SPACE(sizeof(int))];
    } control;
    struct msghdr msg = { 0 };
    struct cmsghdr *header;
    struct timeval timeout = { .tv_sec = 1 };
    int fd;
    if (address(path, &addr))
        return NULL;
    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return NULL;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)))
    {
        close(fd);
        return NULL;
    }
    if (!(c = connection(fd)))
        return NULL;
    c->memory = memfd_create("spatial-scene", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (c->memory < 0 || ftruncate(c->memory, sizeof(struct sp_ring)))
        goto fail;
    if (fcntl(c->memory, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL))
        goto fail;
    c->ring = mmap(NULL, sizeof(struct sp_ring), PROT_READ | PROT_WRITE, MAP_SHARED, c->memory, 0);
    if (c->ring == MAP_FAILED)
        goto fail;
    if (getrandom(&hello.generation, sizeof(hello.generation), 0) != sizeof(hello.generation)
        || !hello.generation)
        goto fail;
    if (sp_ring_init(c->ring, hello.generation))
        goto fail;
    hello.stream_id = stream_id ? stream_id : hello.generation;
    hello.magic = SP_PROTOCOL_MAGIC;
    hello.version = SP_PROTOCOL_VERSION;
    hello.bytes = sizeof(struct sp_ring);
    hello.sample_rate = 48000;
    memset(&control, 0, sizeof(control));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control.bytes;
    msg.msg_controllen = sizeof(control.bytes);
    header = CMSG_FIRSTHDR(&msg);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(header), &c->memory, sizeof(int));
    if (sendmsg(fd, &msg, MSG_NOSIGNAL) != sizeof(hello))
        goto fail;
    /* Publishing is enabled only after the host accepts this exact contract. */
    if (recv(fd, &reply, sizeof(reply), MSG_TRUNC) != sizeof(reply) || reply.magic != hello.magic
        || reply.version != hello.version || reply.bytes != hello.bytes
        || reply.sample_rate != hello.sample_rate || reply.generation != hello.generation
        || reply.stream_id != hello.stream_id)
        goto fail;
    c->generation = hello.generation;
    c->stream_id = hello.stream_id;
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return c;
fail:
    sp_disconnect(c);
    return NULL;
}
struct sp_connection *sp_connect(const char *path)
{
    return sp_connect_stream(path, 0);
}
struct sp_connection *sp_accept(int listener)
{
    struct sp_connection *c;
    struct hello hello;
    struct iovec iov = { &hello, sizeof(hello) };
    union
    {
        struct cmsghdr align;
        char bytes[CMSG_SPACE(sizeof(int) * 4)];
    } control;
    struct msghdr msg = { 0 };
    struct cmsghdr *header;
    struct timeval timeout = { .tv_sec = 1 };
    struct stat st;
    ssize_t received;
    int seals;
    int fd = accept4(listener, NULL, NULL, SOCK_CLOEXEC), count = 0;
    if (fd < 0)
        return NULL;
    if (!(c = connection(fd)))
        return NULL;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control.bytes;
    msg.msg_controllen = sizeof(control.bytes);
    received = recvmsg(fd, &msg, MSG_CMSG_CLOEXEC);
    for (header = CMSG_FIRSTHDR(&msg); header; header = CMSG_NXTHDR(&msg, header))
    {
        if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS)
        {
            size_t n = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < n; ++i)
            {
                int passed;
                memcpy(&passed, CMSG_DATA(header) + i * sizeof(int), sizeof(int));
                if (++count == 1)
                    c->memory = passed;
                else
                    close(passed);
            }
        }
    }
    if (received != sizeof(hello) || (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) || count != 1
        || hello.magic != SP_PROTOCOL_MAGIC || hello.version != SP_PROTOCOL_VERSION
        || hello.bytes != sizeof(struct sp_ring) || hello.sample_rate != 48000 || !hello.generation
        || !hello.stream_id)
        goto fail;
    seals = fcntl(c->memory, F_GET_SEALS);
    if (fstat(c->memory, &st) || st.st_size != sizeof(struct sp_ring) || seals < 0
        || (seals & (F_SEAL_SHRINK | F_SEAL_GROW)) != (F_SEAL_SHRINK | F_SEAL_GROW))
        goto fail;
    c->ring = mmap(NULL, sizeof(struct sp_ring), PROT_READ | PROT_WRITE, MAP_SHARED, c->memory, 0);
    if (c->ring == MAP_FAILED)
        goto fail;
    if (c->ring->generation != hello.generation || c->ring->magic != hello.magic
        || c->ring->version != hello.version || c->ring->bytes != hello.bytes
        || c->ring->sample_rate != hello.sample_rate || !atomic_is_lock_free(&c->ring->written)
        || !atomic_is_lock_free(&c->ring->read))
        goto fail;
    c->generation = hello.generation;
    c->stream_id = hello.stream_id;
    if (send(fd, &hello, sizeof(hello), MSG_NOSIGNAL) != sizeof(hello))
        goto fail;
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return c;
fail:
    sp_disconnect(c);
    errno = EPROTO;
    return NULL;
}
void sp_disconnect(struct sp_connection *c)
{
    if (!c)
        return;
    if (c->ring != MAP_FAILED)
        munmap(c->ring, sizeof(struct sp_ring));
    if (c->memory >= 0)
        close(c->memory);
    close(c->socket);
    free(c);
}
uint64_t sp_generation(const struct sp_connection *c)
{
    return c->generation;
}
uint64_t sp_stream_id(const struct sp_connection *c)
{
    return c->stream_id;
}
int sp_peer_pid(const struct sp_connection *c)
{
    return c->pid;
}
int sp_connection_alive(const struct sp_connection *c)
{
    char byte;
    ssize_t n = recv(c->socket, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
    /* Linux defines EWOULDBLOCK as EAGAIN. */
    return n < 0 && errno == EAGAIN;
}
int sp_publish(struct sp_connection *c, const struct sp_packet *p)
{
    return c->ring->generation == c->generation ? sp_ring_push(c->ring, p) : -1;
}
int sp_consume(struct sp_connection *c, struct sp_packet *p)
{
    return c->ring->generation == c->generation ? sp_ring_pop(c->ring, p) : -1;
}
