// --- PLIK: include/rtc.h ---
// Kalendarz: zegar czasu rzeczywistego (RTC), czas systemowy i pory roku w grze
#ifndef RTC_H_INCLUDED
#define RTC_H_INCLUDED

typedef struct {
    int year, month, day;           // Miesiąc 1-12, dzień 1-31
    int hour, minute, second;
} DateTime;

int  rtc_read(DateTime* now);       // Odczyt z układu RTC; 1 = wynik wygląda sensownie

void calendar_init();               // Czyta RTC raz, przy starcie; dalej czas liczymy tyknięciami
void clock_now(DateTime* now);      // Prawdziwa data i godzina
unsigned int game_turn();           // Numer tury: który dzień gry właśnie trwa (liczony od 1)
void game_date(DateTime* date);     // Data w świecie gry: jeden dzień gry na sekundę prawdziwego czasu

#define SEASON_SPRING 0
#define SEASON_SUMMER 1
#define SEASON_AUTUMN 2
#define SEASON_WINTER 3
int season_now();                   // Pora roku w świecie gry
const char* season_name(int season);
const char* month_name(int month);  // W dopełniaczu: "marca", "kwietnia"...

void calendar_report();             // Do dziennika (klawisz F11)

#endif
