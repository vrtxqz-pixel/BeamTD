// The engine's PLT slots, hooked as the shim hooks them on the phone (scene_check, mod_cars).
#pragma once
#include <elf.h>
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

// The PLT slot of `name` in the loaded library whose path contains `so` (nullptr if there is none).
static void** pltSlot(const char* so, const char* name) {
    struct Q { const char* so; const char* name; void** out; } q = {so, name, nullptr};
    dl_iterate_phdr([](dl_phdr_info* info, size_t, void* data) -> int {
        Q* q = (Q*)data;
        if (!info->dlpi_name || !strstr(info->dlpi_name, q->so)) return 0;
        const ElfW(Dyn)* dyn = nullptr;
        for (int i = 0; i < info->dlpi_phnum; ++i)
            if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn)*)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
        if (!dyn) return 0;
        const ElfW(Rela)* rel = nullptr;
        size_t relsz = 0;
        const ElfW(Sym)* syms = nullptr;
        const char* strs = nullptr;
        for (; dyn->d_tag != DT_NULL; ++dyn) {
            if (dyn->d_tag == DT_JMPREL) rel = (const ElfW(Rela)*)dyn->d_un.d_ptr;
            if (dyn->d_tag == DT_PLTRELSZ) relsz = dyn->d_un.d_val;
            if (dyn->d_tag == DT_SYMTAB) syms = (const ElfW(Sym)*)dyn->d_un.d_ptr;
            if (dyn->d_tag == DT_STRTAB) strs = (const char*)dyn->d_un.d_ptr;
        }
        for (size_t i = 0; rel && i < relsz / sizeof *rel; ++i)
            if (!strcmp(strs + syms[ELF64_R_SYM(rel[i].r_info)].st_name, q->name)) {
                q->out = (void**)(info->dlpi_addr + rel[i].r_offset);
                return 1;
            }
        return 0;
    }, &q);
    return q.out;
}

static void* hookPlt(const char* so, const char* name, void* fn) {
    void** slot = pltSlot(so, name);
    if (!slot) { fprintf(stderr, "harness: no PLT slot for %s\n", name); exit(2); }
    long pg = sysconf(_SC_PAGESIZE);
    mprotect((void*)((uintptr_t)slot & ~(uintptr_t)(pg - 1)), (size_t)pg, PROT_READ | PROT_WRITE);
    void* old = *slot;
    *slot = fn;
    return old;
}
