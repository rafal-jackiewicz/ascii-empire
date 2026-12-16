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
#include "msi.h"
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
#define LAPIC_DIVIDE_BY_1   0xB     // Wartość rejestru dzielnika: "nie dziel" (0x3 znaczyło: dziel przez 16)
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

    // Rejestr modelowy 0x1B (IA32_APIC_BASE) mówi, w jakim stanie firmware zostawiło Local APIC:
    //   bit 11 - układ włączony,   bit 10 - pracuje w trybie x2APIC.
    // W trybie x2APIC rejestrów układu NIE czyta się z pamięci (jak my to robimy), tylko rozkazami
    // rdmsr/wrmsr. Firmware włącza ten tryb głównie w maszynach z setkami procesorów, ale bywa i w
    // zwykłych. Nie obsługujemy go - a zapis pod adres, pod którym nikt nie słucha, skończyłby się
    // ciszą albo awarią. Uczciwie: tej gałęzi nie dało się uruchomić w naszym QEMU.
    unsigned int base_low, base_high;
    __asm__ volatile("rdmsr" : "=a"(base_low), "=d"(base_high) : "c"(0x1B));
    if (base_low & (1u << 10)) {
        kprintf("Przerwania: firmware zostawiło Local APIC w trybie x2APIC, którego nie obsługujemy - zostajemy przy układzie PIC\n");
        return;
    }
    if (!(base_low & (1u << 11))) {
        kprintf("Przerwania: Local APIC był wyłączony w rejestrze IA32_APIC_BASE - włączam go\n");
        __asm__ volatile("wrmsr" : : "a"(base_low | (1u << 11)), "d"(base_high), "c"(0x1B));
    }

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
    set_idt_gate(SPURIOUS_VECTOR, (uptr)isr_spurious);
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_SPURIOUS, 0x100 | SPURIOUS_VECTOR);

    apic_mode = 1;
    kprintf("Przerwania: tryb APIC. Local APIC nr %u (wersja 0x%08x), I/O APIC ma %u wejść; stary PIC wyciszony\n",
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
    unsigned long flags = irq_save();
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

// CZEKANIE Z WYJŚCIEM AWARYJNYM (rozdział 12.5)
// Pętla "czekaj, aż zegar tyknie" jest niewinna, dopóki zegar tyka. Na prawdziwym komputerze
// stary układ PIT bywa wyłączony przez firmware - i taka pętla zatrzymałaby start na zawsze,
// przy czarnym ekranie. Liczymy więc obroty: jeśli po kilkuset milionach zegar nie drgnął, wracamy z zerem.
static int wait_for_ticks(unsigned int count) {
    unsigned int target = global_ticks + count;
    for (unsigned long spins = 0; spins < 400000000ul; spins++) {
        if ((int)(global_ticks - target) >= 0) return 1;
        cpu_pause();
    }
    return 0;
}

// LICZNIK ACPI: trzeci zegar, który ma każdy komputer z ACPI. Liczy ze stałą częstotliwością
// 3,579545 MHz, czyta się go z portu podanego w tablicy FADT. Ma 24 bity (bywa, że 32) - przekręca
// się co niecałe 5 sekund, więc różnice liczymy modulo 2^24. Zwraca 0, gdy licznika nie ma albo stoi.
static int acpi_timer_wait_us(unsigned int us) {
    if (!acpi.present || acpi.pm_timer_port == 0 || acpi.pm_timer_port > 0xFFFF) return 0;
    unsigned short port = (unsigned short)acpi.pm_timer_port;
    unsigned int need = (unsigned int)((unsigned long long)us * 3579545 / 1000000);
    unsigned int start = port_dword_in(port) & 0xFFFFFF, last = start, stuck = 0;
    while (1) {
        unsigned int now = port_dword_in(port) & 0xFFFFFF;
        if (((now - start) & 0xFFFFFF) >= need) return 1;
        if (now == last) { if (++stuck > 10000000) return 0; }      // Licznik nie rusza się wcale
        else { stuck = 0; last = now; }
    }
}

// PARA ODCZYTÓW (rozdział 13.10): licznik Local APIC, zegar HPET, znów licznik Local APIC.
// Odczyt HPET jest POWOLNY (na laptopie z rozdziału 13: od 6 do 11 mikrosekund), odczyt licznika APIC -
// błyskawiczny. Bierzemy więc powolny odczyt w kleszcze dwóch szybkich: HPET został odczytany gdzieś między
// nimi i przyjmujemy, że w połowie. "Gdzieś" nie szkodzi, dopóki za każdym razem jest to TO SAMO miejsce -
// dlatego z ośmiu prób bierzemy najciaśniejszą: taką, w której nic nam nie przeszkodziło.
// Z HPET czytamy tylko dolne 32 bity: jeden odczyt zamiast trzech, a różnica dwóch takich liczb
// jest poprawna także wtedy, gdy licznik w międzyczasie się przekręcił (arytmetyka bez znaku).
typedef struct { unsigned int hpet; unsigned int apic; unsigned int width; } ClockSample;
static ClockSample clock_sample(void) {
    ClockSample best = { 0, 0, 0xFFFFFFFF };
    for (int i = 0; i < 8; i++) {
        unsigned int before = lapic_read(LAPIC_TIMER_CURRENT);
        unsigned int hpet = hpet_counter_low();
        unsigned int after = lapic_read(LAPIC_TIMER_CURRENT);
        unsigned int width = before - after;                // Licznik APIC liczy W DÓŁ
        if (width < best.width) { best.hpet = hpet; best.apic = before - width / 2; best.width = width; }
    }
    return best;
}

int lapic_timer_start(unsigned int hz) {
    if (!apic_mode) return 0;

    // 1. Kalibracja: puszczamy licznik od największej możliwej wartości i sprawdzamy, ile ubyło
    //    przez odmierzony czas. Wzorce mamy trzy i próbujemy ich po kolei:
    //    HPET (najdokładniejszy), tyknięcia starego zegara PIT, licznik ACPI.
    lapic_write(LAPIC_TIMER_DIVIDE, LAPIC_DIVIDE_BY_1);     // Bez dzielenia: najdrobniejsza jednostka, na jaką licznik pozwala
    lapic_write(LAPIC_LVT_TIMER, LVT_MASKED);               // Na czas pomiaru bez przerwań
    unsigned int elapsed = 0, measured_us = 0;
    unsigned int exact_counts = 0;                          // Wynik pomiaru parami (tylko z HPET)
    const char* reference = 0;
    if (hpet_present) {
        // Rozdział 13.10. Dawniej: "czekam 100 ms, patrzę, ile ubyło" - i zakładałem, że czekanie trwało
        // RÓWNO 100 ms. Nie trwało: pętla czekająca kończyła się kilkadziesiąt mikrosekund za późno.
        // Teraz niczego nie zakładam. Biorę PARY odczytów (oba zegary w tej samej chwili) i dzielę przyrost
        // jednego przez przyrost drugiego. Ile naprawdę trwało czekanie - przestaje mieć znaczenie.
        // Par jest trzy, czyli pomiary dwa: jeśli obie połówki dają to samo, wynikowi można wierzyć.
        lapic_write(LAPIC_TIMER_INITIAL, 0xFFFFFFFF);
        ClockSample first = clock_sample();
        unsigned int before_wait = lapic_read(LAPIC_TIMER_CURRENT);
        hpet_wait_us(100000);
        unsigned int old_way = before_wait - lapic_read(LAPIC_TIMER_CURRENT);  // Stary sposób: odczyt przed pętlą i zaraz po niej - tylko do porównania w dzienniku
        ClockSample middle = clock_sample();
        hpet_wait_us(100000);
        ClockSample last = clock_sample();
        // Ile tyknięć HPET mieści jedno tyknięcie zegara systemowego (z zaokrągleniem, nie obcięciem)
        unsigned long long tick_fs = 1000000000000000ULL / hz;
        unsigned long long hpet_per_tick = (tick_fs + hpet_period_fs / 2) / hpet_period_fs;
        unsigned int apic_elapsed = first.apic - last.apic, hpet_elapsed = last.hpet - first.hpet;
        unsigned int apic_half_1 = first.apic - middle.apic, hpet_half_1 = middle.hpet - first.hpet;
        unsigned int apic_half_2 = middle.apic - last.apic,  hpet_half_2 = last.hpet - middle.hpet;
        if (hpet_elapsed != 0 && apic_elapsed != 0 && hpet_half_1 != 0 && hpet_half_2 != 0) {
            exact_counts = (unsigned int)(((unsigned long long)apic_elapsed * hpet_per_tick + hpet_elapsed / 2) / hpet_elapsed);
            unsigned int counts_1 = (unsigned int)(((unsigned long long)apic_half_1 * hpet_per_tick + hpet_half_1 / 2) / hpet_half_1);
            unsigned int counts_2 = (unsigned int)(((unsigned long long)apic_half_2 * hpet_per_tick + hpet_half_2 / 2) / hpet_half_2);
            unsigned int old_counts = old_way / (100000 / (1000000 / hz));
            elapsed = apic_elapsed; measured_us = 200000;
            reference = "HPET";
            kprintf("Zegar: pomiar: licznik Local APIC przeszedł %u jednostek w %u tyknięciach HPET (odczyt HPET trwał %u, %u i %u jednostek licznika)\n",
                    apic_elapsed, hpet_elapsed, first.width, middle.width, last.width);
            kprintf("      na tyknięcie zegara systemowego: %u jednostek (pierwsza połowa pomiaru: %u, druga: %u)\n", exact_counts, counts_1, counts_2);
            kprintf("      stary sposób (zakładał równe 100 ms) dałby %u, czyli o %d na milion inaczej\n", old_counts,
                    (int)(((long long)old_counts - (long long)exact_counts) * 1000000 / (long long)exact_counts));
        }
    }
    if (reference == 0) {
        if (wait_for_ticks(1)) {                            // Czekamy na równe tyknięcie
            lapic_write(LAPIC_TIMER_INITIAL, 0xFFFFFFFF);
            if (wait_for_ticks(5)) {                        // 5 tyknięć po 10 ms
                elapsed = 0xFFFFFFFF - lapic_read(LAPIC_TIMER_CURRENT);
                measured_us = 50000;
                reference = "układ PIT";
            }
        }
        if (reference == 0) kprintf("Zegar: BŁĄD - układ PIT nie tyka (wyłączony przez firmware albo jego przerwanie do nas nie dociera)\n");
    }
    if (reference == 0) {
        lapic_write(LAPIC_TIMER_INITIAL, 0xFFFFFFFF);
        if (acpi_timer_wait_us(100000)) {
            elapsed = 0xFFFFFFFF - lapic_read(LAPIC_TIMER_CURRENT);
            measured_us = 100000;
            reference = "licznik ACPI";
        }
    }
    lapic_write(LAPIC_TIMER_INITIAL, 0);                    // Stop
    if (reference == 0) {
        // Nie mamy czym zmierzyć czasu. Lepszy zegar, który chodzi źle, niż żaden: bez tyknięć
        // nie działa ani planista, ani gra. Zakładamy magistralę 100 MHz - dokładność "na oko".
        kprintf("Zegar: BŁĄD - brak wzorca czasu (ani HPET, ani PIT, ani licznik ACPI); zgaduję szybkość licznika Local APIC\n");
        elapsed = 100000000 / 10;
        measured_us = 100000;
        reference = "zgadywanie";
    }
    kprintf("Zegar: licznik Local APIC zmierzony wzorcem: %s\n", reference);
    if (elapsed == 0 || elapsed == 0xFFFFFFFF) return 0;    // Licznik stoi albo się przekręcił

    // 2. Tyle jednostek licznika mieści się w jednym tyknięciu zegara systemowego
    unsigned int counts = exact_counts != 0 ? exact_counts : (unsigned int)((unsigned long long)elapsed * 1000000 / measured_us / hz);
    if (counts == 0) return 0;
    lapic_timer_counts_per_tick = counts;

    // 3. Start w trybie okresowym pod własnym wektorem. Stary zegar PIT przestaje być potrzebny.
    set_idt_gate(TIMER_VECTOR, (uptr)isr48);
    irq_disable(0);
    lapic_write(LAPIC_LVT_TIMER, TIMER_VECTOR | LVT_PERIODIC);
    lapic_write(LAPIC_TIMER_INITIAL, counts);
    return 1;
}

// Każdy procesor ma własny licznik i własne przerwanie zegara. Szybkość zmierzył już procesor
// startowy; magistrala jest wspólna, więc pozostałe biorą jego wynik.
void lapic_timer_start_this_cpu() {
    if (lapic_timer_counts_per_tick == 0) return;
    lapic_write(LAPIC_TIMER_DIVIDE, LAPIC_DIVIDE_BY_1);
    lapic_write(LAPIC_LVT_TIMER, TIMER_VECTOR | LVT_PERIODIC);
    lapic_write(LAPIC_TIMER_INITIAL, lapic_timer_counts_per_tick);
}

// Urządzenia PCI zapisane do wspólnej puli (opis na końcu pliku)
#define POOL_MAX 8
static IrqHandler pool_handlers[POOL_MAX];
static const char* pool_names[POOL_MAX];
static unsigned char pool_declared[POOL_MAX];   // Którą linię podało urządzenie w rejestrze "Interrupt Line"
static unsigned char pool_line[16];             // 1 = ta linia należy do puli PCI

void irqchip_report() {
    static const char* names[16] = { "zegar PIT", "klawiatura", "(kaskada PIC)", "", "", "", "", "", "zegar RTC", "ACPI", "", "", "mysz", "", "", "" };
    kprintf("[%u] Przerwania: pracuje %s\n", global_ticks, apic_mode ? "Local APIC + I/O APIC" : "stary układ PIC (8259)");
    if (apic_mode) {
        kprintf("      Local APIC nr %u, próg ważności %u; I/O APIC: %u wejść\n", lapic_read(LAPIC_ID) >> 24, lapic_read(LAPIC_TPR), ioapic_inputs);
    } else {
        kprintf("      maski: pierwszy układ 0x%08x, drugi układ 0x%08x (bit zgaszony = linia czynna)\n", port_byte_in(0x21), port_byte_in(0xA1));
    }
    for (unsigned int irq = 0; irq < 16; irq++) {
        if (!irq_enabled[irq]) continue;
        if (apic_mode) {
            kprintf("      linia %2u -> wejście %2u -> wektor %u, %s, przerwań: %u  %s\n", irq, irq_gsi[irq], IRQ_VECTOR_BASE + irq,
                    irq_level[irq] ? "poziomem" : "zboczem", irq_counts[irq], names[irq]);
        } else {
            kprintf("      linia %2u -> wektor %u, przerwań: %u  %s\n", irq, IRQ_VECTOR_BASE + irq, irq_counts[irq], names[irq]);
        }
        if (pool_line[irq]) kprintf("                 linia z puli PCI\n");
    }
    for (int i = 0; i < POOL_MAX; i++) {
        if (pool_handlers[i] != 0) kprintf("      urządzenie PCI: %s; według własnego rejestru zgłasza się linią %u\n", pool_names[i], pool_declared[i]);
    }
    msi_report();
}

// LINIE WSPÓLNE I PULA PCI
// Linia przerwania PCI to jeden przewód, do którego może być podpiętych kilka urządzeń.
// Procesor wie tylko, że "ktoś na linii 11 czegoś chce". Kto? Trzeba zapytać każdego.
//
// Do rozdziału 11.2 pytaliśmy urządzenia zapisane do TEJ linii, a numer linii braliśmy z rejestru
// "Interrupt Line" urządzenia. Po starcie z UEFI okazało się, że temu rejestrowi nie można ufać:
// to tylko notatka, którą firmware zostawia systemowi, a nie ustawienie sprzętu. Pod OVMF karta
// sieciowa ma w notatce linię 11, a zgłasza się linią 10. (Prawdziwą trasę opisują tablice ACPI
// w języku AML - metoda _PRT - do którego czytania potrzebny jest cały interpreter.)
// Robimy więc tak: wszystkie urządzenia PCI trafiają do JEDNEJ puli, a przerwanie na KTÓREJKOLWIEK
// linii, którą firmware zwykle przydziela urządzeniom PCI, odpytuje całą pulę. Kosztuje to kilka
// zbędnych pytań na przerwanie; w zamian nie musimy wiedzieć, którędy przerwanie przyszło.
extern uptr shared_stub_table[16];

// Linie, które chipsety PC przeznaczają dla PCI (pozostałe mają stałych, starych lokatorów)
static const unsigned char pci_candidate_lines[] = { 5, 9, 10, 11 };

static void pool_claim_line(unsigned int irq) {
    if (irq >= 16 || pool_line[irq] || irq_enabled[irq]) return;    // Już nasza albo ma innego lokatora
    pool_line[irq] = 1;
    // W trybie starych układów PIC o tym, czy linia działa zboczem, czy poziomem, decyduje rejestr
    // ELCR (porty 0x4D0 i 0x4D1, po jednym bicie na linię). BIOS ustawia go dla linii PCI sam;
    // firmware UEFI nie musi - a linia PCI potraktowana jak "zbocze" gubi przerwania.
    if (!apic_mode) {
        unsigned short port = irq < 8 ? 0x4D0 : 0x4D1;
        port_byte_out(port, port_byte_in(port) | (unsigned char)(1 << (irq & 7)));
    }
    set_idt_gate(IRQ_VECTOR_BASE + irq, shared_stub_table[irq]);
    irq_enable(irq);
}

int irq_attach(unsigned int irq, IrqHandler handler, const char* name) {
    for (int i = 0; i < POOL_MAX; i++) {
        if (pool_handlers[i] != 0) continue;
        pool_names[i] = name;
        pool_declared[i] = (unsigned char)irq;
        pool_handlers[i] = handler;
        // Linia z notatki urządzenia i wszystkie pozostałe linie PCI: słuchamy na każdej
        pool_claim_line(irq);
        for (unsigned int n = 0; n < sizeof(pci_candidate_lines); n++) pool_claim_line(pci_candidate_lines[n]);
        return 1;
    }
    return 0;
}

// Bezpiecznik. Linie PCI działają "poziomem": dopóki urządzenie nie zostanie obsłużone, linia
// zgłasza przerwanie bez końca. Jeśli na linii z puli siedzi urządzenie, do którego NIE MAMY
// sterownika, nikt go nie uciszy i procesor nie zrobi już nic innego. Dlatego linia, która
// zgłosiła się tysiące razy w ciągu jednego tyknięcia zegara, zostaje odcięta.
#define STORM_LIMIT 20000
static unsigned int storm_tick[16], storm_count[16];

void shared_irq_c(unsigned int irq) {
    int yield = 0;
    for (int i = 0; i < POOL_MAX; i++) {
        if (pool_handlers[i] != 0) yield |= pool_handlers[i]();
    }
    if (storm_tick[irq] != global_ticks) { storm_tick[irq] = global_ticks; storm_count[irq] = 0; }
    if (++storm_count[irq] > STORM_LIMIT) {
        irq_disable(irq);
        kprintf("[%u] Przerwania: linia %u zgłasza się bez przerwy i nikt jej nie ucisza - odcinam ją\n", global_ticks, irq);
    }
    irq_done(irq);                          // "Obsłużone" dopiero, gdy każde urządzenie zgasiło swoje zgłoszenie
    if (yield) task_yield();
}
