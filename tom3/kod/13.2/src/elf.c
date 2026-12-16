// --- PLIK: src/elf.c ---
// Zwój z Rozkazami: wczytywanie programu z pliku ELF.
// Plik pochodzi z zewnątrz, więc traktujemy go jak każdy argument od użytkownika:
// żadnej liczbie z nagłówków nie wierzymy, dopóki jej nie sprawdzimy.

#include "pmm.h"
#include "vmm.h"
#include "elf.h"
#include "process.h"        // Adresy notatnika i stosu programu

// Zwraca adres (w oknie jądra na RAM) ramki stojącej za stroną 'page' w przestrzeni 'space'.
// Jeśli strony jeszcze nie ma - przydziela wyzerowaną ramkę i ją podpina.
// 'rights' to prawa, których potrzebuje segment: PAGE_WRITABLE i/lub PAGE_EXECUTE.
static unsigned char* page_for(uptr space, uptr page, unsigned int rights) {
    uptr frame;
    if (vmm_translate_in(space, page, &frame)) {
        // Dwa segmenty mogą dzielić jedną stronę. Strona dostaje wtedy sumę ich praw.
        unsigned int old = vmm_page_flags_in(space, page) & (PAGE_WRITABLE | PAGE_EXECUTE);
        if ((old | rights) != old) vmm_map_in(space, page, frame, PAGE_USER | old | rights);
        return (unsigned char*)P2V(PAGE_BASE(frame));
    }
    frame = pmm_alloc_frame();
    if (frame == 0) return 0;
    unsigned char* bytes = (unsigned char*)P2V(frame);
    for (int i = 0; i < PAGE_SIZE; i++) bytes[i] = 0;
    if (!vmm_map_in(space, page, frame, PAGE_USER | rights)) {
        pmm_free_frame(frame);
        return 0;
    }
    return bytes;
}

int elf_load(const unsigned char* file, unsigned int size, uptr space,
             uptr* entry, const char** error) {
    const ElfHeader* header = (const ElfHeader*)file;

    // --- Kontrola nagłówka pliku ---
    if (size < sizeof(ElfHeader)) { *error = "plik krótszy niż nagłówek ELF"; return 0; }
    if (header->ident[0] != 0x7F || header->ident[1] != 'E' || header->ident[2] != 'L' || header->ident[3] != 'F') {
        *error = "brak sygnatury 0x7F 'E' 'L' 'F' - to nie jest plik ELF"; return 0;
    }
    if (header->ident[4] != 2) { *error = "to nie jest ELF 64-bitowy (program dla starego, 32-bitowego jądra?)"; return 0; }
    if (header->ident[5] != 1) { *error = "zła kolejność bajtów (oczekiwano little-endian)"; return 0; }
    if (header->type != 2)     { *error = "to nie jest plik wykonywalny (typ inny niż 2)"; return 0; }
    if (header->machine != 62) { *error = "program dla innego procesora niż x86-64"; return 0; }
    if (header->phentsize != sizeof(ElfProgramHeader) || header->phnum == 0 || header->phnum > 16) {
        *error = "podejrzana tablica nagłówków programu"; return 0;
    }
    if (header->phoff > size || header->phnum * sizeof(ElfProgramHeader) > size - header->phoff) {
        *error = "tablica nagłówków programu wychodzi poza plik"; return 0;
    }

    // --- Segmenty ---
    const ElfProgramHeader* segments = (const ElfProgramHeader*)(file + header->phoff);
    for (int s = 0; s < header->phnum; s++) {
        const ElfProgramHeader* segment = &segments[s];
        if (segment->type != ELF_PT_LOAD || segment->memsz == 0) continue;

        // Segment musi w całości leżeć w pliku i w całości w pamięci użytkownika
        if (segment->filesz > segment->memsz)        { *error = "segment: w pliku więcej bajtów niż w pamięci"; return 0; }
        if (segment->offset > size || segment->filesz > size - segment->offset) {
            *error = "segment wychodzi poza plik"; return 0;
        }
        u64 end = segment->vaddr + segment->memsz;
        if (end < segment->vaddr || end > USER_LIMIT || segment->vaddr < PAGE_SIZE) {
            *error = "segment chce trafić pod adres spoza pamięci użytkownika"; return 0;
        }
        // Segment nie może też nachodzić na strony, które jądro za chwilę podepnie programowi samo:
        // notatnik i stos. Ta sama strona dostałaby drugą ramkę, a pierwsza przepadłaby bez śladu (wyciek).
        uptr first_page = PAGE_BASE(segment->vaddr);
        if ((first_page <= USER_NOTEBOOK && end > USER_NOTEBOOK) ||
            end > USER_STACK_TOP - USER_STACK_PAGES * PAGE_SIZE) {
            *error = "segment nachodzi na notatnik albo stos programu"; return 0;
        }

        // Prawa segmentu przepisujemy z pliku na strony: zapis tylko dla zmiennych, wykonywanie tylko
        // dla kodu. Segment, który chce obu naraz, odrzucamy - uczciwy kompilator takich nie tworzy.
        unsigned int rights = ((segment->flags & ELF_PF_WRITE) ? PAGE_WRITABLE : 0) | ((segment->flags & ELF_PF_EXECUTE) ? PAGE_EXECUTE : 0);
        if (rights == (PAGE_WRITABLE | PAGE_EXECUTE)) { *error = "segment jednocześnie zapisywalny i wykonywalny"; return 0; }
        for (uptr page = PAGE_BASE(segment->vaddr); page < end; page += PAGE_SIZE) {
            unsigned char* bytes = page_for(space, page, rights);
            if (bytes == 0) { *error = "brak pamięci"; return 0; }

            // Która część tej strony pochodzi z pliku? Reszta zostaje wyzerowana (.bss).
            for (unsigned int i = 0; i < PAGE_SIZE; i++) {
                uptr address = page + i;
                if (address < segment->vaddr) continue;
                u64 offset_in_segment = address - segment->vaddr;
                if (offset_in_segment >= segment->filesz) break;
                bytes[i] = file[segment->offset + offset_in_segment];
            }
        }
    }

    if (header->entry < PAGE_SIZE || header->entry >= USER_LIMIT) { *error = "adres wejścia spoza pamięci użytkownika"; return 0; }
    *entry = header->entry;
    return 1;
}
