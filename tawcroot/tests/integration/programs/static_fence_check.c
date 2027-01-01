/* SYNC_IOC_MERGE on eventfds, which stand in for the kernel's fences.
 * Exit 42 on success; every other code names the failed step. */

#define _GNU_SOURCE
#include <errno.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int merge(int a, int b)
{
	struct sync_merge_data d = { .name = "check", .fd2 = b, .fence = -1 };
	return ioctl(a, SYNC_IOC_MERGE, &d) ? -errno : d.fence;
}

static int ready(int fd)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	return poll(&p, 1, 0) == 1 && (p.revents & POLLIN);
}

static void signal_fence(int fd)
{
	uint64_t one = 1;
	(void)!write(fd, &one, sizeof one);
}

static void *later(void *fd)
{
	usleep(50000);
	signal_fence(*(int *)fd);
	return 0;
}

int main(void)
{
	int a = eventfd(0, EFD_CLOEXEC), b = eventfd(0, EFD_CLOEXEC);
	/* One fence merged with itself: how libui copies one */
	int m = merge(a, a);
	if (m < 0 || m == a) return 1;
	if (ready(m)) return 2;
	signal_fence(a);
	if (!ready(m)) return 3;
	/* A signalled one leaves the other, either way round */
	int ab = merge(a, b), ba = merge(b, a);
	if (ab < 0 || ba < 0) return 4;
	if (ready(ab) || ready(ba)) return 5;
	signal_fence(b);
	if (!ready(ab) || !ready(ba)) return 6;
	/* Two pending ones: signalled only once both are */
	int c = eventfd(0, EFD_CLOEXEC), d = eventfd(0, EFD_CLOEXEC);
	pthread_t t;
	if (pthread_create(&t, 0, later, &c)) return 7;
	int cd = merge(c, d);
	if (cd < 0 || !ready(c) || ready(cd)) return 8;
	signal_fence(d);
	if (!ready(cd)) return 9;
	pthread_join(t, 0);
	/* Anything else still fails: ENOTTY, or EACCES under SELinux */
	int p[2];
	if (pipe(p) || merge(p[0], p[0]) >= 0) return 10;
	if (merge(a, 9999) >= 0) return 11;
	return 42;
}
