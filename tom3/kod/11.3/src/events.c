// --- PLIK: src/events.c ---
// Kolejka zdarzeń

#include "events.h"
#include "irq.h"
#include "sync.h"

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
//
// Od rozdziału 7 karteczki zostawia też wątek poczmistrza - a on może pracować na INNYM procesorze.
// Wyłączenie przerwań chroni tylko przed tym, co dzieje się na naszym procesorze; przed sąsiadem
// chroni dopiero blokada. Spinlock robi jedno i drugie naraz.
static Spinlock event_lock = SPINLOCK_INIT;

void push_event(int event_id) {
    spin_lock(&event_lock);
    int next = (eq_head + 1) % MAX_EVENTS;  // Za końcem tablicy wracamy na jej początek
    if (next != eq_tail) {                  // Szpikulec pełny? Gubimy zamówienie zamiast psuć kolejkę
        event_queue[eq_head] = event_id;
        eq_head = next;
    }
    spin_unlock(&event_lock);
}

// Funkcja, której Pętla Gry używa, by czytać "karteczki"
int pop_event() {
    if (eq_head == eq_tail) return 0; // Brak zdarzeń do obsłużenia (zerknięcie bez blokady nie szkodzi: najwyżej wrócimy za klatkę)
    spin_lock(&event_lock);
    int event_id = 0;
    if (eq_head != eq_tail) {
        event_id = event_queue[eq_tail];
        eq_tail = (eq_tail + 1) % MAX_EVENTS;
    }
    spin_unlock(&event_lock);
    return event_id;
}
