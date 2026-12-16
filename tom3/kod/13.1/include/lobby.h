// --- PLIK: include/lobby.h ---
// Lobby: gry w tej samej sieci ogłaszają się co dwie sekundy i dzięki temu znajdują się same
#ifndef LOBBY_H_INCLUDED
#define LOBBY_H_INCLUDED

#define LOBBY_PLAYERS 4
#define LOBBY_NAME 24               // Imię Wodza: najwyżej 23 bajty UTF-8 i zero na końcu

void lobby_init(void);
void lobby_set_name(const char* name);      // Rozkaz "imie"
void lobby_report(void);                    // Rozkaz "lobby": spis graczy do dziennika
void lobby_toggle_window(void);
const char* lobby_my_name(void);            // Imię, którym się przedstawiamy
int lobby_count(void);                      // Ilu graczy widzimy (do panelu bocznego)
int lobby_give(int player, int amount);     // Złoto dla gracza nr 1..4, wprost na jego adres; 1 = wysłano

#endif
