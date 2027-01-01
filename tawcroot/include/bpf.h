#ifndef TAWCROOT_BPF_H
#define TAWCROOT_BPF_H

#include <ucontext.h>
#include "arch.h"

/* bpf(2) in an init session: the map commands, on the files of bpfmap.h. */
long tawcroot_bpf(const tawcroot_syscall_args *a, ucontext_t *uc);

#endif
