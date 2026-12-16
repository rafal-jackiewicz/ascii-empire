// --- PLIK: include/chat.h ---
// Sala Narad: czat między Wodzami na niezawodnym połączeniu TCP
#ifndef CHAT_H_INCLUDED
#define CHAT_H_INCLUDED

#define CHAT_PORT 5000

void chat_init(void);                               // Okno i serwer narady na porcie 5000
void chat_say(const char* text);                    // Rozkaz "czat": nasza wypowiedź do wszystkich obecnych
void chat_join(unsigned int ip, unsigned short port);   // Rozkaz "dolacz": idziemy na cudzą naradę
void chat_leave(void);                              // Rozkaz "odejdz"
void chat_report(void);                             // Rozkaz "narada": kto jest w sali
void chat_toggle_window(void);

#endif
