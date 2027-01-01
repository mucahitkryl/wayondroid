/* A BPF map as a plain file, for guests: apps may not call bpf(2), and
 * Android's network stack keeps its state in maps pinned in /sys/fs/bpf.
 * The guest's map loader (vine_bpf_maps.c) writes the header; bpf.c
 * serves the map commands on any fd of such a file. */
#ifndef TAWCROOT_BPFMAP_H
#define TAWCROOT_BPFMAP_H

#include <stdint.h>

#define BPFMAP_MAGIC 0x504d4254u
#define BPFMAP_MAX_KEY 256u
#define BPFMAP_MAX_BYTES (64u << 20)

/* BPF_MAP_TYPE_* */
enum { BPFMAP_HASH = 1, BPFMAP_ARRAY = 2, BPFMAP_LRU_HASH = 9, BPFMAP_LPM_TRIE = 11, BPFMAP_DEVMAP_HASH = 25 };

/* Followed by the slots: an array's values by index, or else an open
 * hash table of { uint32_t state, pad; key; value }. */
struct bpfmap_header {
	uint32_t magic, type, key_size, value_size, max_entries, flags;
	uint32_t count;
	uint32_t pad[9];
};

enum { BPFMAP_FREE, BPFMAP_USED, BPFMAP_DELETED };

static inline uint64_t bpfmap_round8(uint64_t n) { return (n + 7) & ~7ull; }

static inline uint64_t bpfmap_slots(const struct bpfmap_header *h)
{
	return h->type == BPFMAP_ARRAY ? h->max_entries : (uint64_t)h->max_entries + h->max_entries / 2 + 1;
}

static inline uint64_t bpfmap_slot_size(const struct bpfmap_header *h)
{
	return h->type == BPFMAP_ARRAY ? bpfmap_round8(h->value_size) :
		8 + bpfmap_round8(h->key_size) + bpfmap_round8(h->value_size);
}

/* The file's size, or 0 for a map this can't hold. */
static inline uint64_t bpfmap_bytes(const struct bpfmap_header *h)
{
	if (h->type != BPFMAP_HASH && h->type != BPFMAP_ARRAY && h->type != BPFMAP_LRU_HASH &&
	    h->type != BPFMAP_LPM_TRIE && h->type != BPFMAP_DEVMAP_HASH)
		return 0;
	if (!h->key_size || h->key_size > BPFMAP_MAX_KEY || !h->value_size || h->value_size > 65536 || !h->max_entries ||
	    (h->type == BPFMAP_ARRAY && h->key_size != 4) || (h->type == BPFMAP_LPM_TRIE && h->key_size <= 4))
		return 0;
	uint64_t n = sizeof *h + bpfmap_slots(h) * bpfmap_slot_size(h);
	return n > BPFMAP_MAX_BYTES ? 0 : n;
}

#endif
