// --- PLIK: include/events.h ---
#ifndef EVENTS_H_INCLUDED
#define EVENTS_H_INCLUDED

// Kody zdarzeń (Nasze "zamówienia")
#define EV_MOVE_UP 1
#define EV_MOVE_DOWN 2
#define EV_MOVE_LEFT 3
#define EV_MOVE_RIGHT 4
#define EV_BUILD_CITY 5
#define EV_RECRUIT 6
#define EV_SAVE 7
#define EV_LOAD 8
#define EV_TRADE 9
#define EV_TEST_DIV0 10   // Klawisz 0: celowe dzielenie przez zero
#define EV_TEST_UD 11     // Klawisz U: celowy nieznany rozkaz
#define EV_TEST_PMM 12    // Klawisz M: test zarządcy ramek
#define EV_TEST_VMM 13    // Klawisz P: jedna ramka pod dwoma adresami
#define EV_TEST_HEAP 15   // Klawisz F: test obciążeniowy sterty
#define EV_HORDE 16       // Klawisz H: pobór 300 wojowników
#define EV_DISBAND 17     // Klawisz X: rozpuszczenie armii
#define EV_TEST_OVERFLOW 18  // Klawisz O: celowe przepełnienie bufora
#define EV_TEST_DOUBLE 19    // Klawisz D: celowe podwójne zwolnienie
#define EV_GREEDY 20      // Klawisz Z: wątek-zachłanny, który nie oddaje procesora
#define EV_INVADE 21      // Klawisz J: najazd Barbarzyńców
#define EV_AI_MODE 22     // Klawisz G: A* w wątku / w pętli gry
#define EV_TAXES 23       // Klawisz K: pobór podatków (pokaz wyścigu)
#define EV_DEADLOCK 24    // Klawisz Y: pokaz zakleszczenia
#define EV_USER_1 31       // Klawisz 1: wędrowiec
#define EV_USER_2 32       // Klawisz 2: buntownik - rozkaz cli
#define EV_USER_3 33       // Klawisz 3: szpieg - zły adres w wywołaniu systemowym
#define EV_USER_4 34       // Klawisz 4: buntownik - zapis do pamięci jądra
#define EV_USER_5 35       // Klawisz 5: pechowiec - pusty wskaźnik
#define EV_USER_MEMORY 36  // Klawisz 6: raport "osobne światy"
#define EV_USER_7 37       // Klawisz 7: plik, który nie jest programem
#define EV_USER_8 38       // Klawisz 8: buntownik - zapis do własnego kodu
#define EV_USER_9 39       // Klawisz 9: sztuczna inteligencja "ostrożna"
#define EV_USER_MINUS 40   // Klawisz -: sztuczna inteligencja "agresywna"
#define EV_TOURNAMENT 41   // Klawisz =: turniej dwóch sztucznych inteligencji
#define EV_CLEANUP_TEST 42 // Klawisz Tab: test sprzątania po programach
#define EV_LIST_FILES 43   // Klawisz F1: spis plików
#define EV_FILE_TEST 44    // Klawisz F2: test systemu plików
#define EV_SCRIBE 45       // Klawisz F3: program "kronikarz" (pisze do pliku)
#define EV_CACHE_TOGGLE 46 // Klawisz F4: pamięć podręczna bloków wł./wył.
#define EV_AHCI_REPORT 50  // Klawisz F5: raport o kontrolerze AHCI
#define EV_DISK_RACE 51    // Klawisz F6: Wyścig Magazynierów (pomiar szybkości dysku)
#define EV_SPREAD 60       // Klawisz V: programy na dowolnym procesorze / tylko na procesorze 0
#define EV_TLB_DEMO 61     // Klawisz I: pokaz "Plotka" - nieaktualny wpis TLB na innym procesorze
#define EV_COUNCIL 62      // Klawisz E: narada strategów - pomiar na programach użytkownika
#define EV_WINDOW_1 69      // Klawisz [: okno "Dyplomacja"
#define EV_WINDOW_2 70      // Klawisz ]: okno "Miasto"
#define EV_SOUND_REPORT 74   // Klawisz Home: raport o karcie dźwiękowej
#define EV_SOUND_TONE 75     // Klawisz PageUp: ton próbny
#define EV_SOUND_FANFARE 76  // Klawisz PageDown: fanfara z pliku WAV
#define EV_SOUND_COIN 77     // Klawisz End: brzęk monety (plik stereo)
#define EV_SOUND_SWORD 78    // Klawisz Insert: szczęk miecza (plik 8-bitowy)
#define EV_SOUND_MUSIC 79    // Klawisz Delete: muzyka
#define EV_COMMAND 80        // Spacja: Kancelaria z gotowym do pisania polem rozkazu
#define EV_THREADS_WINDOW 73 // Klawisz `: okno z listą wątków
#define EV_WINDOW_3 72      // Klawisz \: okno "Kancelaria"
#define EV_WINDOWS_REPORT 71 // Klawisz ,: spis otwartych okien
#define EV_PARTIAL 68       // Klawisz .: następny sposób wysyłania obrazu na kartę (cały / porównanie / ślad zmian)
#define EV_FONT_DEMO 67     // Klawisz ': próba pisma - napisy w kilku alfabetach i dwóch rozmiarach
#define EV_TILES_TOGGLE 66  // Klawisz ;: mapa z kafelków albo po staremu, z kwadratów i liter
#define EV_SCREEN_REPORT 65 // Klawisz /: raport o trybie graficznym i czasie klatki
#define EV_USB_PROBE 64    // Klawisz A: sonda - seria poleceń próbnych do kontrolera USB
#define EV_USB_REPORT 63   // Klawisz W: raport o kontrolerze USB i jego portach
#define EV_WORKERS 59      // Klawisz C: rachmistrze - pomiar przyspieszenia na wielu procesorach
#define EV_CPU_REPORT 58   // Klawisz F12: raport o procesorach
#define EV_CALENDAR 56     // Klawisz F11: kalendarz
#define EV_QUIT 57         // Klawisz Q: pytanie o zakończenie gry
#define EV_CLOCK_REPORT 55 // Klawisz F10: raport o zegarach
#define EV_IRQ_REPORT 54   // Klawisz F9: raport o układzie przerwań
#define EV_ACPI_REPORT 53  // Klawisz F8: raport z tablic ACPI
#define EV_LEAGUE 52       // Klawisz F7: Wielki Turniej - zawodnicy wczytywani z dysku
#define EV_MENU_ACCEPT 47  // Enter: zatwierdzenie wyboru na ekranie archiwum
#define EV_MENU_CANCEL 48  // Esc: zamknięcie ekranu archiwum
#define EV_MENU_DELETE 49  // Backspace: usunięcie wybranego zapisu
#define EV_TEST_NULL 14   // Klawisz N: celowy zapis przez pusty wskaźnik

// Znak wpisany z klawiatury w trybie tekstowym: zdarzenie o numerze EV_CHAR_BASE + kod znaku (Unicode)
#define EV_CHAR_BASE 0x10000

void push_event(int event_id);   // Wołają przerwania, a od rozdziału 5 także pętla gry (przyciski w oknach)
int pop_event();                 // Woła pętla gry; 0 = brak zdarzeń

#endif
