// --- PLIK: include/audio.h ---
// Orkiestra: dźwięki wczytane z plików WAV i wątek, który podaje je karcie
#ifndef AUDIO_H_INCLUDED
#define AUDIO_H_INCLUDED

// Dźwięk gotowy do grania: zawsze w formacie karty (stereo, 16 bitów ze znakiem, częstotliwość karty),
// niezależnie od tego, jaki format miał plik. Przeliczamy raz, przy wczytaniu.
typedef struct {
    const char* name;
    short* frames;                  // Ramki stereo: lewy, prawy, lewy, prawy...
    unsigned int frame_count;
    // Jak wyglądał plik (do raportu)
    unsigned int file_rate;
    int file_channels, file_bits;
} Sound;

// Nagłówek opisu formatu w pliku WAV (zawartość kawałka "fmt ")
typedef struct {
    unsigned short format;          // 1 = zwykłe próbki (PCM); inne wartości oznaczają kompresję
    unsigned short channels;        // 1 = mono, 2 = stereo
    unsigned int   rate;            // Próbek na sekundę
    unsigned int   bytes_per_second;
    unsigned short block_align;     // Bajtów na jedną ramkę (wszystkie kanały)
    unsigned short bits;            // Bitów na próbkę: 8 albo 16
} __attribute__((packed)) WavFormat;

#define SOUND_TONE     0            // Ton próbny 375 Hz (wytworzony w pamięci, nie z pliku)
#define SOUND_FANFARE  1            // fanfara.wav
#define SOUND_COIN     2            // moneta.wav
#define SOUND_SWORD    3            // miecz.wav
#define SOUND_MUSIC    4            // muzyka.wav
#define SOUND_COUNT    5

void audio_init();                  // Wczytuje dźwięki i uruchamia wątek orkiestry
int  sound_load_wav(const char* path, Sound* sound);    // 1 = wczytano i przeliczono
void audio_play(int which);         // Gra wskazany dźwięk od początku (zastępuje grany dotąd)
void audio_report();                // Klawisz Home

#endif
