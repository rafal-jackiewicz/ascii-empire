// --- PLIK: src/smp.c ---
// Rada Wojenna: budzenie dodatkowych procesorów.
// Po włączeniu komputera pracuje tylko JEDEN procesor (startowy, ang. bootstrap processor).
// Pozostałe czekają uśpione, aż ktoś je zawoła. Wołamy je, wysyłając przez Local APIC dwa
// specjalne przerwania: INIT ("zresetuj się") i SIPI ("zacznij wykonywać kod pod tym adresem").

#include "kprintf.h"
#include "timer.h"
#include "heap.h"
#include "vmm.h"
#include "idt.h"
#include "gdt.h"
#include "acpi.h"
#include "hpet.h"
#include "irqchip.h"
#include "task.h"
#include "cpu.h"
#include "smp.h"
#include "syscall.h"

int smp_spread = 1;

static unsigned char online_apic_id[MAX_CPUS];  // Numery Local APIC procesorów, które się zgłosiły
static unsigned int bsp_apic_id = 0;

// Etykiety i parametry z pliku trampoline.asm
extern unsigned char ap_trampoline_start[], ap_trampoline_end[];
extern u64 ap_param_cr3, ap_param_cr4, ap_param_cr0, ap_param_efer, ap_param_stack, ap_param_entry;
#define TRAMPOLINE_ADDRESS 0x8000

// Krótkie czekanie. Standard każe odczekać 10 ms po INIT i 200 mikrosekund po SIPI.
static void wait_us(unsigned int microseconds) {
    if (hpet_present) hpet_wait_us(microseconds);
    else sleep(microseconds / 10000 + 1);       // Bez HPET mamy tylko tyknięcia co 10 ms
}

// PIERWSZA FUNKCJA W C, którą wykonuje obudzony procesor. Jesteśmy już "na wzgórzu",
// na własnym stosie, ale ten procesor nie ma jeszcze ani naszej tablicy GDT, ani IDT.
static void ap_main() {
    lapic_enable_this_cpu();                    // Każdy procesor włącza SWÓJ Local APIC (od teraz wie, kim jest)
    pat_init(write_combine_on);                 // ...i dostaje tę samą tablicę PAT co procesor startowy (rozdział 13.1)
    int me = cpu_index();
    gdt_load(me);                               // Prawdziwa GDT jądra i własna TSS
    syscall_init_cpu(me);                       // Własna baza GS i rejestry rozkazu syscall (są osobne w każdym procesorze)
    __asm__ volatile("lidt (%0)" : : "r" (&idt_reg));

    // Zgłaszamy gotowość. Dwa procesory mogłyby zwiększać licznik jednocześnie, więc robimy to
    // rozkazem z przedrostkiem "lock" - procesor blokuje wtedy dostęp do tej komórki pozostałym.
    unsigned int index = __sync_fetch_and_add(&cpus_online, 1);
    if (index < MAX_CPUS) online_apic_id[index] = (unsigned char)lapic_id();
    cpus[me].online = 1;

    // Własny zegar i przerwania: od tej chwili planista tego procesora zagląda do kółka wątków
    // sto razy na sekundę. Ten przebieg jest już jego wątkiem bezczynności (zadbał o to procesor startowy).
    lapic_timer_start_this_cpu();
    __asm__ volatile("sti");
    while (1) __asm__ volatile("hlt");
}

void smp_init() {
    if (!apic_mode) { kprintf("Procesory: tryb zgodności z układem PIC - pracuje tylko procesor startowy\n"); return; }
    ipi_init();
    bsp_apic_id = lapic_id();
    online_apic_id[0] = (unsigned char)bsp_apic_id;
    cpu_register(0, bsp_apic_id);
    if (acpi.cpu_count <= 1) { kprintf("Procesory: tablice ACPI wymieniają jeden procesor - nie ma kogo budzić\n"); return; }

    // 1. Trampolina pod adres 0x8000. Budzony procesor zaczyna bez stronicowania, a po jego włączeniu
    //    przez chwilę wykonuje jeszcze rozkazy spod tego niskiego adresu - musi więc istnieć strona,
    //    pod którą adres wirtualny 0x8000 prowadzi do ramki 0x8000. Zakładamy ją tylko na czas budzenia.
    //    (To jedyna chwila, w której dolna połowa przestrzeni adresowej JĄDRA nie jest pusta.)
    unsigned int size = (unsigned int)(ap_trampoline_end - ap_trampoline_start);
    unsigned char* low = (unsigned char*)P2V(TRAMPOLINE_ADDRESS);
    for (unsigned int i = 0; i < size; i++) low[i] = ap_trampoline_start[i];
    vmm_map(TRAMPOLINE_ADDRESS, TRAMPOLINE_ADDRESS, PAGE_WRITABLE | PAGE_EXECUTE);   // Jedyna strona jądra z prawem zapisu I wykonywania - na 200 ms

    // Parametry wpisujemy do KOPII pod 0x8000 (stamtąd przeczyta je budzony procesor)
    #define PARAM(name) (*(u64*)(low + ((unsigned char*)&name - ap_trampoline_start)))
    PARAM(ap_param_cr3) = vmm_kernel_directory();
    // Budzony procesor ma dostać DOKŁADNIE te same ustawienia co startowy: rejestry sterujące
    // CR0 i CR4 oraz rejestr EFER (to w nim siedzi bit LME, włącznik trybu długiego).
    u64 cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r" (cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r" (cr4));
    unsigned int efer_low, efer_high;
    __asm__ volatile("rdmsr" : "=a" (efer_low), "=d" (efer_high) : "c" (0xC0000080));
    PARAM(ap_param_cr0) = cr0;
    PARAM(ap_param_cr4) = cr4;
    PARAM(ap_param_efer) = efer_low & ~(1u << 10);      // Bez bitu LMA ("tryb długi aktywny"): ten ustawia sam procesor
    PARAM(ap_param_entry) = (u64)ap_main;

    // 2. Budzimy procesory po kolei - każdy potrzebuje własnego stosu, a parametr jest jeden
    for (unsigned int i = 0; i < acpi.cpu_count && cpus_online < MAX_CPUS; i++) {
        unsigned int id = acpi.cpu_apic_id[i];
        if (id == bsp_apic_id) continue;

        void* stack = malloc(TASK_STACK_SIZE);
        if (stack == 0) break;
        PARAM(ap_param_stack) = ((u64)stack + TASK_STACK_SIZE) & ~(u64)15;

        // Przygotowujemy nowemu procesorowi miejsce w systemie, ZANIM się obudzi: numer i wątek bezczynności
        int index = (int)cpus_online;
        cpu_register(index, id);
        task_attach_idle(index, (char*)stack);

        unsigned int before = cpus_online;
        lapic_send_ipi(id, 0x00004500);                 // INIT: "zresetuj się i czekaj"
        wait_us(10000);
        for (int attempt = 0; attempt < 2 && cpus_online == before; attempt++) {
            // SIPI: młodszy bajt to numer strony z kodem (0x08 -> adres 0x8000)
            lapic_send_ipi(id, 0x00004600 | (TRAMPOLINE_ADDRESS >> 12));
            wait_us(200);
        }
        for (int waited = 0; waited < 200 && cpus_online == before; waited++) wait_us(1000);    // Najwyżej 200 ms
        if (cpus_online == before) kprintf("Procesory: procesor o numerze APIC %u nie odpowiedział\n", id);
    }
    #undef PARAM

    vmm_unmap(TRAMPOLINE_ADDRESS);              // Strona pod niskim adresem zrobiła swoje
    smp_report();
}

void smp_toggle_spread() {
    smp_spread = !smp_spread;
    kprintf("[%u] Procesory: nowe programy użytkownika będą pracować %s\n", global_ticks,
            smp_spread ? "na DOWOLNYM procesorze" : "tylko na procesorze 0 (jak w tomie 2)");
}

void smp_report() {
    kprintf("[%u] Procesory: %u w tablicach ACPI, pracuje %u\n", global_ticks, acpi.cpu_count, cpus_online);
    for (unsigned int i = 0; i < cpus_online && i < MAX_CPUS; i++) {
        kprintf("      procesor %u: numer Local APIC %u, %s\n", i, online_apic_id[i],
                i == 0 ? "startowy" : "obudzony, planuje wątki");
    }
    kprintf("      programy użytkownika: %s; gońców \"obudź się\": %u, unieważnień TLB: %u\n",
            smp_spread ? "na dowolnym procesorze" : "tylko na procesorze 0", ipi_resched_count, ipi_tlb_count);
}
