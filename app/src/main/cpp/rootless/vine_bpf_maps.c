/* Runs in the guest as its bpfloader: makes the maps its BPF objects
 * describe, as files tawcroot serves through bpf(2) (bpfmap.h). Programs
 * can't be loaded by an app, so none are pinned.
 *
 *   vine_bpf_maps <dir of .o files>... */
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "../../../../../tawcroot/include/bpfmap.h"

/* bpf_map_def.h as of Android 16, in the section .android_maps */
struct map_def {
    uint32_t type, key_size, value_size, max_entries, flags;
    uint32_t uid, gid, mode;
    uint32_t min_loader, max_loader;
    uint32_t min_kernel, max_kernel;
    char locations[140]; /* where to create it, if not in place, and where to pin it */
    uint32_t name;
};
_Static_assert(sizeof(struct map_def) == 192, "bpf_map_def is 192 bytes");

#define PREFIX "/sys/fs/bpf/"

static void make_parents(char* path) {
    for (char* p = path + sizeof PREFIX - 1; (p = strchr(p, '/')); ++p) {
        *p = 0;
        mkdir(path, 0771);
        *p = '/';
    }
}

static int make_map(const struct map_def* d) {
    /* The pin location is the last of them: their lengths vary */
    char path[sizeof d->locations + 1] = "";
    for (size_t i = sizeof d->locations - sizeof PREFIX; i < sizeof d->locations; --i)
        if (!memcmp(d->locations + i, PREFIX, sizeof PREFIX - 1) && (i == 0 || !d->locations[i - 1])) {
            memcpy(path, d->locations + i, sizeof d->locations - i);
            break;
        }
    if (!path[0] || strstr(path, "/../")) {
        errno = EINVAL;
        return -1;
    }
    const struct bpfmap_header h = {
        .magic = BPFMAP_MAGIC, .type = d->type, .key_size = d->key_size, .value_size = d->value_size,
        .max_entries = d->max_entries, .flags = d->flags,
    };
    const uint64_t bytes = bpfmap_bytes(&h);
    if (!bytes) return 0;  /* ring buffers, socket storage: only programs fill them */
    make_parents(path);
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0660);
    if (fd < 0) return errno == EEXIST ? 0 : -1;
    int ok = ftruncate(fd, (off_t)bytes) == 0 && write(fd, &h, sizeof h) == (ssize_t)sizeof h;
    close(fd);
    return ok ? 1 : -1;
}

static int load(const char* path, uint32_t kernel) {
    int made = 0, fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(Elf64_Ehdr) || st.st_size > 64 << 20) {
        if (fd >= 0) close(fd);
        return -1;
    }
    const size_t size = (size_t)st.st_size;
    char* d = malloc(size);
    if (!d || read(fd, d, size) != (ssize_t)size) made = -1;
    close(fd);
    const Elf64_Ehdr* e = (const Elf64_Ehdr*)d;
    if (!made && (memcmp(e->e_ident, ELFMAG, SELFMAG) != 0 || e->e_shentsize != sizeof(Elf64_Shdr) ||
                  e->e_shoff > size || e->e_shnum > (size - e->e_shoff) / sizeof(Elf64_Shdr) || e->e_shstrndx >= e->e_shnum))
        made = -1;
    if (!made) {
        const Elf64_Shdr* s = (const Elf64_Shdr*)(d + e->e_shoff);
        const Elf64_Shdr* names = &s[e->e_shstrndx];
        static const char want[] = ".android_maps";
        for (int i = 0; i < e->e_shnum && made >= 0; ++i) {
            if (names->sh_offset > size || s[i].sh_name > size - names->sh_offset ||
                size - names->sh_offset - s[i].sh_name < sizeof want ||
                memcmp(d + names->sh_offset + s[i].sh_name, want, sizeof want) != 0 ||
                s[i].sh_offset > size || s[i].sh_size > size - s[i].sh_offset)
                continue;
            for (size_t k = 0; k + sizeof(struct map_def) <= s[i].sh_size; k += sizeof(struct map_def)) {
                struct map_def m;
                memcpy(&m, d + s[i].sh_offset + k, sizeof m);
                if (kernel < m.min_kernel || kernel >= m.max_kernel) continue;
                int r = make_map(&m);
                if (r < 0) {
                    fprintf(stderr, "vine_bpf_maps: map %zu of %s: %s\n", k / sizeof m, path, strerror(errno));
                    made = -1;
                    break;
                }
                made += r;
            }
        }
    }
    free(d);
    return made;
}

int main(int argc, char** argv) {
    struct utsname u;
    unsigned major = 0, minor = 0, patch = 0;
    if (uname(&u) != 0 || sscanf(u.release, "%u.%u.%u", &major, &minor, &patch) < 2) return 1;
    const uint32_t kernel = major << 24 | minor << 16 | (patch > 65535 ? 65535 : patch);
    int made = 0, failed = 0;
    for (int i = 1; i < argc; ++i) {
        DIR* dir = opendir(argv[i]);
        if (!dir) continue;
        for (struct dirent* e; (e = readdir(dir));) {
            size_t n = strlen(e->d_name);
            char path[512];
            if (n < 3 || strcmp(e->d_name + n - 2, ".o") != 0 || !strcmp(e->d_name, "test.o") ||
                snprintf(path, sizeof path, "%s/%s", argv[i], e->d_name) >= (int)sizeof path)
                continue;
            int r = load(path, kernel);
            if (r < 0) failed = 1;
            else made += r;
        }
        closedir(dir);
    }
    fprintf(stderr, "vine_bpf_maps: %d maps\n", made);
    return failed;
}
