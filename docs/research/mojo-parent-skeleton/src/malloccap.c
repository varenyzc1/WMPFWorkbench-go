// DYLD interposer (our own harness only). Capture host_launch's 544-byte (0x220) handle
// allocation and keep it readable, so the harness can inspect handle state (+0x30, +0xf8
// runtime, +0x150 check) after host_launch returns NULL.
//
// Key: do NOT use dlsym(RTLD_NEXT,"malloc") to find the real allocator - that recurses
// through the interposed malloc and hangs. Call the lower-level zone allocator directly
// (malloc_zone_malloc / malloc_zone_free), which is not interposed.
#include <stddef.h>
#include <stdlib.h>
#include <malloc/malloc.h>

#define CAP 256
void *g_h220[CAP];
int   g_h220_n = 0;

void *my_malloc(size_t n) {
    void *p = malloc_zone_malloc(malloc_default_zone(), n);
    if (n == 0x220 && p && g_h220_n < CAP) { g_h220[g_h220_n] = p; g_h220_n++; }
    return p;
}
void my_free(void *p) {
    if (!p) return;
    for (int i = 0; i < g_h220_n && i < CAP; i++) if (g_h220[i] == p) return; // leak tracked handles
    malloc_zone_free(malloc_zone_from_ptr(p) ? malloc_zone_from_ptr(p) : malloc_default_zone(), p);
}
void *my_calloc(size_t c, size_t n) {
    void *p = malloc_zone_calloc(malloc_default_zone(), c, n);
    if (c * n == 0x220 && p && g_h220_n < CAP) { g_h220[g_h220_n] = p; g_h220_n++; }
    return p;
}
void *my_realloc(void *o, size_t n) {
    return malloc_zone_realloc(malloc_zone_from_ptr(o) ? malloc_zone_from_ptr(o) : malloc_default_zone(), o, n);
}

__attribute__((used)) static struct { const void *r; const void *o; }
interp[] __attribute__((section("__DATA,__interpose"))) = {
    { (const void *)&my_malloc,  (const void *)&malloc },
    { (const void *)&my_free,    (const void *)&free },
    { (const void *)&my_calloc,  (const void *)&calloc },
    { (const void *)&my_realloc, (const void *)&realloc },
};
