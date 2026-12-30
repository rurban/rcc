// --prove: z3 is asked whether what each function takes is bounded.
#include <stdlib.h>

void *any(size_t n) { return malloc(n); } // WARN: unproved
void *small(size_t n) { return n > 1000 ? NULL : malloc(n); }
