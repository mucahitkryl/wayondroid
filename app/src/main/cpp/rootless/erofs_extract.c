// Read-only EROFS extractor, see erofs_extract.h.
//
// Covers what Android's image builds produce: plain and inline files, and
// LZ4 with full or compacted indexes, with or without zero padding, and
// big pclusters.
// Refuses the rest (chunks, fragments, tail packing, other algorithms,
// extra devices) instead of guessing. Every offset and length from the
// image is checked before use. Build the CLI with
// -DVINE_IMAGE_EXTRACT_MAIN, together with ext4_extract.c.

#define _GNU_SOURCE
#include "erofs_extract.h"
#include "ext4_extract.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>

#include "extract_owners.h"

#define EROFS_MAGIC 0xe0f5e1e2u

#define INCOMPAT_ZERO_PADDING 0x1u
#define INCOMPAT_BIG_PCLUSTER 0x2u  // also: compression configs follow the superblock
#define INCOMPAT_SUPPORTED    (INCOMPAT_ZERO_PADDING | INCOMPAT_BIG_PCLUSTER)

enum { FLAT_PLAIN, COMPRESSED_FULL, FLAT_INLINE, COMPRESSED_COMPACT };

#define ADVISE_COMPACTED_2B   0x1u
#define ADVISE_BIG_PCLUSTER_1 0x2u
#define ADVISE_BIG_PCLUSTER_2 0x4u

enum { LC_PLAIN, LC_HEAD, LC_NONHEAD, LC_HEAD2 };
#define LC_CBLKCNT 0x800u  // a nonhead's delta holds its pcluster's block count

#define MAX_PCLUSTER (1u << 20)

struct seen { uint64_t nid; char *path; };

struct fs {
    int fd;
    uint64_t image_size;
    uint32_t block_bits, block_size;
    uint64_t meta;  // byte offset inode numbers count from
    uint32_t build_time;
    uint32_t incompat;
    char *err;
    unsigned long err_len;
    // first extracted path of each multiply linked inode
    struct seen *seen;
    size_t seen_len, seen_cap;
    int root_fd;
    struct tawcroot_owners_header *owners;
    uint8_t *in;  // one pcluster
    uint8_t *out; // one decoded extent
    size_t out_cap;
};

struct inode {
    uint64_t nid;
    uint16_t mode;
    uint32_t uid, gid, links;
    uint64_t size;
    uint64_t mtime;
    int layout;
    uint32_t start_block;
    uint64_t end;  // byte offset after the inode and its xattrs
};

static int fail(struct fs *fs, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(fs->err, fs->err_len, fmt, ap);
    va_end(ap);
    return -1;
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

static int read_at(struct fs *fs, void *out, size_t len, uint64_t off)
{
    if (off > fs->image_size || fs->image_size - off < len) return fail(fs, "read past the end of the image");
    for (size_t done = 0; done < len;) {
        ssize_t n = pread(fs->fd, (uint8_t *)out + done, len - done, (off_t)(off + done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return fail(fs, "read image: %s", n ? strerror(errno) : "short read");
        done += (size_t)n;
    }
    return 0;
}

static int read_inode(struct fs *fs, uint64_t nid, struct inode *in)
{
    if (nid > fs->image_size / 32) return fail(fs, "bad inode %llu", (unsigned long long)nid);
    uint64_t off = fs->meta + nid * 32;
    uint8_t raw[64];
    if (read_at(fs, raw, 32, off)) return -1;
    uint16_t format = le16(raw), xattrs = le16(raw + 2);
    uint32_t len = format & 1 ? 64 : 32;
    if (len == 64 && read_at(fs, raw, 64, off)) return -1;
    if (format >> 4) return fail(fs, "inode %llu has an unknown format %#x", (unsigned long long)nid, format);
    in->nid = nid;
    in->layout = format >> 1 & 7;
    in->mode = le16(raw + 4);
    in->start_block = le32(raw + 16);
    if (len == 64) {
        in->size = le64(raw + 8);
        in->uid = le32(raw + 24);
        in->gid = le32(raw + 28);
        in->mtime = le64(raw + 32);
        in->links = le32(raw + 44);
    } else {
        in->links = le16(raw + 6);
        in->size = le32(raw + 8);
        in->uid = le16(raw + 24);
        in->gid = le16(raw + 26);
        in->mtime = fs->build_time;
    }
    in->end = off + len + (xattrs ? 12 + (uint64_t)(xattrs - 1) * 4 : 0);
    return 0;
}

// ---- contents -----------------------------------------------------------

// Receives a file's bytes in order
typedef int (*sink_fn)(struct fs *fs, const uint8_t *data, size_t len, void *ctx);

static int read_flat(struct fs *fs, const struct inode *in, sink_fn sink, void *ctx)
{
    uint64_t raw = in->size;
    // Inline: the last block's bytes follow the inode
    if (in->layout == FLAT_INLINE && in->size) raw = (in->size - 1) >> fs->block_bits << fs->block_bits;
    for (uint64_t done = 0; done < in->size;) {
        uint64_t left = done < raw ? raw - done : in->size - done;
        size_t n = left < MAX_PCLUSTER ? (size_t)left : MAX_PCLUSTER;
        uint64_t off = done < raw ? ((uint64_t)in->start_block << fs->block_bits) + done : in->end + (done - raw);
        if (read_at(fs, fs->in, n, off) || sink(fs, fs->in, n, ctx)) return -1;
        done += n;
    }
    return 0;
}

// One LZ4 block that decodes to exactly out_len bytes, or with `more` to at
// least that many, the rest dropped. 0 on success.
static int lz4_decode(const uint8_t *ip, size_t in_len, uint8_t *out, size_t out_len, int more)
{
    const uint8_t *iend = ip + in_len;
    uint8_t *op = out, *oend = out + out_len;
    while (ip < iend) {
        unsigned token = *ip++;
        size_t len = token >> 4;
        if (len == 15) {
            uint8_t b;
            do {
                if (ip >= iend) return -1;
                len += b = *ip++;
            } while (b == 255);
        }
        if (more && len > (size_t)(oend - op)) len = (size_t)(oend - op);
        if (len > (size_t)(iend - ip) || len > (size_t)(oend - op)) return -1;
        memcpy(op, ip, len);
        op += len;
        ip += len;
        if (op == oend) return 0;  // the last sequence has no match
        if (iend - ip < 2) return -1;
        size_t dist = le16(ip);
        ip += 2;
        if (!dist || dist > (size_t)(op - out)) return -1;
        len = token & 15;
        if (len == 15) {
            uint8_t b;
            do {
                if (ip >= iend) return -1;
                len += b = *ip++;
            } while (b == 255);
        }
        len += 4;
        if (more && len > (size_t)(oend - op)) len = (size_t)(oend - op);
        if (len > (size_t)(oend - op)) return -1;
        if (dist >= len) {
            memcpy(op, op - dist, len);
            op += len;
        } else {
            for (; len; len--, op++) *op = op[-(ptrdiff_t)dist];
        }
        if (more && op == oend) return 0;
    }
    return -1;
}

// A compressed file's index: one entry per logical cluster (a block)
struct index {
    uint8_t *data;
    uint64_t base, len;  // the part of the image in data
    uint64_t start;      // byte offset of the first entry
    uint64_t count;
    uint64_t first4, packed2;  // compacted: entries of 4 bytes, then of 2
    int full, big;
};

struct cluster { unsigned type; uint32_t ofs, blocks; uint32_t block; };

// Entry i of the pack at p: 2 of 4 bytes or 16 of 2, then a block number
static unsigned pack_entry(const uint8_t *p, unsigned bits, unsigned i, uint32_t *lo)
{
    unsigned at = bits * i;
    uint32_t v = (p[at / 8] | (uint32_t)p[at / 8 + 1] << 8 | (uint32_t)p[at / 8 + 2] << 16) >> (at & 7);
    *lo = v & 0xfff;
    return v >> 12 & 3;
}

static int load_cluster(struct fs *fs, const struct index *x, uint64_t lcn, struct cluster *c)
{
    c->blocks = 0;
    c->block = 0;
    if (x->full) {
        uint64_t off = x->start + lcn * 8 - x->base;
        if (off + 8 > x->len) return fail(fs, "corrupt compression index");
        const uint8_t *e = x->data + off;
        c->type = le16(e) & 3;
        c->ofs = le16(e + 2);
        if (c->type != LC_NONHEAD) c->block = le32(e + 4);
        else if (le16(e + 4) & LC_CBLKCNT) c->blocks = le16(e + 4) & ~LC_CBLKCNT;
        return 0;
    }
    uint64_t pos = x->start;
    unsigned size = 4;
    if (lcn >= x->first4) {
        lcn -= x->first4;
        pos += x->first4 * 4;
        if (lcn < x->packed2) {
            size = 2;
        } else {
            lcn -= x->packed2;
            pos += x->packed2 * 2;
        }
    }
    pos += lcn * size;
    unsigned pack = size == 2 ? 32 : 8, bits = size == 2 ? 14 : 16;
    unsigned i = (unsigned)(pos % pack) / size;
    uint64_t off = pos - pos % pack - x->base;
    if (off + pack > x->len) return fail(fs, "corrupt compression index");
    const uint8_t *p = x->data + off;
    uint32_t lo;
    c->type = pack_entry(p, bits, i, &lo);
    c->ofs = lo;
    if (c->type == LC_NONHEAD) {
        if (lo & LC_CBLKCNT) c->blocks = lo & ~LC_CBLKCNT;
        return 0;
    }
    // The pack stores the block before its first head's; count the blocks
    // of the pclusters that start between there and here.
    uint32_t n = x->big ? 0 : 1;
    while (i > 0) {
        unsigned type = pack_entry(p, bits, --i, &lo);
        if (type != LC_NONHEAD) {
            n++;
        } else if (!x->big) {
            if (lo > i) break;  // its head is in an earlier pack
            i -= lo;
            n++;
        } else if (lo & LC_CBLKCNT) {
            // This one holds its head's size; the head comes right before
            n += lo & ~LC_CBLKCNT;
            if (!i) break;
            i--;
        } else {
            if (lo < 2) return fail(fs, "corrupt compression index");
            // Land after the entry that holds the size
            if (lo - 2 >= i) {
                i = 0;
                break;
            }
            i -= lo - 2;
        }
    }
    c->block = le32(p + pack - 4) + n;
    return 0;
}

// Decodes one extent: len bytes of the file from `blocks` blocks
static int read_extent(struct fs *fs, const struct cluster *c, uint64_t len, sink_fn sink, void *ctx)
{
    uint64_t in_len = (uint64_t)c->blocks << fs->block_bits;
    if (!in_len || in_len > MAX_PCLUSTER) return fail(fs, "corrupt compressed extent size");
    if (read_at(fs, fs->in, (size_t)in_len, (uint64_t)c->block << fs->block_bits)) return -1;
    if (c->type == LC_PLAIN) {
        if (len > in_len) return fail(fs, "corrupt stored extent");
        return sink(fs, fs->in, (size_t)len, ctx);
    }
    if (len > in_len * 256) return fail(fs, "corrupt compressed extent length");  // beyond what LZ4 can reach
    if (len > fs->out_cap) {
        uint8_t *out = realloc(fs->out, (size_t)len);
        if (!out) return fail(fs, "out of memory");
        fs->out = out;
        fs->out_cap = (size_t)len;
    }
    // The data ends with the pcluster, zeros before it. The legacy format
    // starts with it, and may hold more than the extent uses.
    const int legacy = !(fs->incompat & INCOMPAT_ZERO_PADDING);
    size_t pad = 0;
    if (!legacy)
        while (pad < in_len && !fs->in[pad]) pad++;
    if (lz4_decode(fs->in + pad, (size_t)in_len - pad, fs->out, (size_t)len, legacy)) return fail(fs, "corrupt LZ4 data");
    return sink(fs, fs->out, (size_t)len, ctx);
}

static int read_compressed(struct fs *fs, const struct inode *in, sink_fn sink, void *ctx)
{
    if (!in->size) return 0;
    uint8_t h[8];
    uint64_t at = (in->end + 7) & ~7ull;
    if (read_at(fs, h, sizeof h, at)) return -1;
    unsigned advise = le16(h + 4), algorithm = h[6], cluster_bits = h[7];
    if (advise & ~(ADVISE_COMPACTED_2B | ADVISE_BIG_PCLUSTER_1 | ADVISE_BIG_PCLUSTER_2))
        return fail(fs, "unsupported compression layout %#x", advise);
    if (algorithm & 15) return fail(fs, "unsupported compression algorithm %u", algorithm & 15);
    if (cluster_bits || fs->block_bits != 12) return fail(fs, "unsupported compression cluster size");

    struct index x = { .full = in->layout == COMPRESSED_FULL, .big = !!(advise & ADVISE_BIG_PCLUSTER_1) };
    x.count = (in->size + fs->block_size - 1) >> fs->block_bits;
    if (x.count > fs->image_size) return fail(fs, "implausible file size");
    uint64_t bytes;
    if (x.full) {
        x.start = at + 16;
        bytes = x.count * 8;
    } else {
        x.start = at + 8;
        x.first4 = (32 - x.start % 32) / 4 & 7;
        if (x.first4 > x.count) x.first4 = x.count;
        if (advise & ADVISE_COMPACTED_2B) x.packed2 = (x.count - x.first4) / 16 * 16;
        bytes = x.packed2 * 2 + (x.count - x.packed2) * 4;
    }
    x.base = x.start & ~31ull;
    x.len = ((x.start + bytes + 31) & ~31ull) - x.base;
    if (x.base < fs->image_size && x.len > fs->image_size - x.base) x.len = fs->image_size - x.base;
    x.data = malloc((size_t)x.len);
    if (!x.data) return fail(fs, "out of memory");
    int rv = read_at(fs, x.data, (size_t)x.len, x.base);

    struct cluster head = {0}, c;
    uint64_t head_start = 0, head_lcn = 0;
    for (uint64_t lcn = 0; !rv && lcn < x.count; lcn++) {
        if ((rv = load_cluster(fs, &x, lcn, &c))) break;
        if (c.type == LC_NONHEAD) {
            if (!lcn) rv = fail(fs, "corrupt compression index");
            else if (lcn == head_lcn + 1 && c.blocks && x.big) head.blocks = c.blocks;
            continue;
        }
        if (c.type == LC_HEAD2) {
            rv = fail(fs, "unsupported second compression algorithm");
            break;
        }
        uint64_t start = (lcn << fs->block_bits) + c.ofs;
        if (c.ofs >= fs->block_size || (!lcn && start)) {
            rv = fail(fs, "corrupt compression index");
            break;
        }
        if (start >= in->size) break;  // marks where the last extent ends
        if (lcn) rv = read_extent(fs, &head, start - head_start, sink, ctx);
        head = c;
        head.blocks = 1;
        head_start = start;
        head_lcn = lcn;
    }
    if (!rv) rv = read_extent(fs, &head, in->size - head_start, sink, ctx);
    free(x.data);
    return rv;
}

static int read_contents(struct fs *fs, const struct inode *in, sink_fn sink, void *ctx)
{
    switch (in->layout) {
    case FLAT_PLAIN:
    case FLAT_INLINE:
        return read_flat(fs, in, sink, ctx);
    case COMPRESSED_FULL:
    case COMPRESSED_COMPACT:
        return read_compressed(fs, in, sink, ctx);
    default:
        return fail(fs, "unsupported file layout %d", in->layout);
    }
}

struct mem { uint8_t *data; uint64_t size, used; };

static int to_mem(struct fs *fs, const uint8_t *data, size_t len, void *ctx)
{
    struct mem *m = ctx;
    if (len > m->size - m->used) return fail(fs, "file longer than its size");
    memcpy(m->data + m->used, data, len);
    m->used += len;
    return 0;
}

// Directories and symlinks; adds a terminating zero
static int read_all(struct fs *fs, const struct inode *in, struct mem *m)
{
    if (in->size > (64u << 20)) return fail(fs, "directory or symlink too large");
    *m = (struct mem){ .data = calloc(1, (size_t)in->size + 1), .size = in->size };
    if (!m->data) return fail(fs, "out of memory");
    if (!read_contents(fs, in, to_mem, m)) return 0;
    free(m->data);
    return -1;
}

static int to_file(struct fs *fs, const uint8_t *data, size_t len, void *ctx)
{
    int out = *(int *)ctx;
    while (len) {
        ssize_t n = write(out, data, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return fail(fs, "write: %s", strerror(errno));
        data += n;
        len -= (size_t)n;
    }
    return 0;
}

// ---- tree -----------------------------------------------------------------

static struct seen *find_seen(struct fs *fs, uint64_t nid)
{
    for (size_t i = 0; i < fs->seen_len; i++)
        if (fs->seen[i].nid == nid) return &fs->seen[i];
    return NULL;
}

static void add_seen(struct fs *fs, uint64_t nid, const char *path)
{
    if (fs->seen_len == fs->seen_cap) {
        size_t cap = fs->seen_cap ? fs->seen_cap * 2 : 64;
        struct seen *s = realloc(fs->seen, cap * sizeof *s);
        if (!s) return;  // later links become copies
        fs->seen = s;
        fs->seen_cap = cap;
    }
    char *copy = strdup(path);
    if (copy) fs->seen[fs->seen_len++] = (struct seen){ nid, copy };
}

static void finish(struct fs *fs, int fd, const struct inode *in)
{
    struct timespec ts[2] = { { (time_t)in->mtime, 0 }, { (time_t)in->mtime, 0 } };
    struct stat st;
    fchmod(fd, in->mode & 07777);
    futimens(fd, ts);
    if (!fstat(fd, &st)) own(fs->owners, &st, in->uid, in->gid);
}

static int extract_dir(struct fs *fs, const struct inode *in, int dirfd, const char *rel, int depth);

static int extract_entry(struct fs *fs, uint64_t nid, int dirfd, const char *name, const char *rel, int depth)
{
    struct inode in;
    if (read_inode(fs, nid, &in)) return -1;
    switch (in.mode & S_IFMT) {
    case S_IFDIR: {
        if (mkdirat(dirfd, name, 0700) && errno != EEXIST) return fail(fs, "mkdir %s: %s", rel, strerror(errno));
        int sub = openat(dirfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (sub < 0) return fail(fs, "open %s: %s", rel, strerror(errno));
        int rv = extract_dir(fs, &in, sub, rel, depth + 1);
        if (!rv) finish(fs, sub, &in);
        close(sub);
        return rv;
    }
    case S_IFREG: {
        struct seen *first = in.links > 1 ? find_seen(fs, nid) : NULL;
        // Android denies link(2) to apps: falls back to a copy
        if (first && !linkat(fs->root_fd, first->path, dirfd, name, 0)) return 0;
        int out = openat(dirfd, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (out < 0) return fail(fs, "create %s: %s", rel, strerror(errno));
        int rv = read_contents(fs, &in, to_file, &out);
        if (rv) {
            char why[256];
            snprintf(why, sizeof why, "%s", fs->err);
            fail(fs, "%s: %s", rel, why);
        } else {
            finish(fs, out, &in);
            if (in.links > 1 && !first) add_seen(fs, nid, rel);
        }
        close(out);
        return rv;
    }
    case S_IFLNK: {
        struct mem m;
        if (read_all(fs, &in, &m)) return -1;
        int rv = symlinkat((const char *)m.data, dirfd, name) ? fail(fs, "symlink %s: %s", rel, strerror(errno)) : 0;
        free(m.data);
        struct stat st;
        if (!rv) {
            struct timespec ts[2] = { { (time_t)in.mtime, 0 }, { (time_t)in.mtime, 0 } };
            utimensat(dirfd, name, ts, AT_SYMLINK_NOFOLLOW);
            if (!fstatat(dirfd, name, &st, AT_SYMLINK_NOFOLLOW)) own(fs->owners, &st, in.uid, in.gid);
        }
        return rv;
    }
    default:
        return 0;  // device nodes, fifos and sockets, as in ext4_extract.c
    }
}

static int extract_dir(struct fs *fs, const struct inode *in, int dirfd, const char *rel, int depth)
{
    if (depth > 64) return fail(fs, "directory nesting too deep at %s", rel);
    struct mem m;
    if (read_all(fs, in, &m)) return -1;
    int rv = 0;
    char child[4096], name[256];
    for (uint64_t block = 0; !rv && block < m.size; block += fs->block_size) {
        // Each block: 12-byte entries, then their names
        const uint8_t *b = m.data + block;
        uint32_t len = m.size - block < fs->block_size ? (uint32_t)(m.size - block) : fs->block_size;
        uint32_t names = len >= 12 ? le16(b + 8) : 0;
        if (names < 12 || names % 12 || names > len) {
            rv = fail(fs, "corrupt directory %s", rel);
            break;
        }
        for (uint32_t e = 0; !rv && e < names; e += 12) {
            uint32_t from = le16(b + e + 8), to = e + 12 < names ? le16(b + e + 20) : len;
            if (from < names || to <= from || to > len) {
                rv = fail(fs, "corrupt directory %s", rel);
                break;
            }
            size_t n = strnlen((const char *)b + from, to - from);
            if (!n || n > 255) {
                rv = fail(fs, "corrupt name in directory %s", rel);
                break;
            }
            memcpy(name, b + from, n);
            name[n] = 0;
            if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
            if (strchr(name, '/') || snprintf(child, sizeof child, "%s%s%s", rel, *rel ? "/" : "", name) >= (int)sizeof child) {
                rv = fail(fs, "corrupt name in directory %s", rel);
                break;
            }
            rv = extract_entry(fs, le64(b + e), dirfd, name, child, depth);
        }
    }
    free(m.data);
    return rv;
}

int vine_erofs_extract(const char *image, const char *dest, const char *owners_path, char *err, unsigned long err_len)
{
    struct fs fs = { .fd = -1, .root_fd = -1, .err = err, .err_len = err_len };
    if (err_len) err[0] = 0;
    int owners_fd = -1, rv = -1;
    struct stat ist;
    struct inode root;
    uint8_t sb[128];
    fs.fd = open(image, O_RDONLY | O_CLOEXEC);
    if (fs.fd < 0) return fail(&fs, "open %s: %s", image, strerror(errno));
    if (fstat(fs.fd, &ist)) {
        fail(&fs, "stat %s: %s", image, strerror(errno));
        goto out;
    }
    fs.image_size = (uint64_t)ist.st_size;
    if (read_at(&fs, sb, sizeof sb, 1024)) goto out;
    if (le32(sb) != EROFS_MAGIC) {
        fail(&fs, "%s is not an EROFS image", image);
        goto out;
    }
    fs.incompat = le32(sb + 80);
    if (fs.incompat & ~INCOMPAT_SUPPORTED) {
        fail(&fs, "unsupported EROFS features %#x", fs.incompat & ~INCOMPAT_SUPPORTED);
        goto out;
    }
    fs.block_bits = sb[12];
    if (fs.block_bits < 9 || fs.block_bits > 16 || sb[90]) {
        fail(&fs, "implausible superblock");
        goto out;
    }
    fs.block_size = 1u << fs.block_bits;
    fs.meta = (uint64_t)le32(sb + 40) << fs.block_bits;
    fs.build_time = le32(sb + 24);
    fs.in = malloc(MAX_PCLUSTER);
    if (!fs.in) {
        fail(&fs, "out of memory");
        goto out;
    }
    if (mkdir(dest, 0700) && errno != EEXIST) {
        fail(&fs, "mkdir %s: %s", dest, strerror(errno));
        goto out;
    }
    fs.root_fd = open(dest, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fs.root_fd < 0) {
        fail(&fs, "open %s: %s", dest, strerror(errno));
        goto out;
    }
    if (owners_path && !(fs.owners = open_owners(owners_path, &owners_fd, err, err_len))) goto out;
    if (read_inode(&fs, le16(sb + 14), &root)) goto out;
    if (!S_ISDIR(root.mode)) {
        fail(&fs, "the root inode is not a directory");
        goto out;
    }
    rv = extract_dir(&fs, &root, fs.root_fd, "", 0);
    if (!rv) finish(&fs, fs.root_fd, &root);
out:
    if (fs.owners) munmap(fs.owners, TAWCROOT_OWNERS_BYTES);
    if (owners_fd >= 0) close(owners_fd);
    for (size_t i = 0; i < fs.seen_len; i++) free(fs.seen[i].path);
    free(fs.seen);
    free(fs.in);
    free(fs.out);
    if (fs.root_fd >= 0) close(fs.root_fd);
    close(fs.fd);
    return rv;
}

int vine_image_extract(const char *image, const char *dest, const char *owners_path, char *err, unsigned long err_len)
{
    uint8_t magic[4] = {0};
    int fd = open(image, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        if (pread(fd, magic, sizeof magic, 1024) != (ssize_t)sizeof magic) memset(magic, 0, sizeof magic);
        close(fd);
    }
    return (le32(magic) == EROFS_MAGIC ? vine_erofs_extract : vine_ext4_extract)(image, dest, owners_path, err, err_len);
}

#ifdef VINE_IMAGE_EXTRACT_MAIN
int main(int argc, char **argv)
{
    const char *owners = argc == 5 && !strcmp(argv[3], "--owners") ? argv[4] : NULL;
    if (argc != 3 && !owners) {
        fprintf(stderr, "usage: imgextract IMAGE DEST [--owners TABLE]\n");
        return 2;
    }
    char err[512];
    if (vine_image_extract(argv[1], argv[2], owners, err, sizeof err)) {
        fprintf(stderr, "imgextract: %s\n", err);
        return 1;
    }
    return 0;
}
#endif
