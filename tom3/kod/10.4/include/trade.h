// --- PLIK: include/trade.h ---
// Handel złotem przez sieć (od tomu 1): na razie po staremu, ręcznie sklejaną kopertą UDP
#ifndef TRADE_H_INCLUDED
#define TRADE_H_INCLUDED

void trade_init(void);
void trade_send_gold(void);             // Klawisz T: 50 sztuk złota do wszystkich w sieci
int trade_take_received(void);          // Pętla gry: ile złota przyszło od ostatniego pytania (0 = nic)

#endif
