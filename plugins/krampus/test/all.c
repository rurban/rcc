// What --krampus=all adds (ALL), and --krampus leaves out as usual in C.
// Each function is one line: without -g the code has no other line for it.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>

int opens(const char *p) { return open(p, 0); } // ALL: passed
int closes(FILE *f) { return fclose(f); } // ALL: passed
void drops(const char *p) { open(p, 0); } // WARN: ignored
char **rows(int n) { char **v = malloc(n * sizeof *v); if (!v) return 0; for (int i = 0; i < n; i++) v[i] = malloc(10); return v; } // ALL: alloc
