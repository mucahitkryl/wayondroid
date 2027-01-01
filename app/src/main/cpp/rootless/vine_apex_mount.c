// The guest's apexd-bootstrap on images with .apex modules: shows the
// modules the engine unpacked (rootless_apex.h) as /apex. Static, since
// the guest's dynamic linker is itself in one of them.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>

int main(void)
{
    // Read-only, or ART refuses to run the apps in them
    if (!mount("/system/vine_apex", "/apex", NULL, MS_BIND, NULL) &&
        !mount(NULL, "/apex", NULL, MS_BIND | MS_REMOUNT | MS_RDONLY, NULL))
        return 0;
    fprintf(stderr, "vine_apex_mount: /apex: %s\n", strerror(errno));
    return 1;
}
