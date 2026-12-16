// --- PLIK: include/irqchip.h ---
// Nowy Herold: jedna warstwa nad dwoma rodzajami układów przerwań.
// Reszta jądra mówi "włącz linię 1" i "obsłużyłem linię 1"; to, czy pod spodem pracuje
// stary układ PIC, czy para Local APIC + I/O APIC, wie tylko plik irqchip.c.
#ifndef IRQCHIP_H_INCLUDED
#define IRQCHIP_H_INCLUDED

#define IRQ_VECTOR_BASE 0x20            // Linia nr n trafia do wektora 0x20 + n (jak od tomu 1)
#define SPURIOUS_VECTOR 0xFF            // Wektor "fałszywego alarmu" Local APIC

extern int apic_mode;                   // 1 = pracujemy na APIC, 0 = na starym PIC

// Wybiera i uruchamia układ przerwań. 'allow_apic' = 0 wymusza stary PIC (tryb zgodności).
// Wołać po acpi_init(), przed włączeniem przerwań.
void irqchip_init(int allow_apic);

void irq_enable(unsigned int irq);      // Od teraz linia 'irq' (0-15) może budzić procesor
void irq_done(unsigned int irq);        // "Obsłużone" (EOI) - wołać w każdej procedurze przerwania
void irq_disable(unsigned int irq);     // Wycisza linię

// Linia wspólna: kilka urządzeń PCI na jednym przerwaniu. Każde zapisuje swoją funkcję;
// gdy linia się odezwie, wołamy wszystkie po kolei. Funkcja sama sprawdza w rejestrach
// SWOJEGO urządzenia, czy to ono wołało. Zwraca 1, jeśli obudziła wątek, który powinien
// dostać procesor od razu (jak dysk w tomie 2), albo 0.
typedef int (*IrqHandler)(void);
int irq_attach(unsigned int irq, IrqHandler handler, const char* name);   // 1 = zapisano, 0 = brak miejsca

// --- Licznik wbudowany w Local APIC (rozdział 1.3) ---
#define TIMER_VECTOR 0x30               // Wektor przerwania licznika Local APIC
extern unsigned int lapic_timer_counts_per_tick;    // Wynik kalibracji: ile jednostek licznika mieści jedno tyknięcie

// Mierzy szybkość licznika Local APIC i uruchamia go jako zegar systemowy o podanej częstotliwości.
// Zwraca 1, gdy się udało (wtedy stary zegar PIT zostaje wyciszony).
int lapic_timer_start(unsigned int hz);
unsigned int lapic_id();                // Numer Local APIC procesora, który to woła
void lapic_enable_this_cpu();           // Włącza Local APIC bieżącego procesora (woła go każdy budzony procesor)
void lapic_send_ipi(unsigned int apic_id, unsigned int command);    // Przerwanie od procesora do procesora
void lapic_timer_start_this_cpu();       // Uruchamia licznik na procesorze, który to woła (ta sama szybkość co na startowym)
void lapic_done();                      // "Obsłużone" dla przerwań, które rodzą się w samym Local APIC

void irqchip_report();                  // Wypisuje stan układu i tabelę tras (klawisz F9)

#endif
