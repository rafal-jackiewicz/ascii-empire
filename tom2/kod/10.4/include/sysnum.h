// --- PLIK: include/sysnum.h ---
// Okienko Podawcze: numery wywołań systemowych.
// Ten jeden plik dołączają OBIE strony: jądro i programy użytkownika. To cała "umowa" między nimi.
#ifndef SYSNUM_H_INCLUDED
#define SYSNUM_H_INCLUDED

#define SYS_LOG     1       // (tekst)        wypisz komunikat w dzienniku jądra
#define SYS_SLEEP   2       // (tyknięcia)    czekaj
#define SYS_LOOK    3       // (dx, dy)       rozejrzyj się: co leży na polu obok? (zwraca rodzaj terenu albo -1)
#define SYS_MOVE    4       // (kierunek)     ruch o jedno pole; zwraca 1, gdy się udał
#define SYS_BUILD   5       // ()             zbuduj osadę tam, gdzie stoisz; zwraca 1, gdy się udało
#define SYS_WHERE   6       // (&x, &y)       gdzie jestem? jądro wpisuje współrzędne pod podane adresy
#define SYS_TICKS   7       // ()             ile tyknięć zegara minęło od startu systemu
#define SYS_EXIT    8       // (kod)          zakończ program; kod trafi do tego, kto na niego czeka
#define SYS_SPAWN   9       // (nazwa)        uruchom inny program; zwraca jego numer albo 0
#define SYS_WAIT    10      // (numer)        czekaj na koniec uruchomionego programu; zwraca jego kod (-1 = zabity lub nie ma takiego)
#define SYS_ANNOUNCE 11     // (tekst)        ogłoszenie na ekranie gry

// Kierunki dla SYS_MOVE
#define DIR_NORTH   0
#define DIR_SOUTH   1
#define DIR_WEST    2
#define DIR_EAST    3

// Rodzaje terenu zwracane przez SYS_LOOK (te same liczby co w map.h jądra)
#define LAND_OCEAN     0
#define LAND_SAND      1
#define LAND_GRASS     2
#define LAND_FOREST    3
#define LAND_HILLS     4
#define LAND_MOUNTAIN  5
#define LOOK_BUILDING  0x100    // Dodawane do wyniku SYS_LOOK, gdy na polu coś już stoi
#define LOOK_RANGE     5        // Jak daleko sięga wzrok (w polach)

#endif
