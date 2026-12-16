// --- PLIK: src/keyboard.c ---
// Sterownik klawiatury PS/2

#include "io.h"
#include "events.h"
#include "keyboard.h"
#include "irqchip.h"

// KOD KLAWISZA -> ZDARZENIE GRY
// Tędy przechodzi każdy naciśnięty klawisz, niezależnie od tego, skąd przyszedł: ze starej
// klawiatury PS/2 (przerwanie IRQ1 poniżej) czy z klawiatury USB (plik hid.c, od rozdziału 3.4).
// Klawiatura USB mówi innym językiem, więc hid.c tłumaczy jej kody na kody PS/2 - dzięki temu
// reszta systemu nie musi wiedzieć, że są dwie klawiatury.
void keyboard_feed(unsigned char scancode) {

    // Zamiast ruszać zmiennymi gry, zgłaszamy Zdarzenie do Kelnera!
    if (scancode == 0x48) push_event(EV_MOVE_UP);
    else if (scancode == 0x50) push_event(EV_MOVE_DOWN);
    else if (scancode == 0x4B) push_event(EV_MOVE_LEFT);
    else if (scancode == 0x4D) push_event(EV_MOVE_RIGHT);
    else if (scancode == 0x30) push_event(EV_BUILD_CITY); // B
    else if (scancode == 0x13) push_event(EV_RECRUIT);    // R
    else if (scancode == 0x1F) push_event(EV_SAVE);       // S
    else if (scancode == 0x26) push_event(EV_LOAD);       // L
    else if (scancode == 0x14) push_event(EV_TRADE);      // T
    else if (scancode == 0x0B) push_event(EV_TEST_DIV0);  // 0 (zero)
    else if (scancode == 0x16) push_event(EV_TEST_UD);    // U
    else if (scancode == 0x32) push_event(EV_TEST_PMM);   // M
    else if (scancode == 0x21) push_event(EV_TEST_HEAP);  // F
    else if (scancode == 0x23) push_event(EV_HORDE);      // H
    else if (scancode == 0x2D) push_event(EV_DISBAND);    // X
    else if (scancode == 0x18) push_event(EV_TEST_OVERFLOW); // O
    else if (scancode == 0x20) push_event(EV_TEST_DOUBLE);   // D
    else if (scancode == 0x2C) push_event(EV_GREEDY);     // Z
    else if (scancode == 0x24) push_event(EV_INVADE);     // J
    else if (scancode == 0x22) push_event(EV_AI_MODE);    // G
    else if (scancode == 0x25) push_event(EV_TAXES);      // K
    else if (scancode == 0x15) push_event(EV_DEADLOCK);   // Y
    else if (scancode == 0x02) push_event(EV_USER_1);     // 1
    else if (scancode == 0x03) push_event(EV_USER_2);     // 2
    else if (scancode == 0x04) push_event(EV_USER_3);     // 3
    else if (scancode == 0x05) push_event(EV_USER_4);     // 4
    else if (scancode == 0x06) push_event(EV_USER_5);     // 5
    else if (scancode == 0x07) push_event(EV_USER_MEMORY); // 6
    else if (scancode == 0x08) push_event(EV_USER_7);     // 7
    else if (scancode == 0x09) push_event(EV_USER_8);     // 8
    else if (scancode == 0x0A) push_event(EV_USER_9);     // 9
    else if (scancode == 0x0C) push_event(EV_USER_MINUS); // - (minus)
    else if (scancode == 0x0D) push_event(EV_TOURNAMENT); // = (równa się)
    else if (scancode == 0x0F) push_event(EV_CLEANUP_TEST); // Tab
    else if (scancode == 0x3B) push_event(EV_LIST_FILES); // F1
    else if (scancode == 0x3C) push_event(EV_FILE_TEST);  // F2
    else if (scancode == 0x3D) push_event(EV_SCRIBE);     // F3
    else if (scancode == 0x3E) push_event(EV_CACHE_TOGGLE); // F4
    else if (scancode == 0x3F) push_event(EV_AHCI_REPORT);  // F5
    else if (scancode == 0x40) push_event(EV_DISK_RACE);    // F6
    else if (scancode == 0x41) push_event(EV_LEAGUE);       // F7
    else if (scancode == 0x42) push_event(EV_ACPI_REPORT);  // F8
    else if (scancode == 0x43) push_event(EV_IRQ_REPORT);   // F9
    else if (scancode == 0x44) push_event(EV_CLOCK_REPORT); // F10
    else if (scancode == 0x57) push_event(EV_CALENDAR);     // F11
    else if (scancode == 0x58) push_event(EV_CPU_REPORT);   // F12
    else if (scancode == 0x2E) push_event(EV_WORKERS);      // C
    else if (scancode == 0x2F) push_event(EV_SPREAD);       // V
    else if (scancode == 0x17) push_event(EV_TLB_DEMO);     // I
    else if (scancode == 0x12) push_event(EV_COUNCIL);      // E
    else if (scancode == 0x11) push_event(EV_USB_REPORT);   // W
    else if (scancode == 0x1E) push_event(EV_USB_PROBE);    // A
    else if (scancode == 0x35) push_event(EV_SCREEN_REPORT); // / (ukośnik)
    else if (scancode == 0x27) push_event(EV_TILES_TOGGLE);  // ; (średnik)
    else if (scancode == 0x28) push_event(EV_FONT_DEMO);     // ' (apostrof)
    else if (scancode == 0x34) push_event(EV_PARTIAL);       // . (kropka)
    else if (scancode == 0x1A) push_event(EV_WINDOW_1);      // [
    else if (scancode == 0x1B) push_event(EV_WINDOW_2);      // ]
    else if (scancode == 0x33) push_event(EV_WINDOWS_REPORT); // , (przecinek)
    else if (scancode == 0x10) push_event(EV_QUIT);         // Q
    else if (scancode == 0x1C) push_event(EV_MENU_ACCEPT);  // Enter
    else if (scancode == 0x01) push_event(EV_MENU_CANCEL);  // Esc
    else if (scancode == 0x0E) push_event(EV_MENU_DELETE);  // Backspace
    else if (scancode == 0x19) push_event(EV_TEST_VMM);   // P
    else if (scancode == 0x31) push_event(EV_TEST_NULL);  // N
}

// REAKCJA NA DZWONEK KLAWIATURY (IRQ1) - mniej krzyku, więcej porządku
void keyboard_handler_c() {
    // Fałszywy dzwonek? Bit 0 portu 0x64 mówi, czy w skrzynce układu NAPRAWDĘ czeka bajt.
    // Tuż po starcie (po rozmowie z myszą) zdarza się przerwanie przy pustej skrzynce; odczyt
    // portu 0x60 zwraca wtedy stary bajt 0x41 - a to akurat kod klawisza F7. Bez tego
    // sprawdzenia Wielki Turniej ruszałby sam w pierwszej sekundzie po włączeniu komputera.
    if ((port_byte_in(0x64) & 0x01) == 0) {
        irq_done(1);
        return;
    }
    unsigned char scancode = port_byte_in(0x60);
    keyboard_feed(scancode);
    irq_done(1);        // "Obsłużone" - niezależnie od tego, jaki układ przerwań pracuje
}
