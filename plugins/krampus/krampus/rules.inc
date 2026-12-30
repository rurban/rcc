// made by santa (python3 -m santa.safe_say). Do not edit.
struct Rule { const char *id, *level, *name, *fix; };
inline constexpr Rule rule_table[] = {
    {"balance", "error", "stack pointer not restored", "give back exactly what was taken, on every way out"},
    {"grows", "error", "stack grows in a loop", "take the memory once, before the loop, or use malloc"},
    {"below", "error", "access below the stack", "move the stack pointer first, then write"},
    {"gets", "error", "input without a limit", "use fgets, which takes the size"},
    {"outside", "error", "heap overrun", "stop at the end of the block; do the last few bytes one by one"},
    {"unset", "error", "reads memory never written", "set it before the first read, or use calloc"},
    {"dynamic", "warning", "variable-size stack", "check the size against a limit first, or use malloc"},
    {"frame", "warning", "large stack frame", "move the big array to the heap, or make it static"},
    {"depth", "warning", "deep stack", "make the largest frame on that way smaller"},
    {"recursion", "warning", "recursion", "make it a loop, or count the depth and stop"},
    {"data", "warning", "loop without a bound", "also compare the pointer with the end of the buffer"},
    {"copy", "warning", "copy without a limit", "use snprintf, or memcpy with a length that was checked"},
    {"alloc", "warning", "allocates in a loop", "free in the loop, or allocate once before it"},
    {"stack", "warning", "more stack in use", "look at the largest frames"},
    {"heap", "warning", "more heap in use", "look for a buffer that grew, or is freed later than before"},
    {"left", "warning", "more memory not freed", "free it, if it grows with the input"},
    {"ignored", "warning", "result lost", "check the result"},
    {"passed", "warning", "result lost", "check the result (nothing to do if the caller gets it)"},
    {"unproved", "warning", "memory not proved bounded", "check the size against a limit first, below zero too"},
    {"unseen", "warning", "unchecked allocation", "compare the pointer with NULL before using it"},
    {"kernel", "note", "goes to the kernel directly", ""},
    {nullptr, nullptr, nullptr, nullptr}};
struct Why { const char *call, *text; };
inline constexpr Why why_table[] = {
    {"fclose", "If the disk is full, the end of the file is missing and nobody is told."},
    {"write", "A full disk or a short write goes unnoticed."},
    {"fwrite", "A full disk goes unnoticed."},
    {"rename", "If it fails, the old file is still there and nobody is told."},
    {nullptr, nullptr}};
