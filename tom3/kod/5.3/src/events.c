// --- PLIK: src/events.c ---
// Kolejka zdarzeń

#include "events.h"
#include "irq.h"

// KOLEJKA ZDARZEŃ (EVENT QUEUE - KELNER)
#define MAX_EVENTS 256
volatile int event_queue[MAX_EVENTS];
volatile int eq_head = 0; // Tu przerwania dodają zdarzenia
volatile int eq_tail = 0; // Stąd Pętla Gry pobiera zdarzenia

// Kody zdarzeń (Nasze "zamówienia")


// Funkcja, której Przerwania używają, by zostawić "karteczkę"
// Od rozdziału 5 karteczki zostawiają nie tylko przerwania, ale i pętla gry (kliknięty przycisk
// zgłasza to samo zdarzenie co klawisz). Gdyby przerwanie klawiatury wskoczyło w środek takiego
// dopisywania, oba wpisy trafiłyby w to samo miejsce. Na czas dopisania wyłączamy więc przerwania.
void push_event(int event_id) {
    unsigned int flags = irq_save();
    int next = (eq_head + 1) % MAX_EVENTS;  // Za końcem tablicy wracamy na jej początek
    if (next != eq_tail) {                  // Szpikulec pełny? Gubimy zamówienie zamiast psuć kolejkę
        event_queue[eq_head] = event_id;
        eq_head = next;
    }
    irq_restore(flags);
}

// Funkcja, której Pętla Gry używa, by czytać "karteczki"
int pop_event() {
    if (eq_head == eq_tail) return 0; // Brak zdarzeń do obsłużenia
    int event_id = event_queue[eq_tail];
    eq_tail = (eq_tail + 1) % MAX_EVENTS;
    return event_id;
}
