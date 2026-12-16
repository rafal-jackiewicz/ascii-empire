// --- PLIK: src/ipi.c ---
// Gońcy między procesorami: przerwania międzyprocesorowe (IPI) i trzy sprawy, które nimi załatwiamy.
//   1. "Obudź się, jest praca"        - procesor, który śpi, nie musi czekać na swoje tyknięcie zegara
//   2. "Zapomnij ten adres"           - unieważnienie wpisu TLB na WSZYSTKICH procesorach
//   3. "Stój!"                        - przy awarii jądra pozostałe procesory muszą się zatrzymać

#include "kprintf.h"
#include "timer.h"
#include "irq.h"
#include "idt.h"
#include "task.h"
#include "cpu.h"
#include "irqchip.h"
#include "smp.h"

extern void isr_ipi_resched();
extern void isr_ipi_tlb();
extern void isr_ipi_stop();

unsigned int ipi_resched_count = 0;         // Statystyka do raportu
unsigned int ipi_tlb_count = 0;

// Rozkaz dla rejestru ICR: bity 18-19 = 3 oznaczają "do wszystkich oprócz mnie"
#define IPI_ALL_BUT_SELF 0x000C0000

void ipi_init() {
    set_idt_gate(IPI_RESCHED_VECTOR, (unsigned int)isr_ipi_resched);
    set_idt_gate(IPI_TLB_VECTOR, (unsigned int)isr_ipi_tlb);
    set_idt_gate(IPI_STOP_VECTOR, (unsigned int)isr_ipi_stop);
}

// --- 1. Pobudka ---
void ipi_kick(int cpu) {
    if (!apic_mode || cpu < 0 || cpu >= MAX_CPUS || !cpus[cpu].online) return;
    lapic_send_ipi(cpus[cpu].apic_id, IPI_RESCHED_VECTOR);
}

void ipi_resched_handler_c() {
    ipi_resched_count++;
    lapic_done();
    task_yield();               // Zaglądamy do kółka wątków od razu, zamiast czekać na zegar
}

// --- 2. Unieważnienie TLB ("plotka musi dotrzeć do wszystkich") ---
// Każdy procesor ma własny notes TLB. Gdy zmieniamy wpis w tablicy stron jądra, rozkaz invlpg
// poprawia notes tylko TEGO procesora, który go wykonał. Pozostałe mogą dalej korzystać ze starego
// tłumaczenia - czyli czytać i pisać ramkę, która już do tego adresu nie należy.
//
// Jest tu pułapka. Wysyłamy gońca i czekamy, aż wszyscy potwierdzą. A co, jeśli inny procesor
// właśnie kręci się z WYŁĄCZONYMI przerwaniami, czekając na blokadę, którą trzymamy my? Gońca
// nie odbierze, my blokady nie oddamy - zakleszczenie. Dlatego prośba jest zapisana także
// w zmiennej tlb_pending (jeden bit na procesor), a każda pętla czekania na blokadę zagląda do niej
// funkcją tlb_poll(). Kto nie może odebrać gońca, ten i tak wykona prośbę.
volatile unsigned int tlb_pending = 0;              // Bit n = procesor n ma jeszcze unieważnić adres
static volatile int shoot_busy = 0;                 // Jedno unieważnianie naraz
static volatile unsigned int shoot_address = 0;

void tlb_poll_slow() {
    unsigned int bit = 1u << cpu_index();
    if (tlb_pending & bit) {
        __asm__ volatile("invlpg (%0)" : : "r" (shoot_address) : "memory");
        __sync_fetch_and_and(&tlb_pending, ~bit);   // "Zrobione" - bit gaszony niepodzielnie
    }
}

void ipi_tlb_handler_c() {
    tlb_poll_slow();
    lapic_done();
}

int tlb_shootdown(unsigned int address) {
    __asm__ volatile("invlpg (%0)" : : "r" (address) : "memory");      // Najpierw własny notes
    if (!apic_mode || cpus_online <= 1) return 1;

    unsigned int flags = irq_save();                // Nie chcemy w połowie roboty zmienić procesora
    while (atomic_exchange(&shoot_busy, 1) != 0) { tlb_poll(); cpu_pause(); }

    int me = cpu_index();
    unsigned int others = 0;
    for (int i = 0; i < MAX_CPUS; i++) if (cpus[i].online && i != me) others |= 1u << i;
    shoot_address = address;
    tlb_pending = others;
    ipi_tlb_count++;
    lapic_send_ipi(0, IPI_ALL_BUT_SELF | IPI_TLB_VECTOR);

    // Czekamy na wszystkich. Zegar systemowy może teraz stać (przerwania są wyłączone),
    // więc cierpliwość mierzymy liczbą obrotów pętli, nie tyknięciami.
    unsigned int spins = 0;
    while (tlb_pending != 0 && spins < 200000000u) { cpu_pause(); spins++; }
    int ok = (tlb_pending == 0);
    unsigned int missing = tlb_pending;
    tlb_pending = 0;
    shoot_busy = 0;
    irq_restore(flags);
    if (!ok) kprintf("[%u] TLB: procesory (maska 0x%x) nie potwierdziły unieważnienia adresu %p\n", global_ticks, missing, address);
    return ok;
}

// --- 3. Stój! ---
void ipi_stop_handler_c() {
    while (1) __asm__ volatile("cli; hlt");         // Bez potwierdzenia: ten procesor już nic nie zrobi
}

void smp_stop_others() {
    if (!apic_mode || cpus_online <= 1) return;
    lapic_send_ipi(0, IPI_ALL_BUT_SELF | IPI_STOP_VECTOR);
}
