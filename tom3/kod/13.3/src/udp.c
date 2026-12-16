// --- PLIK: src/udp.c ---
// UDP: porty. Adres IP doprowadza pakiet do komputera; numer portu - do właściwego programu na nim.

#include "udp.h"
#include "sync.h"
#include "timer.h"
#include "kprintf.h"

#define MAX_BINDINGS 8
static struct { unsigned short port; UdpHandler handler; const char* name; unsigned int count; } bindings[MAX_BINDINGS];
static int binding_count = 0;
static Spinlock udp_lock = SPINLOCK_INIT;
static unsigned int datagrams_in = 0, datagrams_out = 0, bad_length = 0, bad_checksum = 0, no_listener = 0;

int udp_bind(unsigned short port, UdpHandler handler, const char* name) {
    int ok = 0;
    spin_lock(&udp_lock);
    int taken = 0;
    for (int i = 0; i < binding_count; i++) if (bindings[i].port == port) taken = 1;
    if (!taken && binding_count < MAX_BINDINGS) {
        bindings[binding_count].port = port;
        bindings[binding_count].handler = handler;
        bindings[binding_count].name = name;
        bindings[binding_count].count = 0;
        binding_count++;
        ok = 1;
    }
    spin_unlock(&udp_lock);
    return ok;
}

// Pseudonagłówek to 12 bajtów, których w pakiecie NIE MA: adres nadawcy, adres adresata, zero,
// numer protokołu i długość. Dodajemy je do sumy "na niby" - po obu stronach tak samo.
unsigned int transport_sum(unsigned int source_ip, unsigned int destination_ip, unsigned char protocol, int length) {
    return (source_ip >> 16) + (source_ip & 0xFFFF) + (destination_ip >> 16) + (destination_ip & 0xFFFF) + protocol + (unsigned int)length;
}

// Nagłówek UDP ma 8 bajtów: port nadawcy, port adresata, długość (nagłówek + dane), suma kontrolna
void udp_send_from(NetBuf* buffer, unsigned int source_ip, unsigned int destination_ip, unsigned short source_port, unsigned short destination_port) {
    unsigned char* h = netbuf_push(buffer, UDP_HEADER);
    if (h == 0) { netbuf_free(buffer); return; }
    put16(h, source_port);
    put16(h + 2, destination_port);
    put16(h + 4, (unsigned short)buffer->length);
    put16(h + 6, 0);
    unsigned short sum = net_checksum(h, buffer->length, transport_sum(source_ip, destination_ip, IP_PROTOCOL_UDP, buffer->length));
    // W UDP zero w polu sumy znaczy "nadawca sumy nie policzył". Gdy prawdziwa suma wychodzi zero,
    // wpisuje się więc 0xFFFF - w tej arytmetyce to ta sama liczba.
    put16(h + 6, sum == 0 ? 0xFFFF : sum);
    datagrams_out++;
    ip_send_from(buffer, source_ip, destination_ip, IP_PROTOCOL_UDP);
}

void udp_send(NetBuf* buffer, unsigned int destination_ip, unsigned short source_port, unsigned short destination_port) {
    udp_send_from(buffer, net_ip, destination_ip, source_port, destination_port);
}

static void udp_input(NetBuf* buffer, unsigned int source_ip, unsigned int destination_ip) {
    const unsigned char* h = buffer->data;
    datagrams_in++;
    int length = (buffer->length >= UDP_HEADER) ? get16(h + 4) : 0;
    if (length < UDP_HEADER || length > buffer->length) { bad_length++; netbuf_free(buffer); return; }
    buffer->length = length;
    if (get16(h + 6) != 0 && net_checksum(h, length, transport_sum(source_ip, destination_ip, IP_PROTOCOL_UDP, length)) != 0) {
        bad_checksum++;
        netbuf_free(buffer);
        return;
    }
    unsigned short source_port = get16(h), destination_port = get16(h + 2);

    UdpHandler handler = 0;
    spin_lock(&udp_lock);
    for (int i = 0; i < binding_count; i++) {
        if (bindings[i].port == destination_port) { handler = bindings[i].handler; bindings[i].count++; }
    }
    spin_unlock(&udp_lock);

    if (handler == 0) {
        // Nikt nie słucha na tym porcie. Grzeczny komputer odsyła wiadomość ICMP "port nieosiągalny" -
        // ale tylko gdy datagram był wysłany wprost do niego, nie do wszystkich.
        no_listener++;
        if (destination_ip == net_ip) icmp_unreachable(buffer, source_ip, 3);
        else netbuf_free(buffer);
        return;
    }
    netbuf_pull(buffer, UDP_HEADER);
    handler(buffer, source_ip, source_port);
}

void udp_report(void) {
    kprintf("      UDP: odebrano %u datagramów, wysłano %u; odrzucono: zła długość %u, zła suma %u, nikt nie słucha %u\n",
            datagrams_in, datagrams_out, bad_length, bad_checksum, no_listener);
    for (int i = 0; i < binding_count; i++) kprintf("        port %u (%s): %u datagramów\n", bindings[i].port, bindings[i].name, bindings[i].count);
}

void udp_init(void) {
    ip_register(IP_PROTOCOL_UDP, udp_input, "UDP");
}
