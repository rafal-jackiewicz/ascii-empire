// --- PLIK: include/ac97.h ---
// Orkiestra Dworska: karta dźwiękowa w standardzie AC'97
#ifndef AC97_H_INCLUDED
#define AC97_H_INCLUDED

#include "sync.h"

// REJESTRY MIKSERA (pierwszy zakres portów, "NAM"): głośność i ustawienia przetwornika.
// Wszystkie mają 16 bitów; podajemy przesunięcie od początku zakresu.
#define AC97_RESET            0x00      // Zapis czegokolwiek przywraca ustawienia fabryczne
#define AC97_MASTER_VOLUME    0x02      // Głośność główna: 0 = najgłośniej, bit 15 = wyciszenie
#define AC97_PCM_VOLUME       0x18      // Głośność naszego strumienia próbek: 0x0808 = bez zmiany (0 dB)
#define AC97_EXT_AUDIO_ID     0x28      // Bit 0: przetwornik umie zmieniać częstotliwość próbkowania
#define AC97_EXT_AUDIO_CTRL   0x2A      // Bit 0: włącza zmienną częstotliwość
#define AC97_DAC_RATE         0x2C      // Częstotliwość próbkowania odtwarzania, w hercach
#define AC97_VENDOR_ID1       0x7C      // Kto wyprodukował przetwornik (dwa rejestry)
#define AC97_VENDOR_ID2       0x7E

// REJESTRY STEROWANIA PRZESYŁANIEM (drugi zakres portów, "NABM"). Kanał odtwarzania zaczyna się od 0x10.
#define AC97_PO_BDBAR         0x10      // Adres FIZYCZNY listy buforów (32 bity)
#define AC97_PO_CIV           0x14      // Numer bufora odtwarzanego w tej chwili (8 bitów)
#define AC97_PO_LVI           0x15      // Numer ostatniego bufora, który wolno odtworzyć (8 bitów)
#define AC97_PO_STATUS        0x16      // Stan (16 bitów): bit 0 = stoi, bit 2 = doszedł do ostatniego, bit 3 = skończył bufor
#define AC97_PO_PICB          0x18      // Ile próbek zostało w bieżącym buforze (16 bitów)
#define AC97_PO_CONTROL       0x1B      // Sterowanie (8 bitów): bit 0 = graj, bit 1 = reset, bit 2 i 4 = zgody na przerwania
#define AC97_GLOBAL_CONTROL   0x2C      // 32 bity: bit 1 = wyjście z "zimnego resetu"
#define AC97_GLOBAL_STATUS    0x30      // 32 bity: bit 8 = przetwornik gotowy

#define AC97_BUFFERS          32        // Lista ma zawsze 32 pozycje
#define AC97_FRAMES           1024      // Jeden bufor = strona pamięci = 1024 ramki stereo po 4 bajty
#define AC97_RATE             48000     // Częstotliwość, o którą prosimy

// Pozycja listy buforów: gdzie leżą próbki, ile ich jest i co zrobić po odtworzeniu
typedef struct {
    unsigned int address;               // Adres FIZYCZNY bufora
    unsigned short samples;             // Liczba PRÓBEK (nie bajtów i nie ramek): ramka stereo to dwie próbki
    unsigned short flags;               // Bit 15: zgłoś przerwanie po tym buforze
} __attribute__((packed)) Ac97BufferEntry;

extern int ac97_ready;                  // 1 = karta znaleziona i gotowa do grania
extern unsigned int ac97_rate;          // Częstotliwość próbkowania, którą karta naprawdę ustawiła

void ac97_init();                       // Szuka karty, budzi przetwornik, ustawia głośność i częstotliwość
void ac97_report();                     // Stan karty (część raportu spod klawisza Home)

// Strumień: dopisuje do koła buforów tyle, by mieć zapas; próbki dostarcza funkcja 'fill'.
// Pierwsze wywołanie uruchamia odtwarzanie.
void ac97_stream_fill(void (*fill)(short* frames, int count));
extern Semaphore ac97_buffer_done;      // Podnoszony, gdy karta skończy bufor (jest miejsce na następny)

#endif
