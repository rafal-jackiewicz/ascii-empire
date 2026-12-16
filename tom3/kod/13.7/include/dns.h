// --- PLIK: include/dns.h ---
// DNS: książka adresowa Internetu - z nazwy "debian.org" robi adres IP
#ifndef DNS_H_INCLUDED
#define DNS_H_INCLUDED

void dns_init(void);
// Zamienia nazwę (albo adres zapisany cyframi) na adres IP. Wołać tylko ze zwykłego wątku - czeka na odpowiedź.
// 1 = udało się. Powód niepowodzenia trafia do dziennika.
int dns_resolve(const char* name, unsigned int* address);
void dns_set_server(unsigned int ip, unsigned short port);  // Rozkaz "serwernazw"
void dns_lookup_order(const char* name);                    // Rozkaz "dns nazwa": pytanie w osobnym wątku
void dns_report(void);

#endif
