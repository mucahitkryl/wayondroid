/* bpf(2) for a guest Android: see bpfmap.h. Programs are refused, as an
 * app's are by the host; the map commands work on map files. Every call
 * maps the file anew: the callers look things up a few times a second. */
#include <stddef.h>
#include <stdint.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <asm/unistd.h>
#include "bpf.h"
#include "bpfmap.h"
#include "dispatch.h"
#include "errno_neg.h"
#include "io.h"
#include "raw_sys.h"
#include "sysnr.h"
#include "tawc_string.h"
#include "usercopy.h"

enum { MAP_LOOKUP = 1, MAP_UPDATE, MAP_DELETE, MAP_NEXT, OBJ_GET = 7, OBJ_INFO = 15, MAP_LOOKUP_DELETE = 21 };
enum { F_NOEXIST = 1, F_EXIST = 2, F_RDONLY = 8, F_WRONLY = 16 };

struct map { long fd; uint64_t size; struct bpfmap_header *h; };

static long header_of(int fd, struct bpfmap_header *h)
{
	if (tawc_pread64(fd, h, sizeof *h, 0) != (long)sizeof *h || h->magic != BPFMAP_MAGIC || !bpfmap_bytes(h))
		return TAWC_EINVAL;
	return 0;
}

static void map_close(struct map *m)
{
	if (m->h) tawc_munmap(m->h, m->size);
	tawc_close((int)m->fd);
}

/* A descriptor of its own, for a lock that also holds between threads. */
static long map_open(struct map *m, int fd, int write)
{
	struct bpfmap_header h;
	long e = header_of(fd, &h);
	if (e) return e;
	long fl = TAWC_RAW(TAWC_SYS_fcntl, fd, F_GETFL, 0, 0, 0, 0);
	if (fl < 0) return fl;
	if (write && (fl & O_ACCMODE) == O_RDONLY) return TAWC_EPERM;
	char path[32];
	size_t n = 0;
	(void)tawc_str_append(path, sizeof path, &n, "/proc/self/fd/");
	(void)tawc_str_append_dec(path, sizeof path, &n, fd);
	m->h = 0;
	m->size = bpfmap_bytes(&h);
	m->fd = tawc_openat(AT_FDCWD, path, O_RDWR | O_CLOEXEC, 0);
	if (m->fd < 0) return m->fd;
	struct { long words[32]; } st;  /* struct stat: st_size is at 48 on both */
	e = TAWC_RAW(TAWC_SYS_fstat, m->fd, (long)&st, 0, 0, 0, 0);
	if (!e && (uint64_t)st.words[6] < m->size) e = TAWC_EINVAL;
	if (!e) e = TAWC_RAW(__NR_flock, m->fd, 2 /*LOCK_EX*/, 0, 0, 0, 0);
	if (!e) {
		long p = tawc_mmap(0, m->size, PROT_READ | PROT_WRITE, MAP_SHARED, (int)m->fd, 0);
		if (p < 0 && p >= -4095) e = p;
		else m->h = (struct bpfmap_header *)p;
	}
	if (e) map_close(m);
	return e;
}

static unsigned char *slot_at(const struct map *m, uint64_t i)
{
	return (unsigned char *)(m->h + 1) + i * bpfmap_slot_size(m->h);
}

static uint32_t *state_of(unsigned char *slot) { return (uint32_t *)slot; }
static unsigned char *key_of(unsigned char *slot) { return slot + 8; }
static unsigned char *value_of(const struct map *m, unsigned char *slot)
{
	return m->h->type == BPFMAP_ARRAY ? slot : slot + 8 + bpfmap_round8(m->h->key_size);
}

/* The key's slot, or NULL; `room` gets the slot an insert would take. */
static unsigned char *find(const struct map *m, const unsigned char *key, unsigned char **room)
{
	uint64_t n = bpfmap_slots(m->h), hash = 0xcbf29ce484222325ull;
	for (uint32_t i = 0; i < m->h->key_size; ++i) hash = (hash ^ key[i]) * 0x100000001b3ull;
	hash ^= hash >> 32;
	unsigned char *spare = 0;
	for (uint64_t k = 0; k < n; ++k) {
		unsigned char *s = slot_at(m, (hash + k) % n);
		if (*state_of(s) == BPFMAP_USED) {
			if (!memcmp(key_of(s), key, m->h->key_size)) return s;
			continue;
		}
		if (!spare) spare = s;
		if (*state_of(s) == BPFMAP_FREE) break;
	}
	if (room) *room = spare;
	return 0;
}

/* LPM_TRIE: a prefix length, then the bytes, most significant first. */
static unsigned char *longest_prefix(const struct map *m, const unsigned char *key)
{
	uint32_t want, best = 0;
	unsigned char *hit = 0;
	memcpy(&want, key, 4);
	for (uint64_t i = 0; i < bpfmap_slots(m->h); ++i) {
		unsigned char *s = slot_at(m, i), *k = key_of(s);
		uint32_t len;
		memcpy(&len, k, 4);
		if (*state_of(s) != BPFMAP_USED || len > want || len > (m->h->key_size - 4) * 8 || (hit && len <= best)) continue;
		uint32_t whole = len / 8, rest = len % 8;
		if (memcmp(k + 4, key + 4, whole)) continue;
		if (rest && ((k[4 + whole] ^ key[4 + whole]) >> (8 - rest))) continue;
		hit = s;
		best = len;
	}
	return hit;
}

static void erase(struct map *m, unsigned char *slot)
{
	const uint64_t n = bpfmap_slots(m->h), size = bpfmap_slot_size(m->h);
	uint64_t i = (uint64_t)(slot - slot_at(m, 0)) / size;
	*state_of(slot) = BPFMAP_DELETED;
	--m->h->count;
	/* Nothing probes past a free slot, so none before one need be kept */
	if (*state_of(slot_at(m, (i + 1) % n)) != BPFMAP_FREE) return;
	for (uint64_t k = 0; k < n && *state_of(slot_at(m, i)) == BPFMAP_DELETED; ++k, i = (i + n - 1) % n)
		*state_of(slot_at(m, i)) = BPFMAP_FREE;
}

static long update(struct map *m, const unsigned char *key, uint64_t gvalue, uint64_t flags)
{
	struct bpfmap_header *h = m->h;
	if (flags > F_EXIST) return TAWC_EINVAL;
	unsigned char *slot, *room = 0;
	if (h->type == BPFMAP_ARRAY) {
		uint32_t i;
		memcpy(&i, key, 4);
		if (i >= h->max_entries) return TAWC_E2BIG;
		if (flags == F_NOEXIST) return TAWC_EEXIST;
		slot = slot_at(m, i);
	} else {
		slot = find(m, key, &room);
		if (slot && flags == F_NOEXIST) return TAWC_EEXIST;
		if (!slot && flags == F_EXIST) return TAWC_ENOENT;
		if (!slot && h->count >= h->max_entries) {
			if (h->type != BPFMAP_LRU_HASH) return TAWC_E2BIG;
			/* Any entry may go: the use order isn't kept */
			for (uint64_t i = 0; i < bpfmap_slots(h); ++i)
				if (*state_of(slot_at(m, i)) == BPFMAP_USED) { erase(m, slot_at(m, i)); break; }
			(void)find(m, key, &room);
		}
	}
	unsigned char *to = slot ? slot : room;
	if (!to) return TAWC_E2BIG;
	if (tawc_copy_from_guest(value_of(m, to), h->value_size, (const void *)(uintptr_t)gvalue) < 0) return TAWC_EFAULT;
	if (!slot) {
		memcpy(key_of(to), key, h->key_size);
		*state_of(to) = BPFMAP_USED;
		++h->count;
	}
	return 0;
}

static long next_key(const struct map *m, const unsigned char *key, uint64_t gnext)
{
	const struct bpfmap_header *h = m->h;
	uint64_t i = 0;
	if (h->type == BPFMAP_ARRAY) {
		uint32_t k = 0;
		if (key) {
			memcpy(&k, key, 4);
			k = k < h->max_entries ? k + 1 : 0;
		}
		if (k >= h->max_entries) return TAWC_ENOENT;
		return tawc_copy_to_guest((void *)(uintptr_t)gnext, &k, 4) < 0 ? TAWC_EFAULT : 0;
	}
	unsigned char *at = key ? find(m, key, 0) : 0;
	if (at) i = (uint64_t)(at - slot_at(m, 0)) / bpfmap_slot_size(h) + 1;
	for (; i < bpfmap_slots(h); ++i) {
		unsigned char *s = slot_at(m, i);
		if (*state_of(s) == BPFMAP_USED)
			return tawc_copy_to_guest((void *)(uintptr_t)gnext, key_of(s), h->key_size) < 0 ? TAWC_EFAULT : 0;
	}
	return TAWC_ENOENT;
}

static long map_call(long cmd, int fd, uint64_t gkey, uint64_t gvalue, uint64_t flags)
{
	struct map m;
	long e = map_open(&m, fd, cmd != MAP_LOOKUP && cmd != MAP_NEXT);
	if (e) return e;
	unsigned char key[BPFMAP_MAX_KEY];
	if ((gkey || cmd != MAP_NEXT) &&
	    tawc_copy_from_guest(key, m.h->key_size, (const void *)(uintptr_t)gkey) < 0) {
		map_close(&m);
		return TAWC_EFAULT;
	}
	if (cmd == MAP_UPDATE) {
		e = update(&m, key, gvalue, flags);
	} else if (cmd == MAP_NEXT) {
		e = next_key(&m, gkey ? key : 0, gvalue);
	} else {
		unsigned char *slot;
		if (m.h->type == BPFMAP_ARRAY) {
			uint32_t i;
			memcpy(&i, key, 4);
			slot = i < m.h->max_entries ? slot_at(&m, i) : 0;
			if (cmd != MAP_LOOKUP) e = TAWC_EINVAL;
		} else {
			slot = cmd == MAP_LOOKUP && m.h->type == BPFMAP_LPM_TRIE ? longest_prefix(&m, key) : find(&m, key, 0);
		}
		if (!e && !slot) e = TAWC_ENOENT;
		if (!e && cmd != MAP_DELETE &&
		    tawc_copy_to_guest((void *)(uintptr_t)gvalue, value_of(&m, slot), m.h->value_size) < 0)
			e = TAWC_EFAULT;
		if (!e && cmd != MAP_LOOKUP) erase(&m, slot);
	}
	map_close(&m);
	return e;
}

static long object_get(uint64_t gpath, uint32_t flags, ucontext_t *uc)
{
	if (flags & ~(uint32_t)(F_RDONLY | F_WRONLY)) return TAWC_EINVAL;
	tawcroot_syscall_args a = { .nr = TAWC_SYS_openat, .a = AT_FDCWD, .b = (long)gpath };
	a.c = O_CLOEXEC | (flags & F_RDONLY ? O_RDONLY : O_RDWR);
	long fd = tawcroot_dispatch_get(TAWC_SYS_openat)(&a, uc);
	if (fd < 0) return fd;
	struct bpfmap_header h;
	long e = header_of((int)fd, &h);
	if (!e) return fd;
	tawc_close((int)fd);
	return e;
}

static long object_info(int fd, uint32_t len, uint64_t ginfo, uint64_t gattr)
{
	struct bpfmap_header h;
	long e = header_of(fd, &h);
	if (e) return e;
	/* struct bpf_map_info up to its flags; ids aren't emulated */
	const uint32_t info[6] = { h.type, 1, h.key_size, h.value_size, h.max_entries, h.flags };
	if (len > sizeof info) len = sizeof info;
	if (tawc_copy_to_guest((void *)(uintptr_t)ginfo, info, len) < 0 ||
	    tawc_copy_to_guest((void *)(uintptr_t)(gattr + 4), &len, 4) < 0)
		return TAWC_EFAULT;
	return 0;
}

long tawcroot_bpf(const tawcroot_syscall_args *a, ucontext_t *uc)
{
	union {
		struct { uint32_t fd, pad; uint64_t key, value, flags; } map;
		struct { uint64_t path; uint32_t fd, flags; } obj;
		struct { uint32_t fd, len; uint64_t info; } info;
	} attr;
	memset(&attr, 0, sizeof attr);
	size_t n = (size_t)a->c < sizeof attr ? (size_t)a->c : sizeof attr;
	if (tawc_copy_from_guest(&attr, n, (const void *)(uintptr_t)a->b) < 0) return TAWC_EFAULT;
	switch (a->a) {
	case MAP_LOOKUP: case MAP_UPDATE: case MAP_DELETE: case MAP_NEXT: case MAP_LOOKUP_DELETE:
		return map_call(a->a, (int)attr.map.fd, attr.map.key, attr.map.value, attr.map.flags);
	case OBJ_GET:
		return object_get(attr.obj.path, attr.obj.flags, uc);
	case OBJ_INFO:
		return object_info((int)attr.info.fd, attr.info.len, attr.info.info, (uint64_t)a->b);
	}
	return TAWC_EPERM;
}
