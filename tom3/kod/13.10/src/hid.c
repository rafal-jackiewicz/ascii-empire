// --- PLIK: src/hid.c ---
// Prawdziwe Klawiatury: klasa HID w TRYBIE ROZRUCHOWYM.
// Urządzenie HID normalnie samo opisuje format swoich raportów (w "deskryptorze raportu" -
// osobnym, dość zawiłym języku). Żeby BIOS-y nie musiały go rozumieć, standard przewiduje
// tryb uproszczony: klawiatura ZAWSZE wysyła 8 bajtów w ustalonym układzie, mysz - co najmniej 3.
// Korzystamy z niego: wystarczy poprosić urządzenie prośbą SET_PROTOCOL(0).

#include "kprintf.h"
#include "timer.h"
#include "keyboard.h"
#include "mouse.h"
#include "monitor.h"
#include "xhci.h"
#include "hid.h"

#define HID_SET_IDLE        0x0A
#define HID_SET_PROTOCOL    0x0B

#define KIND_KEYBOARD 1
#define KIND_MOUSE    2

typedef struct {
    int kind;                           // 0 = wolne
    UsbDevice* device;
    unsigned int reports;               // Ile raportów przysłało urządzenie
    unsigned char last_keys[6];         // Klawiatura: klawisze wciśnięte w poprzednim raporcie
    unsigned int keys_pressed;          // Ile naciśnięć rozpoznaliśmy
    unsigned char buttons;              // Mysz: stan przycisków
    int moved_x, moved_y;               // Mysz: suma przesunięć
} HidDevice;

static HidDevice hids[USB_MAX_DEVICES];

// Powtarzanie: klawiatura PS/2 sama powtarza przytrzymany klawisz. Klawiatura USB tego nie robi -
// melduje tylko "wciśnięty" i "puszczony" - więc powtarzanie musi zrobić system.
static volatile unsigned char repeat_scancode = 0;      // 0 = nic nie jest przytrzymane
static volatile unsigned int repeat_next_tick = 0;
static unsigned int repeats_made = 0;                   // Ile powtórzeń wygenerowaliśmy (do raportu)
#define REPEAT_DELAY_TICKS 30           // 300 ms do pierwszego powtórzenia...
#define REPEAT_EVERY_TICKS 4            // ...potem co 40 ms

// TŁUMACZ: numer klawisza USB ("usage") -> kod klawisza PS/2 (zestaw 1), którego używa reszta systemu.
// USB numeruje klawisze po kolei według alfabetu; PS/2 - według położenia na klawiaturze z 1981 roku.
static unsigned char usage_to_scancode(unsigned char usage) {
    static const unsigned char letters[26] = {      // Usage 0x04 ('a') .. 0x1D ('z')
        0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
        0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C
    };
    if (usage >= 0x04 && usage <= 0x1D) return letters[usage - 0x04];
    if (usage >= 0x1E && usage <= 0x27) return 0x02 + (usage - 0x1E);      // Cyfry 1-9 i 0
    if (usage >= 0x3A && usage <= 0x43) return 0x3B + (usage - 0x3A);      // F1-F10
    switch (usage) {
        case 0x28: return 0x1C;     // Enter
        case 0x29: return 0x01;     // Esc
        case 0x2A: return 0x0E;     // Backspace
        case 0x2B: return 0x0F;     // Tab
        case 0x2C: return 0x39;     // Spacja
        case 0x2D: return 0x0C;     // Minus
        case 0x2E: return 0x0D;     // Równa się
        case 0x38: return 0x35;     // Ukośnik
        case 0x33: return 0x27;     // Średnik
        case 0x34: return 0x28;     // Apostrof
        case 0x37: return 0x34;     // Kropka
        case 0x2F: return 0x1A;     // [
        case 0x30: return 0x1B;     // ]
        case 0x36: return 0x33;     // Przecinek
        case 0x31: return 0x2B;     // Ukośnik wsteczny
        case 0x35: return 0x29;     // Odwrócony apostrof
        case 0x4A: return 0x47;     // Home
        case 0x4B: return 0x49;     // PageUp
        case 0x4E: return 0x51;     // PageDown
        case 0x4D: return 0x4F;     // End
        case 0x49: return 0x52;     // Insert
        case 0x4C: return 0x53;     // Delete
        case 0x44: return 0x57;     // F11
        case 0x45: return 0x58;     // F12
        case 0x4F: return 0x4D;     // Strzałka w prawo
        case 0x50: return 0x4B;     // Strzałka w lewo
        case 0x51: return 0x50;     // Strzałka w dół
        case 0x52: return 0x48;     // Strzałka w górę
        default:   return 0;        // Klawisz, którego gra nie używa
    }
}

// RAPORT KLAWIATURY (8 bajtów):
//   bajt 0: klawisze-modyfikatory, po jednym bicie (Ctrl, Shift, Alt, GUI - lewe i prawe)
//   bajt 1: zarezerwowany
//   bajty 2-7: numery do sześciu klawiszy wciśniętych W TEJ CHWILI (0 = puste miejsce)
// Raport opisuje STAN, nie zdarzenie. "Naciśnięto" wyliczamy sami: to klawisz, który jest
// w nowym raporcie, a nie było go w poprzednim. Wołane z przerwania kontrolera.
static void keyboard_report(void* context, const unsigned char* data, unsigned int length) {
    HidDevice* hid = (HidDevice*)context;
    if (length < 8) return;
    hid->reports++;
    if (data[2] == 0x01) return;        // Kod 1 we wszystkich polach: "za dużo klawiszy naraz" - ignorujemy

    // Bajt 0: modyfikatory. Bity 1 i 5 to lewy i prawy Shift, bity 2 i 6 - lewy i prawy Alt.
    keyboard_set_modifiers((data[0] & 0x22) != 0, (data[0] & 0x44) != 0);

    unsigned char newest = 0;
    for (int i = 2; i < 8; i++) {
        unsigned char usage = data[i];
        if (usage < 0x04) continue;
        int was_down = 0;
        for (int k = 0; k < 6; k++) if (hid->last_keys[k] == usage) was_down = 1;
        if (was_down) continue;

        unsigned char scancode = usage_to_scancode(usage);
        if (scancode == 0) continue;
        hid->keys_pressed++;
        keyboard_feed(scancode);        // Dalej klawisz idzie tą samą drogą co z klawiatury PS/2
        newest = scancode;
    }

    // Przytrzymanie: powtarzamy ostatnio naciśnięty klawisz, dopóki jest w raporcie
    int any_down = 0;
    for (int i = 2; i < 8; i++) if (data[i] >= 0x04) any_down = 1;
    if (newest != 0) {
        repeat_scancode = newest;
        repeat_next_tick = global_ticks + REPEAT_DELAY_TICKS;
    } else if (!any_down) {
        repeat_scancode = 0;
    } else if (repeat_scancode != 0) {
        // Jakiś klawisz puszczono. Jeśli to ten powtarzany - przestajemy.
        int still_down = 0;
        for (int i = 2; i < 8; i++) if (usage_to_scancode(data[i]) == repeat_scancode) still_down = 1;
        if (!still_down) repeat_scancode = 0;
    }
    for (int k = 0; k < 6; k++) hid->last_keys[k] = data[2 + k];
}

// RAPORT MYSZY (co najmniej 3 bajty): przyciski (bit 0 lewy, 1 prawy, 2 środkowy),
// przesunięcie w poziomie i w pionie jako liczby ze znakiem (-127..127). Oś Y rośnie w dół.
static void mouse_report(void* context, const unsigned char* data, unsigned int length) {
    HidDevice* hid = (HidDevice*)context;
    if (length < 3) return;
    hid->reports++;
    hid->buttons = data[0] & 0x07;
    mouse_buttons = hid->buttons;       // Ten sam układ bitów co w myszy PS/2: lewy, prawy, środkowy
    int delta_x = (signed char)data[1], delta_y = (signed char)data[2];
    hid->moved_x += delta_x;
    hid->moved_y += delta_y;
    mouse_move(delta_x, delta_y);
}

// Wołane z pętli gry raz na klatkę
void hid_repeat() {
    unsigned char scancode = repeat_scancode;
    if (scancode != 0 && (int)(global_ticks - repeat_next_tick) >= 0) {
        repeat_next_tick = global_ticks + REPEAT_EVERY_TICKS;
        repeats_made++;
        keyboard_feed(scancode);
    }
}

int hid_attach(UsbDevice* device) {
    // Szukamy interfejsu klasy 3 (HID), podklasy 1 (zna tryb rozruchowy), protokołu 1 lub 2
    const UsbInterface* interface = 0;
    const UsbEndpoint* endpoint = 0;
    for (int i = 0; i < device->interface_count && interface == 0; i++) {
        const UsbInterface* candidate = &device->interfaces[i];
        if (candidate->interface_class != 3 || candidate->subclass != 1) continue;
        if (candidate->protocol != 1 && candidate->protocol != 2) continue;
        for (int e = 0; e < candidate->endpoint_count; e++) {
            const UsbEndpoint* ep = &candidate->endpoints[e];
            if ((ep->address & 0x80) && (ep->attributes & 3) == 3) {       // Przerwaniowy, do komputera
                interface = candidate;
                endpoint = ep;
                break;
            }
        }
    }
    if (interface == 0) return 0;

    HidDevice* hid = 0;
    for (int i = 0; i < USB_MAX_DEVICES; i++) if (hids[i].kind == 0) { hid = &hids[i]; break; }
    if (hid == 0) return 0;
    int kind = (interface->protocol == 1) ? KIND_KEYBOARD : KIND_MOUSE;
    hid->device = device;
    hid->reports = hid->keys_pressed = 0;
    hid->buttons = 0;
    hid->moved_x = hid->moved_y = 0;
    for (int k = 0; k < 6; k++) hid->last_keys[k] = 0;

    // 1. SET_CONFIGURATION: dopiero teraz urządzenie "włącza" swoje interfejsy i punkty końcowe.
    //    Do tej chwili odpowiadało wyłącznie na punkcie nr 0.
    if (xhci_control(device->slot, 0x00, 9, device->configuration_value, 0, 0, 0) < 0) return 0;

    // 2. SET_PROTOCOL(0): tryb rozruchowy. Prośba klasy HID skierowana do interfejsu (0x21).
    if (xhci_control(device->slot, 0x21, HID_SET_PROTOCOL, 0, interface->number, 0, 0) < 0) return 0;

    // 3. SET_IDLE(0): "nie powtarzaj raportu, gdy nic się nie zmienia". Urządzenie ma prawo odmówić
    //    (myszy często odmawiają) - to nie błąd, więc wyniku nie sprawdzamy.
    xhci_control(device->slot, 0x21, HID_SET_IDLE, 0, interface->number, 0, 0);

    // 4. Nasłuch na punkcie przerwaniowym. Zamawiamy tyle bajtów, ile wynosi pakiet punktu (najwyżej 8).
    unsigned int packet = endpoint->max_packet_size & 0x7FF;
    if (packet > 8) packet = 8;
    hid->kind = kind;
    if (!xhci_open_interrupt_in(device->slot, device->speed, endpoint->address, packet, endpoint->interval,
                                kind == KIND_KEYBOARD ? keyboard_report : mouse_report, hid)) {
        hid->kind = 0;
        return 0;
    }
    kprintf("[%u] USB: %s w porcie %u gotowa (tryb rozruchowy, punkt 0x%02x, raport %u bajtów)\n", global_ticks,
            kind == KIND_KEYBOARD ? "klawiatura" : "mysz", device->port, endpoint->address, packet);
    game_message(kind == KIND_KEYBOARD ? "Klawiatura USB gotowa - steruj!" : "Mysz USB gotowa");
    return 1;
}

void hid_detach(UsbDevice* device) {
    for (int i = 0; i < USB_MAX_DEVICES; i++) {
        if (hids[i].kind != 0 && hids[i].device == device) {
            if (hids[i].kind == KIND_KEYBOARD) repeat_scancode = 0;     // Wyjęta klawiatura niczego już nie "trzyma"
            hids[i].kind = 0;
        }
    }
}

void hid_report() {
    for (int i = 0; i < USB_MAX_DEVICES; i++) {
        const HidDevice* hid = &hids[i];
        if (hid->kind == KIND_KEYBOARD) {
            kprintf("      klawiatura USB (port %u): raportów %u, rozpoznanych naciśnięć %u, powtórzeń przytrzymanego klawisza %u\n",
                    hid->device->port, hid->reports, hid->keys_pressed, repeats_made);
        } else if (hid->kind == KIND_MOUSE) {
            kprintf("      mysz USB (port %u): raportów %u, suma przesunięć (%d, %d), przyciski 0x%02x, kursor (%d, %d)\n",
                    hid->device->port, hid->reports, hid->moved_x, hid->moved_y, hid->buttons, mouse_x, mouse_y);
        }
    }
}
