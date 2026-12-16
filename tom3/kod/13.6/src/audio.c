// --- PLIK: src/audio.c ---
// Orkiestra. Dwie sprawy:
//   1. plik WAV -> dźwięk w formacie karty (inna częstotliwość, liczba kanałów i głębia to częsty przypadek),
//   2. mikser: kilka dźwięków naraz (muzyka i efekty) zsumowanych w jeden strumień,
//   3. wątek, który śpi do chwili, gdy karta skończy bufor, i dopisuje jej następne próbki.

#include "kprintf.h"
#include "timer.h"
#include "heap.h"
#include "vfs.h"
#include "task.h"
#include "sync.h"
#include "monitor.h"
#include "ac97.h"
#include "hda.h"
#include "sound.h"
#include "audio.h"

// KTÓRA KARTA GRA (rozdział 13.6). Orkiestra zna dwie: AC'97 z rozdziału 6 i HD Audio z rozdziału 13.
// Jeśli komputer ma obie, wybieramy starszą - tę, na której wszystko było dotąd sprawdzane.
static int card_ready() { return ac97_ready || hda_ready; }
static unsigned int card_rate() { return ac97_ready ? (ac97_rate ? ac97_rate : 48000) : HDA_RATE; }

static Sound sounds[SOUND_COUNT];

// =====================================================================
// 1. PLIK WAV
// Format RIFF: plik to nagłówek ("RIFF", długość, "WAVE"), a po nim KAWAŁKI. Każdy kawałek zaczyna się
// czteroliterową nazwą i długością - znany nam wzór "rodzaj, długość, treść". Interesują nas dwa:
//   "fmt "  - opis formatu próbek,
//   "data"  - same próbki.
// Inne kawałki (tytuł, wykonawca...) przeskakujemy.
// =====================================================================
static unsigned int read32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned int)p[3] << 24); }
static int tag(const unsigned char* p, const char* name) { return p[0] == name[0] && p[1] == name[1] && p[2] == name[2] && p[3] == name[3]; }

// Jedna próbka z pliku jako liczba 16-bitowa ze znakiem. 'frame' to numer ramki, 'channel' - kanału.
// Pliki 8-bitowe przechowują liczby BEZ znaku (cisza = 128); 16-bitowe - ze znakiem (cisza = 0).
static int source_sample(const unsigned char* data, const WavFormat* format, unsigned int frame, int channel) {
    if (channel >= format->channels) channel = 0;               // Plik mono: oba kanały biorą tę samą próbkę
    const unsigned char* p = data + frame * format->block_align + (unsigned int)channel * (format->bits / 8);
    if (format->bits == 8) return ((int)p[0] - 128) << 8;
    return (short)(p[0] | (p[1] << 8));
}

int sound_load_wav(const char* path, Sound* sound) {
    unsigned int size;
    unsigned char* file = (unsigned char*)vfs_load(path, &size, 8 * 1024 * 1024);
    if (file == 0) { kprintf("Orkiestra: nie udało się wczytać %s\n", path); return 0; }

    const char* problem = 0;
    const WavFormat* format = 0;
    const unsigned char* data = 0;
    unsigned int data_bytes = 0;
    if (size < 12 || !tag(file, "RIFF") || !tag(file + 8, "WAVE")) problem = "to nie jest plik WAV (brak napisów RIFF i WAVE)";

    // Wędrówka po kawałkach. Każda długość pochodzi z pliku, więc każdą sprawdzamy, zanim jej użyjemy.
    unsigned int offset = 12;
    while (problem == 0 && offset + 8 <= size) {
        unsigned int length = read32(file + offset + 4);
        if (length > size - offset - 8) { problem = "kawałek wystaje poza koniec pliku"; break; }
        if (tag(file + offset, "fmt ") && length >= sizeof(WavFormat)) format = (const WavFormat*)(file + offset + 8);
        if (tag(file + offset, "data")) { data = file + offset + 8; data_bytes = length; }
        offset += 8 + length + (length & 1);        // Kawałki o nieparzystej długości mają bajt dopełnienia
    }
    if (problem == 0 && (format == 0 || data == 0)) problem = "brak kawałka \"fmt \" albo \"data\"";
    if (problem == 0 && format->format != 1) problem = "plik jest skompresowany (obsługujemy tylko zwykłe próbki PCM)";
    if (problem == 0 && (format->channels < 1 || format->channels > 2)) problem = "obsługujemy pliki mono i stereo";
    if (problem == 0 && format->bits != 8 && format->bits != 16) problem = "obsługujemy próbki 8- i 16-bitowe";
    if (problem == 0 && (format->rate < 4000 || format->rate > 96000)) problem = "podejrzana częstotliwość próbkowania";
    if (problem == 0 && format->block_align != format->channels * (format->bits / 8)) problem = "niespójny opis formatu";
    if (problem != 0) { kprintf("Orkiestra: %s: %s\n", path, problem); free(file); return 0; }

    unsigned int source_frames = data_bytes / format->block_align;
    if (source_frames < 2) { kprintf("Orkiestra: %s jest pusty\n", path); free(file); return 0; }

    // PRZELICZANIE CZĘSTOTLIWOŚCI
    // Plik ma, powiedzmy, 22050 ramek na sekundę, a karta gra 48000. Na każdą ramkę WYJŚCIOWĄ pytamy:
    // w którym miejscu pliku wypada ten moment? Zwykle między dwiema ramkami źródłowymi - bierzemy więc
    // wartość pośrednią, proporcjonalnie do odległości (interpolacja liniowa).
    unsigned int out_rate = card_rate();
    unsigned int out_frames = (unsigned int)((unsigned long long)source_frames * out_rate / format->rate);
    short* frames = (short*)malloc(out_frames * 2 * sizeof(short));
    if (frames == 0) { kprintf("Orkiestra: brak pamięci na %s\n", path); free(file); return 0; }
    for (unsigned int i = 0; i < out_frames; i++) {
        unsigned long long position = (unsigned long long)i * format->rate;     // W jednostkach 1/out_rate ramki źródłowej
        unsigned int index = (unsigned int)(position / out_rate);
        int fraction = (int)(position % out_rate);                               // Jak daleko za ramką 'index' jesteśmy
        unsigned int next = index + 1 < source_frames ? index + 1 : index;
        for (int channel = 0; channel < 2; channel++) {
            int a = source_sample(data, format, index, channel), b = source_sample(data, format, next, channel);
            frames[i * 2 + channel] = (short)(a + (int)((long long)(b - a) * fraction / (int)out_rate));
        }
    }
    sound->frames = frames;
    sound->frame_count = out_frames;
    sound->file_rate = format->rate;
    sound->file_channels = format->channels;
    sound->file_bits = format->bits;
    kprintf("Orkiestra: %s: %u Hz, %s, %u bitów, %u ramek -> %u ramek po %u Hz (%u ms)\n", path, sound->file_rate,
            sound->file_channels == 2 ? "stereo" : "mono", sound->file_bits, source_frames, out_frames, out_rate, out_frames * 1000 / out_rate);
    free(file);                                 // Surowy plik nie jest już potrzebny
    return 1;
}

// Przybliżenie sinusa na liczbach całkowitych (wzór Bhaskary z VII wieku): dla t od 0 do 1
// sin(pi * t) ~ 16 t (1 - t) / (5 - 4 t (1 - t)). Błąd poniżej 0,2% - dla ucha bez znaczenia.
static int sine(int phase, int period, int amplitude) {
    int half = period / 2, sign = 1;
    if (phase >= half) { phase -= half; sign = -1; }
    int q = phase * (half - phase);
    return sign * (amplitude * 16 * q / (5 * half * half - 4 * q));
}

// Ton próbny z rozdziału 6.1 jako zwykły dźwięk w pamięci: 375 Hz przez 0,7 sekundy
static void make_tone(Sound* sound) {
    unsigned int rate = card_rate(), count = rate * 7 / 10;
    int period = (int)(rate / 375);
    sound->frames = (short*)malloc(count * 2 * sizeof(short));
    if (sound->frames == 0) return;
    for (unsigned int i = 0; i < count; i++) {
        short value = (short)sine((int)(i % (unsigned int)period), period, 8000);
        sound->frames[i * 2] = value;
        sound->frames[i * 2 + 1] = value;
    }
    sound->frame_count = count;
    sound->file_rate = rate; sound->file_channels = 2; sound->file_bits = 16;
}

// =====================================================================
// 2. MIKSER
// Karta gra JEDEN strumień próbek. Żeby muzyka i efekty brzmiały jednocześnie, trzeba je zmieszać -
// a mieszanie dźwięków to po prostu DODAWANIE próbek: dwie fale w powietrzu też się dodają.
// Każdy grany właśnie dźwięk to "głos": wskaźnik na dźwięk, miejsce, do którego doszliśmy, i głośność.
// Głosy zmienia pętla gry (audio_play), a czyta wątek orkiestry - być może na innym procesorze.
// =====================================================================
#define VOICES 8
#define MUSIC_VOICE 0                       // Głos nr 0 jest zarezerwowany dla muzyki (gra w pętli)

typedef struct {
    const Sound* sound;                     // 0 = głos wolny
    unsigned int position;                  // Numer następnej ramki do zagrania
    int volume;                             // 0-256; 256 = bez zmiany
    int loop;                               // 1 = po dojściu do końca zacznij od początku
} Voice;

static Spinlock audio_lock = SPINLOCK_INIT;
static Voice voices[VOICES];
static int master_volume = 200;             // Głośność całości, 0-256
static unsigned int sounds_started = 0, frames_mixed = 0, clipped_samples = 0;
static volatile int peak_level = 0;         // Największe wychylenie w ostatnim buforze (do wskaźnika w oknie)

// Wypełnia bufor karty mieszanką wszystkich głosów. Trzy kroki:
//   1. zerujemy "kocioł" - tablicę liczb 32-bitowych (suma kilku głosów nie mieści się w 16 bitach),
//   2. każdy głos dolewa swoje próbki, pomnożone przez swoją głośność,
//   3. wynik mnożymy przez głośność główną i OBCINAMY do zakresu 16 bitów.
static void fill_buffer(short* out, int count) {
    static int pot[AC97_FRAMES * 2];
    for (int i = 0; i < count * 2; i++) pot[i] = 0;

    spin_lock(&audio_lock);
    for (int v = 0; v < VOICES; v++) {
        Voice* voice = &voices[v];
        if (voice->sound == 0) continue;
        for (int i = 0; i < count; i++) {
            if (voice->position >= voice->sound->frame_count) {
                if (!voice->loop) { voice->sound = 0; break; }      // Dźwięk się skończył: głos jest wolny
                voice->position = 0;                                // Muzyka: od początku
            }
            pot[i * 2]     += voice->sound->frames[voice->position * 2] * voice->volume / 256;
            pot[i * 2 + 1] += voice->sound->frames[voice->position * 2 + 1] * voice->volume / 256;
            voice->position++;
        }
    }
    int volume = master_volume;
    spin_unlock(&audio_lock);

    // Obcinanie. Gdyby sumę większą niż 32767 po prostu wpisać do liczby 16-bitowej, "przekręciłaby się"
    // na wartość ujemną - słychać to jako głośny trzask. Obcięcie do granicy zakresu zniekształca dźwięk
    // dużo łagodniej. Liczymy obcięte próbki: jeśli jest ich dużo, mikser gra za głośno.
    int peak = 0;
    for (int i = 0; i < count * 2; i++) {
        int value = pot[i] * volume / 256;
        if (value > 32767)  { value = 32767;  clipped_samples++; }
        if (value < -32768) { value = -32768; clipped_samples++; }
        out[i] = (short)value;
        int magnitude = value < 0 ? -value : value;
        if (magnitude > peak) peak = magnitude;
    }
    peak_level = peak;
    frames_mixed += (unsigned int)count;
}

// WĄTEK ORKIESTRY: dopisz, ile trzeba, i śpij do następnego przerwania karty
// Od rozdziału 13.6 karty są dwie. Stara (AC'97) budzi nas przerwaniem po każdym buforze;
// nowa (HD Audio) pracuje bez przerwań, więc zaglądamy do niej co tyknięcie zegara.
static void orchestra_thread(void* arg) {
    (void)arg;
    while (1) {
        if (ac97_ready) {
            ac97_stream_fill(fill_buffer);
            sem_down(&ac97_buffer_done);
        } else {
            hda_stream_fill(fill_buffer);
            task_sleep(1);
        }
    }
}

int audio_available(int which) { return card_ready() && which >= 0 && which < SOUND_COUNT && sounds[which].frames != 0; }

// Gra dźwięk jako EFEKT: zajmuje wolny głos (nie zerowy - ten należy do muzyki). Gdy wszystkie są zajęte,
// wypiera ten, który jest najbliżej końca - jego urwanie będzie najmniej słyszalne.
void audio_play(int which) {
    if (!audio_available(which)) {
        kprintf("[%u] Orkiestra: nie mogę zagrać dźwięku nr %d (brak karty albo pliku)\n", global_ticks, which);
        return;
    }
    spin_lock(&audio_lock);
    int chosen = -1;
    unsigned int least_left = 0xFFFFFFFF;
    for (int v = 1; v < VOICES && chosen < 0; v++) if (voices[v].sound == 0) chosen = v;
    if (chosen < 0) {
        for (int v = 1; v < VOICES; v++) {
            unsigned int left = voices[v].sound->frame_count - voices[v].position;
            if (left < least_left) { least_left = left; chosen = v; }
        }
    }
    voices[chosen].sound = &sounds[which];
    voices[chosen].position = 0;
    voices[chosen].volume = 256;
    voices[chosen].loop = 0;
    sounds_started++;
    spin_unlock(&audio_lock);
}

// Efekt dźwiękowy gry: z karty, jeśli jest; inaczej po staremu, z głośniczka
void sound_effect(int which, unsigned int fallback_frequency, int fallback_ticks) {
    if (audio_available(which)) audio_play(which);
    else beep(fallback_frequency, fallback_ticks);
}

int audio_music_playing() { return voices[MUSIC_VOICE].sound != 0; }

void audio_music(int on) {
    if (on && !audio_available(SOUND_MUSIC)) return;
    spin_lock(&audio_lock);
    voices[MUSIC_VOICE].sound = on ? &sounds[SOUND_MUSIC] : 0;
    voices[MUSIC_VOICE].position = 0;
    voices[MUSIC_VOICE].volume = 150;       // Muzyka gra ciszej niż efekty: jest tłem
    voices[MUSIC_VOICE].loop = 1;
    spin_unlock(&audio_lock);
    kprintf("[%u] Orkiestra: muzyka %s\n", global_ticks, on ? "gra (w pętli)" : "ucichła");
}

void audio_change_volume(int delta) {
    spin_lock(&audio_lock);
    master_volume += delta;
    if (master_volume < 0) master_volume = 0;
    if (master_volume > 256) master_volume = 256;
    spin_unlock(&audio_lock);
}

int audio_volume() { return master_volume; }
int audio_peak() { return peak_level; }
int audio_active_voices() {
    int count = 0;
    for (int v = 0; v < VOICES; v++) if (voices[v].sound != 0) count++;
    return count;
}

void audio_report() {
    ac97_report();
    if (!card_ready()) return;
    kprintf("      mikser: głośność %d/256, czynnych głosów %d z %d, muzyka %s; rozpoczętych efektów %u, zmieszanych ramek %u (%u ms), obciętych próbek %u\n",
            master_volume, audio_active_voices(), VOICES, audio_music_playing() ? "gra" : "nie gra", sounds_started, frames_mixed,
            frames_mixed / (card_rate() / 1000), clipped_samples);
    for (int i = 0; i < SOUND_COUNT; i++) {
        if (sounds[i].frames == 0) { kprintf("      %d. %-12s BRAK\n", i, sounds[i].name); continue; }
        kprintf("      %d. %-12s %6u ms; plik: %u Hz, %s, %d bitów\n", i, sounds[i].name, sounds[i].frame_count * 1000 / card_rate(),
                sounds[i].file_rate, sounds[i].file_channels == 2 ? "stereo" : "mono", sounds[i].file_bits);
    }
}

void audio_init() {
    static const char* names[SOUND_COUNT] = { "ton próbny", "fanfara.wav", "moneta.wav", "miecz.wav", "muzyka.wav" };
    for (int i = 0; i < SOUND_COUNT; i++) sounds[i].name = names[i];
    if (!card_ready()) return;
    make_tone(&sounds[SOUND_TONE]);
    sound_load_wav("/boot/fanfara.wav", &sounds[SOUND_FANFARE]);
    sound_load_wav("/boot/moneta.wav", &sounds[SOUND_COIN]);
    sound_load_wav("/boot/miecz.wav", &sounds[SOUND_SWORD]);
    sound_load_wav("/boot/muzyka.wav", &sounds[SOUND_MUSIC]);
    task_create("orkiestra", orchestra_thread, 0);
}
