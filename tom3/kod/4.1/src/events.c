// --- PLIK: src/events.c ---
// Kolejka zdarzeń

#include "events.h"

// KOLEJKA ZDARZEŃ (EVENT QUEUE - KELNER)
#define MAX_EVENTS 256
volatile int event_queue[MAX_EVENTS];
volatile int eq_head = 0; // Tu przerwania dodają zdarzenia
volatile int eq_tail = 0; // Stąd Pętla Gry pobiera zdarzenia

// Kody zdarzeń (Nasze "zamówienia")


// Funkcja, której Przerwania używają, by zostawić "karteczkę"
void push_event(int event_id) {
    int next = (eq_head + 1) % MAX_EVENTS;  // Za końcem tablicy wracamy na jej początek
    if (next == eq_tail) return;            // Szpikulec pełny - gubimy zamówienie zamiast psuć kolejkę
    event_queue[eq_head] = event_id;
    eq_head = next;
}

// Funkcja, której Pętla Gry używa, by czytać "karteczki"
int pop_event() {
    if (eq_head == eq_tail) return 0; // Brak zdarzeń do obsłużenia
    int event_id = event_queue[eq_tail];
    eq_tail = (eq_tail + 1) % MAX_EVENTS;
    return event_id;
}
