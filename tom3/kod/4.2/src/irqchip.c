// --- PLIK: src/irqchip.c ---
// Nowy Herold: Local APIC i I/O APIC w miejsce układu PIC.
//
// Stary PIC (8259) był jednym układem z ośmioma, a po dołożeniu drugiego - piętnastoma wejściami,
// podłączonym do jednego procesora. Nowy system dzieli tę pracę na dwie części:
//   I/O APIC   - stoi przy urządzeniach; ma (zwykle) 24 wejścia i TABELĘ TRAS: dla każdego wejścia
//                zapisano, jaki wektor ma dostać procesor i KTÓRY procesor;
//   Local APIC - siedzi w każdym procesorze (rdzeniu); przyjmuje przerwania, pilnuje ich
//                kolejności i czeka na nasze "obsłużone".

#include "io.h"
#include "kprintf.h"
#include "timer.h"
#include "vmm.h"
#include "idt.h"
#include "acpi.h"
#include "hpet.h"
#include "irqchip.h"
#include "task.h"
#include "irq.h"

int apic_mode = 0;

static volatile unsigned int* lapic = 0;        // Rejestry Local APIC (adres wirtualny)
static volatile unsigned int* ioapic = 0;       // Rejestry I/O APIC
static unsigned int ioapic_inputs = 0;          // Ile wejść ma I/O APIC
static unsigned int irq_counts[16];             // Ile przerwań przyszło każdą linią
static unsigned int irq_gsi[16];                // Do którego wejścia I/O APIC trafiła linia
static unsigned char irq_enabled[16];
static unsigned char irq_level[16];             // 1 = wyzwalana poziomem, 0 = zboczem

// Rejestry Local APIC: przesunięcia w bajtach od początku obszaru. Każdy rejestr ma 32 bity.
#define LAPIC_ID        0x020       // Numer tego procesora
#define LAPIC_VERSION   0x030
#define LAPIC_TPR       0x080       // Próg ważności: przerwania o niższej ważności czekają
#define LAPIC_EOI       0x0B0       // Zapis zera = "obsłużone"        
#define LAPIC_SPURIOUS  0x0F0       // Bit 8 włącza układ; bity 0-7 to wektor fałszywego alarmu
#define LAPIC_LVT_TIMER 0x320       // Jak licznik ma zgłaszać przerwanie: wektor, tryb, maska
#define LAPIC_TIMER_INITIAL 0x380   // Wartość, od której licznik odlicza w dół
#define LAPIC_TIMER_CURRENT 0x390   // Bieżąca wartość licznika (tylko do odczytu)
#define LAPIC_TIMER_DIVIDE  0x3E0   // Dzielnik częstotliwości
#define LVT_MASKED      (1 << 16)
#define LVT_PERIODIC    (1 << 17)   // Po dojściu do zera zaczynaj od nowa

static unsigned int lapic_read(unsigned int reg)              { return lapic[reg / 4]; }
static void lapic_write(unsigned int reg, unsigned int value) { lapic[reg / 4] = value; }

// I/O APIC ma tylko DWA rejestry widoczne w pamięci: "numer" i "okno". Żeby sięgnąć do któregoś
// z jego wewnętrznych rejestrów, wpisujemy jego numer pod przesunięcie 0x00, a potem czytamy
// albo piszemy przez przesunięcie 0x10. (Tak samo działała konfiguracja PCI: port adresu i port danych.)
static unsigned int ioapic_read(unsigned int reg) {
    ioapic[0] = reg;
    return ioapic[4];
}

static void ioapic_write(unsigned int reg, unsigned int value) {
    ioapic[0] = reg;
    ioapic[4] = value;
}

#define IOAPIC_VERSION      0x01    // Bity 16-23: numer ostatniego wejścia
#define IOAPIC_ROUTE_BASE   0x10    // Trasa wejścia n zajmuje rejestry 0x10 + 2n (dół) i 0x11 + 2n (góra)
#define ROUTE_ACTIVE_LOW    (1 << 13)
#define ROUTE_LEVEL         (1 << 15)
#define ROUTE_MASKED        (1 << 16)

// Czy procesor w ogóle ma Local APIC? Pytamy go rozkazem CPUID (funkcja 1, bit 9 rejestru EDX).
static int cpu_has_apic() {
    unsigned int eax = 1, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "+a" (eax), "=b" (ebx), "=c" (ecx), "=d" (edx));
    (void)ebx; (void)ecx;
    return (edx >> 9) & 1;
}

// Stary układ PIC: przesunięcie numerów na 0x20-0x2F (jak w tomie 1) i wyciszenie wszystkich linii.
// Robimy to ZAWSZE - także wtedy, gdy za chwilę przejdziemy na APIC. Wyciszony, ale nieprzesunięty
// PIC potrafi zgłosić fałszywe przerwanie pod wektorem 15 (0x0F) albo 0x77: pierwszy leży w środku
// wyjątków procesora, drugi tam, gdzie nie mamy żadnej bramy.
static void pic_init() {
    port_byte_out(0x20, 0x11); port_byte_out(0xA0, 0x11);
    port_byte_out(0x21, 0x20); port_byte_out(0xA1, 0x28);
    port_byte_out(0x21, 0x04); port_byte_out(0xA1, 0x02);
    port_byte_out(0x21, 0x01); port_byte_out(0xA1, 0x01);
    port_byte_out(0x21, 0xFF); port_byte_out(0xA1, 0xFF);
}

extern void isr_spurious();

void irqchip_init(int allow_apic) {
    pic_init();
    for (int i = 0; i < 16; i++) { irq_counts[i] = 0; irq_enabled[i] = 0; irq_level[i] = 0; irq_gsi[i] = i; }

    if (!allow_apic)               { kprintf("Przerwania: tryb zgodności - zostajemy przy układzie PIC\n"); return; }
    if (!acpi.present)             { kprintf("Przerwania: brak tablic ACPI - zostajemy przy układzie PIC\n"); return; }
    if (acpi.io_apic_address == 0) { kprintf("Przerwania: komputer nie ma I/O APIC - zostajemy przy układzie PIC\n"); return; }
    if (!cpu_has_apic())           { kprintf("Przerwania: procesor nie ma Local APIC - zostajemy przy układzie PIC\n"); return; }

    lapic = (volatile unsigned int*)vmm_map_device(acpi.local_apic_address, 0x1000);
    ioapic = (volatile unsigned int*)vmm_map_device(acpi.io_apic_address, 0x1000);
    if (lapic == 0 || ioapic == 0) { kprintf("Przerwania: nie udało się odwzorować rejestrów APIC\n"); return; }

    // 1. I/O APIC: na początek wyciszamy wszystkie wejścia
    ioapic_inputs = ((ioapic_read(IOAPIC_VERSION) >> 16) & 0xFF) + 1;
    for (unsigned int input = 0; input < ioapic_inputs; input++) {
        ioapic_write(IOAPIC_ROUTE_BASE + input * 2, ROUTE_MASKED);
        ioapic_write(IOAPIC_ROUTE_BASE + input * 2 + 1, 0);
    }

    // 2. Local APIC: próg ważności 0 (przyjmuj wszystko), włączenie układu (bit 8) i wektor
    //    fałszywego alarmu. Fałszywy alarm zdarza się, gdy przerwanie zniknie, zanim procesor
    //    zdąży je odebrać; jego procedura nie robi nic i - wyjątkowo - NIE wysyła "obsłużone".
    set_idt_gate(SPURIOUS_VECTOR, (unsigned int)isr_spurious);
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_SPURIOUS, 0x100 | SPURIOUS_VECTOR);

    apic_mode = 1;
    kprintf("Przerwania: tryb APIC. Local APIC nr %u (wersja %p), I/O APIC ma %u wejść; stary PIC wyciszony\n",
            lapic_read(LAPIC_ID) >> 24, lapic_read(LAPIC_VERSION) & 0xFF, ioapic_inputs);
}

void irq_enable(unsigned int irq) {
    if (irq >= 16) return;
    irq_enabled[irq] = 1;

    if (!apic_mode) {
        // Stary sposób: gasimy bit maski. Linie 8-15 należą do drugiego układu, który sam
        // wisi na linii 2 pierwszego - więc ją też trzeba odblokować.
        if (irq < 8) port_byte_out(0x21, port_byte_in(0x21) & ~(1 << irq));
        else {
            port_byte_out(0xA1, port_byte_in(0xA1) & ~(1 << (irq - 8)));
            port_byte_out(0x21, port_byte_in(0x21) & ~(1 << 2));
        }
        return;
    }

    // Nowy sposób: wpis w tabeli tras. Najpierw pytamy ACPI, do którego wejścia ta linia
    // jest NAPRAWDĘ podłączona i jak sygnalizuje (domyślnie: zboczem, stanem wysokim).
    unsigned int gsi = irq, flags = 0;
    for (unsigned int i = 0; i < acpi.override_count; i++) {
        if (acpi.overrides[i].source_irq == irq) { gsi = acpi.overrides[i].gsi; flags = acpi.overrides[i].flags; }
    }
    unsigned int input = gsi - acpi.io_apic_gsi_base;
    if (input >= ioapic_inputs) return;

    unsigned int route = IRQ_VECTOR_BASE + irq;             // Bity 0-7: wektor
    if ((flags & 0x03) == 0x03) route |= ROUTE_ACTIVE_LOW;  // Flagi ACPI, bity 0-1: 3 = aktywny stan niski
    if ((flags & 0x0C) == 0x0C) { route |= ROUTE_LEVEL; irq_level[irq] = 1; }   // Bity 2-3: 3 = wyzwalanie poziomem
    irq_gsi[irq] = gsi;

    // Górna połowa wpisu: numer Local APIC procesora, który ma dostać przerwanie (bity 24-31).
    // Mamy jeden procesor, więc wszystko idzie do niego. W rozdziale 2 to się zmieni.
    ioapic_write(IOAPIC_ROUTE_BASE + input * 2 + 1, (lapic_read(LAPIC_ID) >> 24) << 24);
    ioapic_write(IOAPIC_ROUTE_BASE + input * 2, route);     // Bez bitu maski = wejście czynne
}

void irq_done(unsigned int irq) {
    if (irq < 16) irq_counts[irq]++;
    if (apic_mode) {
        lapic_write(LAPIC_EOI, 0);              // Jeden zapis, niezależnie od numeru linii
    } else {
        if (irq >= 8) port_byte_out(0xA0, 0x20);
        port_byte_out(0x20, 0x20);
    }
}

void irq_disable(unsigned int irq) {
    if (irq >= 16) return;
    irq_enabled[irq] = 0;
    if (!apic_mode) {
        if (irq < 8) port_byte_out(0x21, port_byte_in(0x21) | (1 << irq));
        else         port_byte_out(0xA1, port_byte_in(0xA1) | (1 << (irq - 8)));
        return;
    }
    unsigned int input = irq_gsi[irq] - acpi.io_apic_gsi_base;
    if (input < ioapic_inputs) ioapic_write(IOAPIC_ROUTE_BASE + input * 2, ROUTE_MASKED);
}

unsigned int lapic_id() {
    return apic_mode ? lapic_read(LAPIC_ID) >> 24 : 0;
}

// Rejestry Local APIC leżą pod TYM SAMYM adresem w każdym procesorze, ale każdy procesor
// widzi pod nim swój własny układ. Ta funkcja, wykonana na obudzonym procesorze, włącza jego APIC.
void lapic_enable_this_cpu() {
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_SPURIOUS, 0x100 | SPURIOUS_VECTOR);
}

// Przerwanie międzyprocesorowe (IPI). Rozkaz składa się z dwóch rejestrów: do górnego wpisujemy
// numer adresata, do dolnego - rodzaj przerwania. Zapis do dolnego wysyła.
#define LAPIC_ICR_LOW   0x300
#define LAPIC_ICR_HIGH  0x310
void lapic_send_ipi(unsigned int apic_id, unsigned int command) {
    // Rozkaz składa się z dwóch zapisów. Gdyby między nimi wskoczyło przerwanie, które samo wysyła
    // gońca, nadpisałoby nam adresata - dlatego na tę chwilę wyłączamy przerwania.
    unsigned int flags = irq_save();
    lapic_write(LAPIC_ICR_HIGH, apic_id << 24);
    lapic_write(LAPIC_ICR_LOW, command);
    for (int i = 0; i < 100000 && (lapic_read(LAPIC_ICR_LOW) & (1 << 12)); i++) { }     // Bit 12: wysyłanie trwa
    irq_restore(flags);
}

void lapic_done() {
    if (apic_mode) lapic_write(LAPIC_EOI, 0);
}

// LICZNIK LOCAL APIC
// Każdy procesor ma w swoim Local APIC własny licznik: wpisujemy liczbę, on odlicza do zera
// i zgłasza przerwanie. Kłopot w tym, że nikt nie mówi, JAK SZYBKO liczy - zależy to od
// częstotliwości magistrali konkretnego komputera. Trzeba to zmierzyć innym zegarem.
unsigned int lapic_timer_counts_per_tick = 0;
extern void isr48();

int lapic_timer_start(unsigned int hz) {
    if (!apic_mode) return 0;

    // 1. Kalibracja: puszczamy licznik od największej możliwej wartości i sprawdzamy, ile ubyło
    //    przez odmierzony czas. Wzorcem jest HPET; gdy go nie ma - tyknięcia starego zegara PIT.
    lapic_write(LAPIC_TIMER_DIVIDE, 0x3);                   // Dzielnik 16
    lapic_write(LAPIC_LVT_TIMER, LVT_MASKED);               // Na czas pomiaru bez przerwań
    unsigned int elapsed, measured_us;
    if (hpet_present) {
        measured_us = 100000;                               // 100 ms: dłuższy pomiar = mniejszy błąd
        lapic_write(LAPIC_TIMER_INITIAL, 0xFFFFFFFF);
        hpet_wait_us(measured_us);
        elapsed = 0xFFFFFFFF - lapic_read(LAPIC_TIMER_CURRENT);
    } else {
        unsigned int tick = global_ticks;
        while (global_ticks == tick) { }                    // Czekamy na równe tyknięcie
        lapic_write(LAPIC_TIMER_INITIAL, 0xFFFFFFFF);
        tick = global_ticks;
        while (global_ticks < tick + 5) { }                 // 5 tyknięć po 10 ms
        elapsed = 0xFFFFFFFF - lapic_read(LAPIC_TIMER_CURRENT);
        measured_us = 50000;
    }
    lapic_write(LAPIC_TIMER_INITIAL, 0);                    // Stop
    if (elapsed == 0 || elapsed == 0xFFFFFFFF) return 0;    // Licznik stoi albo się przekręcił

    // 2. Tyle jednostek licznika mieści się w jednym tyknięciu zegara systemowego
    unsigned int counts = (unsigned int)((unsigned long long)elapsed * 1000000 / measured_us / hz);
    if (counts == 0) return 0;
    lapic_timer_counts_per_tick = counts;

    // 3. Start w trybie okresowym pod własnym wektorem. Stary zegar PIT przestaje być potrzebny.
    set_idt_gate(TIMER_VECTOR, (unsigned int)isr48);
    irq_disable(0);
    lapic_write(LAPIC_LVT_TIMER, TIMER_VECTOR | LVT_PERIODIC);
    lapic_write(LAPIC_TIMER_INITIAL, counts);
    return 1;
}

// Każdy procesor ma własny licznik i własne przerwanie zegara. Szybkość zmierzył już procesor
// startowy; magistrala jest wspólna, więc pozostałe biorą jego wynik.
void lapic_timer_start_this_cpu() {
    if (lapic_timer_counts_per_tick == 0) return;
    lapic_write(LAPIC_TIMER_DIVIDE, 0x3);
    lapic_write(LAPIC_LVT_TIMER, TIMER_VECTOR | LVT_PERIODIC);
    lapic_write(LAPIC_TIMER_INITIAL, lapic_timer_counts_per_tick);
}

// Urządzenia zapisane do linii wspólnych (opis na końcu pliku)
#define SHARE_MAX 4
static IrqHandler shared_handlers[16][SHARE_MAX];
static const char* shared_names[16][SHARE_MAX];

void irqchip_report() {
    static const char* names[16] = { "zegar PIT", "klawiatura", "(kaskada PIC)", "", "", "", "", "", "zegar RTC", "ACPI", "", "", "mysz", "", "", "" };
    kprintf("[%u] Przerwania: pracuje %s\n", global_ticks, apic_mode ? "Local APIC + I/O APIC" : "stary układ PIC (8259)");
    if (apic_mode) {
        kprintf("      Local APIC nr %u, próg ważności %u; I/O APIC: %u wejść\n", lapic_read(LAPIC_ID) >> 24, lapic_read(LAPIC_TPR), ioapic_inputs);
    } else {
        kprintf("      maski: pierwszy układ %p, drugi układ %p (bit zgaszony = linia czynna)\n", port_byte_in(0x21), port_byte_in(0xA1));
    }
    for (unsigned int irq = 0; irq < 16; irq++) {
        if (!irq_enabled[irq]) continue;
        if (apic_mode) {
            kprintf("      linia %2u -> wejście %2u -> wektor %u, %s, przerwań: %u  %s\n", irq, irq_gsi[irq], IRQ_VECTOR_BASE + irq,
                    irq_level[irq] ? "poziomem" : "zboczem", irq_counts[irq], names[irq]);
        } else {
            kprintf("      linia %2u -> wektor %u, przerwań: %u  %s\n", irq, IRQ_VECTOR_BASE + irq, irq_counts[irq], names[irq]);
        }
        for (int i = 0; i < SHARE_MAX; i++) {
            if (shared_handlers[irq][i] != 0) kprintf("                 na tej linii: %s\n", shared_names[irq][i]);
        }
    }
}

// LINIE WSPÓLNE
// Linia przerwania PCI to jeden przewód, do którego może być podpiętych kilka urządzeń.
// Procesor wie tylko, że "ktoś na linii 11 czegoś chce". Kto? Trzeba zapytać każdego.
extern unsigned int shared_stub_table[16];

int irq_attach(unsigned int irq, IrqHandler handler, const char* name) {
    if (irq >= 16) return 0;
    for (int i = 0; i < SHARE_MAX; i++) {
        if (shared_handlers[irq][i] != 0) continue;
        shared_names[irq][i] = name;
        shared_handlers[irq][i] = handler;
        if (i == 0) {                       // Pierwsze urządzenie na tej linii: podpinamy łapacz i odblokowujemy ją
            set_idt_gate(IRQ_VECTOR_BASE + irq, shared_stub_table[irq]);
            irq_enable(irq);
        }
        return 1;
    }
    return 0;
}

void shared_irq_c(unsigned int irq) {
    int yield = 0;
    for (int i = 0; i < SHARE_MAX; i++) {
        if (shared_handlers[irq][i] != 0) yield |= shared_handlers[irq][i]();
    }
    irq_done(irq);                          // "Obsłużone" dopiero, gdy każde urządzenie zgasiło swoje zgłoszenie
    if (yield) task_yield();
}
