/* `tawcroot --init` mount emulation: tmpfs, bind (recursive too), move and umount
 * through the session's mount table, seen by an older process, an
 * exec'd image and /proc/self/mountinfo; mount namespaces
 * (unshare(CLONE_NEWNS)) keep their changes private; plus the container-style
 * uid_map and read-only /proc/sys.
 *
 * Exit 42 on success; every other code names the failed step. */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include "../../../include/bpfmap.h"
#include <sys/vfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int exists(const char *p) { return access(p, F_OK) == 0; }

static int slurp(const char *path, char *buf, size_t cap)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	size_t have = 0;
	ssize_t n;
	while (have + 1 < cap && (n = read(fd, buf + have, cap - 1 - have)) > 0)
		have += (size_t)n;
	close(fd);
	buf[have] = 0;
	return (int)have;
}

static int touch(const char *p)
{
	int fd = open(p, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	close(fd);
	return 0;
}

static long map_op(int cmd, int fd, const void *key, void *value, unsigned long long flags)
{
	struct { unsigned fd, pad; unsigned long long key, value, flags; } a =
		{ (unsigned)fd, 0, (unsigned long long)(uintptr_t)key, (unsigned long long)(uintptr_t)value, flags };
	return syscall(__NR_bpf, cmd, &a, sizeof a);
}

enum { LOOKUP = 1, UPDATE, DELETE, NEXT, OBJ_GET = 7, INFO = 15 };

static int make_map(const char *path, unsigned type, unsigned key_size, unsigned value_size, unsigned entries)
{
	const struct bpfmap_header h = { .magic = BPFMAP_MAGIC, .type = type, .key_size = key_size,
		.value_size = value_size, .max_entries = entries };
	int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
	if (fd < 0 || ftruncate(fd, (off_t)bpfmap_bytes(&h)) != 0 || write(fd, &h, sizeof h) != sizeof h) return -1;
	close(fd);
	struct { unsigned long long path; unsigned fd, flags; } g = { (unsigned long long)(uintptr_t)path, 0, 0 };
	return (int)syscall(__NR_bpf, OBJ_GET, &g, sizeof g);
}

static int bpf_maps(const char *path)
{
	unsigned k = 0, next = 0, seen = 0;
	unsigned long long v = 0;
	int fd = make_map(path, BPFMAP_HASH, 4, 8, 3);
	if (fd < 0) return 63;
	unsigned info[6] = { 0 };
	struct { unsigned fd, len; unsigned long long info; } q = { (unsigned)fd, sizeof info, (unsigned long long)(uintptr_t)info };
	if (syscall(__NR_bpf, INFO, &q, sizeof q) != 0 || info[2] != 4 || info[3] != 8 || info[4] != 3) return 64;
	if (map_op(LOOKUP, fd, &k, &v, 0) != -1 || errno != ENOENT) return 65;
	for (k = 10; k < 13; ++k) {
		v = k * 7;
		if (map_op(UPDATE, fd, &k, &v, 0) != 0) return 66;
	}
	if (map_op(UPDATE, fd, &k, &v, 0) != -1 || errno != E2BIG) return 67;
	k = 11;
	if (map_op(UPDATE, fd, &k, &v, 1 /* BPF_NOEXIST */) != -1 || errno != EEXIST) return 68;
	if (map_op(LOOKUP, fd, &k, &v, 0) != 0 || v != 77) return 69;
	for (long r = map_op(NEXT, fd, NULL, &next, 0); r == 0; r = map_op(NEXT, fd, &k, &next, 0)) {
		seen += next;
		k = next;
	}
	if (errno != ENOENT || seen != 33) return 70;
	k = 11;
	if (map_op(DELETE, fd, &k, NULL, 0) != 0 || map_op(DELETE, fd, &k, NULL, 0) != -1 || errno != ENOENT) return 71;
	k = 12;
	if (map_op(LOOKUP, fd, &k, &v, 0) != 0 || v != 84) return 72;
	close(fd);

	fd = make_map(path, BPFMAP_ARRAY, 4, 8, 2);
	k = 1;
	v = 5;
	if (fd < 0 || map_op(UPDATE, fd, &k, &v, 0) != 0) return 73;
	v = 0;
	if (map_op(LOOKUP, fd, &k, &v, 0) != 0 || v != 5) return 74;
	k = 2;
	if (map_op(LOOKUP, fd, &k, &v, 0) != -1 || errno != ENOENT) return 75;
	close(fd);

	/* The longest matching prefix: 10.0.0.0/8, then 10.1.0.0/16 */
	struct { unsigned len; unsigned char ip[4]; } p = { 8, { 10, 0, 0, 0 } };
	fd = make_map(path, BPFMAP_LPM_TRIE, 8, 8, 4);
	v = 8;
	if (fd < 0 || map_op(UPDATE, fd, &p, &v, 0) != 0) return 76;
	p.len = 16; p.ip[1] = 1; v = 16;
	if (map_op(UPDATE, fd, &p, &v, 0) != 0) return 76;
	p.len = 32; p.ip[3] = 9;
	if (map_op(LOOKUP, fd, &p, &v, 0) != 0 || v != 16) return 77;
	p.ip[1] = 2;
	if (map_op(LOOKUP, fd, &p, &v, 0) != 0 || v != 8) return 78;
	p.ip[0] = 11;
	if (map_op(LOOKUP, fd, &p, &v, 0) != -1 || errno != ENOENT) return 79;
	close(fd);
	int plain = open("/proc/self/status", O_RDONLY);
	if (map_op(LOOKUP, plain, &k, &v, 0) != -1 || errno != EINVAL) return 80;
	close(plain);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "vfork")) return 0;
	if (argc > 1 && !strcmp(argv[1], "ns-exec"))   /* exec keeps the namespace */
		return exists("/mnt/n/z") && !exists("/mnt/v/y") ? 0 : 1;
	if (argc > 1 && !strcmp(argv[1], "joined")) return exists("/run/joined") ? 42 : 1;
	if (argc > 1) return exists("/mnt/t/x") ? 0 : 1;   /* after exec */

	char buf[8192];
	mkdir("/mnt", 0755);
	if (mkdir("/mnt/t", 0755) != 0 || mkdir("/mnt/b", 0755) != 0 ||
	    mkdir("/mnt/c", 0755) != 0) return 1;
	if (touch("/mnt/t/under") != 0) return 2;

	/* A process started before the mount sees it afterwards. */
	int p[2];
	if (pipe(p) != 0) return 3;
	pid_t old = fork();
	if (old < 0) return 4;
	if (old == 0) {
		char c;
		if (read(p[0], &c, 1) != 1) _exit(1);
		_exit(exists("/mnt/t/x") && !exists("/mnt/t/under") ? 0 : 2);
	}

	/* libmount-style watch: epoll on a mountinfo fd wakes on changes. */
	int ep = epoll_create1(EPOLL_CLOEXEC);
	int mi = open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
	struct epoll_event ev = { .events = EPOLLPRI | EPOLLIN | EPOLLET,
				  .data.u64 = 0xb400006fcd663aa8ull }, got;
	if (ep < 0 || mi < 0 || epoll_ctl(ep, EPOLL_CTL_ADD, mi, &ev) != 0) return 5;
	if (epoll_wait(ep, &got, 1, 0) != 0) return 6;
	struct timespec ms = { 0, 1500000 }, bad = { 0, 1000000000 };   /* epoll_pwait2 */
	if (syscall(441, ep, &got, 1, &ms, 0, 8) != 0) return 57;
	if (syscall(441, ep, &got, 1, &bad, 0, 8) != -1 || errno != EINVAL) return 58;

	if (mount("tmpfs", "/mnt/t", "tmpfs", 0, "mode=0755") != 0) return 10;
	if (epoll_wait(ep, &got, 1, 2000) != 1) return 7;
	if (got.data.u64 != ev.data.u64) return 17;   /* full 64-bit data back */
	close(open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC));   /* drains */
	if (epoll_wait(ep, &got, 1, 0) != 0) return 8;
	if (exists("/mnt/t/under")) return 11;
	struct statfs sf;
	if (statfs("/mnt/t", &sf) != 0 || sf.f_type != 0x01021994) return 12;
	struct stat st;
	if (stat("/mnt/t", &st) != 0 || (st.st_mode & 07777) != 0755) return 13;
	if (touch("/mnt/t/x") != 0) return 14;
	if (slurp("/proc/self/mountinfo", buf, sizeof buf) < 0 ||
	    !strstr(buf, " /mnt/t rw,relatime - tmpfs tmpfs ")) return 15;
	if (slurp("/proc/mounts", buf, sizeof buf) < 0 ||
	    !strstr(buf, "tmpfs /mnt/t tmpfs rw")) return 16;

	int status = 0;
	if (write(p[1], "g", 1) != 1 || waitpid(old, &status, 0) != old ||
	    !WIFEXITED(status) || WEXITSTATUS(status) != 0) return 20;
	pid_t c = fork();
	if (c == 0) {
		execl("/bin/static_mount_check", "static_mount_check", "after-exec", (char *)0);
		_exit(9);
	}
	if (c < 0 || waitpid(c, &status, 0) != c || !WIFEXITED(status) ||
	    WEXITSTATUS(status) != 0) return 21;

	if (mount("/mnt/t", "/mnt/b", 0, MS_BIND, 0) != 0) return 30;
	if (!exists("/mnt/b/x")) return 31;
	/* An fd's path (bionic's realpath) goes through the newest of the
	 * binds sharing a source */
	int xfd = open("/mnt/b/x", O_PATH | O_CLOEXEC);
	char fdlink[64], real[256];
	snprintf(fdlink, sizeof fdlink, "/proc/self/fd/%d", xfd);
	ssize_t rl = xfd < 0 ? -1 : readlink(fdlink, real, sizeof real - 1);
	if (xfd >= 0) close(xfd);
	if (rl <= 0) return 39;
	real[rl] = 0;
	if (strcmp(real, "/mnt/b/x")) return 29;
	if (mount("/mnt/b", "/mnt/c", 0, MS_MOVE, 0) != 0) return 32;
	if (exists("/mnt/b/x") || !exists("/mnt/c/x")) return 33;
	if (umount2("/mnt/c", 0) != 0 || exists("/mnt/c/x")) return 34;

	/* MS_REC brings the mounts under the source along (zygote binds
	 * /mnt/user/<u> with FUSE inside onto /storage); a plain bind not. */
	if (mkdir("/mnt/t/sub", 0755) != 0 || mount("tmpfs", "/mnt/t/sub", "tmpfs", 0, 0) != 0 ||
	    touch("/mnt/t/sub/y") != 0) return 35;
	if (mount("/mnt/t", "/mnt/b", 0, MS_BIND | MS_REC, 0) != 0 || !exists("/mnt/b/sub/y")) return 36;
	if (mount("/mnt/t", "/mnt/c", 0, MS_BIND, 0) != 0 || !exists("/mnt/c/sub") || exists("/mnt/c/sub/y")) return 37;
	if (umount2("/mnt/c", 0) != 0 || umount2("/mnt/b/sub", 0) != 0 || umount2("/mnt/b", 0) != 0 ||
	    umount2("/mnt/t/sub", 0) != 0 || exists("/mnt/b/x")) return 38;

	close(open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC));
	if (umount2("/mnt/t", 0) != 0) return 40;
	if (epoll_wait(ep, &got, 1, 2000) != 1) return 9;
	if (!exists("/mnt/t/under") || exists("/mnt/t/x")) return 41;
	if (umount2("/mnt/t", 0) == 0 || errno != EINVAL) return 45;
	if (mount("none", "/mnt/t", "debugfs", 0, 0) == 0 || errno != EPERM) return 43;
	if (mount("tmpfs", "/run", "tmpfs", 0, 0) != 0) return 44;

	/* A level-triggered watcher that re-reads its own fd instead of
	 * reopening it (init's MountHandler) wakes once per change, not
	 * forever. */
	int ep2 = epoll_create1(EPOLL_CLOEXEC);
	int mi2 = open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
	struct epoll_event lt = { .events = EPOLLPRI | EPOLLERR }, got2;
	if (ep2 < 0 || mi2 < 0 || epoll_ctl(ep2, EPOLL_CTL_ADD, mi2, &lt) != 0) return 46;
	if (mount("tmpfs", "/mnt/b", "tmpfs", 0, 0) != 0) return 47;
	if (epoll_wait(ep2, &got2, 1, 2000) != 1) return 48;
	ssize_t got_n = (lseek(mi2, 0, SEEK_SET) == 0) ? read(mi2, buf, sizeof buf - 1) : -1;
	if (got_n <= 0) return 49;
	buf[got_n] = 0;
	if (!strstr(buf, " /mnt/b ")) return 55;
	if (epoll_wait(ep2, &got2, 1, 0) != 0) return 50;
	if (umount2("/mnt/b", 0) != 0 || epoll_wait(ep2, &got2, 1, 2000) != 1) return 51;
	/* the rewound fd reads the table as it is now */
	got_n = (lseek(mi2, 0, SEEK_SET) == 0) ? read(mi2, buf, sizeof buf - 1) : -1;
	if (got_n <= 0) return 52;
	buf[got_n] = 0;
	if (strstr(buf, " /mnt/b ")) return 53;
	close(mi2);
	close(ep2);

	/* Another process mounts; a vfork child (posix_spawn) is the first
	 * to see it, in memory it shares with us but with its own fds. */
	if (mkdir("/mnt/v", 0755) != 0) return 60;
	c = fork();
	if (c == 0) _exit(mount("tmpfs", "/mnt/v", "tmpfs", 0, 0) || touch("/mnt/v/y"));
	if (c < 0 || waitpid(c, &status, 0) != c || !WIFEXITED(status) ||
	    WEXITSTATUS(status) != 0) return 61;
	c = vfork();
	if (c == 0) {
		execl("/bin/static_mount_check", "static_mount_check", "vfork", (char *)0);
		_exit(9);
	}
	if (c < 0 || waitpid(c, &status, 0) != c || !WIFEXITED(status) ||
	    WEXITSTATUS(status) != 0) return 62;
	if (!exists("/mnt/v/y")) return 63;

	/* unshare(CLONE_NEWNS): the child's mounts and umounts stay in its
	 * copy of the table, and it keeps that copy across exec. */
	if (mkdir("/mnt/n", 0755) != 0) return 70;
	int go[2], done[2];
	if (pipe(go) != 0 || pipe(done) != 0) return 71;
	c = fork();
	if (c == 0) {
		char g;
		if (unshare(CLONE_NEWNS) != 0) _exit(1);
		if (mount("rootfs", "/", 0, MS_SLAVE | MS_REC, 0) != 0) _exit(2);
		if (mount("tmpfs", "/mnt/n", "tmpfs", 0, 0) != 0 || touch("/mnt/n/z") != 0) _exit(3);
		if (umount2("/mnt/v", 0) != 0 || exists("/mnt/v/y")) _exit(4);
		if (write(done[1], "m", 1) != 1 || read(go[0], &g, 1) != 1) _exit(5);
		execl("/bin/static_mount_check", "static_mount_check", "ns-exec", (char *)0);
		_exit(9);
	}
	char g;
	if (c < 0 || read(done[0], &g, 1) != 1) return 72;
	if (exists("/mnt/n/z") || !exists("/mnt/v/y")) return 73;
	if (write(go[1], "g", 1) != 1 || waitpid(c, &status, 0) != c || !WIFEXITED(status) ||
	    WEXITSTATUS(status) != 0) return 74;
	if (!exists("/mnt/v/y")) return 75;   /* the child's umount kept our tmpfs */

	/* Looks like a user-namespaced container. */
	if (slurp("/proc/self/uid_map", buf, sizeof buf) < 0 ||
	    strncmp(buf, "         0 ", 11) != 0) return 50;
	struct statvfs sv;
	if (statvfs("/proc/sys", &sv) != 0 || !(sv.f_flag & ST_RDONLY)) return 51;

	/* BPF maps are files in a bpf mount (bpf.c) */
	if (mkdir("/mnt/bpf", 0755) != 0 || mount("bpf", "/mnt/bpf", "bpf", 0, NULL) != 0) return 62;
	c = bpf_maps("/mnt/bpf/map_a");
	if (c) return c;
	if (umount2("/mnt/bpf", 0) != 0) return 62;

	/* Android's init: two peer namespaces it switches between by handle.
	 * Another process that unshares does get its own. */
	int ns = open("/proc/self/ns/mnt", O_RDONLY | O_CLOEXEC);
	if (ns < 0) return 52;
	if (getpid() == 1) {
		/* ...and tells apart by what the link reads */
		char first[64] = "", second[64] = "", back[64] = "";
		if (readlink("/proc/self/ns/mnt", first, sizeof first - 1) <= 0) return 59;
		if (unshare(CLONE_NEWNS) != 0) return 53;
		if (readlink("/proc/self/ns/mnt", second, sizeof second - 1) <= 0 || !strcmp(first, second)) return 60;
		if (setns(ns, CLONE_NEWNS) != 0) return 53;
		if (readlink("/proc/self/ns/mnt", back, sizeof back - 1) <= 0 || strcmp(first, back)) return 61;
		c = fork();
		if (c == 0) {
			if (setns(ns, CLONE_NEWNS) != 0) _exit(1);
			if (unshare(CLONE_NEWNS) != 0) _exit(2);
			_exit(setns(ns, CLONE_NEWNS) == -1 && errno == EPERM ? 0 : 3);
		}
		if (c < 0 || waitpid(c, &status, 0) != c || !WIFEXITED(status) || WEXITSTATUS(status) != 0) return 54;
	}
	if (setns(0, CLONE_NEWNS) != -1) return 55;
	close(ns);
	/* for a later `--join` run */
	if (mount("tmpfs", "/run", "tmpfs", 0, 0) != 0 || touch("/run/joined") != 0) return 56;
	return 42;
}
