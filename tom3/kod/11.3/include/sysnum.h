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
#define SYS_OPEN    12      // (ścieżka, tryb)        otwórz plik; zwraca deskryptor albo -1
#define SYS_READ    13      // (deskryptor, bufor, ile)   czytaj; zwraca liczbę bajtów
#define SYS_WRITE   14      // (deskryptor, bufor, ile)   pisz; zwraca liczbę bajtów
#define SYS_CLOSE   15      // (deskryptor)           zamknij plik
#define SYS_READDIR 16      // (ścieżka, numer, &pozycja) pozycja katalogu o podanym numerze; zwraca 1, gdy istnieje

// Sieć (rozdział 8.3). Gniazdo to mała liczba, jak deskryptor pliku; adres IP to jedna liczba 32-bitowa
// (10.0.2.2 = 0x0A000202). Wynik ujemny oznacza błąd.
#define SYS_CONNECT   17    // (adres IP, port)       połącz się; zwraca numer gniazda
#define SYS_LISTEN    18    // (port)                 zacznij przyjmować połączenia; zwraca numer gniazda
#define SYS_ACCEPT    19    // (gniazdo słuchacza)    odbierz połączenie; czeka najwyżej 5 s; -2 = nikt nie przyszedł
#define SYS_SEND      20    // (gniazdo, bufor, rozmiar) wyślij; zwraca liczbę przyjętych bajtów
#define SYS_RECV      21    // (gniazdo, bufor, rozmiar) odbierz; 0 = koniec strumienia, -2 = cisza przez 5 s
#define SYS_SHUT      22    // (gniazdo)              zamknij gniazdo

#define NET_ERROR    (-1)
#define NET_TIMEOUT  (-2)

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

// Tryby otwarcia pliku (można je łączyć znakiem |)
#define O_READ    1         // Będziemy czytać
#define O_WRITE   2         // Będziemy pisać
#define O_CREATE  4         // Jeśli pliku nie ma - utwórz go
#define O_TRUNC   8         // Jeśli plik istnieje - opróżnij go
#define O_APPEND  16        // Zacznij pisać od końca pliku

// Jedna pozycja w katalogu - w tej postaci jądro oddaje ją programom
#define VFS_NAME_MAX   32   // Najdłuższa nazwa pliku (razem z zerem na końcu)
typedef struct {
    char name[VFS_NAME_MAX];
    unsigned int size;
    int is_directory;
} DirEntry;

#endif
