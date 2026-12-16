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

void irqchip_report();                  // Wypisuje stan układu i tabelę tras (klawisz F9)

#endif
