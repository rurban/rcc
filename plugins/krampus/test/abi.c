// --prove with the calling convention of the target: all of this is bounded,
// which is seen only where the arguments and the registers that a call keeps
// are those of the target (System V, or Windows: rcx rdx r8 r9, rsi and rdi
// kept, and ___chkstk_ms before a frame of a page or more).
#include <stdio.h>
#include <stdlib.h>

void *second(int tag, size_t n) { return n > 1000 ? NULL : realloc(NULL, n); }
void *third(void **out, size_t align, size_t n) { return n > 1000 || align != 16 ? NULL : calloc(align, n); }

// the size lives through a call
void *after(size_t n, size_t m) {
    if (n > 1000 || m > 1000) return NULL;
    puts("first");
    void *p = malloc(n);
    puts("second");
    free(p);
    return malloc(m);
}

// a frame of more than a page
int frame(const char *s, size_t n) {
    char page[3 * 4096];
    if (n >= sizeof page) return 0;
    for (size_t k = 0; k < n; k++) page[k] = s[k];
    page[n] = 0;
    void *p = n > 100 ? NULL : malloc(n + 1);
    free(p);
    return puts(page);
}
