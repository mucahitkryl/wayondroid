#pragma once

// The tawcroot ownership table (owners_table.h) as the image extractors
// write it. Included by each of them, so that either builds on its own.

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "owners_table.h"

// Records st's file as uid:gid; h may be NULL
static void own(struct tawcroot_owners_header *h, const struct stat *st, uint32_t uid, uint32_t gid)
{
    if (!h) return;
    struct tawcroot_owner_slot *slots = (struct tawcroot_owner_slot *)(h + 1);
    uint64_t dev = (uint64_t)st->st_dev, ino = (uint64_t)st->st_ino;
    uint64_t ids = uid | (uint64_t)gid << 32;
    uint32_t i = tawcroot_owners_hash(dev, ino);
    struct tawcroot_owner_slot *tomb = NULL;
    // Same publication order as tawcroot's writer (owners_table.h).
    for (uint32_t n = 0; n < TAWCROOT_OWNERS_SLOTS; n++, i = (i + 1) & (TAWCROOT_OWNERS_SLOTS - 1)) {
        struct tawcroot_owner_slot *s = &slots[i];
        if (!s->ino) break;
        if (s->dev == dev && s->ino == ino) {
            if (ids) __atomic_store_n(&s->ids, ids, __ATOMIC_RELEASE);
            else __atomic_store_n(&s->dev, TAWCROOT_OWNERS_TOMB, __ATOMIC_RELEASE);
            return;
        }
        if (s->dev == TAWCROOT_OWNERS_TOMB && !tomb) tomb = s;
    }
    if (!ids) return;
    struct tawcroot_owner_slot *s = tomb;
    if (!s) {
        if (h->used >= TAWCROOT_OWNERS_SLOTS / 4 * 3) return;
        s = &slots[i];
        __atomic_store_n(&s->dev, TAWCROOT_OWNERS_TOMB, __ATOMIC_RELAXED);
        h->used++;
    }
    __atomic_store_n(&s->ino, ino, __ATOMIC_RELEASE);
    __atomic_store_n(&s->ids, ids, __ATOMIC_RELEASE);
    __atomic_store_n(&s->dev, dev, __ATOMIC_RELEASE);
}

// Opens or creates the table, locked until *fd_out is closed. NULL with a
// message in err on failure.
static struct tawcroot_owners_header *open_owners(const char *path, int *fd_out, char *err, unsigned long err_len)
{
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        snprintf(err, err_len, "open %s: %s", path, strerror(errno));
        return NULL;
    }
    struct stat st;
    if (flock(fd, LOCK_EX) || fstat(fd, &st) ||
        ((uint64_t)st.st_size < TAWCROOT_OWNERS_BYTES && ftruncate(fd, (off_t)TAWCROOT_OWNERS_BYTES))) {
        snprintf(err, err_len, "prepare %s: %s", path, strerror(errno));
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, TAWCROOT_OWNERS_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        snprintf(err, err_len, "map %s: %s", path, strerror(errno));
        close(fd);
        return NULL;
    }
    struct tawcroot_owners_header *h = p;
    if (!h->magic) {
        h->magic = TAWCROOT_OWNERS_MAGIC;
        h->version = TAWCROOT_OWNERS_VERSION;
        h->slots = TAWCROOT_OWNERS_SLOTS;
    } else if (h->magic != TAWCROOT_OWNERS_MAGIC || h->version != TAWCROOT_OWNERS_VERSION ||
               h->slots != TAWCROOT_OWNERS_SLOTS) {
        munmap(p, TAWCROOT_OWNERS_BYTES);
        snprintf(err, err_len, "%s is not a tawcroot ownership table", path);
        close(fd);
        return NULL;
    }
    *fd_out = fd;  // closing it drops the lock
    return h;
}
