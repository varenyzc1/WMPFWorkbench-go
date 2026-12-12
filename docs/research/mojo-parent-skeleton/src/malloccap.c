// DYLD interposer (our own harness only): intercept free() and, for any 0x220-byte block
// (host_launch's handle size), record the pointer and DON'T free it, so the harness can
// read the handle state (+0x30, +0xf8 runtime, +0x150 check) after host_launch returns.
#include <stddef.h>
#include <stdlib.h>
#include <dlfcn.h>
#include <malloc/malloc.h>   // malloc_size

#define CAP 256
void *g_h220[CAP];
int   g_h220_n = 0;

typedef void (*free_fn)(void *);
void my_free(void *p) {
    static free_fn real = NULL;
    if (!real) {
        // Bootstrap: dlsym may itself free() before `real` is set -> guard against
        // infinite recursion by leaking any free that arrives mid-resolution.
        static int resolving = 0;
        if (resolving) return;
        resolving = 1;
        real = (free_fn)dlsym(RTLD_NEXT, "free");
        resolving = 0;
        if (!real) return;
    }
    if (p && malloc_size(p) == 0x220) {
        if (g_h220_n < CAP) g_h220[g_h220_n] = p;
        g_h220_n++;
        return;                 // leak it so it stays readable
    }
    real(p);
}

__attribute__((used)) static struct { const void *r; const void *o; }
interp[] __attribute__((section("__DATA,__interpose"))) = {
    { (const void *)&my_free, (const void *)&free },
};
