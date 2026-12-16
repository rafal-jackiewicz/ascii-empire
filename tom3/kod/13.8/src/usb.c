// --- PLIK: src/usb.c ---
// Kapitan Portu: wątek, który wita każde wetknięte urządzenie USB. Powitanie nazywa się
// WYLICZANIEM (enumeration) i zawsze wygląda tak samo:
//   1. reset portu - urządzenie budzi się z adresem 0,
//   2. slot i adres - od tej chwili można z nim rozmawiać na osobności,
//   3. deskryptor urządzenia - "kim jesteś?",
//   4. deskryptor konfiguracji - "co umiesz?" (interfejsy i punkty końcowe),
//   5. napisy - nazwa producenta i wyrobu.
// Kod w tym pliku nie wie, że kontroler to xHCI. Zna tylko kilka usług z xhci.h.

#include "kprintf.h"
#include "timer.h"
#include "task.h"
#include "sync.h"
#include "hpet.h"
#include "monitor.h"
#include "xhci.h"
#include "usb.h"
#include "hid.h"
#include "usbdisk.h"

static UsbDevice devices[USB_MAX_DEVICES];
static Semaphore port_events;               // Podnoszony w przerwaniu; śpi na nim Kapitan Portu
static unsigned int attached_total, detached_total;

void usb_port_event() {
    sem_up(&port_events);
}

static UsbDevice* device_on_port(unsigned int port) {
    for (int i = 0; i < USB_MAX_DEVICES; i++) if (devices[i].used && devices[i].port == port) return &devices[i];
    return 0;
}

// NAPISY
// Urządzenie trzyma napisy w kodowaniu UTF-16 (dwa bajty na znak). Pierwsze dwa bajty odpowiedzi
// to długość i rodzaj deskryptora. Najpierw pytamy o same dwa bajty, żeby poznać długość -
// i dopiero potem o całość. 0x0409 to numer języka: angielski (USA), jedyny, który mają wszyscy.
static void read_string(unsigned int slot, unsigned char index, char* text, int size) {
    text[0] = 0;
    if (index == 0) return;                                 // Urządzenie nie ma takiego napisu
    unsigned char raw[64];
    if (xhci_control(slot, 0x80, USB_GET_DESCRIPTOR, (USB_DESC_STRING << 8) | index, 0x0409, raw, 2) != 2) return;
    unsigned int length = raw[0];
    if (length < 2 || raw[1] != USB_DESC_STRING) return;
    if (length > sizeof(raw)) length = sizeof(raw);
    if (xhci_control(slot, 0x80, USB_GET_DESCRIPTOR, (USB_DESC_STRING << 8) | index, 0x0409, raw, length) != (int)length) return;

    int out = 0;
    for (unsigned int i = 2; i + 1 < length && out < size - 1; i += 2) {
        unsigned int code = raw[i] | (raw[i + 1] << 8);
        text[out++] = (code >= 32 && code < 127) ? (char)code : '?';   // Poza ASCII wstawiamy pytajnik
    }
    text[out] = 0;
}

// DESKRYPTOR KONFIGURACJI
// To nie jeden deskryptor, tylko PACZKA: konfiguracja, a za nią jej interfejsy, punkty końcowe
// i dodatki klas - jeden za drugim. Każdy zaczyna się dwoma bajtami: długość i rodzaj.
// Idziemy więc przez bufor, przeskakując po "długość" bajtów, i wybieramy to, co znamy.
static void parse_configuration(UsbDevice* device, const unsigned char* data, unsigned int total) {
    device->configuration_value = data[5];
    device->max_power = data[8];
    device->interface_count = 0;
    UsbInterface* current = 0;

    unsigned int offset = 0;
    while (offset + 2 <= total) {
        unsigned int length = data[offset], type = data[offset + 1];
        if (length < 2 || offset + length > total) break;       // Uszkodzona paczka - nie idziemy dalej
        const unsigned char* d = &data[offset];

        if (type == USB_DESC_INTERFACE && length >= 9) {
            current = 0;
            // Bajt 3 to "ustawienie alternatywne"; bierzemy tylko podstawowe (0)
            if (d[3] == 0 && device->interface_count < USB_MAX_INTERFACES) {
                current = &device->interfaces[device->interface_count++];
                current->number = d[2];
                current->interface_class = d[5];
                current->subclass = d[6];
                current->protocol = d[7];
                current->report_length = 0;
                current->endpoint_count = 0;
            }
        } else if (type == USB_DESC_HID && length >= 9 && current != 0) {
            current->report_length = d[7] | (d[8] << 8);
        } else if (type == USB_DESC_ENDPOINT && length >= 7 && current != 0 && current->endpoint_count < USB_MAX_ENDPOINTS) {
            UsbEndpoint* endpoint = &current->endpoints[current->endpoint_count++];
            endpoint->address = d[2];
            endpoint->attributes = d[3];
            endpoint->max_packet_size = d[4] | (d[5] << 8);
            endpoint->interval = d[6];
        }
        offset += length;
    }
}

static const char* class_name(unsigned int interface_class) {
    switch (interface_class) {
        case 0x01: return "dźwięk";
        case 0x02: return "komunikacja";
        case 0x03: return "HID - urządzenie dla ludzi";
        case 0x07: return "drukarka";
        case 0x08: return "pamięć masowa";
        case 0x09: return "koncentrator";
        case 0x0E: return "obraz";
        case 0xFF: return "własna producenta";
        default:   return "inna";
    }
}

static void describe(const UsbDevice* device) {
    kprintf("      port %u, slot %u, adres %u: \"%s\" (%s), numery %04x:%04x, USB %x.%x, prędkość %s, wyliczanie %u ms\n",
            device->port, device->slot, device->address, device->product[0] ? device->product : "bez nazwy",
            device->manufacturer[0] ? device->manufacturer : "producent nieznany",
            device->descriptor.vendor_id, device->descriptor.product_id,
            device->descriptor.usb_version >> 8, (device->descriptor.usb_version >> 4) & 0xF,
            xhci_speed_name(device->speed), device->enumeration_ms);
    // W USB 3 pole "rozmiar pakietu" zawiera wykładnik potęgi dwójki (9 oznacza 512 bajtów)
    unsigned int packet0 = device->descriptor.usb_version >= 0x0300 ? (1u << device->descriptor.max_packet_size)
                                                                    : device->descriptor.max_packet_size;
    kprintf("         pakiet sterujący %u bajtów, konfiguracja nr %u, pobór do %u mA, interfejsów: %d\n",
            packet0, device->configuration_value, device->max_power * (device->speed >= 4 ? 8 : 2), device->interface_count);
    for (int i = 0; i < device->interface_count; i++) {
        const UsbInterface* interface = &device->interfaces[i];
        kprintf("         interfejs %u: klasa %u (%s), podklasa %u, protokół %u", interface->number,
                interface->interface_class, class_name(interface->interface_class), interface->subclass, interface->protocol);
        if (interface->interface_class == 3) {
            kprintf(" - %s%s", interface->protocol == 1 ? "klawiatura" : interface->protocol == 2 ? "mysz" : "inne",
                    interface->subclass == 1 ? ", zna tryb rozruchowy" : "");
        }
        kprintf("\n");
        for (int e = 0; e < interface->endpoint_count; e++) {
            const UsbEndpoint* endpoint = &interface->endpoints[e];
            static const char* kinds[4] = { "sterujący", "izochroniczny", "masowy", "przerwaniowy" };
            kprintf("            punkt końcowy 0x%02x: nr %u, %s, %s, pakiet %u bajtów, odstęp %u\n", endpoint->address,
                    endpoint->address & 0x0F, (endpoint->address & 0x80) ? "do komputera" : "do urządzenia",
                    kinds[endpoint->attributes & 3], endpoint->max_packet_size & 0x7FF, endpoint->interval);
        }
    }
}

// WYLICZANIE jednego urządzenia. Zwraca 1, gdy doszliśmy do końca.
static int attach(unsigned int port) {
    UsbDevice* device = 0;
    for (int i = 0; i < USB_MAX_DEVICES; i++) if (!devices[i].used) { device = &devices[i]; break; }
    if (device == 0) {
        kprintf("[%u] USB: port %u: za dużo urządzeń naraz\n", global_ticks, port);
        return 0;
    }
    unsigned long long start_ns = hpet_now_ns();
    unsigned int start_tick = global_ticks;

    // 1. Reset portu; kontroler podaje potem prędkość, a z niej wynika rozmiar pakietu na początek
    unsigned int speed = 0;
    if (!xhci_port_reset(port, &speed)) {
        kprintf("[%u] USB: port %u: urządzenie nie odpowiedziało na reset\n", global_ticks, port);
        return 0;
    }
    unsigned int packet_size = (speed == 4) ? 512 : (speed == 3) ? 64 : 8;     // Super / High / pozostałe

    // 2. Slot i adres
    unsigned int slot = xhci_open_device(port, speed, packet_size);
    if (slot == 0) return 0;

    // 3. Deskryptor urządzenia. Przy prędkości Full prawdziwy rozmiar pakietu (8-64) poznajemy
    //    z pierwszych ośmiu bajtów - więc najpierw prosimy tylko o nie.
    UsbDeviceDescriptor* dd = &device->descriptor;
    if (speed == 1) {
        if (xhci_control(slot, 0x80, USB_GET_DESCRIPTOR, USB_DESC_DEVICE << 8, 0, dd, 8) != 8) goto failed;
        if (dd->max_packet_size != packet_size) {
            if (dd->max_packet_size != 16 && dd->max_packet_size != 32 && dd->max_packet_size != 64) goto failed;
            if (!xhci_set_packet_size(slot, dd->max_packet_size)) goto failed;
        }
    }
    if (xhci_control(slot, 0x80, USB_GET_DESCRIPTOR, USB_DESC_DEVICE << 8, 0, dd, 18) != 18) goto failed;
    if (dd->length != 18 || dd->type != USB_DESC_DEVICE) goto failed;

    // 4. Deskryptor konfiguracji: najpierw 9 bajtów nagłówka (jest w nim długość całej paczki), potem całość
    unsigned char config[USB_CONFIG_BYTES];
    if (xhci_control(slot, 0x80, USB_GET_DESCRIPTOR, USB_DESC_CONFIGURATION << 8, 0, config, 9) != 9) goto failed;
    unsigned int total = config[2] | (config[3] << 8);
    if (total < 9) goto failed;
    if (total > sizeof(config)) total = sizeof(config);
    if (xhci_control(slot, 0x80, USB_GET_DESCRIPTOR, USB_DESC_CONFIGURATION << 8, 0, config, total) != (int)total) goto failed;
    parse_configuration(device, config, total);

    // 5. Napisy (nieobowiązkowe - jeśli się nie uda, urządzenie zostaje "bez nazwy")
    read_string(slot, dd->manufacturer_string, device->manufacturer, sizeof(device->manufacturer));
    read_string(slot, dd->product_string, device->product, sizeof(device->product));

    device->port = port;
    device->slot = slot;
    device->speed = speed;
    device->address = xhci_device_address(slot);
    device->enumeration_ms = hpet_present ? (unsigned int)((hpet_now_ns() - start_ns) / 1000000) : (global_ticks - start_tick) * 10;
    device->used = 1;
    attached_total++;

    kprintf("[%u] USB: nowe urządzenie\n", global_ticks);
    describe(device);
    game_message("USB: w porcie %u pojawiło się urządzenie \"%s\"", port, device->product[0] ? device->product : "bez nazwy");

    // 6. Czy to coś, co umiemy obsłużyć? Znamy dwie klasy: klawiatury i myszy oraz (od rozdziału 13.2) pamięci USB.
    if (!hid_attach(device)) usbdisk_attach(device);
    return 1;

failed:
    kprintf("[%u] USB: port %u: urządzenie nie przedstawiło się poprawnie - pomijam je\n", global_ticks, port);
    xhci_close_device(slot);
    return 0;
}

static void detach(UsbDevice* device) {
    kprintf("[%u] USB: z portu %u wyjęto \"%s\" (slot %u wraca do puli)\n", global_ticks, device->port,
            device->product[0] ? device->product : "urządzenie bez nazwy", device->slot);
    game_message("USB: z portu %u wyjęto urządzenie \"%s\"", device->port, device->product[0] ? device->product : "bez nazwy");
    usbdisk_detach(device);
    hid_detach(device);                     // Najpierw sterownik klasy puszcza urządzenie...
    xhci_close_device(device->slot);        // ...potem zwalniamy slot
    device->used = 0;
    detached_total++;
}

// WĄTEK KAPITANA PORTU
// Śpi na semaforze. Budzi go przerwanie "zmiana w porcie" - oraz my sami, raz, na starcie,
// żeby obejrzał urządzenia wetknięte jeszcze przed uruchomieniem systemu.
static void harbour_master_thread(void* arg) {
    (void)arg;
    while (1) {
        sem_down(&port_events);
        sleep(10);                          // 100 ms: styki wtyczki przez chwilę "drgają", czekamy, aż się uspokoją
        unsigned int count = xhci_port_count();
        for (unsigned int port = 1; port <= count; port++) {
            int changed = xhci_port_take_change(port);
            UsbDevice* device = device_on_port(port);
            if (device != 0 && (changed || !xhci_port_connected(port))) {      // Wyjęte (albo wyjęte i wetknięte na nowo)
                detach(device);
                device = 0;
            }
            if (device == 0 && xhci_port_connected(port)) attach(port);
        }
    }
}

void usb_report() {
    int count = 0;
    for (int i = 0; i < USB_MAX_DEVICES; i++) if (devices[i].used) count++;
    kprintf("      urządzeń USB: %d (od startu przyjęto %u, pożegnano %u)\n", count, attached_total, detached_total);
    for (int i = 0; i < USB_MAX_DEVICES; i++) if (devices[i].used) describe(&devices[i]);
    hid_report();
    usbdisk_report();
}

void usb_init() {
    if (!xhci_running) return;
    sem_init(&port_events, 0);
    task_create("kapitan portu", harbour_master_thread, 0);
    sem_up(&port_events);                   // Pierwszy obchód: urządzenia obecne od startu
}
