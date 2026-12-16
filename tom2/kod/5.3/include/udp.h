// --- PLIK: include/udp.h ---
#ifndef UDP_H_INCLUDED
#define UDP_H_INCLUDED

void send_internet_trade_offer(unsigned int target_ip);
int receive_internet_trade_offer();   // Zwraca ilość złota z odebranej paczki albo 0

#endif
