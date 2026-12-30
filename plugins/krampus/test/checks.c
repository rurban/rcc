// The checks of --krampus that the source shows: each WARN names the check
// that is expected at that line, and no other line may have a warning.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#include <malloc.h>
#else
#include <alloca.h>
#include <unistd.h>
#endif

struct Big {
    char bytes[20000];
};

int copies(char *out, const char *in) {
    char name[16];
    strcpy(name, in); // WARN: copy
    strcpy(out, name); // WARN: copy
    return name[0];
}

void closes(FILE *f, FILE *g) {
    fflush(f); // WARN: ignored
    (void)fflush(g);
    if (fclose(f)) abort();
    fclose(g); // WARN: ignored
}

int checked(int fd, const char *s) {
    long n = write(fd, s, strlen(s));
    return n < 0;
}

int
by_value(struct Big b) // WARN: byvalue
{
    return b.bytes[0];
}

int by_pointer(const struct Big *b) {
    return b->bytes[0];
}

int stack_of(int n) {
    char *p = alloca(n); // WARN: dynamic
    p[0] = 0;
    return p[0];
}

int array_of(int n) {
    char v[n]; // WARN: dynamic
    memset(v, 0, n);
    return v[0];
}

int odd(int n);
int even(int n) { // WARN: recursion
    return n ? odd(n - 1) : 1;
}
int odd(int n) {
    return n ? even(n - 1) : 0;
}

static int depth(int n) // WARN: recursion
{
    return n ? depth(n - 1) + 1 : 0;
}

int deep(int n) {
    return depth(n);
}
