// SPDX-License-Identifier: LGPL-2.1-or-later
// Native ELF64 linker for rcc.
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/mman.h>

// ELF constants
#define ELFMAG0 0x7f
#define ELFMAG1 'E'
#define ELFMAG2 'L'
#define ELFMAG3 'F'
#define ELFCLASS64 2
#define ELFDATA2LSB 1
#define EV_CURRENT 1
#define ET_REL 1
#define ET_EXEC 2
#define ET_DYN 3
#define EM_X86_64 62
#define EM_AARCH64 183

#define SHT_NULL 0
#define SHT_PROGBITS 1
#define SHT_SYMTAB 2
#define SHT_STRTAB 3
#define SHT_RELA 4
#define SHT_NOBITS 8
#define SHT_REL 9
#define SHT_INIT_ARRAY 14
#define SHT_FINI_ARRAY 15
#define SHT_DYNSYM 11
#define SHT_HASH 5
#define SHT_DYNAMIC 6
#define SHT_GNU_verdef 0x6ffffffd
#define SHT_GNU_versym 0x6fffffff
#define SHT_GNU_verneed 0x6ffffffe

#define SHF_WRITE 0x1
#define SHF_ALLOC 0x2
#define SHF_EXECINSTR 0x4
#define SHF_TLS 0x400
#define SHF_INFO_LINK 0x40

#define STB_LOCAL 0
#define STB_GLOBAL 1
#define STB_WEAK 2
#define STT_NOTYPE 0
#define STT_OBJECT 1
#define STT_FUNC 2
#define STT_SECTION 3
#define STT_FILE 4
#define STT_TLS 6
#define STV_DEFAULT 0
#define STV_INTERNAL 1
#define STV_HIDDEN 2
#define SHN_UNDEF 0
#define SHN_ABS 0xfff1
#define SHN_COMMON 0xfff2

#define PT_LOAD 1
#define PT_INTERP 3
#define PT_DYNAMIC 2
#define PT_TLS 7
#define PF_X 1
#define PF_W 2
#define PF_R 4
#define PT_GNU_STACK 0x6474e551

#define R_X86_64_64 1
#define R_X86_64_PC32 2
#define R_X86_64_32 10
#define R_X86_64_32S 11
#define R_X86_64_GOTPCREL 9
#define R_X86_64_GOTPCRELX 41
#define R_X86_64_REX_GOTPCRELX 42
#define R_X86_64_PLT32 4
#define R_X86_64_TPOFF32 23
#define R_X86_64_PC64 24
#define R_X86_64_JUMP_SLOT 7
#define R_X86_64_GLOB_DAT 6
#define R_X86_64_RELATIVE 8

#define R_AARCH64_ABS64 257
#define R_AARCH64_ABS32 258
#define R_AARCH64_PREL32 261
#define R_AARCH64_CALL26 283
#define R_AARCH64_JUMP26 282
#define R_AARCH64_ADR_PREL_PG_HI21 275
#define R_AARCH64_ADD_ABS_LO12_NC 277
#define R_AARCH64_LDST64_ABS_LO12_NC 286
#define R_AARCH64_LDST32_ABS_LO12_NC 285
#define R_AARCH64_LDST16_ABS_LO12_NC 284
#define R_AARCH64_LDST8_ABS_LO12_NC 278
#define R_AARCH64_ADR_GOT_PAGE 311
#define R_AARCH64_LD64_GOT_LO12_NC 312
#define R_AARCH64_TLSLE_ADD_TPREL_HI12 549
#define R_AARCH64_TLSLE_ADD_TPREL_LO12 550
#define R_AARCH64_TLSLE_ADD_TPREL_LO12_NC 551
#define R_AARCH64_GLOB_DAT 1025
#define R_AARCH64_JUMP_SLOT 1026
#define R_AARCH64_RELATIVE 1027

// Dynamic tags
#define DT_NULL 0
#define DT_NEEDED 1
#define DT_SONAME 14
#define DT_HASH 4
#define DT_STRTAB 5
#define DT_SYMTAB 6
#define DT_RELA 7
#define DT_RELASZ 8
#define DT_RELAENT 9
#define DT_STRSZ 10
#define DT_SYMENT 11
#define DT_INIT 12
#define DT_FINI 13
#define DT_INIT_ARRAY 25
#define DT_FINI_ARRAY 26
#define DT_INIT_ARRAYSZ 27
#define DT_FINI_ARRAYSZ 28
#define DT_JMPREL 23
#define DT_PLTREL 20
#define DT_PLTRELSZ 2
#define DT_FLAGS 30
#define DT_FLAGS_1 0x6ffffffb
#define DF_BIND_NOW 0x8
#define DF_1_NOW 1
#define DF_ORIGIN 0x1
#define DF_1_ORIGIN 0x80
#define DT_RPATH 15
#define DT_RUNPATH 0x1d
#define DT_VERSYM 0x6ffffff0
#define DT_VERNEED 0x6ffffffe
#define DT_VERNEEDNUM 0x6fffffff
#define VER_NDX_GLOBAL 1
#define VERSYM_HIDDEN 0x8000

static uint8_t r8(const uint8_t *p) { return p[0]; }
static uint16_t r16le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t r32le(const uint8_t *p) {
    return (uint32_t)r16le(p) | ((uint32_t)r16le(p + 2) << 16);
}
// The classic ar/ranlib archive symbol table ("/" member) always stores
// its offset entries big-endian, independent of the target ELF's own
// byte order -- a fixed historical convention of the ar file format
// itself, not something to swap based on ELFDATA2LSB/MSB.
static uint32_t r32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static uint64_t r64le(const uint8_t *p) {
    return (uint64_t)r32le(p) | ((uint64_t)r32le(p + 4) << 32);
}

static void w16le_m(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void w32le_m(uint8_t *p, uint32_t v) {
    w16le_m(p, (uint16_t)v);
    w16le_m(p + 2, (uint16_t)(v >> 16));
}
static void w64le_m(uint8_t *p, uint64_t v) {
    w32le_m(p, (uint32_t)v);
    w32le_m(p + 4, (uint32_t)(v >> 32));
}

static void w8(FILE *f, uint8_t v) { fputc(v, f); }
static void w16le(FILE *f, uint16_t v) {
    w8(f, v);
    w8(f, v >> 8);
}
static void w32le(FILE *f, uint32_t v) {
    w16le(f, v);
    w16le(f, v >> 16);
}
static void w64le(FILE *f, uint64_t v) {
    w32le(f, v);
    w32le(f, v >> 32);
}
static void wbuf(FILE *f, const void *b, size_t n) { fwrite(b, 1, n, f); }
static void wzeros(FILE *f, size_t n) {
    uint8_t z[64];
    memset(z, 0, sizeof(z));
    while (n >= 64) {
        fwrite(z, 1, 64, f);
        n -= 64;
    }
    if (n) fwrite(z, 1, n, f);
}

static uint64_t align_up(uint64_t v, uint64_t a) {
    return (v + a - 1) & ~(a - 1);
}

typedef struct {
    const uint8_t *image;
    size_t size;
    int is_mmap;
} ElfFile;

static int elf_open(const char *path, ElfFile *ef) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return -1;
    }
    size_t sz = (size_t)st.st_size;
    void *m = mmap(NULL, sz, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return -1;
    ef->image = m;
    ef->size = sz;
    ef->is_mmap = 1;
    return 0;
}

static void elf_close(ElfFile *ef) {
    if (!ef->image) return;
    if (ef->is_mmap) munmap((void *)ef->image, ef->size);
    else
        free((void *)ef->image);
    ef->image = NULL;
}

static const char *shstr(const ElfFile *ef, uint64_t shstroff, uint32_t name) {
    if (shstroff + name >= ef->size) return "";
    return (const char *)ef->image + shstroff + name;
}

static int map_reloc_type(uint32_t elf_type, LinkArch arch) {
    if (arch == ARCH_X86_64) {
        switch (elf_type) {
        case R_X86_64_64: return RL_ABS64;
        case R_X86_64_PC32: return RL_PC32;
        case R_X86_64_PLT32: return RL_PC32_PLT;
        case R_X86_64_32: return RL_ABS32U;
        case R_X86_64_32S: return RL_ABS32;
        case R_X86_64_PC64: return RL_PC64;
        case R_X86_64_GOTPCREL:
        case R_X86_64_GOTPCRELX:
        case R_X86_64_REX_GOTPCRELX: return RL_GOTPCREL;
        case R_X86_64_TPOFF32: return RL_TPOFF32;
        }
    } else {
        switch (elf_type) {
        case R_AARCH64_ABS64: return RL_ABS64;
        case R_AARCH64_ABS32: return RL_ABS32U;
        case R_AARCH64_PREL32: return RL_PC32;
        case R_AARCH64_CALL26:
        case R_AARCH64_JUMP26: return RL_ARM64_B26;
        case R_AARCH64_ADR_PREL_PG_HI21: return RL_ARM64_ADR_PG;
        case R_AARCH64_ADD_ABS_LO12_NC:
        case R_AARCH64_LDST64_ABS_LO12_NC:
        case R_AARCH64_LDST32_ABS_LO12_NC:
        case R_AARCH64_LDST16_ABS_LO12_NC:
        case R_AARCH64_LDST8_ABS_LO12_NC: return RL_ARM64_ADD_LO;
        case R_AARCH64_ADR_GOT_PAGE: return RL_ARM64_GOT_PG;
        case R_AARCH64_LD64_GOT_LO12_NC: return RL_ARM64_GOT_LO;
        case R_AARCH64_TLSLE_ADD_TPREL_HI12: return RL_ARM64_TPREL_HI;
        case R_AARCH64_TLSLE_ADD_TPREL_LO12:
        case R_AARCH64_TLSLE_ADD_TPREL_LO12_NC: return RL_ARM64_TPREL_LO;
        }
    }
    return 0;
}

static int map_input_sec_to_output(const char *name, bool *alloc, bool *write,
                                   bool *exec, bool *bss, bool *tls) {
    *alloc = *write = *exec = *bss = *tls = false;
    // Per-file ELF metadata (this input's own symbol table, string
    // table, section-name string table, and relocation sections),
    // never a real "content" section to merge by name into the output
    // -- elf_load_object() already parses these via their SHT_SYMTAB/
    // SHT_STRTAB/SHT_RELA/SHT_REL *type*, in its own dedicated passes
    // below. Falling through to the generic "keep unknown sections"
    // path created a same-named, wrongly-typed (PROGBITS) merged copy
    // of each input file's own .symtab/.strtab/.shstrtab/.rela.* --
    // harmless for a normal executable/shared-object link (only
    // SHF_ALLOC sections ever get a section-header entry there, and
    // these never carry SHF_ALLOC), but link_elf_relocatable()'s ET_REL
    // writer emits a header for every merged section, so it wrote out
    // BOTH that garbage copy and its own real, correctly-typed
    // .symtab/.strtab/.shstrtab/.relaX under the identical names --
    // which a real linker (verified with LLD, FreeBSD/OpenBSD's base
    // one) rejects outright: "section type mismatch for .symtab".
    if (strcmp(name, ".symtab") == 0 || strcmp(name, ".strtab") == 0 ||
        strcmp(name, ".shstrtab") == 0 || !strncmp(name, ".rela.", 6) ||
        !strncmp(name, ".rel.", 5))
        return -1;
    if (strcmp(name, ".text") == 0 || strcmp(name, ".init") == 0 ||
        strcmp(name, ".fini") == 0) {
        *alloc = true;
        *exec = true;
        return 0;
    }
    if (strcmp(name, ".data") == 0) {
        *alloc = true;
        *write = true;
        return 0;
    }
    if (strcmp(name, ".rodata") == 0 || strcmp(name, ".rodata.*") == 0 ||
        strncmp(name, ".rodata.", 8) == 0) {
        *alloc = true;
        return 0;
    }
    if (strcmp(name, ".bss") == 0) {
        *alloc = true;
        *write = true;
        *bss = true;
        return 0;
    }
    if (strcmp(name, ".tdata") == 0) {
        *alloc = true;
        *write = true;
        *tls = true;
        return 0;
    }
    if (strcmp(name, ".tbss") == 0) {
        *alloc = true;
        *write = true;
        *bss = true;
        *tls = true;
        return 0;
    }
    if (strcmp(name, ".init_array") == 0) {
        *alloc = true;
        *write = true;
        return 0;
    }
    if (strcmp(name, ".fini_array") == 0) {
        *alloc = true;
        *write = true;
        return 0;
    }
    if (strncmp(name, ".debug", 6) == 0) return 0;
    if (strcmp(name, ".comment") == 0 || strcmp(name, ".note") == 0 ||
        strncmp(name, ".note.", 6) == 0) return 0;
    if (strcmp(name, ".eh_frame") == 0) {
        *alloc = true;
        return 0;
    }
    if (strcmp(name, ".gcc_except_table") == 0) {
        *alloc = true;
        return 0;
    }
    // default: keep unknown allocatable sections
    return 0;
}

// Elf64_Shdr layout: sh_name(0,4) sh_type(4,4) sh_flags(8,8) sh_addr(16,8)
// sh_offset(24,8) sh_size(32,8) sh_link(40,4) sh_info(44,4)
// sh_addralign(48,8) sh_entsize(56,8) -- the field this input section's
// placement in the merged output section must actually align to is
// sh_addralign at offset 48, NOT sh_size at offset 32. Reading sh_size
// fed a completely unrelated value (the section's own byte length,
// almost never a power of 2) into align_up()'s power-of-2-only bitmask
// trick below, which for a non-power-of-2 "alignment" computes garbage
// instead of a round-up -- silently splicing a few zero-filled padding
// bytes into the middle of the merged section. For .init_array this
// planted zero-valued constructor-pointer slots that the CRT then
// calls unconditionally at startup, jumping to address 0 (SIGSEGV)
// before main() ever runs; for any other alloc section it corrupts
// data/code contents the same way, just less immediately visibly.
static size_t sec_alignment(const ElfFile *ef, uint64_t shoff, int idx) {
    const uint8_t *sh = ef->image + shoff + idx * 64;
    uint64_t a = r64le(sh + 48);
    return a ? (size_t)a : 1; // sh_addralign 0/1 both mean "no alignment constraint"
}

static int elf_load_object(LinkState *s, const char *path);

int link_load_object(LinkState *s, const char *path) {
    return elf_load_object(s, path);
}

static int elf_load_object(LinkState *s, const char *path) {
    ElfFile ef;
    if (elf_open(path, &ef) != 0) {
        fprintf(stderr, "rcc: link: cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }
    if (ef.size < 64 || ef.image[0] != ELFMAG0 || ef.image[1] != ELFMAG1 ||
        ef.image[2] != ELFMAG2 || ef.image[3] != ELFMAG3 ||
        ef.image[4] != ELFCLASS64 || ef.image[5] != ELFDATA2LSB ||
        ef.image[6] != EV_CURRENT) {
        fprintf(stderr, "rcc: link: %s: not a valid ELF64 file\n", path);
        elf_close(&ef);
        return -1;
    }
    uint16_t e_type = r16le(ef.image + 16);
    uint16_t e_machine = r16le(ef.image + 18);
    uint64_t e_shoff = r64le(ef.image + 40);
    uint16_t e_shnum = r16le(ef.image + 60);
    uint16_t e_shstrndx = r16le(ef.image + 62);
    if (e_type != ET_REL) {
        fprintf(stderr, "rcc: link: %s: expected relocatable object\n", path);
        elf_close(&ef);
        return -1;
    }
    LinkArch expected = (e_machine == EM_AARCH64) ? ARCH_AARCH64 : ARCH_X86_64;
    if (expected != s->arch) {
        fprintf(stderr, "rcc: link: %s: architecture mismatch\n", path);
        elf_close(&ef);
        return -1;
    }

    const uint8_t *shstr_sh = ef.image + e_shoff + (uint64_t)e_shstrndx * 64;
    uint64_t shstroff = r64le(shstr_sh + 24);

    int *sec_map = xcalloc((size_t)e_shnum, sizeof(int));
    int *sym_map = xcalloc((size_t)e_shnum, sizeof(int));
    uint64_t *sec_base_off = xcalloc((size_t)e_shnum, sizeof(uint64_t));
    for (int i = 0; i < e_shnum; i++) sec_map[i] = -1;

    // First pass: create output sections for allocatable input sections.
    // Also track whether this object's .note.GNU-stack section (if any)
    // requests an executable stack, and whether the section is present at
    // all -- mirrors GNU ld's algorithm: the output only gets an
    // executable-stack PT_GNU_STACK if some linked-in object explicitly
    // asked for one (SHF_EXECINSTR) or is missing the marker section
    // entirely (pre-marker-era object, treated conservatively).
    bool saw_stack_note = false;
    for (int i = 0; i < e_shnum; i++) {
        const uint8_t *sh = ef.image + e_shoff + (uint64_t)i * 64;
        uint32_t type = r32le(sh + 4);
        if (type == SHT_NULL) continue;
        const char *name = shstr(&ef, shstroff, r32le(sh));
        if (strcmp(name, ".note.GNU-stack") == 0) {
            saw_stack_note = true;
            uint64_t flags = r64le(sh + 8);
            if (flags & SHF_EXECINSTR) s->stack_note_exec = true;
        }
        bool alloc, write, exec, bss, tls;
        int kind = map_input_sec_to_output(name, &alloc, &write, &exec, &bss, &tls);
        if (kind == 0) {
            uint64_t flags = r64le(sh + 8);
            if (flags & SHF_ALLOC) alloc = true;
            if (flags & SHF_WRITE) write = true;
            if (flags & SHF_EXECINSTR) exec = true;
            if (flags & SHF_TLS) tls = true;
            size_t align = sec_alignment(&ef, e_shoff, i);
            if (align < 1) align = 1;
            sec_map[i] = link_find_or_create_sec(s, name, alloc, write, exec, bss, tls, align);
        }
    }
    if (!saw_stack_note) s->stack_note_missing = true;

    // Second pass: append section data and record base offsets.
    for (int i = 0; i < e_shnum; i++) {
        const uint8_t *sh = ef.image + e_shoff + (uint64_t)i * 64;
        uint32_t type = r32le(sh + 4);
        if (type == SHT_NULL) continue;
        uint64_t base_off = 0;
        int out_idx = sec_map[i];
        if (out_idx < 0) continue;
        uint64_t off = r64le(sh + 24);
        uint64_t size = r64le(sh + 32);
        if (s->secs[out_idx].is_bss) {
            base_off = link_sec_append(s, out_idx, NULL, (size_t)size, sec_alignment(&ef, e_shoff, i));
        } else if (size > 0) {
            base_off = link_sec_append(s, out_idx, ef.image + off, (size_t)size, sec_alignment(&ef, e_shoff, i));
        }
        sec_base_off[i] = base_off;
    }

    // Load symbol tables and relocations.
    for (int i = 0; i < e_shnum; i++) {
        const uint8_t *sh = ef.image + e_shoff + (uint64_t)i * 64;
        uint32_t type = r32le(sh + 4);
        uint32_t link = r32le(sh + 40);
        if (type == SHT_SYMTAB) {
            const uint8_t *sym_sh = ef.image + e_shoff + (uint64_t)link * 64;
            uint64_t stroff = r64le(sym_sh + 24);
            uint64_t sym_off = r64le(sh + 24);
            uint64_t sym_size = r64le(sh + 32);
            int nsyms = (int)(sym_size / 24);
            {
                sym_map = xrealloc(sym_map, (size_t)nsyms * sizeof(int));
            }
            for (int k = 0; k < nsyms; k++) {
                const uint8_t *sym = ef.image + sym_off + (uint64_t)k * 24;
                uint32_t name_off = r32le(sym);
                uint8_t info = r8(sym + 4);
                uint8_t other = r8(sym + 5);
                uint16_t shndx = r16le(sym + 6);
                uint64_t value = r64le(sym + 8);
                uint64_t symsize = r64le(sym + 16);
                const char *name = (const char *)ef.image + stroff + name_off;
                if (k == 0) {
                    sym_map[k] = -1;
                    continue;
                }
                int bind = (info >> 4);
                int stype = info & 0xf;
                int out_sec = -1;
                if (shndx == SHN_UNDEF) out_sec = -1;
                else if (shndx == SHN_ABS)
                    out_sec = -2;
                else if (shndx == SHN_COMMON)
                    out_sec = -3;
                else if (shndx < e_shnum)
                    out_sec = sec_map[shndx];
                else
                    out_sec = -1;
                (void)other;
                if (bind == STB_LOCAL && stype == STT_SECTION) {
                    // Section symbols are unnamed but ARE valid relocation
                    // targets: "this input section's base address", with
                    // the actual offset carried by the relocation's own
                    // addend (e.g. gcc-emitted crt startup objects
                    // reference internal statics like "__wrap_main" this
                    // way instead of by name). Map to the merged output
                    // section at its base offset instead of dropping the
                    // symbol -- silently skipping it left any relocation
                    // against it unpatched, corrupting local address
                    // computations that depend on it (e.g. AArch64 crt1.o's
                    // ADRP+ADD sequence loading &__wrap_main to pass to
                    // __libc_start_main).
                    // st_value of a section symbol is normally 0, but a
                    // `-r` output (see link_elf_relocatable()) carries the
                    // contribution's base offset there instead of
                    // rewriting every addend -- honor it.
                    int sym_idx = link_add_sym(s, "", out_sec,
                                               out_sec >= 0 ? sec_base_off[shndx] + value : 0,
                                               0, 0, 0, s->n_objs);
                    if (sym_idx < 0) {
                        free(sec_map);
                        free(sym_map);
                        elf_close(&ef);
                        return -1;
                    }
                    sym_map[k] = sym_idx;
                    continue;
                }
                if (stype == STT_FILE) {
                    // Compiler-emitted ".file" debug metadata (the
                    // source filename, e.g. "foo.c") -- pure debug
                    // info, never a real relocation target. Its
                    // SHN_ABS section index maps to out_sec=-2, which
                    // gets folded to map_sec=-1 (undefined) below same
                    // as any other absolute symbol; left in, that
                    // makes it indistinguishable from a genuine
                    // undefined external reference by the time
                    // link_elf()'s "identify unresolved undefined
                    // symbols" pass runs, so it was getting synthesized
                    // a bogus DT_NEEDED/PLT entry and rejected by the
                    // runtime loader as "undefined symbol: foo.c".
                    sym_map[k] = -1;
                    continue;
                }
                if (bind == STB_LOCAL && *name == '\0') {
                    sym_map[k] = -1;
                    continue;
                }
                if (*name == '\0') name = "";
                int map_sec = out_sec;
                if (out_sec == -2 || out_sec == -3) map_sec = -1;
                // Adjust symbol value for position in merged output section.
                if (out_sec >= 0 && shndx < e_shnum) value += sec_base_off[shndx];
                int sym_idx = link_add_sym(s, name, map_sec, value, symsize,
                                           bind == STB_WEAK ? 2 : (bind == STB_GLOBAL ? 1 : 0),
                                           stype == STT_FUNC ? 2 : (stype == STT_OBJECT ? 1 : 0),
                                           s->n_objs);
                if (sym_idx < 0) {
                    free(sec_map);
                    free(sym_map);
                    elf_close(&ef);
                    return -1;
                }
                // Carry the object symbol's ELF visibility (st_other low
                // bits) into the merged LinkSym so -shared .dynsym can
                // honor -fvisibility=hidden / visibility("hidden")
                // (glib's check-abis.sh leaks G_GNUC_INTERNAL symbols
                // otherwise). Only a definition sets it: a plain
                // undefined *reference* to a symbol (typically
                // st_other=0) must not clobber the defining object's
                // visibility.
                if (out_sec >= 0)
                    s->syms[sym_idx].visibility = other & 3;
                sym_map[k] = sym_idx;
            }
        }
    }

    // Third pass: relocations (adjust r_offset by section base offset).
    for (int i = 0; i < e_shnum; i++) {
        const uint8_t *sh = ef.image + e_shoff + (uint64_t)i * 64;
        uint32_t type = r32le(sh + 4);
        if (type != SHT_RELA && type != SHT_REL) continue;
        uint32_t info = r32le(sh + 44);
        int target_sec = (int)info;
        if (target_sec < 0 || target_sec >= e_shnum) continue;
        int out_idx = sec_map[target_sec];
        if (out_idx < 0) continue;
        uint64_t roff = r64le(sh + 24);
        uint32_t link = r32le(sh + 40);
        uint64_t ent_size = r64le(sh + 56);
        int nrel = (int)(r64le(sh + 32) / ent_size);
        const uint8_t *sym_sh = ef.image + e_shoff + (uint64_t)link * 64;
        uint64_t sym_off = r64le(sym_sh + 24);
        (void)sym_off;
        for (int k = 0; k < nrel; k++) {
            const uint8_t *rel = ef.image + roff + (uint64_t)k * ent_size;
            uint64_t r_offset = r64le(rel) + sec_base_off[target_sec];
            uint64_t r_info = r64le(rel + 8);
            uint32_t sym_idx = (uint32_t)(r_info >> 32);
            uint32_t r_type = (uint32_t)r_info;
            int64_t addend = (type == SHT_RELA) ? (int64_t)r64le(rel + 16) : 0;
            if (sym_idx == 0) continue;
            int mapped_sym = sym_map[sym_idx];
            if (mapped_sym < 0) continue;
            int rl_type;
            if (s->opt_relocatable) {
                // `-r`: the output is another ELF object, not something
                // this linker ever applies -- write r_type straight back
                // out unmapped (see link_elf_relocatable()) instead of
                // going through the lossy, apply-time-only RL_* taxonomy
                // (e.g. it collapses AArch64's ADD_ABS_LO12_NC and every
                // LDST*_ABS_LO12_NC width into one RL_ARM64_ADD_LO --
                // fine for link_reloc_apply(), which decodes the real
                // immediate width from the instruction bits already in
                // the section data, but wrong to re-emit as a *relocation
                // type* for a later linker to reinterpret). Every type is
                // "supported" here since nothing tries to interpret it.
                rl_type = (int)r_type;
            } else {
                rl_type = map_reloc_type(r_type, s->arch);
                if (rl_type == 0) {
                    // An unhandled relocation means the native linker cannot
                    // produce a correct binary for this object. Fail the
                    // native link so the driver falls back to the real
                    // system linker (which handles every relocation type)
                    // instead of silently emitting a broken output with the
                    // relocation left unresolved (e.g. R_AARCH64_LDST128 on
                    // the bundled libdfp.a's exception-flag globals produced
                    // a binary that read garbage data and segfaulted).
                    if (link_verbose)
                        fprintf(stderr, "rcc: link: %s: unhandled reloc type %u\n", path, r_type);
                    free(sec_map);
                    free(sym_map);
                    elf_close(&ef);
                    return -1;
                }
            }
            link_add_reloc(s, out_idx, r_offset, rl_type, mapped_sym, addend);
        }
    }

    // Track loaded object.
    if (s->n_objs == s->cap_objs) {
        s->cap_objs = s->cap_objs ? s->cap_objs * 2 : 8;
        s->objs = xrealloc(s->objs, (size_t)s->cap_objs * sizeof(LinkObj));
    }
    LinkObj *obj = &s->objs[s->n_objs++];
    obj->path = xstrdup(path);
    obj->image = NULL;
    obj->image_size = 0;
    free(sec_map);
    free(sym_map);
    free(sec_base_off);
    elf_close(&ef);
    return 0;
}

// ---------------------------------------------------------------------------
// Archive loading (GNU ar)
// ---------------------------------------------------------------------------

typedef struct {
    char name[16];
    uint64_t off;
    uint64_t size;
} ArMember;

static int load_archive(LinkState *s, const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t sz = (size_t)st.st_size;
    uint8_t *data = mmap(NULL, sz, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (data == MAP_FAILED) return -1;
    if (sz < 8 || memcmp(data, "!<arch>\n", 8) != 0) {
        munmap(data, sz);
        return -1;
    }

    uint64_t off = 8;
    uint64_t symtab_off = 0, symtab_size = 0;
    while (off + 60 <= sz) {
        char hdr[60];
        memcpy(hdr, data + off, 60);
        char name[16];
        memcpy(name, hdr, 15);
        name[15] = '\0';
        uint64_t msize = (uint64_t)strtoull(hdr + 48, NULL, 10);
        if (strncmp(name, "/ ", 2) == 0 || strcmp(name, "/") == 0) {
            symtab_off = off + 60;
            symtab_size = msize;
        }
        off += 60 + msize;
        if (msize & 1) off++;
    }

    if (symtab_off == 0 || symtab_off + symtab_size > sz) {
        munmap(data, sz);
        return 0;
    }

    // The classic ar symbol table ("/" member): a big-endian symbol
    // count, that many big-endian archive-member-header offsets (each
    // pointing at the ABSOLUTE FILE OFFSET -- including the leading
    // "!<arch>\n" -- of the header of the member defining that symbol),
    // then that many NUL-terminated symbol name strings packed back to
    // back in the same order. Precompute each name's start once, up
    // front, by walking the string table sequentially: strings don't
    // carry their own length or fixed stride, so finding the k-th one
    // requires having already found the (k-1)-th one's terminator.
    uint32_t nsym = r32be(data + symtab_off);
    const uint8_t *nametab = data + symtab_off + 4 + (size_t)nsym * 4;
    const uint8_t *nametab_end = data + symtab_off + symtab_size;
    const char **symnames = xcalloc(nsym, sizeof(char *));
    uint32_t *symoffs = xcalloc(nsym, sizeof(uint32_t));
    const uint8_t *cur = nametab;
    for (uint32_t i = 0; i < nsym && cur < nametab_end; i++) {
        symoffs[i] = r32be(data + symtab_off + 4 + i * 4);
        symnames[i] = (const char *)cur;
        while (cur < nametab_end && *cur) cur++;
        if (cur < nametab_end) cur++; // skip the NUL
    }

    uint8_t *used = xcalloc(nsym, 1);
    int changed = 1, round = 0;
    while (changed && round < 32) {
        changed = 0;
        round++;
        for (uint32_t i = 0; i < nsym; i++) {
            if (used[i] || !symnames[i]) continue;
            if (link_verbose && strstr(symnames[i], "glbflags")) {
                int fs = link_find_sym(s, symnames[i]);
                fprintf(stderr, "DBG sym %u %s find=%d sec=%d\n", i, symnames[i], fs,
                        fs >= 0 ? s->syms[fs].sec : -99);
            }
            // link_find_sym returning >= 0 only means a symbol by this
            // name exists in the table AT ALL -- it says nothing about
            // whether it's still an outstanding, undefined reference.
            // Loading an earlier member in this SAME round routinely
            // *defines* other names this archive's own symbol index
            // also lists (a single .o commonly exports many symbols):
            // checking existence alone made every one of them look
            // "needed" again the moment the first pulled the member in,
            // reloading -- and thus redefining -- the identical member
            // for each additional name it happened to export, which
            // link_add_sym correctly rejects as a duplicate definition.
            // Gate on "referenced but not yet defined" (sec < 0)
            // instead, matching a real archive linker: once a name is
            // defined, every later index for that same name is done.
            int fsym = link_find_sym(s, symnames[i]);
            if (fsym < 0 || s->syms[fsym].sec >= 0) continue;
            // symoffs[i] is the target member header's absolute file
            // offset (including the archive-wide magic); off tracks the
            // same convention while scanning member headers below.
            off = 8;
            while (off + 60 <= sz) {
                char hdr[60];
                memcpy(hdr, data + off, 60);
                uint64_t msize = (uint64_t)strtoull(hdr + 48, NULL, 10);
                if (off == symoffs[i]) {
                    char tmp[] = "/tmp/rcc_link_ar_XXXXXX";
                    int tfd = mkstemp(tmp);
                    if (tfd >= 0) {
                        size_t written = write(tfd, data + off + 60, (size_t)msize);
                        close(tfd);
                        if (written != msize) {
                            perror("write rcc_link_ar");
                            abort();
                        }
                        if (link_verbose)
                            fprintf(stderr, "DBG pulling member for sym %s (offs %u)\n", symnames[i], symoffs[i]);
                        if (elf_load_object(s, tmp) != 0) {
                            unlink(tmp);
                            free(used);
                            free(symnames);
                            free(symoffs);
                            munmap(data, sz);
                            return -1;
                        }
                        if (link_verbose)
                            fprintf(stderr, "DBG loaded member for sym %s\n", symnames[i]);
                        unlink(tmp);
                        used[i] = 1;
                        changed = 1;
                    }
                    break;
                }
                off += 60 + msize;
                if (msize & 1) off++;
            }
        }
    }

    free(used);
    free(symoffs);
    free((void *)symnames);
    munmap(data, sz);
    return 0;
}

// A bare "lib<name>.so" -- what a real linker's -l<name> search looks
// for -- is frequently not a real, loadable ELF shared object at all:
// distro -dev packages commonly ship it as a GNU ld *linker script*
// (plain text, e.g. `GROUP ( /lib64/libm.so.6 AS_NEEDED (...) )`),
// meant only for link-time consumption by a real linker that knows how
// to follow it -- the *runtime* loader (ld.so) has no idea what a
// linker script is and rejects it outright ("invalid ELF header") the
// moment it tries to map a DT_NEEDED entry naming one. Rather than
// parsing linker scripts ourselves, just refuse to claim a name that
// isn't backed by a real, loadable ELF shared object: fall back to the
// mingw/gcc toolchain, whose own linker already knows how to follow
// them.
static bool is_real_elf_so(const char *path) {
    uint8_t hdr[4];
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(hdr, 1, 4, f);
    fclose(f);
    return n == 4 && hdr[0] == 0x7f && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F';
}

// Forward decl: full definition (with the standard-dirs search list)
// comes later in this file; resolve_archives() needs it earlier.
static int find_shared_lib(const char *libname, char *out_path, size_t out_sz,
                           char *out_soname, size_t out_soname_sz);

// Parse -l/-L flags from s->libs and pull in any static archive (.a) that
// resolves an -l<name> to a real file, using load_archive()'s existing
// GNU-ar symbol-table walker.  A shared object of the same name is
// preferred over a static archive when both exist (matching a real
// linker's -l search: .so before .a, unless -static), so an -l<name>
// with a matching .so is left alone here -- that gets a verified
// DT_NEEDED entry later in link_elf() itself, once .dynstr exists to
// hold the name.
static int resolve_archives(LinkState *s) {
    // Real ld only re-scans an archive for a newly-satisfiable member
    // within an explicit -Wl,--start-group/--end-group bracket; this
    // linker doesn't track where those brackets fall within `s->libs`
    // (see link_parse_opts(), which accepts and ignores them) and
    // instead always keeps re-scanning every -l/.a archive until a full
    // pass pulls in nothing new -- a strict superset of --start-group's
    // effect (never resolves less, may resolve a circular dependency
    // between archives the user never bracketed at all), so treating the
    // flag as a no-op here is safe. Bare *.o positionals are loaded
    // exactly once, on round 0 below: loading one twice would redefine
    // every symbol it exports as a "duplicate definition".
    int prev_n_objs = -1;
    for (int round = 0; round == 0 || s->n_objs != prev_n_objs; round++) {
        if (round >= 32) break; // matches load_archive()'s own per-archive round cap
        prev_n_objs = s->n_objs;
        const char *lp = s->libs;
        while (lp && *lp) {
            while (*lp == ' ') lp++;
            if (!*lp) break;
            if (!strncmp(lp, "-l", 2) && lp[2] && lp[2] != ' ') {
                lp += 2;
                const char *end = lp;
                while (*end && *end != ' ') end++;
                size_t len = (size_t)(end - lp);
                if (len > 0 && len < 60) {
                    char aname[64], soname[64];
                    snprintf(aname, sizeof(aname), "lib%.*s.a", (int)len, lp);
                    snprintf(soname, sizeof(soname), "lib%.*s.so", (int)len, lp);
                    char apath[600], sopath[600];
                    bool found_a = false, found_so = false;
                    const char *dp = s->libs;
                    while (dp && *dp && !(found_a && found_so)) {
                        while (*dp == ' ') dp++;
                        if (!*dp) break;
                        if (!strncmp(dp, "-L", 2) && dp[2] && dp[2] != ' ') {
                            dp += 2;
                            const char *dend = dp;
                            while (*dend && *dend != ' ') dend++;
                            if (!found_a) {
                                snprintf(apath, sizeof(apath), "%.*s/%s", (int)(dend - dp), dp, aname);
                                struct stat ast;
                                if (stat(apath, &ast) == 0) found_a = true;
                            }
                            if (!found_so) {
                                snprintf(sopath, sizeof(sopath), "%.*s/%s", (int)(dend - dp), dp, soname);
                                if (is_real_elf_so(sopath)) found_so = true;
                            }
                            dp = dend;
                        } else {
                            while (*dp && *dp != ' ') dp++;
                        }
                    }
                    if (!found_so) {
                        char stdpath[600];
                        if (find_shared_lib(soname, stdpath, sizeof(stdpath), NULL, 0) == 0)
                            found_so = true;
                    }
                    // Only pull the archive in when there's no .so for this
                    // exact name to prefer instead (or we're statically
                    // linking, where a .so wouldn't be usable anyway).
                    if (found_a && (s->opt_static || !found_so)) {
                        if (load_archive(s, apath) != 0) return -1;
                    }
                }
                lp = end;
            } else {
                while (*lp && *lp != ' ') lp++;
            }
        }

        // Positional link inputs (.a archives and .o object files) given
        // directly by path -- e.g. `rcc main.c libmath.a foo.o -o prog` --
        // are placed in s->libs by the driver but previously only .a files
        // were routed through load_archive(): bare .o paths sat unread and
        // the symbols they define stayed permanently undefined (the native
        // link silently succeeded but the resulting binary resolved those
        // symbols to libc or emitted a DT_NEEDED-style import). Load every
        // bare *.a and *.o positional token here by its exact path.
        {
            const char *ap = s->libs;
            while (ap && *ap) {
                while (*ap == ' ') ap++;
                if (!*ap) break;
                const char *aend = ap;
                while (*aend && *aend != ' ') aend++;
                size_t alen = (size_t)(aend - ap);
                if (ap[0] != '-' && alen > 2 && alen < 600) {
                    char fpath[600];
                    memcpy(fpath, ap, alen);
                    fpath[alen] = '\0';
                    if (strncmp(aend - 2, ".a", 2) == 0) {
                        if (load_archive(s, fpath) != 0) return -1;
                    } else if (round == 0 &&
                               (strncmp(aend - 2, ".o", 2) == 0 ||
                                (alen > 3 && (strncmp(aend - 3, ".lo", 3) == 0 || strncmp(aend - 3, ".os", 3) == 0 || strncmp(aend - 3, ".od", 3) == 0)))) {
                        if (link_load_object(s, fpath) != 0) return -1;
                    }
                }
                ap = aend;
            }
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// ELF executable writer
// ---------------------------------------------------------------------------

static void write_ehdr(FILE *f, uint16_t e_type, uint16_t machine, uint64_t entry, uint64_t phoff,
                       uint16_t phnum, uint64_t shoff, uint16_t shnum, uint16_t shstrndx) {
    uint8_t ident[16] = {
        0x7f, 'E', 'L', 'F', 2, 1, 1, 0,
        0, 0, 0, 0, 0, 0, 0, 0};
    wbuf(f, ident, 16);
    w16le(f, e_type);
    w16le(f, machine);
    w32le(f, 1);
    w64le(f, entry);
    w64le(f, phoff);
    w64le(f, shoff);
    w32le(f, 0);
    w16le(f, 64);
    w16le(f, 56);
    w16le(f, phnum);
    w16le(f, 64);
    w16le(f, shnum);
    w16le(f, shstrndx);
}

static void write_phdr(FILE *f, uint32_t type, uint32_t flags, uint64_t offset,
                       uint64_t vaddr, uint64_t paddr, uint64_t filesz,
                       uint64_t memsz, uint64_t align) {
    w32le(f, type);
    w32le(f, flags);
    w64le(f, offset);
    w64le(f, vaddr);
    w64le(f, paddr);
    w64le(f, filesz);
    w64le(f, memsz);
    w64le(f, align);
}

static uint32_t elf_hash(const char *name) {
    uint32_t h = 0, g;
    while (*name) {
        h = (h << 4) + (unsigned char)*name++;
        g = h & 0xf0000000;
        if (g) {
            h ^= g >> 24;
            h &= ~g;
        }
    }
    return h;
}

static uint64_t symbol_address(LinkState *s, int idx) {
    LinkSym *sym = &s->syms[idx];
    if (sym->sec < 0) return 0;
    return s->secs[sym->sec].addr + sym->value;
}

static void auto_dyn_ent(LinkSec *dyn, size_t *pos, uint64_t tag, uint64_t val) {
    uint8_t ent[16];
    w64le_m(ent, tag);
    w64le_m(ent + 8, val);
    memcpy(dyn->data + *pos, ent, 16);
    *pos += 16;
}

static int apply_dynamic_relocs(LinkState *s, const int *dyn_idx, const int *plt_idx,
                                const int *got_map, uint64_t got_addr,
                                uint64_t plt_addr) {
    for (int i = 0; i < s->n_secs; i++) {
        LinkSec *sec = &s->secs[i];
        for (int j = 0; j < sec->n_relocs; j++) {
            LinkReloc *r = &sec->relocs[j];
            LinkSym *sym = &s->syms[r->sym];
            uint8_t *p = sec->data + r->offset;
            uint64_t pc = sec->addr + r->offset;
            int64_t A = r->addend;
            uint64_t S;

            switch (r->type) {
            case RL_ABS64:
                // A dynamic (imported) symbol's real address isn't known
                // until ld.so resolves it at load time -- can't bake it
                // in here. Write just the addend; the R_X86_64_64/
                // R_AARCH64_ABS64 .rela.dyn entry emitted below (after
                // this function returns) tells ld.so to add the symbol's
                // resolved address on top at load time, same as a real
                // linker's copy relocation for a function-pointer-typed
                // global initialized from an external symbol (e.g.
                // `void (*fp)(void) = close;`).
                if (dyn_idx && dyn_idx[r->sym]) {
                    w64le_m(p, (uint64_t)A);
                    break;
                }
                S = symbol_address(s, r->sym);
                w64le_m(p, (r->addend ? 0 : r64le(p)) + S + (uint64_t)A);
                break;
            case RL_ABS32:
                if (dyn_idx && dyn_idx[r->sym]) {
                    w32le_m(p, (uint32_t)A);
                    break;
                }
                S = symbol_address(s, r->sym);
                w32le_m(p, (uint32_t)((int32_t)(r->addend ? 0 : r32le(p)) + (int32_t)A + (int64_t)S));
                break;
            case RL_ABS32U:
                if (dyn_idx && dyn_idx[r->sym]) {
                    w32le_m(p, (uint32_t)A);
                    break;
                }
                S = symbol_address(s, r->sym);
                w32le_m(p, (uint32_t)((r->addend ? 0 : r32le(p)) + (uint64_t)A + S));
                break;
            case RL_PC32:
            case RL_PC32_PLT:
                if (dyn_idx && dyn_idx[r->sym]) {
                    if (!plt_idx || plt_idx[r->sym] < 0) {
                        return -1;
                    }
                    S = plt_addr + 16 + (uint64_t)plt_idx[r->sym] * 16;
                } else {
                    S = symbol_address(s, r->sym);
                }
                w32le_m(p, (uint32_t)((int32_t)(r->addend ? 0 : r32le(p)) + (int32_t)A + (int64_t)(S - pc)));
                break;
            case RL_PC64:
                if (dyn_idx && dyn_idx[r->sym]) {
                    return -1;
                }
                S = symbol_address(s, r->sym);
                w64le_m(p, r64le(p) + (uint64_t)A + S - pc);
                break;
            case RL_GOTPCREL: {
                if (!got_map) {
                    fprintf(stderr, "rcc: link: GOTPCREL without GOT\n");
                    return -1;
                }
                int slot = got_map[r->sym];
                if (slot < 0) {
                    fprintf(stderr, "rcc: link: no GOT slot for '%s'\n", sym->name);
                    return -1;
                }
                S = got_addr + (uint64_t)slot * 8;
                w32le_m(p, (uint32_t)((int32_t)(r->addend ? 0 : r32le(p)) + (int32_t)A + (int64_t)(S - pc)));
                break;
            }
            case RL_TPOFF32: {
                LinkSym *tsym = &s->syms[r->sym];
                if (tsym->sec >= 0 && s->secs[tsym->sec].is_tls) {
                    uint64_t tbase = 0, tsize = 0;
                    for (int k = 0; k < s->n_secs; k++) {
                        if (s->secs[k].is_tls && s->secs[k].alloc) {
                            if (tbase == 0) tbase = s->secs[k].addr;
                            uint64_t end = s->secs[k].addr + s->secs[k].len;
                            if (end - tbase > tsize) tsize = end - tbase;
                        }
                    }
                    uint64_t offset = (s->secs[tsym->sec].addr - tbase) + tsym->value;
                    // x86-64 TLS LE: negative offset from TP
                    S = offset - tsize;
                } else {
                    S = symbol_address(s, r->sym);
                }
                w32le_m(p, (uint32_t)((int32_t)(r->addend ? 0 : r32le(p)) + (int32_t)A + (int64_t)S));
                break;
            }
            case RL_ARM64_TPREL_HI:
            case RL_ARM64_TPREL_LO: {
                // AArch64 local-exec TLS: unlike x86-64's negative,
                // TP-relative offset, AArch64 places the TLS block AFTER
                // a fixed 16-byte TCB header, so the offset is POSITIVE:
                // addr = TP + 16 + (var's offset within the merged block).
                LinkSym *tsym = &s->syms[r->sym];
                uint64_t tprel;
                if (tsym->sec >= 0 && s->secs[tsym->sec].is_tls) {
                    uint64_t tbase = 0;
                    for (int k = 0; k < s->n_secs; k++) {
                        if (s->secs[k].is_tls && s->secs[k].alloc) {
                            if (tbase == 0) tbase = s->secs[k].addr;
                        }
                    }
                    uint64_t offset = (s->secs[tsym->sec].addr - tbase) + tsym->value;
                    tprel = 16 + offset + (uint64_t)A;
                } else {
                    tprel = symbol_address(s, r->sym) + (uint64_t)A;
                }
                uint32_t ins = r32le(p);
                uint32_t imm12 = r->type == RL_ARM64_TPREL_HI
                    ? (uint32_t)((tprel >> 12) & 0xfff)
                    : (uint32_t)(tprel & 0xfff);
                ins = (ins & 0xffc003ff) | (imm12 << 10);
                w32le_m(p, ins);
                break;
            }
            case RL_ARM64_B26: {
                if (dyn_idx && dyn_idx[r->sym]) {
                    if (!plt_idx || plt_idx[r->sym] < 0) {
                        return -1;
                    }
                    S = plt_addr + 16 + (uint64_t)plt_idx[r->sym] * 16;
                } else {
                    S = symbol_address(s, r->sym);
                }
                uint32_t ins = r32le(p);
                int64_t delta = (int64_t)(S + (uint64_t)A - pc);
                delta >>= 2;
                ins = (ins & ~0x03ffffffu) | ((uint32_t)(delta & 0x03ffffffu));
                w32le_m(p, ins);
                break;
            }
            case RL_ARM64_ADR_PG:
                // RCC's codegen always computes external symbol addresses
                // directly (ADRP+ADD), never via GOT indirection on Linux.
                // That can't represent a true dynamic (undefined-until-load)
                // symbol's address, so fall back, matching RL_ABS64/32/32U.
                if (dyn_idx && dyn_idx[r->sym]) {
                    return -1;
                }
                S = symbol_address(s, r->sym);
                {
                    uint32_t ins = r32le(p);
                    int64_t delta = (int64_t)((S + (uint64_t)A) - (pc & ~(uint64_t)0xfff));
                    int64_t imm = delta >> 12;
                    ins = (ins & 0x9f00001f) |
                        ((uint32_t)(imm & 3) << 29) |
                        ((uint32_t)((imm >> 2) & 0x7ffff) << 5);
                    w32le_m(p, ins);
                }
                break;
            case RL_ARM64_ADD_LO:
                if (dyn_idx && dyn_idx[r->sym]) {
                    return -1;
                }
                S = symbol_address(s, r->sym);
                {
                    uint32_t ins = r32le(p);
                    // ADD imm12 is unscaled, unlike LDR/STR's imm12 (scaled by the access size).
                    w32le_m(p, link_arm64_lo12(ins, S + (uint64_t)A));
                }
                break;
            case RL_ARM64_GOT_PG:
            case RL_ARM64_GOT_LO: {
                if (!got_map) {
                    fprintf(stderr, "rcc: link: GOT-relative reloc without GOT\n");
                    return -1;
                }
                int slot = got_map[r->sym];
                if (slot < 0) {
                    fprintf(stderr, "rcc: link: no GOT slot for '%s'\n", sym->name);
                    return -1;
                }
                S = got_addr + (uint64_t)slot * 8;
                uint32_t ins = r32le(p);
                if (r->type == RL_ARM64_GOT_PG) {
                    int64_t delta = (int64_t)((S + (uint64_t)A) - (pc & ~(uint64_t)0xfff));
                    int64_t imm = delta >> 12;
                    ins = (ins & 0x9f00001f) |
                        ((uint32_t)(imm & 3) << 29) |
                        ((uint32_t)((imm >> 2) & 0x7ffff) << 5);
                } else {
                    uint64_t off = (S + (uint64_t)A) & 0xfff;
                    ins = (ins & 0xffc003ff) | ((uint32_t)(off >> 3) << 10);
                }
                w32le_m(p, ins);
                break;
            }
            default:
                // Let the shared backend handle the rest (ARM64, etc.)
                link_reloc_apply(s->arch, sec, r, symbol_address(s, r->sym), pc, 0);
                break;
            }
        }
    }
    return 0;
}

// System library directories searched after -L (shared by find_shared_lib()
// and the lookup of empty glibc stub archives in link_elf()).
static const char *const std_lib_dirs[] = {
#ifdef __aarch64__
    "/usr/lib64",
    "/usr/lib/aarch64-linux-gnu",
    "/usr/aarch64-linux-gnu/lib",
    "/lib/aarch64-linux-gnu",
    "/lib64",
#else
    "/usr/lib64",
    "/usr/lib/x86_64-linux-gnu",
    "/lib/x86_64-linux-gnu",
    "/lib64",
#endif
    NULL,
};

// glibc >= 2.34 keeps atexit/at_quick_exit/pthread_atfork out of libc.so.6;
// they live in libc_nonshared.a, which a real ld reaches through the GROUP()
// in the libc.so linker script, and crtbegin.o supplies __dso_handle that
// they reference. Without this every program calling atexit() reported the
// symbol as undefined and was handed to gcc -- which does not rescan
// archives, so statically linked archives in dependency-wrong order (openrc's
// librc.a/libshared.a) then failed. load_archive() only pulls members that
// satisfy a still-undefined reference, so this never adds unused code.
static void pull_libc_nonshared(LinkState *s) {
    if (s->opt_static) return; // static glibc links need the full libc.a; gcc handles those
    for (int i = 0; std_lib_dirs[i]; i++) {
        char path[600];
        struct stat st;
        snprintf(path, sizeof(path), "%s/libc_nonshared.a", std_lib_dirs[i]);
        if (stat(path, &st) != 0) continue;
        if (load_archive(s, path) != 0) return;
        break;
    }
    int dh = link_find_sym(s, "__dso_handle");
    if (dh >= 0 && s->syms[dh].sec < 0) {
        int data_sec = link_find_or_create_sec(s, ".data", true, true, false, false, false, 8);
        uint8_t zero[8] = {0};
        size_t off = link_sec_append(s, data_sec, zero, 8, 8);
        link_add_sym(s, "__dso_handle", data_sec, off, 8, STB_GLOBAL, STT_OBJECT, -1);
    }
}

// Find a shared library by name in the standard, architecture-specific
// system library directories (never the bare /lib or /usr/lib: on a
// multilib system those commonly hold the *other* architecture's copy,
// and even when they don't, whatever they resolve "libname" to via a
// symlink is not reliably what the runtime loader's own search --
// governed by /etc/ld.so.cache, not by directory-list order here --
// will resolve the same bare name to). Returns 0 and fills out_path
// (the full path actually used) and out_soname (just the basename --
// what a DT_NEEDED entry carries) on success, -1 if nothing usable was
// found anywhere.
//
// A bare "lib<name>.so" is frequently not a real, loadable ELF shared
// object at all: distro -dev packages commonly ship it as a GNU ld
// *linker script* (plain text, e.g. `GROUP ( /lib64/libm.so.6
// AS_NEEDED (...) )`), meant only for link-time consumption by a real
// linker that knows how to follow it -- the *runtime* loader has no
// idea what a linker script is and rejects it outright ("invalid ELF
// header") the moment it tries to map a DT_NEEDED entry naming one.
// Rather than parsing linker scripts in general, special-case the one
// pattern every glibc install actually needs: if "lib<name>.so" itself
// isn't real ELF, retry "lib<name>.so.6" in the same directory -- the
// canonical glibc SONAME a real ld-linked binary ends up with for
// libm/libpthread/etc regardless (glibc's own -dev packages ship
// exactly this script-plus-real-so.6 pairing).
static int find_shared_lib(const char *libname, char *out_path, size_t out_sz,
                           char *out_soname, size_t out_soname_sz) {
    for (int i = 0; std_lib_dirs[i]; i++) {
        snprintf(out_path, out_sz, "%s/%s", std_lib_dirs[i], libname);
        if (is_real_elf_so(out_path)) {
            if (out_soname) snprintf(out_soname, out_soname_sz, "%s", libname);
            return 0;
        }
        char versioned[600];
        snprintf(versioned, sizeof(versioned), "%s.6", out_path);
        if (is_real_elf_so(versioned)) {
            snprintf(out_path, out_sz, "%s", versioned);
            if (out_soname) snprintf(out_soname, out_soname_sz, "%s.6", libname);
            return 0;
        }
    }
    return -1;
}

// For each of the `n` requested symbol `names`, look up the *default*
// (non-hidden) versioned definition of that symbol in the shared library
// at `path`, via its .dynsym / .gnu.version (versym) / .gnu.version_d
// (verdef) sections. out[i] receives a malloc'd version-name string (e.g.
// "GLIBC_2.3.2") for symbols the library defines with version info, or
// NULL if the symbol isn't found or the library carries no version data
// for it (unversioned linking is used for those, unaffected).
//
// This matters because several glibc functions (pthread_cond_init,
// pthread_rwlock_init, etc.) have multiple ABI-incompatible symbol
// versions coexisting in one library for compatibility. An unversioned
// dynamic symbol reference can bind to whichever definition the loader's
// hash lookup happens to find first -- which is not guaranteed to be the
// current (default, "@@") one -- silently corrupting behavior instead of
// failing to link. Emitting proper VERNEED/VERSYM info pins each
// reference to the same version a normal ld-linked binary would use.
static void lookup_lib_symbol_versions(const char *path, const char **names,
                                       char **out, int n) {
    for (int i = 0; i < n; i++) out[i] = NULL;
    ElfFile ef;
    if (elf_open(path, &ef) != 0) return;
    if (ef.size < 64 || memcmp(ef.image, "\x7f"
                                         "ELF",
                               4) != 0) {
        elf_close(&ef);
        return;
    }
    uint64_t e_shoff = r64le(ef.image + 40);
    uint16_t e_shnum = r16le(ef.image + 60);
    if (!e_shoff || e_shnum == 0 || e_shoff + (uint64_t)e_shnum * 64 > ef.size) {
        elf_close(&ef);
        return;
    }

    int dynsym_idx = -1, versym_idx = -1, verdef_idx = -1;
    for (int i = 0; i < e_shnum; i++) {
        const uint8_t *sh = ef.image + e_shoff + (uint64_t)i * 64;
        uint32_t sh_type = r32le(sh + 4);
        if (sh_type == SHT_DYNSYM && dynsym_idx < 0) dynsym_idx = i;
        else if (sh_type == SHT_GNU_versym)
            versym_idx = i;
        else if (sh_type == SHT_GNU_verdef)
            verdef_idx = i;
    }
    if (dynsym_idx < 0 || versym_idx < 0 || verdef_idx < 0) {
        elf_close(&ef); // no version info in this library; leave all NULL
        return;
    }

    const uint8_t *dynsym_sh = ef.image + e_shoff + (uint64_t)dynsym_idx * 64;
    uint64_t dynsym_off = r64le(dynsym_sh + 24);
    uint64_t dynsym_size = r64le(dynsym_sh + 32);
    uint64_t dynsym_link = r32le(dynsym_sh + 40);
    uint64_t dynsym_entsz = r64le(dynsym_sh + 56);
    uint64_t n_syms = dynsym_entsz ? dynsym_size / dynsym_entsz : 0;

    const uint8_t *dynstr_sh = ef.image + e_shoff + dynsym_link * 64;
    uint64_t dynstr_off = r64le(dynstr_sh + 24);

    const uint8_t *versym_sh = ef.image + e_shoff + (uint64_t)versym_idx * 64;
    const uint8_t *versym_data = ef.image + r64le(versym_sh + 24);

    const uint8_t *verdef_sh = ef.image + e_shoff + (uint64_t)verdef_idx * 64;
    uint64_t verdef_off = r64le(verdef_sh + 24);
    uint32_t verdef_link = r32le(verdef_sh + 40);
    const uint8_t *verdefstr_sh = ef.image + e_shoff + (uint64_t)verdef_link * 64;
    uint64_t verdefstr_off = r64le(verdefstr_sh + 24);

    for (uint64_t si = 0; si < n_syms; si++) {
        const uint8_t *se = ef.image + dynsym_off + si * dynsym_entsz;
        uint32_t nm_off = r32le(se);
        uint16_t shndx = r16le(se + 6);
        if (shndx == SHN_UNDEF) continue; // not defined in this library
        uint8_t info = se[4];
        int bind = info >> 4;
        if (bind != STB_GLOBAL && bind != STB_WEAK) continue;
        const char *sname = (const char *)(ef.image + dynstr_off + nm_off);
        int match = -1;
        for (int i = 0; i < n; i++) {
            if (!out[i] && strcmp(sname, names[i]) == 0) {
                match = i;
                break;
            }
        }
        if (match < 0) continue;
        uint16_t vs = r16le(versym_data + si * 2);
        uint16_t vidx = vs & 0x7fff;
        bool hidden = (vs & VERSYM_HIDDEN) != 0;
        if (hidden || vidx < 2) continue; // not a default versioned definition
        // Walk the verdef chain to find the entry defining index `vidx`.
        uint64_t off = verdef_off;
        for (;;) {
            const uint8_t *vd = ef.image + off;
            uint16_t vd_ndx = r16le(vd + 4);
            uint16_t vd_cnt = r16le(vd + 6);
            uint32_t vd_aux = r32le(vd + 12);
            uint32_t vd_next = r32le(vd + 16);
            if (vd_ndx == vidx && vd_cnt > 0) {
                const uint8_t *vda = vd + vd_aux;
                uint32_t vda_name = r32le(vda);
                out[match] = xstrdup((const char *)(ef.image + verdefstr_off + vda_name));
                break;
            }
            if (vd_next == 0) break;
            off += vd_next;
        }
    }
    elf_close(&ef);
}

// Mark found[i]=true for every name in names[0..n) that the ELF shared
// object at `path` defines: a .dynsym entry that is not SHN_UNDEF and
// binds global or weak. Returns true iff the file was a readable ELF
// whose .dynsym could actually be scanned -- so the caller can tell the
// difference between "this library does not define the symbol" (real
// evidence of absence) and "this library could not be inspected" (no
// evidence either way). Unlike lookup_lib_symbol_versions() above this
// needs only .dynsym, so it works against version-less libraries
// (libgcc_s, a bare *.so input) too.
static bool so_mark_defined(const char *path, const char **names,
                            bool *found, int n) {
    ElfFile ef;
    if (elf_open(path, &ef) != 0) return false;
    if (ef.size < 64 || memcmp(ef.image, "\x7f"
                                         "ELF",
                               4) != 0) {
        elf_close(&ef);
        return false;
    }
    uint64_t e_shoff = r64le(ef.image + 40);
    uint16_t e_shnum = r16le(ef.image + 60);
    if (!e_shoff || e_shnum == 0 || e_shoff + (uint64_t)e_shnum * 64 > ef.size) {
        elf_close(&ef);
        return false;
    }
    int dynsym_idx = -1;
    for (int i = 0; i < e_shnum; i++) {
        const uint8_t *sh = ef.image + e_shoff + (uint64_t)i * 64;
        if (r32le(sh + 4) == SHT_DYNSYM) {
            dynsym_idx = i;
            break;
        }
    }
    if (dynsym_idx < 0) {
        elf_close(&ef);
        return false;
    }
    const uint8_t *dynsym_sh = ef.image + e_shoff + (uint64_t)dynsym_idx * 64;
    uint64_t sym_off = r64le(dynsym_sh + 24);
    uint64_t sym_size = r64le(dynsym_sh + 32);
    uint64_t sym_link = r32le(dynsym_sh + 40);
    uint64_t sym_entsz = r64le(dynsym_sh + 56);
    if (!sym_entsz || sym_off + sym_size > ef.size || sym_link >= e_shnum) {
        elf_close(&ef);
        return false;
    }
    const uint8_t *dynstr_sh = ef.image + e_shoff + sym_link * 64;
    uint64_t dynstr_off = r64le(dynstr_sh + 24);
    uint64_t n_syms = sym_size / sym_entsz;
    // .gnu.version (versym): one u16 per .dynsym entry; bit 15 marks a
    // non-default ("hidden", `name@VER`) version. Those are compat symbols a
    // new link cannot bind to -- glibc >= 2.34 keeps __malloc_hook that way, so
    // a configure probe must find it undefined, as `ld` does.
    const uint8_t *versym = NULL;
    for (int i = 0; i < e_shnum; i++) {
        const uint8_t *sh = ef.image + e_shoff + (uint64_t)i * 64;
        if (r32le(sh + 4) == SHT_GNU_versym) {
            uint64_t vo = r64le(sh + 24), vs = r64le(sh + 32);
            if (vo + vs <= ef.size && vs >= n_syms * 2) versym = ef.image + vo;
            break;
        }
    }
    for (uint64_t si = 0; si < n_syms; si++) {
        const uint8_t *se = ef.image + sym_off + si * sym_entsz;
        if (r16le(se + 6) == SHN_UNDEF) continue; // imported, not defined here
        uint8_t bind = se[4] >> 4;
        if (bind != STB_GLOBAL && bind != STB_WEAK) continue;
        if (versym && (r16le(versym + si * 2) & 0x8000)) continue;
        const char *sname = (const char *)(ef.image + dynstr_off + r32le(se));
        for (int i = 0; i < n; i++) {
            if (!found[i] && strcmp(sname, names[i]) == 0) {
                found[i] = true;
                break;
            }
        }
    }
    elf_close(&ef);
    return true;
}

// Index of a shared object's exported (global/weak, defined) .dynsym
// names. Every glibc .so (both DT_HASH and DT_GNU_HASH) and every .so
// this linker itself produces (DT_HASH, see the DT_HASH auto_dyn_ent
// below) already carries a symbol hash table for exactly this lookup
// -- so the fast path here queries that on-disk SysV .hash table
// directly (elf_hash(name) -> bucket -> chain, O(1) average, no scan
// at all) instead of re-deriving an index ourselves. Only a shared
// object with neither hash table (DT_GNU_HASH-only, no DT_HASH) falls
// back to a one-time full-scan-and-build custom hash set. Either way
// this replaces the old so_has_symbol(path, name), which re-opened,
// re-mmap'd and linearly rescanned the *entire* .dynsym for every
// (candidate symbol, library) pair -- O(n_syms * n_libs * dynsym_size)
// file re-parses. Walks PT_DYNAMIC (not section headers) so it works
// even without a section header table.
typedef struct {
    ElfFile ef;
    // Fast path: direct lookup against the shared object's own DT_HASH
    // (SysV .hash) table -- bucket/chain arrays point into ef.image.
    const uint8_t *hash_bucket, *hash_chain;
    uint32_t nbucket, nchain;
    uint64_t sym_off, str_off, strsz;
    bool have_hash;
    // Fallback (DT_HASH absent): a custom hash set built by a one-time
    // full scan, same query interface.
    const char **names; // open-addressing hash set; NULL slot = empty
    uint32_t cap; // power of two, 0 if unused/build failed
} SoSymSet;

// Standard SysV ELF hash (elf(5)/System V ABI); the same algorithm
// every linker (including this one, see DT_HASH above) used to build
// the on-disk .hash table this queries.
static uint32_t elf_sysv_hash(const char *name) {
    uint32_t h = 0, g;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        h = (h << 4) + *p;
        if ((g = h & 0xf0000000)) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

// FNV-1a, only for the DT_HASH-absent fallback's self-built set (any
// hash works there since we both build and query it ourselves).
static uint32_t so_sym_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

static void so_symset_insert(SoSymSet *set, const char *name) {
    uint32_t h = so_sym_hash(name) & (set->cap - 1);
    while (set->names[h]) {
        if (strcmp(set->names[h], name) == 0) return; // duplicate export
        h = (h + 1) & (set->cap - 1);
    }
    set->names[h] = name;
}

// True iff dynsym entry `idx` is a GLOBAL/WEAK symbol defined in this
// object (not merely imported) whose name matches `name`.
static bool so_symset_entry_matches(const SoSymSet *set, uint64_t idx, const char *name) {
    uint64_t off = set->sym_off + idx * 24;
    if (off + 24 > set->ef.size) return false;
    const uint8_t *se = set->ef.image + off;
    if (r16le(se + 6) == SHN_UNDEF) return false; // imported, not defined here
    uint8_t bind = se[4] >> 4;
    if (bind != STB_GLOBAL && bind != STB_WEAK) return false;
    uint32_t nidx = r32le(se);
    if (nidx >= set->strsz) return false;
    return strcmp((const char *)(set->ef.image + set->str_off + nidx), name) == 0;
}

static void so_symset_build(const char *path, SoSymSet *set) {
    memset(set, 0, sizeof(*set));
    ElfFile *ef = &set->ef;
    if (elf_open(path, ef) != 0) return;
    if (ef->size < 64 || memcmp(ef->image, "\x7f"
                                           "ELF",
                                4) != 0) {
        elf_close(ef);
        return;
    }
    uint64_t e_phoff = r64le(ef->image + 32);
    uint16_t e_phnum = r16le(ef->image + 56);
    if (!e_phoff || e_phnum == 0) {
        elf_close(ef);
        return;
    }
    typedef struct {
        uint64_t vaddr, offset, filesz;
    } LoadSeg;
    LoadSeg loads[16];
    int n_loads = 0;
    uint64_t dyn_off = 0, dyn_filesz = 0;
    bool have_dyn = false;
    for (int i = 0; i < e_phnum; i++) {
        uint64_t ph_off = e_phoff + (uint64_t)i * 56;
        if (ph_off + 56 > ef->size) break;
        const uint8_t *ph = ef->image + ph_off;
        uint32_t p_type = r32le(ph);
        if (p_type == PT_DYNAMIC) {
            dyn_off = r64le(ph + 8);
            dyn_filesz = r64le(ph + 32);
            have_dyn = true;
        } else if (p_type == PT_LOAD && n_loads < 16) {
            loads[n_loads].offset = r64le(ph + 8);
            loads[n_loads].vaddr = r64le(ph + 16);
            loads[n_loads].filesz = r64le(ph + 32);
            n_loads++;
        }
    }
    if (!have_dyn || dyn_off + dyn_filesz > ef->size) {
        elf_close(ef);
        return;
    }
    uint64_t symtab_vaddr = 0, strtab_vaddr = 0, hash_vaddr = 0, strsz = 0;
    bool have_symtab = false, have_strtab = false, have_hash_tag = false;
    for (uint64_t off = dyn_off; off + 16 <= dyn_off + dyn_filesz; off += 16) {
        uint64_t tag = r64le(ef->image + off);
        uint64_t val = r64le(ef->image + off + 8);
        if (tag == DT_NULL) break;
        if (tag == DT_SYMTAB) {
            symtab_vaddr = val;
            have_symtab = true;
        } else if (tag == DT_STRTAB) {
            strtab_vaddr = val;
            have_strtab = true;
        } else if (tag == DT_STRSZ) {
            strsz = val;
        } else if (tag == DT_HASH) {
            hash_vaddr = val;
            have_hash_tag = true;
        }
    }
    if (!have_symtab || !have_strtab || !strsz) {
        elf_close(ef);
        return;
    }
    uint64_t sym_off = 0, str_off = 0, hash_off = 0;
    bool mapped_sym = false, mapped_str = false, mapped_hash = !have_hash_tag;
    for (int i = 0; i < n_loads; i++) {
        if (!mapped_sym && symtab_vaddr >= loads[i].vaddr &&
            symtab_vaddr < loads[i].vaddr + loads[i].filesz) {
            sym_off = loads[i].offset + (symtab_vaddr - loads[i].vaddr);
            mapped_sym = true;
        }
        if (!mapped_str && strtab_vaddr >= loads[i].vaddr &&
            strtab_vaddr < loads[i].vaddr + loads[i].filesz) {
            str_off = loads[i].offset + (strtab_vaddr - loads[i].vaddr);
            mapped_str = true;
        }
        if (have_hash_tag && !mapped_hash && hash_vaddr >= loads[i].vaddr &&
            hash_vaddr < loads[i].vaddr + loads[i].filesz) {
            hash_off = loads[i].offset + (hash_vaddr - loads[i].vaddr);
            mapped_hash = true;
        }
    }
    if (!mapped_sym || !mapped_str || sym_off + 24 > ef->size) {
        elf_close(ef);
        return;
    }
    set->sym_off = sym_off;
    set->str_off = str_off;
    set->strsz = strsz;
    if (have_hash_tag && mapped_hash && hash_off + 8 <= ef->size) {
        uint32_t nbucket = r32le(ef->image + hash_off);
        uint32_t nchain = r32le(ef->image + hash_off + 4);
        uint64_t bucket_off = hash_off + 8;
        uint64_t chain_off = bucket_off + (uint64_t)nbucket * 4;
        if (nbucket > 0 && chain_off + (uint64_t)nchain * 4 <= ef->size) {
            set->hash_bucket = ef->image + bucket_off;
            set->hash_chain = ef->image + chain_off;
            set->nbucket = nbucket;
            set->nchain = nchain;
            set->have_hash = true;
            // ef stays mmapped until so_symset_free(); no scan needed.
            return;
        }
    }
    // Fallback: no usable DT_HASH -- build our own set with one full
    // scan (same cost the old so_has_symbol() paid on *every* query).
    uint32_t count = 0;
    for (uint64_t off = sym_off; off + 24 <= ef->size; off += 24) {
        const uint8_t *se = ef->image + off;
        if (r16le(se + 6) == SHN_UNDEF) continue;
        uint8_t bind = se[4] >> 4;
        if (bind != STB_GLOBAL && bind != STB_WEAK) continue;
        count++;
    }
    uint32_t cap = 16;
    while (cap < count * 2) cap *= 2;
    set->names = xcalloc(cap, sizeof(char *));
    set->cap = cap;
    for (uint64_t off = sym_off; off + 24 <= ef->size; off += 24) {
        const uint8_t *se = ef->image + off;
        if (r16le(se + 6) == SHN_UNDEF) continue;
        uint8_t bind = se[4] >> 4;
        if (bind != STB_GLOBAL && bind != STB_WEAK) continue;
        uint32_t nidx = r32le(se);
        if (nidx >= strsz) continue;
        const char *sname = (const char *)(ef->image + str_off + nidx);
        so_symset_insert(set, sname);
    }
}

static bool so_symset_has(const SoSymSet *set, const char *name) {
    if (set->have_hash) {
        uint32_t i = r32le(set->hash_bucket + (elf_sysv_hash(name) % set->nbucket) * 4);
        while (i != 0 /* STN_UNDEF */) {
            if (i >= set->nchain) break; // malformed table, stop rather than run off
            if (so_symset_entry_matches(set, i, name)) return true;
            i = r32le(set->hash_chain + i * 4);
        }
        return false;
    }
    if (set->cap == 0) return false;
    uint32_t h = so_sym_hash(name) & (set->cap - 1);
    while (set->names[h]) {
        if (strcmp(set->names[h], name) == 0) return true;
        h = (h + 1) & (set->cap - 1);
    }
    return false;
}

static void so_symset_free(SoSymSet *set) {
    free(set->names);
    if (set->ef.image) elf_close(&set->ef);
}

// Extract DT_SONAME from an arbitrary ELF shared object by walking its
// PROGRAM headers (PT_DYNAMIC) directly, the same way ld.so itself finds
// it at load time -- unlike lookup_lib_symbol_versions() above, this
// works even against a .so this linker itself produced (which currently
// carries no section headers at all: PT_DYNAMIC/program headers are the
// only structure ld.so ever actually needs). Returns false (caller falls
// back to the file's own basename, matching how ld.so treats a
// soname-less object) if the file has no PT_DYNAMIC or no DT_SONAME tag.
static bool read_soname(const char *path, char *out, size_t out_sz) {
    ElfFile ef;
    if (elf_open(path, &ef) != 0) return false;
    if (ef.size < 64 || memcmp(ef.image, "\x7f"
                                         "ELF",
                               4) != 0) {
        elf_close(&ef);
        return false;
    }
    uint64_t e_phoff = r64le(ef.image + 32);
    uint16_t e_phnum = r16le(ef.image + 56);
    if (!e_phoff || e_phnum == 0) {
        elf_close(&ef);
        return false;
    }

    typedef struct {
        uint64_t vaddr, offset, filesz;
    } LoadSeg;
    LoadSeg loads[16];
    int n_loads = 0;
    uint64_t dyn_off = 0, dyn_filesz = 0;
    bool have_dyn = false;
    for (int i = 0; i < e_phnum; i++) {
        uint64_t ph_off = e_phoff + (uint64_t)i * 56;
        if (ph_off + 56 > ef.size) break;
        const uint8_t *ph = ef.image + ph_off;
        uint32_t p_type = r32le(ph);
        if (p_type == PT_DYNAMIC) {
            dyn_off = r64le(ph + 8); // p_offset
            dyn_filesz = r64le(ph + 32); // p_filesz
            have_dyn = true;
        } else if (p_type == PT_LOAD && n_loads < 16) {
            loads[n_loads].offset = r64le(ph + 8);
            loads[n_loads].vaddr = r64le(ph + 16);
            loads[n_loads].filesz = r64le(ph + 32);
            n_loads++;
        }
    }
    if (!have_dyn || dyn_off + dyn_filesz > ef.size) {
        elf_close(&ef);
        return false;
    }

    uint64_t strtab_vaddr = 0, soname_val = 0;
    bool have_strtab = false, have_soname = false;
    for (uint64_t off = dyn_off; off + 16 <= dyn_off + dyn_filesz; off += 16) {
        uint64_t tag = r64le(ef.image + off);
        uint64_t val = r64le(ef.image + off + 8);
        if (tag == DT_NULL) break;
        if (tag == DT_STRTAB) {
            strtab_vaddr = val;
            have_strtab = true;
        } else if (tag == DT_SONAME) {
            soname_val = val;
            have_soname = true;
        }
    }
    if (!have_strtab || !have_soname) {
        elf_close(&ef);
        return false;
    }

    uint64_t strtab_off = 0;
    bool mapped = false;
    for (int i = 0; i < n_loads; i++) {
        if (strtab_vaddr >= loads[i].vaddr && strtab_vaddr < loads[i].vaddr + loads[i].filesz) {
            strtab_off = loads[i].offset + (strtab_vaddr - loads[i].vaddr);
            mapped = true;
            break;
        }
    }
    if (!mapped) {
        elf_close(&ef);
        return false;
    }

    uint64_t name_off = strtab_off + soname_val;
    if (name_off >= ef.size) {
        elf_close(&ef);
        return false;
    }
    size_t maxlen = (size_t)(ef.size - name_off);
    if (maxlen >= out_sz) maxlen = out_sz - 1;
    size_t n = strnlen((const char *)(ef.image + name_off), maxlen);
    bool ok = n > 0 && n < out_sz;
    if (ok) {
        memcpy(out, ef.image + name_off, n);
        out[n] = '\0';
    }
    elf_close(&ef);
    return ok;
}

static int try_load_crt(LinkState *s, const char *dir, const char *file) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, file);
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    return elf_load_object(s, path);
}

static int load_crt_files(LinkState *s) {
    static const char *dirs[] = {
#ifdef __aarch64__
        "/usr/lib64",
        "/usr/lib/aarch64-linux-gnu",
        "/usr/aarch64-linux-gnu/lib",
        "/lib/aarch64-linux-gnu",
        "/lib64",
#else
        "/usr/lib64",
        "/usr/lib/x86_64-linux-gnu",
        "/lib/x86_64-linux-gnu",
        "/lib64",
#endif
        NULL,
    };
    const char *crt_dir = NULL;
    for (int i = 0; dirs[i]; i++) {
        if (try_load_crt(s, dirs[i], "crt1.o") == 0) {
            crt_dir = dirs[i];
            break;
        }
    }
    if (!crt_dir) {
        // Not found: rcc's native linker doesn't know this platform's crt
        // file layout (e.g. any *BSD). This is expected, routine behavior
        // -- the caller (rcc_link() in main.c) silently falls back to
        // invoking the system cc/gcc as the linker driver, which always
        // finds the right crt1.o for its own platform. Printing this
        // unconditionally would misrepresent a successful fallback as an
        // error and pollute any captured stderr (e.g. run_tests.c
        // comparing a test's stdout against its .expect file); keep it
        // behind -Wl,-v (link_verbose) like the sibling fallback trace in
        // main.c's rcc_link().
        if (link_verbose) fprintf(stderr, "rcc: link: cannot find crt1.o\n");
        return -1;
    }
    if (try_load_crt(s, crt_dir, "crti.o") != 0) {
        if (link_verbose) fprintf(stderr, "rcc: link: cannot find crti.o\n");
        return -1;
    }
    if (try_load_crt(s, crt_dir, "crtn.o") != 0) {
        if (link_verbose) fprintf(stderr, "rcc: link: cannot find crtn.o\n");
        return -1;
    }
    return 0;
}

// Merged non-alloc DWARF content (.debug_info, .debug_line, ...) is carried
// into the output file after the last loaded byte, outside every PT_LOAD,
// with a plain SHT_PROGBITS header (sh_addr 0, no flags). Other non-alloc
// sections (.comment, .note.*) stay dropped, as before.
static bool sec_is_debug_out(const LinkSec *sec) {
    return !sec->alloc && !sec->is_bss && sec->len > 0 && strncmp(sec->name, ".debug", 6) == 0;
}

// Append `nm` to the growing .shstrtab image; returns its sh_name offset.
static uint32_t shstr_append(char **buf, size_t *len, size_t *cap, const char *nm) {
    size_t nl = strlen(nm) + 1;
    if (*len + nl > *cap) {
        while (*len + nl > *cap) *cap *= 2;
        *buf = xrealloc(*buf, *cap);
    }
    uint32_t off = (uint32_t)*len;
    memcpy(*buf + *len, nm, nl);
    *len += nl;
    return off;
}

// Whether `sec` should get a real section-header-table entry. Every
// alloc'd section qualifies except .gnu.version/.gnu.version_r when no
// version info was ever found for this link (n_verneed_versions == 0):
// both are unconditionally created via link_find_or_create_sec() up
// front, but only ever populated with real bytes inside the
// `n_verneed_versions > 0` branch below, matching the equally-gated
// DT_VERSYM/DT_VERNEED dynamic tags. Declaring a *populated-looking*
// SHT_GNU_versym header for an EMPTY section corrupts the 1:1
// versym-per-dynsym-entry invariant BFD enforces: readelf/ld reject the
// object outright ("invalid version offset 1 (max 0)") the moment
// .dynsym has any real entries but .gnu.version has zero.
static bool sec_wants_shdr(const LinkSec *sec, int n_verneed_versions) {
    if (!sec->alloc) return sec_is_debug_out(sec);
    if (n_verneed_versions == 0 &&
        (strcmp(sec->name, ".gnu.version") == 0 || strcmp(sec->name, ".gnu.version_r") == 0))
        return false;
    return true;
}

// ---------------------------------------------------------------------------
// `-r` / partial link: merge every input .o (and any archive member
// needed to satisfy a reference within that same input set) into a
// single ET_REL object instead of an executable or shared object.
// ---------------------------------------------------------------------------
//
// Section contents are concatenated exactly as the full executable/
// shared-object writer below would (elf_load_object() already merges
// same-named sections across every input, and leaves each symbol's
// value as an offset within its output section -- link_layout()'s job
// of turning that into a real virtual address never runs here). What
// changes for `-r` is everything downstream of that merge: no crt
// startup files, no libc/libm/libgcc_s DT_NEEDED, no entry point, no
// program headers, and relocations are written straight back out
// (original ELF r_type preserved verbatim by elf_load_object() when
// s->opt_relocatable is set) instead of being applied -- the output is
// meant to be fed into a *later* link (ld or rcc itself), exactly like
// `ld -r a.o b.o -o combined.o` or Kbuild's own `$(LD) -r` two-stage
// `built-in.o` step, never run directly.
static int link_elf_relocatable(LinkState *s) {
    if (resolve_archives(s) != 0) return -1;

    int n = s->n_syms;
    int *order = xmalloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    int *new_idx = xmalloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    // ELF requires every STB_LOCAL symtab entry to precede every non-local
    // one (sh_info on .symtab records the boundary) -- s->syms[] itself
    // interleaves them in load order, so build a locals-first permutation
    // and a map from the original LinkState index (what every LinkReloc.sym
    // still references) to the final symtab index (+1: slot 0 is the
    // mandatory null entry).
    int m = 0;
    for (int i = 0; i < n; i++)
        if (s->syms[i].bind == STB_LOCAL) order[m++] = i;
    int nlocal = m;
    for (int i = 0; i < n; i++)
        if (s->syms[i].bind != STB_LOCAL) order[m++] = i;
    for (int i = 0; i < n; i++) new_idx[order[i]] = i + 1;

    // .strtab: index 0 is the shared empty string every unnamed local
    // (elf_load_object()'s per-input STT_SECTION placeholder symbols) uses.
    size_t strtab_cap = 256, strtab_len = 1;
    char *strtab = xmalloc(strtab_cap);
    strtab[0] = '\0';
    uint32_t *name_off = xmalloc((size_t)(n > 0 ? n : 1) * sizeof(uint32_t));
    for (int k = 0; k < n; k++) {
        LinkSym *sym = &s->syms[order[k]];
        if (!sym->name || !sym->name[0]) {
            name_off[k] = 0;
            continue;
        }
        size_t nl = strlen(sym->name) + 1;
        if (strtab_len + nl > strtab_cap) {
            while (strtab_len + nl > strtab_cap) strtab_cap *= 2;
            strtab = xrealloc(strtab, strtab_cap);
        }
        name_off[k] = (uint32_t)strtab_len;
        memcpy(strtab + strtab_len, sym->name, nl);
        strtab_len += nl;
    }

    // .shstrtab + section bookkeeping. Unlike the executable/shared-object
    // writer below, every merged section gets a real header here -- even
    // non-alloc ones like .comment or .note.GNU-stack -- matching real
    // `ld -r`'s "keep everything, resolve nothing" contract, plus one
    // ".relaX" header for each section that still carries relocations.
    int n_in_secs = s->n_secs;
    int n_rela = 0;
    for (int i = 0; i < n_in_secs; i++)
        if (s->secs[i].n_relocs > 0) n_rela++;
    uint16_t shnum = (uint16_t)(1 /* NULL */ + n_in_secs + n_rela + 3 /* symtab,strtab,shstrtab */);

    size_t shstr_cap = 256, shstr_len = 1;
    char *shstr = xmalloc(shstr_cap);
    shstr[0] = '\0';
    uint32_t *sec_name_off = xmalloc((size_t)(n_in_secs > 0 ? n_in_secs : 1) * sizeof(uint32_t));
    uint32_t *rela_name_off = xmalloc((size_t)(n_rela > 0 ? n_rela : 1) * sizeof(uint32_t));
#define SHSTR_APPEND(str, outoff) do { \
        size_t _nl = strlen(str) + 1; \
        if (shstr_len + _nl > shstr_cap) { \
            while (shstr_len + _nl > shstr_cap) shstr_cap *= 2; \
            shstr = xrealloc(shstr, shstr_cap); \
        } \
        (outoff) = (uint32_t)shstr_len; \
        memcpy(shstr + shstr_len, str, _nl); \
        shstr_len += _nl; \
    } while (0)
    for (int i = 0; i < n_in_secs; i++) SHSTR_APPEND(s->secs[i].name, sec_name_off[i]);
    {
        int r = 0;
        for (int i = 0; i < n_in_secs; i++) {
            if (s->secs[i].n_relocs == 0) continue;
            char relaname[300];
            snprintf(relaname, sizeof(relaname), ".rela%s", s->secs[i].name);
            SHSTR_APPEND(relaname, rela_name_off[r]);
            r++;
        }
    }
    uint32_t symtab_name_off, strtab_name_off, shstrtab_name_off;
    SHSTR_APPEND(".symtab", symtab_name_off);
    SHSTR_APPEND(".strtab", strtab_name_off);
    SHSTR_APPEND(".shstrtab", shstrtab_name_off);
#undef SHSTR_APPEND

    int symtab_shidx = 1 + n_in_secs;
    int strtab_shidx = symtab_shidx + 1;
    int shstrtab_shidx = (int)shnum - 1;

    // .symtab content: null entry, then every symbol in locals-first
    // order. section indices are 1-based header indices (SHN_UNDEF for
    // an unresolved reference); values are already section-relative.
    size_t symtab_sz = (size_t)(n + 1) * 24;
    uint8_t *symtab_buf = xcalloc(1, symtab_sz);
    for (int k = 0; k < n; k++) {
        LinkSym *sym = &s->syms[order[k]];
        uint8_t *e = symtab_buf + (size_t)(k + 1) * 24;
        uint16_t shndx = SHN_UNDEF;
        if (sym->sec >= 0) shndx = (uint16_t)(sym->sec + 1);
        // elf_load_object() stores its synthetic per-(input,section)
        // anchor symbols as STB_LOCAL with an empty name and type
        // NOTYPE (nothing before this write path cared about the exact
        // type). A later rcc link reading *this* file back in only
        // recognizes such a symbol as a relocatable section anchor via
        // its own `bind==STB_LOCAL && stype==STT_SECTION` check -- write
        // the correct type here so relocations against it still resolve
        // after a chained `-r` (or the eventual real link).
        bool is_sec_anchor = sym->bind == STB_LOCAL && (!sym->name || !sym->name[0]) && sym->sec >= 0;
        uint8_t sttype = is_sec_anchor ? STT_SECTION : (uint8_t)sym->type;
        w32le_m(e + 0, name_off[k]);
        e[4] = (uint8_t)(((uint8_t)sym->bind << 4) | sttype);
        e[5] = (uint8_t)sym->visibility;
        w16le_m(e + 6, shndx);
        w64le_m(e + 8, sym->sec >= 0 ? sym->value : 0);
        w64le_m(e + 16, sym->size);
    }

    // .relaX content: entries in original order, symbol index remapped
    // via new_idx[], r_type copied through verbatim.
    uint8_t **rela_bufs = xcalloc((size_t)(n_rela > 0 ? n_rela : 1), sizeof(uint8_t *));
    size_t *rela_szs = xcalloc((size_t)(n_rela > 0 ? n_rela : 1), sizeof(size_t));
    int *rela_target = xcalloc((size_t)(n_rela > 0 ? n_rela : 1), sizeof(int));
    {
        int r = 0;
        for (int i = 0; i < n_in_secs; i++) {
            LinkSec *sec = &s->secs[i];
            if (sec->n_relocs == 0) continue;
            size_t sz = (size_t)sec->n_relocs * 24;
            uint8_t *buf = xmalloc(sz);
            for (int j = 0; j < sec->n_relocs; j++) {
                LinkReloc *rl = &sec->relocs[j];
                uint8_t *e = buf + (size_t)j * 24;
                w64le_m(e + 0, rl->offset);
                w64le_m(e + 8, ((uint64_t)(uint32_t)new_idx[rl->sym] << 32) | (uint32_t)rl->type);
                w64le_m(e + 16, (uint64_t)rl->addend);
            }
            rela_bufs[r] = buf;
            rela_szs[r] = sz;
            rela_target[r] = i;
            r++;
        }
    }

    // Layout: ELF header, every section's real bytes (each aligned to
    // its own sh_addralign), .symtab, .strtab, each .relaX, .shstrtab,
    // then the header table (8-aligned). No program headers -- an
    // ET_REL object is never loaded/executed directly.
    uint64_t off = 64;
    uint64_t *sec_off = xmalloc((size_t)(n_in_secs > 0 ? n_in_secs : 1) * sizeof(uint64_t));
    for (int i = 0; i < n_in_secs; i++) {
        LinkSec *sec = &s->secs[i];
        if (sec->is_bss || sec->len == 0) {
            sec_off[i] = off;
            continue;
        }
        off = align_up(off, sec->align ? sec->align : 1);
        sec_off[i] = off;
        off += sec->len;
    }
    off = align_up(off, 8);
    uint64_t symtab_off = off;
    off += symtab_sz;
    uint64_t strtab_off = off;
    off += strtab_len;
    uint64_t *rela_off = xmalloc((size_t)(n_rela > 0 ? n_rela : 1) * sizeof(uint64_t));
    for (int r = 0; r < n_rela; r++) {
        off = align_up(off, 8);
        rela_off[r] = off;
        off += rela_szs[r];
    }
    uint64_t shstr_off = off;
    off += shstr_len;
    uint64_t shoff = align_up(off, 8);

    FILE *f = fopen(s->out_path, "wb");
    if (!f) {
        fprintf(stderr, "rcc: link: cannot create %s: %s\n", s->out_path, strerror(errno));
        free(order);
        free(new_idx);
        free(strtab);
        free(name_off);
        free(shstr);
        free(sec_name_off);
        free(rela_name_off);
        free(symtab_buf);
        for (int r = 0; r < n_rela; r++) free(rela_bufs[r]);
        free(rela_bufs);
        free(rela_szs);
        free(rela_target);
        free(sec_off);
        free(rela_off);
        return -1;
    }

    uint16_t machine = (s->arch == ARCH_AARCH64) ? EM_AARCH64 : EM_X86_64;
    write_ehdr(f, ET_REL, machine, 0, 0, 0, shoff, shnum, (uint16_t)shstrtab_shidx);

    uint64_t written = 64;
    for (int i = 0; i < n_in_secs; i++) {
        LinkSec *sec = &s->secs[i];
        if (sec->is_bss || sec->len == 0) continue;
        if (sec_off[i] > written) wzeros(f, sec_off[i] - written);
        wbuf(f, sec->data, sec->len);
        written = sec_off[i] + sec->len;
    }
    if (symtab_off > written) wzeros(f, symtab_off - written);
    wbuf(f, symtab_buf, symtab_sz);
    written = symtab_off + symtab_sz;
    if (strtab_off > written) wzeros(f, strtab_off - written);
    wbuf(f, strtab, strtab_len);
    written = strtab_off + strtab_len;
    for (int r = 0; r < n_rela; r++) {
        if (rela_off[r] > written) wzeros(f, rela_off[r] - written);
        wbuf(f, rela_bufs[r], rela_szs[r]);
        written = rela_off[r] + rela_szs[r];
    }
    if (shstr_off > written) wzeros(f, shstr_off - written);
    wbuf(f, shstr, shstr_len);
    written = shstr_off + shstr_len;
    if (shoff > written) wzeros(f, shoff - written);

    // Section header table: NULL, then every input section, then
    // .symtab/.strtab, then each .relaX, then .shstrtab last.
    {
        uint8_t z[64] = {0};
        wbuf(f, z, 64);
    }
    for (int i = 0; i < n_in_secs; i++) {
        LinkSec *sec = &s->secs[i];
        uint32_t sh_type = sec->is_bss ? SHT_NOBITS : SHT_PROGBITS;
        if (!strcmp(sec->name, ".init_array")) sh_type = SHT_INIT_ARRAY;
        else if (!strcmp(sec->name, ".fini_array"))
            sh_type = SHT_FINI_ARRAY;
        uint32_t sh_flags = 0;
        if (sec->alloc) sh_flags |= SHF_ALLOC;
        if (sec->write) sh_flags |= SHF_WRITE;
        if (sec->exec) sh_flags |= SHF_EXECINSTR;
        if (sec->is_tls) sh_flags |= SHF_TLS;
        uint8_t sh[64];
        memset(sh, 0, sizeof(sh));
        w32le_m(sh + 0, sec_name_off[i]);
        w32le_m(sh + 4, sh_type);
        w64le_m(sh + 8, sh_flags);
        w64le_m(sh + 24, sec_off[i]);
        w64le_m(sh + 32, sec->len);
        w64le_m(sh + 48, (uint64_t)(sec->align ? sec->align : 1));
        wbuf(f, sh, 64);
    }
    {
        uint8_t sh[64];
        memset(sh, 0, sizeof(sh));
        w32le_m(sh + 0, symtab_name_off);
        w32le_m(sh + 4, SHT_SYMTAB);
        w64le_m(sh + 24, symtab_off);
        w64le_m(sh + 32, symtab_sz);
        w32le_m(sh + 40, (uint32_t)strtab_shidx);
        w32le_m(sh + 44, (uint32_t)(nlocal + 1));
        w64le_m(sh + 48, 8);
        w64le_m(sh + 56, 24);
        wbuf(f, sh, 64);
    }
    {
        uint8_t sh[64];
        memset(sh, 0, sizeof(sh));
        w32le_m(sh + 0, strtab_name_off);
        w32le_m(sh + 4, SHT_STRTAB);
        w64le_m(sh + 24, strtab_off);
        w64le_m(sh + 32, strtab_len);
        w64le_m(sh + 48, 1);
        wbuf(f, sh, 64);
    }
    for (int r = 0; r < n_rela; r++) {
        uint8_t sh[64];
        memset(sh, 0, sizeof(sh));
        w32le_m(sh + 0, rela_name_off[r]);
        w32le_m(sh + 4, SHT_RELA);
        w64le_m(sh + 8, SHF_INFO_LINK);
        w64le_m(sh + 24, rela_off[r]);
        w64le_m(sh + 32, rela_szs[r]);
        w32le_m(sh + 40, (uint32_t)symtab_shidx);
        w32le_m(sh + 44, (uint32_t)(rela_target[r] + 1));
        w64le_m(sh + 48, 8);
        w64le_m(sh + 56, 24);
        wbuf(f, sh, 64);
    }
    {
        uint8_t sh[64];
        memset(sh, 0, sizeof(sh));
        w32le_m(sh + 0, shstrtab_name_off);
        w32le_m(sh + 4, SHT_STRTAB);
        w64le_m(sh + 24, shstr_off);
        w64le_m(sh + 32, shstr_len);
        w64le_m(sh + 48, 1);
        wbuf(f, sh, 64);
    }

    fclose(f);
    chmod(s->out_path, 0644); // a partial-link object is never executed directly

    free(order);
    free(new_idx);
    free(strtab);
    free(name_off);
    free(shstr);
    free(sec_name_off);
    free(rela_name_off);
    free(symtab_buf);
    for (int r = 0; r < n_rela; r++) free(rela_bufs[r]);
    free(rela_bufs);
    free(rela_szs);
    free(rela_target);
    free(sec_off);
    free(rela_off);
    return 0;
}

// ---------------------------------------------------------------------------
// .eh_frame_hdr / PT_GNU_EH_FRAME: the binary-search table libgcc's unwinder
// (backtrace(), C++ exceptions, pthread_exit's forced unwind) finds through
// dl_iterate_phdr. Built from the merged .eh_frame; if any CIE uses an
// encoding other than pc-relative sdata4 (what GCC and rcc emit on x86-64)
// the table is not generated and the output stays as it was before.
// ---------------------------------------------------------------------------
#define PT_GNU_EH_FRAME 0x6474e550

typedef struct {
    uint64_t pc, fde;
} EhEnt;

static uint64_t eh_uleb(const uint8_t *d, size_t *p) {
    uint64_t v = 0;
    int shift = 0;
    for (;;) {
        uint8_t b = d[(*p)++];
        v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) return v;
        shift += 7;
    }
}

// Walks the merged .eh_frame. Returns the FDE count, or -1 if the section is
// malformed or uses an unsupported pointer encoding. With `ents` non-NULL
// each FDE's absolute start address (valid once relocations are applied) and
// own address are recorded.
static long eh_frame_scan(const LinkSec *eh, EhEnt *ents) {
    typedef struct {
        size_t off;
        uint8_t enc;
    } CieEnc;
    CieEnc *cies = NULL;
    int ncie = 0, capcie = 0;
    long nfde = 0;
    size_t pos = 0;
    while (pos + 4 <= eh->len) {
        uint32_t l = r32le(eh->data + pos);
        if (l == 0) { // a terminator of one input; keep going
            pos += 4;
            continue;
        }
        if (l == 0xffffffffu || pos + 4 + l > eh->len || l < 4) goto bad;
        size_t end = pos + 4 + l;
        uint32_t id = r32le(eh->data + pos + 4);
        if (id == 0) { // CIE
            size_t p = pos + 8;
            uint8_t version = eh->data[p++];
            if (version != 1 && version != 3) goto bad;
            const char *aug = (const char *)eh->data + p;
            size_t alen = strnlen(aug, end - p);
            if (p + alen >= end) goto bad;
            p += alen + 1;
            eh_uleb(eh->data, &p); // code alignment
            eh_uleb(eh->data, &p); // data alignment (sleb, same length rule)
            if (version == 1) p++;
            else
                eh_uleb(eh->data, &p);
            uint8_t enc = 0;
            if (aug[0] == 'z') {
                eh_uleb(eh->data, &p); // augmentation data length
                for (const char *c = aug + 1; *c; c++) {
                    if (*c == 'R') {
                        enc = eh->data[p++];
                    } else if (*c == 'L') {
                        p++;
                    } else if (*c == 'P') {
                        uint8_t penc = eh->data[p++];
                        switch (penc & 7) {
                        case 0:
                        case 4: p += 8; break;
                        case 2: p += 2; break;
                        case 3: p += 4; break;
                        default: goto bad;
                        }
                    } else if (*c != 'S' && *c != 'B') {
                        goto bad;
                    }
                }
            } else if (aug[0]) {
                goto bad;
            }
            if (p > end || enc != 0x1b) goto bad; // pcrel | sdata4 only
            if (ncie == capcie) {
                capcie = capcie ? capcie * 2 : 8;
                cies = xrealloc(cies, (size_t)capcie * sizeof(CieEnc));
            }
            cies[ncie++] = (CieEnc){pos, enc};
        } else { // FDE: id is the distance back from its own id field to the CIE
            size_t cie_off = pos + 4 - id;
            bool found = false;
            for (int i = 0; i < ncie; i++)
                if (cies[i].off == cie_off) found = true;
            if (!found || pos + 16 > end) goto bad;
            if (ents) {
                int32_t rel = (int32_t)r32le(eh->data + pos + 8);
                ents[nfde].pc = eh->addr + pos + 8 + (int64_t)rel;
                ents[nfde].fde = eh->addr + pos;
            }
            nfde++;
        }
        pos = end;
    }
    free(cies);
    return nfde;
bad:
    free(cies);
    return -1;
}

static int eh_ent_cmp(const void *a, const void *b) {
    uint64_t x = ((const EhEnt *)a)->pc, y = ((const EhEnt *)b)->pc;
    return x < y ? -1 : x > y;
}

// Fill the already-sized .eh_frame_hdr once final addresses and relocations exist.
static void eh_hdr_fill(LinkState *s, int eh_idx, int hdr_idx) {
    LinkSec *eh = &s->secs[eh_idx], *hdr = &s->secs[hdr_idx];
    long n = eh_frame_scan(eh, NULL);
    if (n < 0 || hdr->len != 12 + 8 * (size_t)n) return;
    EhEnt *ents = xmalloc((size_t)(n ? n : 1) * sizeof *ents);
    if (eh_frame_scan(eh, ents) != n) {
        free(ents);
        return;
    }
    qsort(ents, (size_t)n, sizeof *ents, eh_ent_cmp);
    uint8_t *d = hdr->data;
    d[0] = 1; // version
    d[1] = 0x1b; // eh_frame_ptr: pcrel sdata4
    d[2] = 0x03; // fde_count: udata4
    d[3] = 0x3b; // table: datarel sdata4
    w32le_m(d + 4, (uint32_t)(int32_t)(eh->addr - (hdr->addr + 4)));
    w32le_m(d + 8, (uint32_t)n);
    for (long i = 0; i < n; i++) {
        w32le_m(d + 12 + 8 * i, (uint32_t)(int32_t)(ents[i].pc - hdr->addr));
        w32le_m(d + 16 + 8 * i, (uint32_t)(int32_t)(ents[i].fde - hdr->addr));
    }
    free(ents);
}

int link_elf(LinkState *s) {
    // -r: partial link, not an executable/shared object -- entirely
    // different output shape (ET_REL, no program headers, no crt/libc),
    // handled by its own writer. Ignores -static/-shared/-pie, matching
    // real ld's own "-r wins" precedence.
    if (s->opt_relocatable) return link_elf_relocatable(s);
    // Static + shared is nonsensical (there's no "statically linked
    // shared object" concept); refuse rather than guess which one wins.
    if (s->opt_static && s->opt_shared) return -1;
#if defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
    // The dynamic-linking section below hardcodes glibc/Linux SONAME
    // conventions (libc.so.6, libgcc_s.so.1, libm.so.6,
    // /lib64/ld-linux-x86-64.so.2) that don't exist under these BSDs'
    // own libc/ld.so naming schemes -- a shared object built here would
    // record DT_NEEDED entries ld.so can never resolve at load time
    // ("can't load library 'libm.so.6'") even though the real system
    // library exists under a different name. Fall back to the external
    // cc/ld for shared objects here too, matching the crt1.o-driven
    // executable fallback just below -- the system's own linker knows
    // its platform's real SONAMEs.
    if (s->opt_shared) return -1;
#endif
    if (resolve_archives(s) != 0) return -1;
    pull_libc_nonshared(s);

    // -Wl, options this function itself must act on (rpath/soname/
    // -z suboptions/--no-undefined/--as-needed/muldefs handling below);
    // -nodefaultlibs/-nostdlib/-r/muldefs were already consulted earlier
    // (main.c's gate, elf_load_object(), link_add_sym()) but are cheap
    // to re-derive here rather than plumbed all the way through.
    LinkOpts lopts;
    link_parse_opts(s->libs, &lopts);

    // Ensure required sections exist.
    link_find_or_create_sec(s, ".text", true, false, true, false, false, 16);
    link_find_or_create_sec(s, ".rodata", true, false, false, false, false, 1);
    link_find_or_create_sec(s, ".data", true, true, false, false, false, 8);
    link_find_or_create_sec(s, ".bss", true, true, false, true, false, 8);

    // Load C runtime startup files when producing a standalone executable
    // (crt1.o's _start -> __libc_start_main chain). A shared object needs
    // none of this: it has no entry point of its own, and DT_INIT_ARRAY
    // (set up below from any .init_array this link produced) is how its
    // constructors run, the same way crt1.o would have wired them for an
    // executable via .init_array too. -nostdlib also skips it: the user
    // is expected to supply their own _start (freestanding/kernel-style
    // code), matching real gcc's "-nostdlib implies -nostartfiles" rule.
    if (!s->opt_static && !s->opt_shared && !lopts.nostdlib) {
        if (load_crt_files(s) != 0) return -1;
    }

    int entry_sym = -1;
    if (!s->opt_shared) {
        entry_sym = link_find_sym(s, "_start");
        if (entry_sym < 0) {
            // No _start: need C runtime.  Fall back to external linker.
            return -1;
        }
    }

    // Synthesize __start_<name>/__stop_<name> boundary symbols for any
    // section whose name is a valid C identifier -- matches real GNU ld's
    // automatic behavior (ld.bfd/ld.gold/lld all do this), used by source
    // like `extern char __start_foo[]; extern char __stop_foo[];`
    // bracketing data placed via `__attribute__((section("foo")))` (e.g.
    // a GC's "const heap" boundary markers, a linker-collected registry
    // array). All objects are already loaded at this point (link_elf()
    // is only reached after every link_load_object() call in rcc_link()
    // returns), so `sec->len` is final -- no later pass grows a
    // user-object-derived section's *file* content further, only the
    // handful of backend-created sections (.dynstr etc.) referenced by
    // name explicitly below, never through this generic name match.
    for (int i = 0; i < s->n_syms; i++) {
        LinkSym *sym = &s->syms[i];
        if (sym->sec >= 0 || !sym->name) continue;
        bool is_start = !strncmp(sym->name, "__start_", 8);
        bool is_stop = !is_start && !strncmp(sym->name, "__stop_", 7);
        if (!is_start && !is_stop) continue;
        const char *secname = sym->name + (is_start ? 8 : 7);
        if (!*secname) continue;
        int target = -1;
        for (int j = 0; j < s->n_secs; j++) {
            if (!strcmp(s->secs[j].name, secname)) {
                target = j;
                break;
            }
        }
        if (target < 0) continue;
        sym->sec = target;
        sym->value = is_start ? 0 : s->secs[target].len;
        sym->resolved = true;
    }
    // Identify unresolved undefined symbols (excluding weak refs).
    int n_dyn = 0;
    int cap_dyn = 0;
    int *dyn_syms = NULL;
    int *dyn_idx = xcalloc((size_t)s->n_syms, sizeof(int));
    for (int i = 0; i < s->n_syms; i++) {
        LinkSym *sym = &s->syms[i];
        if (sym->sec < 0 && sym->bind != 2 && sym->name && sym->name[0]) {
            if (n_dyn == cap_dyn) {
                cap_dyn = cap_dyn ? cap_dyn * 2 : 16;
                {
                    dyn_syms = xrealloc(dyn_syms, (size_t)cap_dyn * sizeof(int));
                }
            }
            dyn_syms[n_dyn] = i;
            dyn_idx[i] = n_dyn + 1; // dynsym index, 1-based (0 is null)
            n_dyn++;
        }
    }

    // -shared: internal calls to a defined global/weak function must also
    // go through the PLT, not be bound directly -- a direct call would
    // hard-wire the call site to this library's own copy and silently
    // defeat symbol interposition (gnutls' GNUTLS_SKIP_GLOBAL_INIT macro:
    // the executable's strong _gnutls_global_init_skip must override the
    // library's weak one; with a direct call the lib's lib_init()
    // constructor called its own copy and initialized anyway, failing
    // tests/global-init-override). GNU ld emits a PLT entry for every
    // global/weak function reference in a shared object by default, so
    // ld.so's global-scope lookup can resolve a stronger definition in
    // the executable or an LD_PRELOAD. Collect such symbols into the
    // dynamic set so apply_dynamic_relocs routes the call through the
    // PLT and .rela.plt names the symbol for ld.so.
    if (s->opt_shared) {
        for (int i = 0; i < s->n_syms; i++) {
            LinkSym *sym = &s->syms[i];
            if (sym->sec < 0 || sym->bind == STB_LOCAL || dyn_idx[i] ||
                !sym->name || !sym->name[0])
                continue;
            if (sym->visibility == STV_HIDDEN || sym->visibility == STV_INTERNAL)
                continue; // not interposable; a direct call is correct
            bool called = false;
            for (int si = 0; si < s->n_secs && !called; si++) {
                LinkSec *sec = &s->secs[si];
                if (!sec->alloc) continue;
                for (int rj = 0; rj < sec->n_relocs; rj++)
                    if (sec->relocs[rj].sym == i &&
                        (sec->relocs[rj].type == RL_PC32_PLT ||
                         sec->relocs[rj].type == RL_ARM64_B26)) {
                        called = true;
                        break;
                    }
            }
            if (!called) continue;
            if (n_dyn == cap_dyn) {
                cap_dyn = cap_dyn ? cap_dyn * 2 : 16;
                dyn_syms = xrealloc(dyn_syms, (size_t)cap_dyn * sizeof(int));
            }
            dyn_syms[n_dyn] = i;
            dyn_idx[i] = n_dyn + 1;
            n_dyn++;
        }
    }

    // A shared object always needs .dynamic/.dynsym/PT_DYNAMIC
    // infrastructure to be a discoverable, loadable shared object at
    // all -- regardless of whether it happens to import anything.
    bool do_dynamic = (n_dyn > 0 && !s->opt_static) || s->opt_shared;
    if (n_dyn > 0 && !do_dynamic) {
        // Unsupported dynamic linking configuration; fall back.
        free(dyn_syms);
        free(dyn_idx);
        return -1;
    }

    // For -shared, also collect every globally-visible symbol *defined*
    // in this link (not just the undefined ones above) to export via
    // .dynsym with a real address -- so other objects, or a dlopen()
    // caller, can actually resolve this library's own functions/data.
    // Exported entries are appended to .dynsym after the imported ones
    // (dynsym index n_dyn+1 .. n_dyn+n_exp); dyn_idx[] intentionally
    // stays untouched by them since dyn_idx marks *imports* specifically
    // (apply_dynamic_relocs uses it to route a reference through the
    // PLT/GOT instead of resolving it directly).
    //
    // -rdynamic (opt_export_dynamic) requests the identical treatment for
    // an ordinary executable: real ld's --export-dynamic/-E adds every
    // global symbol to .dynsym so a later dlopen()'d shared object (e.g.
    // bash's loadable builtins) can dlsym()/resolve back into the main
    // program's own symbols, which a plain executable's .dynsym would
    // otherwise omit (it normally holds only the imports needed to bind
    // against libraries, not the executable's own definitions).
    int n_exp = 0, cap_exp = 0;
    int *exp_syms = NULL;
    if (s->opt_shared || s->opt_export_dynamic) {
        for (int i = 0; i < s->n_syms; i++) {
            LinkSym *sym = &s->syms[i];
            // STV_HIDDEN/STV_INTERNAL (from -fvisibility=hidden or an
            // explicit visibility("hidden") attribute) are never exported
            // into .dynsym — real ld drops them too, so a dlopen()
            // caller (or glib's check-abis.sh) never sees them.
            if (sym->sec >= 0 && sym->bind != STB_LOCAL && sym->name && sym->name[0] &&
                !dyn_idx[i] &&
                sym->visibility != STV_HIDDEN && sym->visibility != STV_INTERNAL) {
                if (n_exp == cap_exp) {
                    cap_exp = cap_exp ? cap_exp * 2 : 16;
                    {
                        exp_syms = xrealloc(exp_syms, (size_t)cap_exp * sizeof(int));
                    }
                }
                exp_syms[n_exp++] = i;
            }
        }
    }

    int interp_sec = -1, dynamic_sec = -1, dynsym_sec = -1, dynstr_sec = -1;
    int hash_sec = -1, plt_sec = -1, gotplt_sec = -1, relaplt_sec = -1, reladyn_sec = -1;
    int versym_sec = -1, verneed_sec = -1, n_verneed_versions = 0;
    int *dyn_kind = NULL;
    int *plt_idx = NULL;
    int *got_map = NULL;
    int *dynstr_off = NULL;
    int n_func_dyn = 0;
    int n_reladyn = 0;
    int n_relative = 0;
    int n_absdyn = 0;
    int soname_off = 0;
    int rpath_off = 0;
    int libc_off = 0;
    int n_needed = 1;
    int needed_offs[16];
    // Filesystem paths of the DT_NEEDED shared objects this link resolves,
    // captured as they are discovered so the undefined-symbol gate below
    // can scan their .dynsym for genuine unresolved references.
    char scan_paths[32][600];
    int n_scan = 0;

    if (do_dynamic) {
        if (!s->opt_shared)
            interp_sec = link_find_or_create_sec(s, ".interp", true, false, false, false, false, 1);
        dynamic_sec = link_find_or_create_sec(s, ".dynamic", true, false, false, false, false, 8);
        dynsym_sec = link_find_or_create_sec(s, ".dynsym", true, false, false, false, false, 8);
        dynstr_sec = link_find_or_create_sec(s, ".dynstr", true, false, false, false, false, 1);
        hash_sec = link_find_or_create_sec(s, ".hash", true, false, false, false, false, 8);
        plt_sec = link_find_or_create_sec(s, ".plt", true, false, true, false, false, 16);
        gotplt_sec = link_find_or_create_sec(s, ".got.plt", true, true, false, false, false, 8);
        relaplt_sec = link_find_or_create_sec(s, ".rela.plt", true, false, false, false, false, 8);
        reladyn_sec = link_find_or_create_sec(s, ".rela.dyn", true, false, false, false, false, 8);
        versym_sec = link_find_or_create_sec(s, ".gnu.version", true, false, false, false, false, 2);
        verneed_sec = link_find_or_create_sec(s, ".gnu.version_r", true, false, false, false, false, 4);

        // Define the global offset table symbol before scanning unresolved symbols.
        int got_sym = link_find_sym(s, "_GLOBAL_OFFSET_TABLE_");
        if (got_sym < 0) {
            got_sym = link_add_sym(s, "_GLOBAL_OFFSET_TABLE_", gotplt_sec, 0, 8,
                                   STB_GLOBAL, STT_NOTYPE, -1);
        } else {
            s->syms[got_sym].sec = gotplt_sec;
            s->syms[got_sym].value = 0;
            s->syms[got_sym].resolved = true;
        }
        // Remove _GLOBAL_OFFSET_TABLE_ from dynamic symbols if present.
        for (int k = 0; k < n_dyn; k++) {
            if (dyn_syms[k] == got_sym) {
                dyn_idx[got_sym] = 0;
                n_dyn--;
                memmove(&dyn_syms[k], &dyn_syms[k + 1], (size_t)(n_dyn - k) * sizeof(int));
                for (int m = k; m < n_dyn; m++)
                    dyn_idx[dyn_syms[m]] = m + 1;
                break;
            }
        }

        // .interp: only executables need to tell the kernel which
        // dynamic linker to invoke on exec(); a shared object is always
        // loaded *by* one (or by dlopen()), never exec()'d directly.
        if (!s->opt_shared) {
            const char *interp = s->arch == ARCH_AARCH64 ? "/lib/ld-linux-aarch64.so.1"
                                                         : "/lib64/ld-linux-x86-64.so.2";
            link_sec_append(s, interp_sec, (const uint8_t *)interp, strlen(interp) + 1, 1);
        }

        // .dynstr: start with a null byte, then needed library names.
        uint8_t nul = 0;
        link_sec_append(s, dynstr_sec, &nul, 1, 1);

        // -nodefaultlibs / -nostdlib: the user takes over responsibility
        // for every library this program needs (freestanding/custom-libc
        // builds) -- don't record a DT_NEEDED promise for libraries never
        // asked for, and don't scan them for "genuine undefined symbol"
        // evidence below (a symbol only libc happens to define would
        // otherwise "resolve" against a library this binary never
        // actually loads).
        bool skip_default_libs = lopts.nodefaultlibs || lopts.nostdlib;
        int libgcc_off = 0, libm_off = 0;
        if (!skip_default_libs) {
            libc_off = (int)link_sec_append(s, dynstr_sec,
                                            (const uint8_t *)"libc.so.6", 10, 1);

            // Add libgcc_s.so.1 for compiler-rt functions (__udivti3, etc.)
            libgcc_off = (int)link_sec_append(s, dynstr_sec,
                                              (const uint8_t *)"libgcc_s.so.1", 14, 1);

            // Add libm.so.6 unconditionally, matching libgcc_s above: RCC's
            // codegen emits a genuine external call for math.h functions
            // (fabs/sqrt/pow/...) rather than inlining them to native FP
            // instructions the way GCC/Clang do for the simple ones -- so a
            // program merely #including <math.h> and calling e.g. fabs()
            // needs a real libm symbol at load time even though an
            // equivalent GCC-compiled binary wouldn't reference libm at all
            // (its fabs() call never survives past codegen). glibc >= 2.34
            // ships libm.so.6 as an empty compatibility stub -- loading it
            // when unused costs nothing beyond one extra DT_NEEDED entry.
            libm_off = (int)link_sec_append(s, dynstr_sec,
                                            (const uint8_t *)"libm.so.6", 10, 1);
        }

        // DT_SONAME: the name other objects' DT_NEEDED entries record
        // when they link against this library -- what the runtime loader
        // actually looks up at their load time, taking precedence over
        // whatever path this file happened to be found at. -Wl,-soname
        // (or -h) sets it explicitly; lacking that flag, fall back to
        // this output file's own basename (e.g. "libfoo.so"), which is
        // what every DT_NEEDED consumer will look for anyway since
        // that's the name they pass to -l.
        if (s->opt_shared) {
            const char *son;
            char basebuf[512];
            if (lopts.have_soname) {
                son = lopts.soname;
            } else {
                const char *base = strrchr(s->out_path, '/');
                base = base ? base + 1 : s->out_path;
                snprintf(basebuf, sizeof(basebuf), "%s", base);
                son = basebuf;
            }
            soname_off = (int)link_sec_append(s, dynstr_sec,
                                              (const uint8_t *)son, strlen(son) + 1, 1);
        }

        // DT_RUNPATH: -Wl,-rpath/--rpath directories (repeatable,
        // colon-joined by link_parse_opts()), searched by ld.so before
        // the standard system dirs when resolving this binary's own
        // DT_NEEDED entries. Modern GNU ld's default ("new dtags")
        // records DT_RUNPATH rather than the older DT_RPATH; do the same
        // here unconditionally rather than tracking
        // --enable-new-dtags/--disable-new-dtags (link_parse_opts()
        // accepts and ignores both).
        if (lopts.have_rpath) {
            rpath_off = (int)link_sec_append(s, dynstr_sec,
                                             (const uint8_t *)lopts.rpath, strlen(lopts.rpath) + 1, 1);
        }

        // Parse -l flags for additional DT_NEEDED entries.  Collect -L
        // search dirs first (order matters: -L dirs are searched before
        // the standard system dirs, same as a real linker) so each -l
        // name can be verified against a real file instead of assumed.

        const char *user_dirs[16];
        int n_user_dirs = 0;
        {
            const char *dp = s->libs;
            while (dp && *dp) {
                while (*dp == ' ') dp++;
                if (!*dp) break;
                if (!strncmp(dp, "-L", 2) && dp[2] && dp[2] != ' ') {
                    dp += 2;
                    const char *dend = dp;
                    while (*dend && *dend != ' ') dend++;
                    if (n_user_dirs < 16) {
                        char *d = xmalloc((size_t)(dend - dp) + 1);
                        memcpy(d, dp, (size_t)(dend - dp));
                        d[dend - dp] = '\0';
                        user_dirs[n_user_dirs++] = d;
                    }
                    dp = dend;
                } else {
                    while (*dp && *dp != ' ') dp++;
                }
            }
        }

        char needed_names[16][64] = {0};
        if (skip_default_libs) {
            n_needed = 0;
        } else {
            n_needed = 3;
            needed_offs[0] = libc_off;
            needed_offs[1] = libgcc_off;
            needed_offs[2] = libm_off;
            snprintf(needed_names[0], sizeof(needed_names[0]), "libc.so.6");
            snprintf(needed_names[1], sizeof(needed_names[1]), "libgcc_s.so.1");
            snprintf(needed_names[2], sizeof(needed_names[2]), "libm.so.6");
        }
        bool lib_lookup_failed = false;
        bool as_needed = false;
        const char *lp = s->libs;
        while (lp && *lp) {
            while (*lp == ' ') lp++;
            if (!*lp) break;
            const char *tok_end = lp;
            while (*tok_end && *tok_end != ' ') tok_end++;
            size_t tok_len = (size_t)(tok_end - lp);
            if (tok_len == 15 && !strncmp(lp, "-Wl,--as-needed", 15)) {
                as_needed = true;
                lp = tok_end;
            } else if (tok_len == 18 && !strncmp(lp, "-Wl,--no-as-needed", 18)) {
                as_needed = false;
                lp = tok_end;
            } else if (!strncmp(lp, "-l", 2) && lp[2] && lp[2] != ' ') {
                lp += 2;
                const char *end = lp;
                while (*end && *end != ' ') end++;
                size_t len = (size_t)(end - lp);
                // Skip libs integrated into libc on modern glibc.
                if (len == 7 && !memcmp(lp, "pthread", 7)) {
                    lp = end;
                    continue;
                }
                if (len > 0 && len < 60 && n_needed < 16) {
                    char soname[64];
                    snprintf(soname, sizeof(soname), "lib%.*s.so", (int)len, lp);
                    // A DT_NEEDED entry is a promise the dynamic loader
                    // will be able to find this file at run time -- verify
                    // it actually exists (checking -L dirs first, then the
                    // standard system dirs) instead of assuming every
                    // -l<name> names some shared library we've never
                    // looked for. An unverified guess here previously
                    // produced executables that "linked" successfully but
                    // failed at startup with a missing-library error the
                    // moment the loader actually went looking for it.
                    char found_path[600];
                    char resolved_soname[64];
                    snprintf(resolved_soname, sizeof(resolved_soname), "%s", soname);
                    bool found = false;
                    for (int di = 0; di < n_user_dirs && !found; di++) {
                        snprintf(found_path, sizeof(found_path), "%s/%s", user_dirs[di], soname);
                        if (is_real_elf_so(found_path)) {
                            found = true;
                        } else {
                            char versioned[600];
                            // A name that does not fit is not found here.
                            if ((size_t)snprintf(versioned, sizeof(versioned), "%s.6", found_path) < sizeof(versioned) &&
                                is_real_elf_so(versioned) &&
                                (size_t)snprintf(resolved_soname, sizeof(resolved_soname), "%s.6", soname) < sizeof(resolved_soname))
                                found = true;
                        }
                    }
                    if (!found && find_shared_lib(soname, found_path, sizeof(found_path), resolved_soname, sizeof(resolved_soname)) == 0)
                        found = true;
                    if (!found) {
                        // No .so anywhere -- but resolve_archives() above
                        // already pulled in a matching .a for this exact
                        // name if one existed in an -L dir, satisfying
                        // whatever symbols it needed to statically. If
                        // that's what happened, this -l flag needs no
                        // DT_NEEDED entry at all (nothing dynamic to load).
                        char aname[64], apath[600];
                        snprintf(aname, sizeof(aname), "lib%.*s.a", (int)len, lp);
                        bool found_a = false;
                        for (int di = 0; di < n_user_dirs && !found_a; di++) {
                            snprintf(apath, sizeof(apath), "%s/%s", user_dirs[di], aname);
                            struct stat ast;
                            if (stat(apath, &ast) == 0) found_a = true;
                        }
                        // glibc >= 2.34 ships libutil/libdl/libpthread/librt as
                        // empty "!<arch>\n" stubs (the code moved into libc), with
                        // no lib<name>.so at all. Nothing to load or record, so a
                        // real ld links them silently; so do we. A non-empty system
                        // archive is NOT accepted: resolve_archives() only reads
                        // -L dirs, so we would drop its code.
                        for (int si = 0; std_lib_dirs[si] && !found_a; si++) {
                            struct stat ast;
                            snprintf(apath, sizeof(apath), "%s/%s", std_lib_dirs[si], aname);
                            if (stat(apath, &ast) == 0 && ast.st_size == 8) found_a = true;
                        }
                        if (found_a) {
                            lp = end;
                            continue;
                        }
                        // Neither a real .so nor a real .a for this name:
                        // we can't back the promise a DT_NEEDED entry
                        // makes. Fall back to the mingw/gcc toolchain,
                        // which does real -L/-l search.
                        lib_lookup_failed = true;
                        break;
                    }
                    // Dedup against the pre-seeded libc/libgcc_s/libm and
                    // any earlier -l: a repeated -l (rcc's own default
                    // libm plus an explicit -lm from a Makefile/configure
                    // LIBS, or -lfoo -lfoo) must not emit two identical
                    // DT_NEEDED entries -- real ld dedups to one, and a
                    // duplicate corrupts configure probes that parse
                    // `objdump -p` NEEDED lines (gnutls' M_LIBRARY_SONAME
                    // check captured "libm.so.6\nlibm.so.6", producing a
                    // broken config.h define).
                    bool seen = false;
                    for (int k = 0; k < n_needed && !seen; k++)
                        if (needed_names[k][0] && !strcmp(needed_names[k], resolved_soname))
                            seen = true;
                    if (seen) {
                        lp = end;
                        continue;
                    }
                    if (as_needed) {
                        // --as-needed: only record a DT_NEEDED promise for
                        // this library if it actually defines one of the
                        // symbols still outstanding at this point in the
                        // link (real ld's own semantics: skip a linked-
                        // but-unreferenced library's dependency entry).
                        // Unscannable -> conservative, keep it.
                        bool any = false;
                        if (n_dyn > 0) {
                            const char **dnames = xmalloc((size_t)n_dyn * sizeof(char *));
                            bool *dfound = xcalloc((size_t)n_dyn, sizeof(bool));
                            for (int k = 0; k < n_dyn; k++) dnames[k] = s->syms[dyn_syms[k]].name;
                            bool scanned = so_mark_defined(found_path, dnames, dfound, n_dyn);
                            if (scanned) {
                                for (int k = 0; k < n_dyn; k++)
                                    if (dfound[k]) {
                                        any = true;
                                        break;
                                    }
                            } else {
                                any = true;
                            }
                            free(dnames);
                            free(dfound);
                        }
                        if (!any) {
                            lp = end;
                            continue;
                        }
                    }
                    if (n_scan < 32) {
                        snprintf(scan_paths[n_scan], sizeof(scan_paths[0]), "%s", found_path);
                        n_scan++;
                    }
                    needed_offs[n_needed] = (int)link_sec_append(s, dynstr_sec,
                                                                 (const uint8_t *)resolved_soname, strlen(resolved_soname) + 1, 1);
                    snprintf(needed_names[n_needed], sizeof(needed_names[0]), "%s", resolved_soname);
                    n_needed++;
                }
                lp = end;
            } else {
                while (*lp && *lp != ' ') lp++;
            }
        }
        for (int di = 0; di < n_user_dirs; di++) free((void *)user_dirs[di]);
        if (lib_lookup_failed) {
            free(dyn_syms);
            free(dyn_idx);
            return -1;
        }

        // A .so given directly as a positional link input (not via
        // -l<name>) -- e.g. `rcc main.c libsqlite3.so -o prog` -- was
        // previously invisible to DT_NEEDED generation entirely: the -l
        // scan above only recognizes "-l"-prefixed tokens. Any function
        // this linker resolved through a PLT slot (any symbol undefined
        // here is always treated as dynamically importable, above) then
        // had no DT_NEEDED entry naming the library that actually
        // defines it, and ld.so aborted at startup with "undefined
        // symbol" the moment it tried to bind the (unfulfillable) PLT
        // relocation -- the link itself "succeeded" with a broken
        // binary instead of either working or falling back. Verify each
        // bare *.so token is really an ELF shared object, read its real
        // DT_SONAME (falling back to its basename, matching every
        // DT_NEEDED consumer's own lookup key when no soname was
        // recorded), and add a DT_NEEDED entry for it -- the exact same
        // entry a real `ld prog.o /path/to/libsqlite3.so` would produce.
        const char *sp = s->libs;
        while (sp && *sp) {
            while (*sp == ' ') sp++;
            if (!*sp) break;
            const char *send = sp;
            while (*send && *send != ' ') send++;
            size_t slen = (size_t)(send - sp);
            if (sp[0] != '-' && slen > 3 && slen < 600 &&
                strncmp(send - 3, ".so", 3) == 0 && n_needed < 16) {
                char spath[600];
                memcpy(spath, sp, slen);
                spath[slen] = '\0';
                if (is_real_elf_so(spath)) {
                    char resolved_soname[64];
                    if (!read_soname(spath, resolved_soname, sizeof(resolved_soname))) {
                        const char *base = strrchr(spath, '/');
                        base = base ? base + 1 : spath;
                        // A cut name would be a DT_NEEDED of another library.
                        if ((size_t)snprintf(resolved_soname, sizeof(resolved_soname), "%s", base) >= sizeof(resolved_soname)) {
                            sp = send;
                            continue;
                        }
                    }
                    bool seen = false;
                    for (int k = 0; k < n_needed && !seen; k++)
                        if (needed_names[k][0] && !strcmp(needed_names[k], resolved_soname))
                            seen = true;
                    if (seen) {
                        sp = send;
                        continue;
                    }
                    if (n_scan < 32) {
                        snprintf(scan_paths[n_scan], sizeof(scan_paths[0]), "%s", spath);
                        n_scan++;
                    }
                    needed_offs[n_needed] = (int)link_sec_append(s, dynstr_sec,
                                                                 (const uint8_t *)resolved_soname, strlen(resolved_soname) + 1, 1);
                    snprintf(needed_names[n_needed], sizeof(needed_names[0]), "%s", resolved_soname);
                    n_needed++;
                }
            }
            sp = send;
        }

        // A non-shared executable must also export its own definitions of
        // symbols the linked shared libraries reference -- GNU ld does
        // this by default, independent of -rdynamic: without it, ld.so's
        // global-scope lookup for a library's PLT slots cannot see the
        // executable's stronger definition, so a library's weak function
        // binds to the library's own copy instead of the executable's
        // (gnutls' GNUTLS_SKIP_GLOBAL_INIT: the test executable's strong
        // _gnutls_global_init_skip must override libgnutls' weak one, or
        // the lib's implicit-init constructor runs anyway).
        if (!s->opt_shared && !s->opt_static) {
            const char *core_names[3] = {"libc.so.6", "libgcc_s.so.1", "libm.so.6"};
            int n_core = skip_default_libs ? 0 : 3;
            char lib_paths[64][600];
            int n_lib_paths = 0;
            for (int c = 0; c < n_core && n_lib_paths < 64; c++) {
                char cpath[600];
                if (find_shared_lib(core_names[c], cpath, sizeof(cpath), NULL, 0) == 0)
                    snprintf(lib_paths[n_lib_paths++], sizeof(lib_paths[0]), "%s", cpath);
            }
            for (int p = 0; p < n_scan && n_lib_paths < 64; p++)
                memcpy(lib_paths[n_lib_paths++], scan_paths[p], sizeof(lib_paths[0])); // both char[600]
            // Build each library's exported-symbol index once (was:
            // so_has_symbol() re-parsed + re-scanned the whole .dynsym
            // per (candidate symbol, library) pair below).
            SoSymSet lib_symsets[64];
            for (int p = 0; p < n_lib_paths; p++)
                so_symset_build(lib_paths[p], &lib_symsets[p]);
            for (int i = 0; i < s->n_syms; i++) {
                LinkSym *sym = &s->syms[i];
                if (sym->sec < 0 || sym->bind == STB_LOCAL || dyn_idx[i] ||
                    !sym->name || !sym->name[0])
                    continue;
                if (sym->visibility == STV_HIDDEN || sym->visibility == STV_INTERNAL)
                    continue;
                bool already = false;
                for (int e = 0; e < n_exp; e++)
                    if (exp_syms[e] == i) {
                        already = true;
                        break;
                    }
                if (already) continue;
                bool referenced = false;
                for (int p = 0; p < n_lib_paths && !referenced; p++)
                    referenced = so_symset_has(&lib_symsets[p], sym->name);
                if (!referenced) continue;
                if (n_exp == cap_exp) {
                    cap_exp = cap_exp ? cap_exp * 2 : 16;
                    exp_syms = xrealloc(exp_syms, (size_t)cap_exp * sizeof(int));
                }
                exp_syms[n_exp++] = i;
            }
            for (int p = 0; p < n_lib_paths; p++)
                so_symset_free(&lib_symsets[p]);
        }

        // Genuine-undefined-symbol gate (dynamic executables only).
        //
        // Every non-weak symbol left undefined at this point was collected
        // above as a dynamic import and routed through a PLT/GOT slot,
        // deferred to the runtime loader -- so a program referencing a
        // function that lives in *no* linked library nonetheless "links"
        // and only dies at exec with "symbol lookup error". That turns an
        // autoconf-style feature probe (which decides a function exists iff
        // the test program links) into a false positive -- e.g. detecting
        // OpenBSD's pledge() on glibc. A real `ld` rejects such a symbol at
        // link time instead.
        //
        // Prove absence rather than assume it: scan the .dynsym of every
        // DT_NEEDED library this link actually resolved (libc / libm /
        // libgcc_s plus each -l and bare-*.so input). A symbol defined by
        // none of the libraries we could *read* is a genuine unresolved
        // reference; hand the whole link to the system compiler (return -1),
        // which does the authoritative crt/-L/-l/static-libgcc search and
        // then either completes the link or emits the real, nonzero-exit
        // "undefined reference" diagnostic. Only libraries we successfully
        // open count as evidence, so an unreadable or unresolved library
        // never fabricates a false error -- that case still defers exactly
        // as before.
        // Shared objects (-shared) are exempt by default: unresolved
        // imports are legal and bound when the .so is loaded into a
        // process -- unless -Wl,--no-undefined / -Wl,-z,defs asked for
        // the stricter, executable-style check anyway.
        if ((!s->opt_shared || lopts.no_undefined) && n_dyn > 0) {
            const char **names = xmalloc((size_t)n_dyn * sizeof(char *));
            bool *found = xcalloc((size_t)n_dyn, sizeof(bool));
            if (names && found) {
                for (int k = 0; k < n_dyn; k++)
                    names[k] = s->syms[dyn_syms[k]].name;
                bool scanned_any = false;
                // The three libraries this linker adds to DT_NEEDED by
                // default (see above, skipped under -nodefaultlibs/
                // -nostdlib); resolve their real paths.
                const char *core[3] = {"libc.so.6", "libgcc_s.so.1", "libm.so.6"};
                int n_core = skip_default_libs ? 0 : 3;
                for (int c = 0; c < n_core; c++) {
                    char cpath[600];
                    if (find_shared_lib(core[c], cpath, sizeof(cpath), NULL, 0) == 0)
                        scanned_any |= so_mark_defined(cpath, names, found, n_dyn);
                }
                for (int p = 0; p < n_scan; p++)
                    scanned_any |= so_mark_defined(scan_paths[p], names, found, n_dyn);
                int missing = -1;
                if (scanned_any) {
                    for (int k = 0; k < n_dyn; k++)
                        if (!found[k]) {
                            missing = k;
                            break;
                        }
                }
                if (missing >= 0) {
                    if (link_verbose)
                        fprintf(stderr,
                                "rcc: LINK_DEBUG undefined reference to '%s': "
                                "provided by no linked library; deferring to system linker\n",
                                names[missing]);
                    free(names);
                    free(found);
                    free(dyn_syms);
                    free(dyn_idx);
                    return -1;
                }
            }
            free(names);
            free(found);
        }

        // .dynsym: null entry first.
        uint8_t zero24[24] = {0};
        link_sec_append(s, dynsym_sec, zero24, 24, 8);
        dynstr_off = xmalloc((size_t)n_dyn * sizeof(int));
        for (int k = 0; k < n_dyn; k++) {
            LinkSym *sym = &s->syms[dyn_syms[k]];
            int off = (int)link_sec_append(s, dynstr_sec, (const uint8_t *)sym->name,
                                           strlen(sym->name) + 1, 1);
            dynstr_off[k] = off;
            uint8_t ent[24];
            w32le_m(ent, (uint32_t)off);
            ent[4] = (uint8_t)(((sym->bind == 2 ? STB_WEAK : STB_GLOBAL) << 4) |
                               (sym->type == 2 ? STT_FUNC : (sym->type == 1 ? STT_OBJECT : STT_NOTYPE)));
            ent[5] = STV_DEFAULT;
            // A defined-but-dynamic entry (a -shared interposable
            // function collected above) must be marked defined (shndx !=
            // SHN_UNDEF) with its real size; st_value is patched after
            // layout, like the exported entries below.
            w16le_m(ent + 6, sym->sec >= 0 ? 1 : SHN_UNDEF);
            w64le_m(ent + 8, 0);
            w64le_m(ent + 16, sym->sec >= 0 ? sym->size : 0);
            link_sec_append(s, dynsym_sec, ent, 24, 8);
        }

        // Exported (locally-defined, globally-visible) symbols: appended
        // after the imports at dynsym index n_dyn+1..n_dyn+n_exp. Real
        // section index doesn't matter for runtime resolution (this
        // linker never emits a section header table at all, matching its
        // existing ET_EXEC output; ld.so/dlsym() only look at st_value +
        // the library's own load bias) -- 1 just needs to be anything
        // other than SHN_UNDEF/SHN_ABS/SHN_COMMON so ld.so treats the
        // symbol as defined here. st_value is only known after layout;
        // patched in place below once addresses are final.
        for (int k = 0; k < n_exp; k++) {
            LinkSym *sym = &s->syms[exp_syms[k]];
            int off = (int)link_sec_append(s, dynstr_sec, (const uint8_t *)sym->name,
                                           strlen(sym->name) + 1, 1);
            uint8_t ent[24];
            w32le_m(ent, (uint32_t)off);
            ent[4] = (uint8_t)(((sym->bind == 2 ? STB_WEAK : STB_GLOBAL) << 4) |
                               (sym->type == 2 ? STT_FUNC : (sym->type == 1 ? STT_OBJECT : STT_NOTYPE)));
            ent[5] = (uint8_t)sym->visibility; // STV_DEFAULT unless hidden/internal (filtered above)
            w16le_m(ent + 6, 1);
            w64le_m(ent + 8, 0); // st_value: patched after layout
            w64le_m(ent + 16, sym->size);
            link_sec_append(s, dynsym_sec, ent, 24, 8);
        }

        // Symbol versioning: pin each imported dynamic symbol to the same
        // default (non-hidden) glibc version a normal ld-linked binary
        // would bind to. Without this, unversioned lookups can silently
        // resolve to an old ABI-incompatible compat symbol (e.g.
        // pthread_cond_init@GLIBC_2.2.5 instead of @GLIBC_2.3.2) --
        // functions succeed individually but disagree on internal layout.
        char **dyn_versions = xcalloc((size_t)(n_dyn > 0 ? n_dyn : 1), sizeof(char *));
        if (n_dyn > 0) {
            const char **names = xmalloc((size_t)n_dyn * sizeof(char *));
            for (int k = 0; k < n_dyn; k++)
                names[k] = s->syms[dyn_syms[k]].name;
            char libc_path[512];
            if (find_shared_lib("libc.so.6", libc_path, sizeof(libc_path), NULL, 0) == 0)
                lookup_lib_symbol_versions(libc_path, names, dyn_versions, n_dyn);
            // Defined-but-dynamic entries (interposable functions in a
            // -shared link) are defined HERE -- they must not pick up a
            // libc version requirement from a same-named libc symbol.
            for (int k = 0; k < n_dyn; k++)
                if (s->syms[dyn_syms[k]].sec >= 0)
                    dyn_versions[k] = NULL;
            free(names);
        }
        // Assign a VERSYM index (>= 2) to each distinct version name seen,
        // in first-seen order, and record them for the Verneed/Vernaux
        // section. dyn_verndx[k] mirrors dyn_versions[k] as an index.
        char *verneed_names[64];
        int *dyn_verndx = xcalloc((size_t)n_dyn, sizeof(int));
        for (int k = 0; k < n_dyn; k++) {
            if (!dyn_versions[k]) continue;
            int found = -1;
            for (int v = 0; v < n_verneed_versions; v++)
                if (strcmp(verneed_names[v], dyn_versions[k]) == 0) {
                    found = v;
                    break;
                }
            if (found < 0 && n_verneed_versions < 64) {
                found = n_verneed_versions++;
                verneed_names[found] = dyn_versions[k];
            }
            dyn_verndx[k] = found >= 0 ? found + 2 : 0;
        }
        if (n_verneed_versions > 0) {
            // .gnu.version: parallel to .dynsym, null entry first.
            uint8_t vs0[2] = {0, 0};
            link_sec_append(s, versym_sec, vs0, 2, 2);
            for (int k = 0; k < n_dyn; k++) {
                uint16_t vidx = dyn_verndx[k] > 0 ? (uint16_t)dyn_verndx[k] : VER_NDX_GLOBAL;
                uint8_t vb[2];
                w16le_m(vb, vidx);
                link_sec_append(s, versym_sec, vb, 2, 2);
            }
            // .gnu.version is indexed 1:1 with .dynsym -- it must cover
            // every entry there, imports AND (for -shared) the appended
            // exports, or a reader walking past the imports' n_dyn count
            // finds garbage past the array's real end (observed as
            // "<corrupt>" version info on exported symbols via
            // objdump/readelf, and ld.so itself either mis-binding or
            // crashing while resolving them). VER_NDX_GLOBAL (1) is the
            // standard "defined here, no specific version" index.
            for (int k = 0; k < n_exp; k++) {
                uint8_t vb[2];
                w16le_m(vb, VER_NDX_GLOBAL);
                link_sec_append(s, versym_sec, vb, 2, 2);
            }
            // .gnu.version_r: one Verneed record for libc.so.6 with one
            // Vernaux entry per distinct required version. vn_file must
            // name whichever linked library actually provides these
            // GLIBC_x.y.z versions (always libc.so.6): libc_off is only
            // ever set when the default libc was pre-seeded above
            // (skipped under -nodefaultlibs/-nostdlib) -- resolve it from
            // the -l scan's own bookkeeping instead when an explicit
            // -lc supplied it, so vn_file doesn't fall back to dynstr
            // offset 0 (the empty string), which glibc's ld.so rejects
            // at load time with "no version information available".
            if (libc_off == 0) {
                for (int k = 0; k < n_needed; k++)
                    if (!strncmp(needed_names[k], "libc.so", 7)) {
                        libc_off = needed_offs[k];
                        break;
                    }
            }
            uint8_t vnbuf[16];
            w16le_m(vnbuf, 1); // vn_version
            w16le_m(vnbuf + 2, (uint16_t)n_verneed_versions); // vn_cnt
            w32le_m(vnbuf + 4, (uint32_t)libc_off); // vn_file
            w32le_m(vnbuf + 8, 16); // vn_aux: first Vernaux right after this record
            w32le_m(vnbuf + 12, 0); // vn_next: only one Verneed record
            link_sec_append(s, verneed_sec, vnbuf, 16, 4);
            for (int v = 0; v < n_verneed_versions; v++) {
                int name_off = (int)link_sec_append(s, dynstr_sec,
                                                    (const uint8_t *)verneed_names[v], strlen(verneed_names[v]) + 1, 1);
                uint8_t vabuf[16];
                w32le_m(vabuf, elf_hash(verneed_names[v])); // vna_hash
                w16le_m(vabuf + 4, 0); // vna_flags
                w16le_m(vabuf + 6, (uint16_t)(v + 2)); // vna_other (VERSYM index)
                w32le_m(vabuf + 8, (uint32_t)name_off); // vna_name
                w32le_m(vabuf + 12, v + 1 < n_verneed_versions ? 16 : 0); // vna_next
                link_sec_append(s, verneed_sec, vabuf, 16, 4);
            }
        }
        for (int k = 0; k < n_dyn; k++) free(dyn_versions[k]);
        free(dyn_versions);
        free(dyn_verndx);

        // .hash: covers both imported (indices 1..n_dyn) and, for
        // -shared, exported (indices n_dyn+1..n_dyn+n_exp) symbols --
        // anything a consumer might look up by name via ld.so/dlsym().
        uint32_t nchain = (uint32_t)(n_dyn + n_exp + 1);
        uint32_t nbucket = 1;
        while (nbucket < nchain) nbucket <<= 1;
        uint32_t *buckets = xcalloc(nbucket, sizeof(uint32_t));
        uint32_t *chain = xcalloc(nchain, sizeof(uint32_t));
        for (int k = 1; k <= n_dyn; k++) {
            const char *name = s->syms[dyn_syms[k - 1]].name;
            uint32_t h = elf_hash(name) % nbucket;
            chain[k] = buckets[h];
            buckets[h] = k;
        }
        for (int k = 0; k < n_exp; k++) {
            uint32_t idx = (uint32_t)(n_dyn + 1 + k);
            const char *name = s->syms[exp_syms[k]].name;
            uint32_t h = elf_hash(name) % nbucket;
            chain[idx] = buckets[h];
            buckets[h] = idx;
        }
        uint8_t htmp[4];
        w32le_m(htmp, nbucket);
        link_sec_append(s, hash_sec, htmp, 4, 4);
        w32le_m(htmp, nchain);
        link_sec_append(s, hash_sec, htmp, 4, 4);
        for (uint32_t i = 0; i < nbucket; i++) {
            w32le_m(htmp, buckets[i]);
            link_sec_append(s, hash_sec, htmp, 4, 4);
        }
        for (uint32_t i = 0; i < nchain; i++) {
            w32le_m(htmp, chain[i]);
            link_sec_append(s, hash_sec, htmp, 4, 4);
        }
        free(buckets);
        free(chain);

        // Determine dynamic symbol use (function vs data) and GOT/PLT needs.
        dyn_kind = xcalloc((size_t)s->n_syms, sizeof(int));
        plt_idx = xmalloc((size_t)s->n_syms * sizeof(int));
        got_map = xmalloc((size_t)s->n_syms * sizeof(int));
        for (int i = 0; i < s->n_syms; i++) {
            plt_idx[i] = -1;
            got_map[i] = -1;
        }
        // Every dynamic symbol gets a GOT slot at index 2 + dynsym_index.
        for (int k = 0; k < n_dyn; k++) {
            got_map[dyn_syms[k]] = 2 + (k + 1);
        }

        for (int i = 0; i < s->n_secs; i++) {
            LinkSec *sec = &s->secs[i];
            for (int j = 0; j < sec->n_relocs; j++) {
                LinkReloc *r = &sec->relocs[j];
                int si = r->sym;
                if (dyn_idx[si]) {
                    if (r->type == RL_PC32 || r->type == RL_PC32_PLT ||
                        r->type == RL_GOTPCREL || r->type == RL_ARM64_B26 ||
                        r->type == RL_ARM64_GOT_PG) {
                        // Only actual functions get PLT entries.
                        if (s->syms[si].type == STT_FUNC || r->type == RL_PC32_PLT ||
                            r->type == RL_ARM64_B26)
                            dyn_kind[si] = 1; // function reference
                    } else if (r->type == RL_ABS64 || r->type == RL_ABS32 ||
                               r->type == RL_ABS32U) {
                        // A symbol commonly has BOTH kinds of reference --
                        // e.g. a libc function called directly somewhere
                        // (PC32/PLT) and ALSO stored in a function-pointer
                        // table elsewhere (ABS64/32/32U), as sqlite3's VFS
                        // method tables do throughout. Since these two
                        // loops run over every relocation in link order
                        // with no guaranteed ordering between a symbol's
                        // call sites and its address-taken sites, an
                        // ABS64/32/32U hit seen *after* a PC32/PLT hit
                        // must not downgrade dyn_kind back to "data
                        // reference" -- that silently drops the PLT slot
                        // apply_dynamic_relocs() requires for the call
                        // site, which then fails link_elf() outright
                        // (return -1, forcing a GCC fallback that doesn't
                        // even reach this problem). The reverse direction
                        // needs no such guard: the PC32/PLT branch above
                        // always sets dyn_kind[si]=1 unconditionally, so a
                        // function reference seen after a data reference
                        // still correctly wins.
                        if (dyn_kind[si] != 1) dyn_kind[si] = 2; // data reference
                    }
                } else if ((r->type == RL_GOTPCREL || r->type == RL_ARM64_GOT_PG) &&
                           got_map[si] < 0) {
                    // Defined or weak symbol referenced through GOT.
                    got_map[si] = 3 + n_dyn; // placeholder; counted below
                }
            }
        }

        // Count additional GOT slots for non-dynamic GOTPCREL targets.
        int n_extra_got = 0;
        for (int i = 0; i < s->n_secs; i++) {
            LinkSec *sec = &s->secs[i];
            for (int j = 0; j < sec->n_relocs; j++) {
                LinkReloc *r = &sec->relocs[j];
                int si = r->sym;
                if (!dyn_idx[si] && (r->type == RL_GOTPCREL || r->type == RL_ARM64_GOT_PG) &&
                    got_map[si] == 3 + n_dyn) {
                    got_map[si] = 3 + n_dyn + n_extra_got;
                    n_extra_got++;
                }
            }
        }

        // Assign PLT indices to function-like dynamic symbols.
        for (int k = 0; k < n_dyn; k++) {
            int si = dyn_syms[k];
            if (dyn_kind[si] == 1 ||
                (dyn_kind[si] == 0 && s->syms[si].type == STT_FUNC)) {
                plt_idx[si] = n_func_dyn++;
            }
        }
        // ABS64/32/32U relocations against an *imported* (dynamic)
        // symbol -- e.g. `void (*fp)(void) = close;`, a function
        // pointer variable statically initialized from an external
        // symbol -- can't be resolved at link time either: emit a real
        // R_X86_64_64/R_AARCH64_ABS64 .rela.dyn entry naming the symbol,
        // which ld.so resolves and writes at load time (apply_dynamic_
        // relocs() above already left just the addend in place for
        // these). Unlike n_relative/n_extra_got below, this isn't
        // -shared-specific: a dynamically-linked *executable* doing the
        // same thing hits the identical "address not known until load
        // time" problem.
        // Non-allocated sections (.debug_info/.debug_line/.debug_aranges
        // when compiling with -g) carry their own DWARF-internal
        // relocations (against symbol 0, describing offsets *within the
        // debug data itself*, unrelated to the runtime image) -- these
        // must never contribute a .rela.dyn entry: ld.so only ever
        // applies .rela.dyn against the PT_LOAD-mapped image, and a
        // debug section's tiny, non-image offset (e.g. 0x10, sec->addr=0)
        // collides with real, low addresses inside .text (also based at
        // 0 for -shared), corrupting the dynamic linker's own relocation
        // walk at dlopen() time -- a real SIGSEGV inside glibc's
        // elf_machine_rela, not anything in the loaded module's own code.
        // Found via chibi-scheme's `-g3` shared-library build (every
        // lib/*.so): dlopen() crashed unconditionally, deep inside
        // ld.so's own relocation processing.
        for (int i = 0; i < s->n_secs; i++) {
            LinkSec *sec = &s->secs[i];
            if (!sec->alloc) continue;
            for (int j = 0; j < sec->n_relocs; j++) {
                LinkReloc *r = &sec->relocs[j];
                if (dyn_idx[r->sym] &&
                    (r->type == RL_ABS64 || r->type == RL_ABS32 || r->type == RL_ABS32U))
                    n_absdyn++;
            }
        }
        // -shared additionally needs one R_*_RELATIVE .rela.dyn entry per
        // ABS64/32/32U relocation against a *locally* defined symbol:
        // codegen bakes in a link-time address assuming base 0 (this
        // link uses base=0 for -shared, see below), but the real runtime
        // address is base 0 + whatever load bias ld.so/dlopen() picks --
        // ld.so applies that bias for us at load time via this reloc,
        // exactly the way it does for PIE executables. PC-relative/
        // GOT-relative code references need no such fixup: they're
        // position-independent by construction.
        if (s->opt_shared) {
            for (int i = 0; i < s->n_secs; i++) {
                LinkSec *sec = &s->secs[i];
                if (!sec->alloc) continue;
                for (int j = 0; j < sec->n_relocs; j++) {
                    LinkReloc *r = &sec->relocs[j];
                    if (!dyn_idx[r->sym] &&
                        (r->type == RL_ABS64 || r->type == RL_ABS32 || r->type == RL_ABS32U))
                        n_relative++;
                }
            }
        }
        // Extra GOT slots (n_extra_got, above) hold a base-0 absolute
        // address for a locally-resolved GOT-relative reference too --
        // same fixup requirement as n_relative, just via a different
        // write path (got->data directly, not sec->relocs[]).
        n_reladyn = n_dyn - n_func_dyn + n_relative + n_absdyn + (s->opt_shared ? n_extra_got : 0);

        // Allocate .got.plt, .plt, .rela.plt, .rela.dyn.
        int total_got_slots = 3 + n_dyn + n_extra_got;
        size_t got_size = (size_t)total_got_slots * 8;
        uint8_t *got_init = xcalloc(got_size, 1);
        link_sec_append(s, gotplt_sec, got_init, got_size, 8);
        free(got_init);

        size_t plt_size = 16 + (size_t)n_func_dyn * 16;
        uint8_t *plt_init = xcalloc(plt_size, 1);
        link_sec_append(s, plt_sec, plt_init, plt_size, 16);
        free(plt_init);

        if (n_func_dyn > 0) {
            size_t relaplt_size = (size_t)n_func_dyn * 24;
            uint8_t *relaplt_init = xcalloc(relaplt_size, 1);
            link_sec_append(s, relaplt_sec, relaplt_init, relaplt_size, 8);
            free(relaplt_init);
        }
        if (n_reladyn > 0) {
            size_t reladyn_size = (size_t)n_reladyn * 24;
            uint8_t *reladyn_init = xcalloc(reladyn_size, 1);
            link_sec_append(s, reladyn_sec, reladyn_init, reladyn_size, 8);
            free(reladyn_init);
        }

        // Pre-allocate .dynamic entries so layout reserves the correct size.
        int n_dynent = 5 + (n_reladyn > 0 ? 3 : 0) + (n_func_dyn > 0 ? 3 : 0) + n_needed + 3 + 4 + 3 + (s->opt_shared ? 1 : 0) + (lopts.have_rpath ? 1 : 0);
        uint8_t *dyn_placeholder = xcalloc((size_t)n_dynent * 16, 1);
        link_sec_append(s, dynamic_sec, dyn_placeholder, (size_t)n_dynent * 16, 8);
        free(dyn_placeholder);
    }

    // Layout.  Use page-aligned region boundaries so each PT_LOAD segment
    // starts at a valid file offset / virtual address pair.
    // -shared uses base 0: a real shared object's own p_vaddr values are
    // offsets from whatever load address ld.so/dlopen() actually picks
    // (there is no fixed "preferred" address the way an ET_EXEC has),
    // and R_*_RELATIVE relocs (see n_relative above) are computed
    // assuming exactly this base -- ld.so adds its real load bias to
    // them at load time.
    uint64_t base = 0x400000ULL;
    if (s->opt_shared) base = 0;
    else if (s->opt_pie)
        base = 0x10000ULL;
    // Fix BSS section length from symbol sizes.
    {
        int bss_sec = link_find_or_create_sec(s, ".bss", true, true, false, true, false, 8);
        uint64_t max_bss = 0;
        for (int i = 0; i < s->n_syms; i++) {
            LinkSym *sym = &s->syms[i];
            if (sym->sec == bss_sec) {
                uint64_t end = sym->value + sym->size;
                if (end > max_bss) max_bss = end;
                if (link_verbose && strstr(sym->name, "glbflags"))
                    fprintf(stderr, "DBG bss sym %s sec=%d value=%llu size=%llu\n", sym->name, sym->sec,
                            (unsigned long long)sym->value, (unsigned long long)sym->size);
            }
        }
        if (link_verbose)
            fprintf(stderr, "DBG bss_sec=%d len=%zu max_bss=%llu\n", bss_sec, s->secs[bss_sec].len,
                    (unsigned long long)max_bss);
        if (max_bss > s->secs[bss_sec].len)
            s->secs[bss_sec].len = (size_t)max_bss;
    }

    // .eh_frame_hdr: size it now (layout), fill it after relocations.
    int ehframe_sec = -1, ehhdr_sec = -1;
    for (int i = 0; i < s->n_secs; i++)
        if (!strcmp(s->secs[i].name, ".eh_frame") && s->secs[i].alloc && s->secs[i].len)
            ehframe_sec = i;
    if (ehframe_sec >= 0) {
        long nfde = eh_frame_scan(&s->secs[ehframe_sec], NULL);
        if (nfde > 0) {
            size_t sz = 12 + 8 * (size_t)nfde;
            uint8_t *zero = xcalloc(sz, 1);
            ehhdr_sec = link_find_or_create_sec(s, ".eh_frame_hdr", true, false, false, false, false, 4);
            link_sec_append(s, ehhdr_sec, zero, sz, 4);
            free(zero);
        }
    }

    if (link_layout(s, base, 0x1000) != 0) {
        free(dyn_syms);
        free(dyn_idx);
        free(dyn_kind);
        free(plt_idx);
        free(got_map);
        free(dynstr_off);
        return -1;
    }


    // Compute page-aligned header size for address shifting.
    {
        int phnum = 3;
        if (ehhdr_sec >= 0) phnum++; // PT_GNU_EH_FRAME
        if (do_dynamic) {
            phnum += 1; // PT_DYNAMIC
            if (!s->opt_shared) phnum += 1; // PT_INTERP
        }
        for (int i = 0; i < s->n_secs; i++)
            if (s->secs[i].is_tls) {
                phnum++;
                break;
            }
        uint64_t file_off = align_up(64 + (uint64_t)phnum * 56, 0x1000);
        // Shift vaddrs and fileoffs by page-aligned amount.
        for (int i = 0; i < s->n_secs; i++) {
            LinkSec *sec = &s->secs[i];
            if (!sec->alloc) continue;
            sec->addr += file_off;
            if (!sec->is_bss) sec->fileoff += file_off;
        }
    }

    if (do_dynamic) {
        uint64_t got_addr = s->secs[gotplt_sec].addr;
        uint64_t plt_addr = s->secs[plt_sec].addr;
        LinkSec *got = &s->secs[gotplt_sec];
        LinkSec *plt = &s->secs[plt_sec];
        LinkSec *relaplt = &s->secs[relaplt_sec];
        LinkSec *reladyn = &s->secs[reladyn_sec];

        // GOT initial contents.
        w64le_m(got->data + 0, s->secs[dynamic_sec].addr);
        w64le_m(got->data + 8, 0);
        w64le_m(got->data + 16, 0);
        // Dynamic symbol slots: leave zero for the dynamic linker.
        // Extra GOT slots for defined/weak symbols.
        for (int i = 0; i < s->n_syms; i++) {
            int slot = got_map[i];
            if (slot < 0) continue;
            if (dyn_idx[i]) continue; // resolved by dynamic linker
            uint64_t addr = symbol_address(s, i);
            w64le_m(got->data + (size_t)slot * 8, addr);
        }

        // Patch each exported symbol's dynsym entry with its real,
        // final address (st_value at byte offset 8 within its 24-byte
        // nlist entry, appended at dynsym index n_dyn+1..n_dyn+n_exp
        // when .dynsym was built, before layout knew any addresses).
        LinkSec *dynsym = &s->secs[dynsym_sec];
        for (int k = 0; k < n_exp; k++) {
            uint8_t *ent = dynsym->data + (size_t)(1 + n_dyn + k) * 24;
            w64le_m(ent + 8, symbol_address(s, exp_syms[k]));
        }
        // Defined-but-dynamic entries (interposable functions in a -shared
        // link, dynsym indices 1..n_dyn where the symbol is defined): same
        // real-address patch.
        for (int k = 0; k < n_dyn; k++) {
            if (s->syms[dyn_syms[k]].sec < 0) continue;
            uint8_t *ent = dynsym->data + (size_t)(1 + k) * 24;
            w64le_m(ent + 8, symbol_address(s, dyn_syms[k]));
        }

        // PLT entries.
        if (s->arch == ARCH_AARCH64) {
            // PLT0 (functionally dead: DF_BIND_NOW means ld.so resolves all
            // GOT.PLT slots eagerly before _start runs, so this is never
            // actually executed -- but keep a plausible skeleton).
            //   stp x16, x30, [sp, #-16]!
            //   adrp x16, GOT+16
            //   ldr x17, [x16, #:lo12:GOT+16]
            //   br x17
            w32le_m(plt->data + 0, 0xa9bf7bf0u);
            uint64_t got2_addr = got_addr + 16;
            uint64_t plt0_pc = plt_addr;
            int64_t d0 = (int64_t)(got2_addr - (plt0_pc & ~(uint64_t)0xfff));
            int64_t imm0 = d0 >> 12;
            w32le_m(plt->data + 4, 0x90000010u | ((uint32_t)(imm0 & 3) << 29) | ((uint32_t)((imm0 >> 2) & 0x7ffff) << 5));
            w32le_m(plt->data + 8, 0xf9400211u | (((uint32_t)(got2_addr & 0xfff) >> 3) << 10));
            w32le_m(plt->data + 12, 0xd61f0220u);
        } else {
            // PLT0: push GOTPLT+8(%rip); jmp *GOTPLT+16(%rip); nop
            int32_t disp_push = (int32_t)((got_addr + 8) - (plt_addr + 6));
            int32_t disp_jmp0 = (int32_t)((got_addr + 16) - (plt_addr + 12));
            plt->data[0] = 0xff;
            plt->data[1] = 0x35;
            w32le_m(plt->data + 2, (uint32_t)disp_push);
            plt->data[6] = 0xff;
            plt->data[7] = 0x25;
            w32le_m(plt->data + 8, (uint32_t)disp_jmp0);
            plt->data[12] = 0x0f;
            plt->data[13] = 0x1f;
            plt->data[14] = 0x40;
            plt->data[15] = 0x00;
        }

        int relaplt_pos = 0;
        int reladyn_pos = 0;
        for (int k = 0; k < n_dyn; k++) {
            int si = dyn_syms[k];
            int dynsym_index = k + 1;
            int got_slot = got_map[si];
            uint64_t slot_addr = got_addr + (uint64_t)got_slot * 8;
            if (plt_idx[si] >= 0) {
                int fidx = plt_idx[si];
                uint64_t entry_addr = plt_addr + 16 + (uint64_t)fidx * 16;
                uint8_t *p = plt->data + 16 + (size_t)fidx * 16;
                if (s->arch == ARCH_AARCH64) {
                    // adrp x16, GOT[slot]; ldr x17, [x16, #lo12]; add x16, x16, #lo12; br x17
                    int64_t d = (int64_t)(slot_addr - (entry_addr & ~(uint64_t)0xfff));
                    int64_t imm = d >> 12;
                    w32le_m(p + 0, 0x90000010u | ((uint32_t)(imm & 3) << 29) | ((uint32_t)((imm >> 2) & 0x7ffff) << 5));
                    uint32_t lo12 = (uint32_t)(slot_addr & 0xfff);
                    w32le_m(p + 4, 0xf9400211u | ((lo12 >> 3) << 10));
                    w32le_m(p + 8, 0x91000210u | (lo12 << 10));
                    w32le_m(p + 12, 0xd61f0220u);
                } else {
                    int32_t disp_got = (int32_t)(slot_addr - (entry_addr + 6));
                    int32_t disp_plt0 = (int32_t)(plt_addr - (entry_addr + 11));
                    p[0] = 0xff;
                    p[1] = 0x25;
                    w32le_m(p + 2, (uint32_t)disp_got);
                    p[6] = 0x68;
                    w32le_m(p + 7, (uint32_t)fidx);
                    p[11] = 0xe9;
                    w32le_m(p + 12, (uint32_t)disp_plt0);
                }

                uint8_t *rp = relaplt->data + (size_t)relaplt_pos * 24;
                w64le_m(rp, slot_addr);
                uint32_t jump_slot = s->arch == ARCH_AARCH64 ? R_AARCH64_JUMP_SLOT : R_X86_64_JUMP_SLOT;
                w64le_m(rp + 8, ((uint64_t)dynsym_index << 32) | jump_slot);
                w64le_m(rp + 16, 0);
                relaplt_pos++;
            } else {
                // GLOB_DAT relocation for data-like dynamic symbols.
                uint8_t *rp = reladyn->data + (size_t)reladyn_pos * 24;
                w64le_m(rp, slot_addr);
                uint32_t glob_dat = s->arch == ARCH_AARCH64 ? R_AARCH64_GLOB_DAT : R_X86_64_GLOB_DAT;
                w64le_m(rp + 8, ((uint64_t)dynsym_index << 32) | glob_dat);
                w64le_m(rp + 16, 0);
                reladyn_pos++;
            }
        }

        // Apply relocations using PLT/GOT.
        if (apply_dynamic_relocs(s, dyn_idx, plt_idx, got_map, got_addr, plt_addr) != 0) {
            free(dyn_syms);
            free(dyn_idx);
            free(dyn_kind);
            free(plt_idx);
            free(got_map);
            free(dynstr_off);
            return -1;
        }

        // R_X86_64_64/R_AARCH64_ABS64 entries for ABS64/32/32U relocs
        // against *imported* symbols (n_absdyn, counted above) -- not
        // -shared-specific, applies to any do_dynamic link. Unlike
        // RELATIVE entries this carries a real symbol index: ld.so
        // resolves the named symbol and adds it to r_addend itself.
        {
            uint32_t abs_type = s->arch == ARCH_AARCH64 ? R_AARCH64_ABS64 : R_X86_64_64;
            for (int i = 0; i < s->n_secs; i++) {
                LinkSec *sec = &s->secs[i];
                if (!sec->alloc) continue;
                for (int j = 0; j < sec->n_relocs; j++) {
                    LinkReloc *r = &sec->relocs[j];
                    if (!dyn_idx[r->sym] ||
                        (r->type != RL_ABS64 && r->type != RL_ABS32 && r->type != RL_ABS32U))
                        continue;
                    uint8_t *rp = reladyn->data + (size_t)reladyn_pos * 24;
                    w64le_m(rp, sec->addr + r->offset);
                    w64le_m(rp + 8, ((uint64_t)dyn_idx[r->sym] << 32) | abs_type);
                    w64le_m(rp + 16, (uint64_t)r->addend);
                    reladyn_pos++;
                }
            }
        }

        // R_*_RELATIVE entries for -shared: one per ABS64/32/32U reloc
        // against a locally-defined symbol (n_relative, counted above).
        // apply_dynamic_relocs() already wrote the base-0 link-time value
        // into the data at r->offset (symbol_address() returns an
        // offset from base=0 for -shared, see above) -- read it back as
        // the addend ld.so will add its real load bias to at load time.
        if (s->opt_shared) {
            uint32_t relative = s->arch == ARCH_AARCH64 ? R_AARCH64_RELATIVE : R_X86_64_RELATIVE;
            for (int i = 0; i < s->n_secs; i++) {
                LinkSec *sec = &s->secs[i];
                if (!sec->alloc) continue;
                for (int j = 0; j < sec->n_relocs; j++) {
                    LinkReloc *r = &sec->relocs[j];
                    if (dyn_idx[r->sym] ||
                        (r->type != RL_ABS64 && r->type != RL_ABS32 && r->type != RL_ABS32U))
                        continue;
                    uint8_t *p = sec->data + r->offset;
                    uint64_t addend = r->type == RL_ABS64 ? r64le(p)
                        : r->type == RL_ABS32             ? (uint64_t)(int64_t)(int32_t)r32le(p)
                                                          : (uint64_t)r32le(p);
                    uint8_t *rp = reladyn->data + (size_t)reladyn_pos * 24;
                    w64le_m(rp, sec->addr + r->offset);
                    w64le_m(rp + 8, relative);
                    w64le_m(rp + 16, addend);
                    reladyn_pos++;
                }
            }

            // Same fixup for the "extra" GOT slots filled above for
            // locally-resolved GOT-relative references (e.g. a global
            // variable accessed via GOT-indirect load, standard -fPIC
            // codegen even for symbols defined in this same object):
            // each slot holds symbol_address()'s base-0 value, which
            // ld.so must still bias by the real load address, or code
            // dereferencing the GOT slot's *content* (not the slot
            // itself) follows a pointer into whatever used to be mapped
            // at that offset in the pre-ASLR address space.
            for (int i = 0; i < s->n_syms; i++) {
                int slot = got_map[i];
                if (slot < 0 || dyn_idx[i]) continue;
                if (slot < 3 + n_dyn) continue; // reserved/dynamic slots
                uint8_t *rp = reladyn->data + (size_t)reladyn_pos * 24;
                w64le_m(rp, got_addr + (uint64_t)slot * 8);
                w64le_m(rp + 8, relative);
                w64le_m(rp + 16, symbol_address(s, i));
                reladyn_pos++;
            }
        }

        // Build .dynamic section after layout so addresses are known.
        // The .dynamic section was pre-allocated before layout; patch it now.
        size_t dpos = 0;
        LinkSec *dyn = &s->secs[dynamic_sec];
        auto_dyn_ent(dyn, &dpos, DT_HASH, s->secs[hash_sec].addr);
        auto_dyn_ent(dyn, &dpos, DT_STRTAB, s->secs[dynstr_sec].addr);
        auto_dyn_ent(dyn, &dpos, DT_SYMTAB, s->secs[dynsym_sec].addr);
        auto_dyn_ent(dyn, &dpos, DT_STRSZ, s->secs[dynstr_sec].len);
        auto_dyn_ent(dyn, &dpos, DT_SYMENT, 24);
        if (s->opt_shared)
            auto_dyn_ent(dyn, &dpos, DT_SONAME, (uint64_t)soname_off);
        if (lopts.have_rpath)
            auto_dyn_ent(dyn, &dpos, DT_RUNPATH, (uint64_t)rpath_off);
        if (n_reladyn > 0) {
            auto_dyn_ent(dyn, &dpos, DT_RELA, s->secs[reladyn_sec].addr);
            auto_dyn_ent(dyn, &dpos, DT_RELASZ, (uint64_t)n_reladyn * 24);
            auto_dyn_ent(dyn, &dpos, DT_RELAENT, 24);
        }
        if (n_func_dyn > 0) {
            auto_dyn_ent(dyn, &dpos, DT_JMPREL, s->secs[relaplt_sec].addr);
            auto_dyn_ent(dyn, &dpos, DT_PLTRELSZ, (uint64_t)n_func_dyn * 24);
            auto_dyn_ent(dyn, &dpos, DT_PLTREL, DT_RELA);
        }
        // Emit DT_INIT_ARRAY / DT_FINI_ARRAY if sections exist.
        for (int i = 0; i < s->n_secs; i++) {
            LinkSec *sec = &s->secs[i];
            if (!sec->alloc || sec->len == 0) continue;
            if (strcmp(sec->name, ".init_array") == 0) {
                auto_dyn_ent(dyn, &dpos, DT_INIT_ARRAY, sec->addr);
                auto_dyn_ent(dyn, &dpos, DT_INIT_ARRAYSZ, sec->len);
            }
            if (strcmp(sec->name, ".fini_array") == 0) {
                auto_dyn_ent(dyn, &dpos, DT_FINI_ARRAY, sec->addr);
                auto_dyn_ent(dyn, &dpos, DT_FINI_ARRAYSZ, sec->len);
            }
        }
        for (int k = 0; k < n_needed; k++)
            auto_dyn_ent(dyn, &dpos, DT_NEEDED, (uint64_t)needed_offs[k]);
        if (n_verneed_versions > 0) {
            auto_dyn_ent(dyn, &dpos, DT_VERSYM, s->secs[versym_sec].addr);
            auto_dyn_ent(dyn, &dpos, DT_VERNEED, s->secs[verneed_sec].addr);
            auto_dyn_ent(dyn, &dpos, DT_VERNEEDNUM, 1);
        }
        // -Wl,-z,origin: DF_ORIGIN/DF_1_ORIGIN tell ld.so this object's
        // DT_NEEDED/DT_RUNPATH may contain a literal "$ORIGIN" token to
        // expand -- most useful paired with an $ORIGIN-relative rpath.
        auto_dyn_ent(dyn, &dpos, DT_FLAGS, DF_BIND_NOW | (lopts.z_origin ? DF_ORIGIN : 0));
        auto_dyn_ent(dyn, &dpos, DT_FLAGS_1, DF_1_NOW | (lopts.z_origin ? DF_1_ORIGIN : 0));
        auto_dyn_ent(dyn, &dpos, DT_NULL, 0);
    } else {
        // Static link: apply relocations normally.
        link_apply_relocs(s, 0);
    }

    if (ehhdr_sec >= 0) eh_hdr_fill(s, ehframe_sec, ehhdr_sec);

    // Build program headers.
    uint64_t text_off = 0, text_addr = 0, text_filesz = 0, text_memsz = 0;
    uint64_t rodata_off = 0, rodata_addr = 0, rodata_filesz = 0, rodata_memsz = 0;
    uint64_t data_off = 0, data_addr = 0, data_filesz = 0, data_memsz = 0;
    bool have_text = false, have_rodata = false, have_data = false;
    for (int i = 0; i < s->n_secs; i++) {
        LinkSec *sec = &s->secs[i];
        if (!sec->alloc) continue;
        // .tbss occupies no bytes in any PT_LOAD segment: its storage only
        // exists per-thread via PT_TLS's memsz. .tdata, however, is real
        // file-backed data that physically lives inside the RW LOAD
        // segment (PT_TLS just points at the same bytes as a template),
        // so it must be counted here or ld.so's static TLS copy reads
        // demand-zeroed (unmapped-from-file) memory instead of the image.
        if (sec->is_tls && sec->is_bss) continue;
        if (sec->exec) {
            if (!have_text) {
                have_text = true;
                text_off = 0;
                text_addr = base;
            }
            text_filesz = sec->fileoff + sec->len - text_off;
            text_memsz = text_filesz;
        } else if (!sec->write) {
            if (!have_rodata) {
                have_rodata = true;
                rodata_off = sec->fileoff;
                rodata_addr = sec->addr;
            }
            rodata_filesz = sec->fileoff + sec->len - rodata_off;
            rodata_memsz = rodata_filesz;
        } else {
            if (!have_data) {
                have_data = true;
                data_off = sec->fileoff;
                data_addr = sec->addr;
            }
            if (sec->is_bss) {
                if (sec->len > 0) {
                    uint64_t bss_end = sec->addr + sec->len;
                    if (bss_end - data_addr > data_memsz)
                        data_memsz = bss_end - data_addr;
                }
            } else {
                uint64_t end = sec->fileoff + sec->len - data_off;
                if (end > data_filesz) data_filesz = end;
                if (end > data_memsz) data_memsz = end;
            }
        }
    }

    uint64_t phnum = 0;
    if (text_filesz) phnum++;
    if (rodata_filesz) phnum++;
    if (data_filesz || data_memsz) phnum++;
    if (do_dynamic) {
        phnum += 1; // PT_DYNAMIC
        if (!s->opt_shared) phnum += 1; // PT_INTERP
    }
    phnum++; // PT_GNU_STACK
    if (ehhdr_sec >= 0) phnum++; // PT_GNU_EH_FRAME
    {
        bool htls = false;
        for (int i = 0; i < s->n_secs; i++)
            if (s->secs[i].alloc && s->secs[i].is_tls) htls = true;
        if (htls) phnum++;
    }

    uint64_t ehdr_size = 64;
    uint64_t phdr_size = phnum * 56;
    uint64_t file_off = align_up(ehdr_size + phdr_size, 0x1000);

    // Section fileoffs and vaddrs already shifted above.
    // First LOAD covers offset 0 with text_off=0, text_addr=base.

    // A shared object has no entry point of its own (dlopen()/DT_NEEDED
    // never jump into it directly -- only DT_INIT_ARRAY constructors run,
    // driven by ld.so, not e_entry); leave it 0, matching what a real
    // `ld -shared` output's ELF header carries.
    uint64_t entry_addr = s->opt_shared ? 0 : base;
    if (entry_sym >= 0) {
        entry_addr = s->secs[s->syms[entry_sym].sec].addr + s->syms[entry_sym].value;
    }

    // Build a real ELF section header table (SHT) + .shstrtab so the
    // output is consumable by BFD-based tools -- readelf, objdump, and
    // critically GNU ld itself when this file is later used as a link
    // input (e.g. `gcc prog.c this.so`). This linker's own consumer
    // (ld.so/dlopen) never needed one -- it walks PT_LOAD/PT_DYNAMIC
    // exclusively -- so it was omitted entirely until now; BFD's ELF
    // backend unconditionally rejects any object with e_shoff==0/
    // e_shnum==0 as unrecognized ("file in wrong format"), even though
    // the kernel/ld.so loader has no such requirement. Merged .debug*
    // sections get a header and are written after the last loaded
    // section (never inside a PT_LOAD); other non-alloc'd sections (a
    // stray .comment/.note from a system crt*.o) are deliberately left
    // out: this linker's own layout pass never assigns them a real
    // fileoff/addr, so describing one here would be describing bytes
    // that were never actually written.
    int n_shdr_secs = 0;
    for (int i = 0; i < s->n_secs; i++)
        if (sec_wants_shdr(&s->secs[i], n_verneed_versions)) n_shdr_secs++;
    // A link that carries DWARF also gets a .symtab/.strtab (what `ld`
    // always emits): without them nm/addr2line/debuggers can't map the
    // DWARF addresses back to ELF symbols. Links with no debug sections
    // keep their previous, symbol-table-free layout.
    bool want_symtab = false;
    for (int i = 0; i < s->n_secs; i++)
        if (sec_is_debug_out(&s->secs[i])) want_symtab = true;
    uint16_t shnum = (uint16_t)(1 + n_shdr_secs + (want_symtab ? 2 : 0) + 1); // NULL + real secs + [.symtab, .strtab] + .shstrtab
    uint16_t shstrndx = (uint16_t)(shnum - 1);

    int *sec_to_shidx = xmalloc((size_t)s->n_secs * sizeof(int));
    for (int i = 0; i < s->n_secs; i++) sec_to_shidx[i] = 0;
    size_t shstrtab_cap = 64, shstrtab_len = 1;
    char *shstrtab_buf = xmalloc(shstrtab_cap);
    shstrtab_buf[0] = '\0'; // index 0: the NULL section's empty name
    uint32_t *shdr_name_off = xmalloc((size_t)(n_shdr_secs > 0 ? n_shdr_secs : 1) * sizeof(uint32_t));
    {
        int k = 0;
        for (int i = 0; i < s->n_secs; i++) {
            if (!sec_wants_shdr(&s->secs[i], n_verneed_versions)) continue;
            sec_to_shidx[i] = k + 1; // header index 0 is NULL
            const char *nm = s->secs[i].name;
            size_t nl = strlen(nm) + 1;
            if (shstrtab_len + nl > shstrtab_cap) {
                while (shstrtab_len + nl > shstrtab_cap) shstrtab_cap *= 2;
                {
                    shstrtab_buf = xrealloc(shstrtab_buf, shstrtab_cap);
                }
            }
            shdr_name_off[k] = (uint32_t)shstrtab_len;
            memcpy(shstrtab_buf + shstrtab_len, nm, nl);
            shstrtab_len += nl;
            k++;
        }
    }
    uint32_t symtab_name_off = 0, strtab_name_off = 0;
    if (want_symtab) {
        symtab_name_off = shstr_append(&shstrtab_buf, &shstrtab_len, &shstrtab_cap, ".symtab");
        strtab_name_off = shstr_append(&shstrtab_buf, &shstrtab_len, &shstrtab_cap, ".strtab");
    }
    uint32_t shstrtab_self_name_off =
        shstr_append(&shstrtab_buf, &shstrtab_len, &shstrtab_cap, ".shstrtab");

    // .symtab/.strtab content: every named, defined symbol living in a
    // section that has a header, locals first (sh_info = first non-local).
    uint8_t *symtab_buf = NULL;
    char *strtab_buf = NULL;
    size_t symtab_sz = 0, strtab_len = 1;
    uint32_t symtab_first_global = 1;
    if (want_symtab) {
        size_t strtab_cap = 256;
        strtab_buf = xmalloc(strtab_cap);
        strtab_buf[0] = '\0';
        symtab_buf = xcalloc((size_t)(s->n_syms + 1), 24);
        size_t nsym = 1; // null entry
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < s->n_syms; i++) {
                LinkSym *sym = &s->syms[i];
                if (!sym->name || !sym->name[0] || sym->sec < 0) continue;
                // TLS symbols' st_value would have to be a TLS-segment
                // offset (STT_TLS), not an address; left out instead of
                // emitting a misleading value.
                if (s->secs[sym->sec].is_tls || sec_to_shidx[sym->sec] == 0) continue;
                if ((sym->bind == STB_LOCAL) != (pass == 0)) continue;
                size_t nl = strlen(sym->name) + 1;
                if (strtab_len + nl > strtab_cap) {
                    while (strtab_len + nl > strtab_cap) strtab_cap *= 2;
                    strtab_buf = xrealloc(strtab_buf, strtab_cap);
                }
                uint8_t *e = symtab_buf + nsym * 24;
                w32le_m(e + 0, (uint32_t)strtab_len);
                e[4] = (uint8_t)(((uint8_t)sym->bind << 4) | (uint8_t)sym->type);
                e[5] = (uint8_t)sym->visibility;
                w16le_m(e + 6, (uint16_t)sec_to_shidx[sym->sec]);
                w64le_m(e + 8, symbol_address(s, i));
                w64le_m(e + 16, sym->size);
                memcpy(strtab_buf + strtab_len, sym->name, nl);
                strtab_len += nl;
                nsym++;
            }
            if (pass == 0) symtab_first_global = (uint32_t)nsym;
        }
        symtab_sz = nsym * 24;
    }

    // Where .shstrtab's bytes and the header array will physically land:
    // right after every other section's real file data -- the exact
    // same `written` position the data-write loop below independently
    // arrives at, computed here ahead of time since write_ehdr() (which
    // needs the final e_shoff) runs before that loop.
    uint64_t shstrtab_file_off = file_off;
    for (int i = 0; i < s->n_secs; i++) {
        LinkSec *sec = &s->secs[i];
        if (!sec->alloc || sec->is_bss || sec->len == 0) continue;
        uint64_t end = sec->fileoff + sec->len;
        if (end > shstrtab_file_off) shstrtab_file_off = end;
    }
    // Merged .debug* sections follow the last loaded byte back to back
    // (alignment 1), outside every PT_LOAD; then .symtab/.strtab (if any),
    // then .shstrtab.
    for (int i = 0; i < s->n_secs; i++) {
        LinkSec *sec = &s->secs[i];
        if (!sec_is_debug_out(sec)) continue;
        sec->fileoff = shstrtab_file_off;
        shstrtab_file_off += sec->len;
    }
    uint64_t symtab_file_off = 0, strtab_file_off = 0;
    if (want_symtab) {
        symtab_file_off = align_up(shstrtab_file_off, 8);
        strtab_file_off = symtab_file_off + symtab_sz;
        shstrtab_file_off = strtab_file_off + strtab_len;
    }
    uint64_t shoff = align_up(shstrtab_file_off + shstrtab_len, 8);

    FILE *f = fopen(s->out_path, "wb");
    if (!f) {
        fprintf(stderr, "rcc: link: cannot create %s: %s\n", s->out_path, strerror(errno));
        free(sec_to_shidx);
        free(shdr_name_off);
        free(shstrtab_buf);
        free(symtab_buf);
        free(strtab_buf);
        free(dyn_syms);
        free(dyn_idx);
        free(dyn_kind);
        free(plt_idx);
        free(got_map);
        free(dynstr_off);
        return -1;
    }

    uint16_t machine = (s->arch == ARCH_AARCH64) ? EM_AARCH64 : EM_X86_64;
    write_ehdr(f, s->opt_shared ? ET_DYN : ET_EXEC, machine, entry_addr, ehdr_size, (uint16_t)phnum,
               shoff, shnum, shstrndx);

    // Write program headers.
    uint64_t cur = ehdr_size;
    if (text_filesz) {
        write_phdr(f, PT_LOAD, PF_R | PF_X, text_off, text_addr, text_addr,
                   text_filesz, text_memsz, 0x1000);
        cur += 56;
    }
    if (rodata_filesz) {
        write_phdr(f, PT_LOAD, PF_R, rodata_off,
                   rodata_addr, rodata_addr, rodata_filesz, rodata_memsz, 0x1000);
        cur += 56;
    }
    if (data_filesz || data_memsz) {
        write_phdr(f, PT_LOAD, PF_R | PF_W, data_off,
                   data_addr, data_addr, data_filesz, data_memsz, 0x1000);
        cur += 56;
    }
    // PT_TLS: thread-local storage segment
    {
        uint64_t tls_off = 0, tls_addr = 0, tls_filesz = 0, tls_memsz = 0;
        bool have_tls = false;
        for (int i = 0; i < s->n_secs; i++) {
            LinkSec *sec = &s->secs[i];
            if (!sec->alloc || !sec->is_tls) continue;
            if (!have_tls) {
                have_tls = true;
                tls_off = sec->fileoff;
                tls_addr = sec->addr;
            }
            if (sec->is_bss) {
                uint64_t end = sec->addr + sec->len - tls_addr;
                if (end > tls_memsz) tls_memsz = end;
            } else {
                uint64_t end = sec->fileoff + sec->len - tls_off;
                if (end > tls_filesz) tls_filesz = end;
                if (end > tls_memsz) tls_memsz = end;
            }
        }
        if (have_tls) {
            write_phdr(f, PT_TLS, PF_R, tls_off, tls_addr, tls_addr, tls_filesz, tls_memsz, 1);
            cur += 56;
        }
    }
    if (do_dynamic && !s->opt_shared) {
        LinkSec *interp = &s->secs[interp_sec];
        write_phdr(f, PT_INTERP, PF_R, interp->fileoff, interp->addr,
                   interp->addr, interp->len, interp->len, 1);
        cur += 56;
    }
    if (do_dynamic) {
        LinkSec *dyn = &s->secs[dynamic_sec];
        write_phdr(f, PT_DYNAMIC, PF_R, dyn->fileoff, dyn->addr,
                   dyn->addr, dyn->len, dyn->len, 8);
        cur += 56;
    }
    // glibc's ld.so refuses to dlopen()/load-as-a-dependency any shared
    // object whose PT_GNU_STACK requests an executable stack ("cannot
    // enable executable stack as shared object requires") -- a
    // hardening check that doesn't apply to ET_EXEC (the kernel's own
    // loader doesn't enforce it). PF_X here exists only for GNU nested-
    // function trampolines (-shared doesn't support emitting
    // executable-stack code into anyway); mirror GNU ld's algorithm and
    // only request it when some linked-in object's .note.GNU-stack
    // section actually asked for it (SHF_EXECINSTR) or is missing the
    // marker entirely (pre-marker-era object, treated conservatively) --
    // NOT unconditionally for every non-shared link.
    bool need_exec_stack = !s->opt_shared &&
        (s->stack_note_exec || s->stack_note_missing);
    // -Wl,-z,noexecstack / -Wl,-z,execstack: an explicit request
    // overrides whatever the linked objects' own .note.GNU-stack
    // sections asked for, matching real ld.
    if (lopts.noexecstack) need_exec_stack = false;
    else if (lopts.execstack)
        need_exec_stack = true;
    write_phdr(f, PT_GNU_STACK, PF_R | PF_W | (need_exec_stack ? PF_X : 0), 0, 0, 0, 0, 0, 0x10);
    cur += 56;
    if (ehhdr_sec >= 0) {
        LinkSec *hs = &s->secs[ehhdr_sec];
        write_phdr(f, PT_GNU_EH_FRAME, PF_R, hs->fileoff, hs->addr, hs->addr, hs->len, hs->len, 4);
        cur += 56;
    }
    wzeros(f, file_off - cur);

    // Write section data in file-offset order so later sections never
    // overwrite earlier ones.
    typedef struct {
        LinkSec *sec;
    } WriteSec;
    WriteSec *wsecs = NULL;
    int n_wsecs = 0;
    for (int i = 0; i < s->n_secs; i++) {
        LinkSec *sec = &s->secs[i];
        if (!sec->alloc || sec->is_bss || sec->len == 0) continue;
        {
            wsecs = xrealloc(wsecs, (size_t)(n_wsecs + 1) * sizeof(WriteSec));
        }
        wsecs[n_wsecs++].sec = sec;
    }
    for (int i = 0; i < n_wsecs; i++) {
        for (int j = i + 1; j < n_wsecs; j++) {
            if (wsecs[j].sec->fileoff < wsecs[i].sec->fileoff) {
                WriteSec t = wsecs[i];
                wsecs[i] = wsecs[j];
                wsecs[j] = t;
            }
        }
    }
    uint64_t written = file_off;
    for (int i = 0; i < n_wsecs; i++) {
        LinkSec *sec = wsecs[i].sec;
        if (sec->fileoff > written) wzeros(f, sec->fileoff - written);
        wbuf(f, sec->data, sec->len);
        written = sec->fileoff + sec->len;
    }
    free(wsecs);
    // Merged .debug* sections, laid out contiguously above.
    for (int i = 0; i < s->n_secs; i++) {
        LinkSec *sec = &s->secs[i];
        if (!sec_is_debug_out(sec)) continue;
        if (sec->fileoff > written) wzeros(f, sec->fileoff - written);
        wbuf(f, sec->data, sec->len);
        written = sec->fileoff + sec->len;
    }
    if (want_symtab) {
        if (symtab_file_off > written) wzeros(f, symtab_file_off - written);
        wbuf(f, symtab_buf, symtab_sz);
        wbuf(f, strtab_buf, strtab_len);
        written = strtab_file_off + strtab_len;
    }

    // .shstrtab bytes, then the section header array -- both physically
    // land exactly where shoff/e_shstrndx above assumed they would.
    if (written < shstrtab_file_off) wzeros(f, shstrtab_file_off - written);
    wbuf(f, shstrtab_buf, shstrtab_len);
    written = shstrtab_file_off + shstrtab_len;
    if (shoff > written) wzeros(f, shoff - written);

    // Section header 0: the mandatory all-zero NULL entry.
    {
        uint8_t z[64] = {0};
        wbuf(f, z, 64);
    }
    {
        int k = 0;
        for (int i = 0; i < s->n_secs; i++) {
            LinkSec *sec = &s->secs[i];
            if (!sec_wants_shdr(sec, n_verneed_versions)) continue;
            uint32_t sh_type = sec->is_bss ? SHT_NOBITS : SHT_PROGBITS;
            uint32_t sh_link = 0, sh_info = 0;
            uint64_t sh_entsize = 0;
            // This linker only ever creates a fixed, known set of
            // dynamic-linking section names (see the do_dynamic block
            // above); anything else -- .text/.data/.rodata/.bss/
            // .init_array/user .o sections passed through by
            // map_input_sec_to_output() -- is plain SHT_PROGBITS/
            // NOBITS, already the default set above.
            if (strcmp(sec->name, ".dynsym") == 0) {
                sh_type = SHT_DYNSYM;
                sh_link = (uint32_t)sec_to_shidx[dynstr_sec];
                sh_info = 1; // first non-local symbol: every entry we emit is global/weak
                sh_entsize = 24;
            } else if (strcmp(sec->name, ".dynstr") == 0) {
                sh_type = SHT_STRTAB;
            } else if (strcmp(sec->name, ".hash") == 0) {
                sh_type = SHT_HASH;
                sh_link = (uint32_t)sec_to_shidx[dynsym_sec];
                sh_entsize = 4;
            } else if (strcmp(sec->name, ".dynamic") == 0) {
                sh_type = SHT_DYNAMIC;
                sh_link = (uint32_t)sec_to_shidx[dynstr_sec];
                sh_entsize = 16;
            } else if (strcmp(sec->name, ".rela.plt") == 0 ||
                       strcmp(sec->name, ".rela.dyn") == 0) {
                sh_type = SHT_RELA;
                sh_link = (uint32_t)sec_to_shidx[dynsym_sec];
                sh_entsize = 24;
            } else if (strcmp(sec->name, ".gnu.version") == 0) {
                sh_type = SHT_GNU_versym;
                sh_link = (uint32_t)sec_to_shidx[dynsym_sec];
                sh_entsize = 2;
            } else if (strcmp(sec->name, ".gnu.version_r") == 0) {
                sh_type = SHT_GNU_verneed;
                sh_link = (uint32_t)sec_to_shidx[dynstr_sec];
                sh_info = n_verneed_versions > 0 ? 1 : 0; // one Verneed record (libc.so.6)
            } else if (strcmp(sec->name, ".init_array") == 0) {
                sh_type = SHT_INIT_ARRAY;
            }
            bool dbg = !sec->alloc;
            uint32_t sh_flags = dbg ? 0 : SHF_ALLOC;
            if (sec->write) sh_flags |= SHF_WRITE;
            if (sec->exec) sh_flags |= SHF_EXECINSTR;
            if (sec->is_tls) sh_flags |= SHF_TLS;

            uint8_t sh[64];
            memset(sh, 0, sizeof(sh));
            w32le_m(sh + 0, shdr_name_off[k]);
            w32le_m(sh + 4, sh_type);
            w64le_m(sh + 8, sh_flags);
            w64le_m(sh + 16, sec->addr);
            w64le_m(sh + 24, sec->fileoff);
            w64le_m(sh + 32, sec->len);
            w32le_m(sh + 40, sh_link);
            w32le_m(sh + 44, sh_info);
            w64le_m(sh + 48, dbg ? 1 : (uint64_t)(sec->align ? sec->align : 1));
            w64le_m(sh + 56, sh_entsize);
            wbuf(f, sh, 64);
            k++;
        }
    }
    if (want_symtab) {
        uint8_t sh[64];
        memset(sh, 0, sizeof(sh));
        w32le_m(sh + 0, symtab_name_off);
        w32le_m(sh + 4, SHT_SYMTAB);
        w64le_m(sh + 24, symtab_file_off);
        w64le_m(sh + 32, symtab_sz);
        w32le_m(sh + 40, (uint32_t)(shnum - 2)); // sh_link: .strtab
        w32le_m(sh + 44, symtab_first_global); // sh_info: first non-local symbol
        w64le_m(sh + 48, 8);
        w64le_m(sh + 56, 24);
        wbuf(f, sh, 64);
        memset(sh, 0, sizeof(sh));
        w32le_m(sh + 0, strtab_name_off);
        w32le_m(sh + 4, SHT_STRTAB);
        w64le_m(sh + 24, strtab_file_off);
        w64le_m(sh + 32, strtab_len);
        w64le_m(sh + 48, 1);
        wbuf(f, sh, 64);
    }
    // .shstrtab's own section header, last (index shstrndx).
    {
        uint8_t sh[64];
        memset(sh, 0, sizeof(sh));
        w32le_m(sh + 0, shstrtab_self_name_off);
        w32le_m(sh + 4, SHT_STRTAB);
        w64le_m(sh + 24, shstrtab_file_off);
        w64le_m(sh + 32, shstrtab_len);
        w64le_m(sh + 48, 1);
        wbuf(f, sh, 64);
    }
    free(sec_to_shidx);
    free(shdr_name_off);
    free(shstrtab_buf);
    free(symtab_buf);
    free(strtab_buf);

    fclose(f);
    chmod(s->out_path, 0755);

    free(dyn_syms);
    free(dyn_idx);
    free(dyn_kind);
    free(plt_idx);
    free(got_map);
    free(dynstr_off);
    return 0;
}
