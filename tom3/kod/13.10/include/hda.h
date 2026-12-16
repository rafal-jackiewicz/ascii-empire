// --- PLIK: include/hda.h ---
// Karta dźwiękowa HD Audio (rozdział 13.5): kontroler, kodeki i mapa ich budowy
#ifndef HDA_H
#define HDA_H

#define HDA_CODECS_MAX  4
#define HDA_WIDGETS_MAX 64
#define HDA_INPUTS_MAX  8
#define HDA_PATH_MAX    5

// Jeden klocek kodeka
typedef struct {
    unsigned int caps;                  // Możliwości; rodzaj klocka w bitach 20-23
    unsigned int config;                // Dla gniazd: co to za gniazdo i gdzie jest
    unsigned int pin_caps;              // Dla gniazd: czy umie być wyjściem, czy ma włącznik wzmacniacza
    unsigned char type;                 // 0 przetwornik do głośników, 1 z mikrofonu, 2 mikser, 3 przełącznik, 4 gniazdo...
    unsigned char input_count;
    unsigned char inputs[HDA_INPUTS_MAX];   // Numery klocków, z których ten może brać sygnał
} HdaWidget;

typedef struct {
    unsigned int address;               // Adres kodeka na łączu (0-14)
    unsigned int vendor;                // Producent (górne 16 bitów) i model (dolne)
    unsigned int audio_group;           // Numer widżetu "grupa funkcji dźwiękowych"
    unsigned int first_widget, widget_count;
    HdaWidget widgets[HDA_WIDGETS_MAX];
    unsigned char output_path[HDA_PATH_MAX];    // Droga dźwięku: [0] = gniazdo, ostatni = przetwornik
    int output_path_length;             // 0 = drogi nie znaleziono
} HdaCodec;

typedef struct {
    int present;
    unsigned int output_streams, input_streams;
    unsigned int codec_count;
    HdaCodec codecs[HDA_CODECS_MAX];
} HdaInfo;

extern HdaInfo hda_info;
extern int hda_prefer_headphones;       // 1 = szukaj drogi najpierw do słuchawek, potem do głośnika
void hda_init();                        // Reset kontrolera, pierścienie rozkazów, opis każdego kodeka
void hda_report();                      // Rozkaz "hda"

// Granie (rozdział 13.6) - te same usługi, które wątkowi orkiestry daje sterownik AC'97
#define HDA_RATE 48000
extern int hda_ready;                   // 1 = kodek i strumień ustawione
void hda_stream_fill(void (*fill)(short* frames, int count));       // Dopisuje bufory przed kontrolerem; pierwsze wywołanie uruchamia strumień
unsigned int hda_position();            // Pozycja kontrolera w kole buforów (bajty)
#define HDA_VOLUME_MAX     10           // Skala głośności: 10 = pełna siła przetwornika (0 dB), krok skali = 3 dB
#define HDA_VOLUME_DEFAULT 8            // Na start 6 dB poniżej pełnej siły
int hda_set_volume(int level);          // Rozkaz "glosnosc N"; zwraca ustawiony poziom

#endif
