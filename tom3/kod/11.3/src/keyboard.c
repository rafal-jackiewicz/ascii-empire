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
// TRYB TEKSTOWY
// Zwykle klawisz to rozkaz dla gry: "R" znaczy "rekrutuj". Gdy jednak fokus ma pole tekstowe
// w oknie, "R" ma być literą. Menedżer okien ustawia wtedy keyboard_text_mode, a my zamieniamy
// kod klawisza na ZNAK - z uwzględnieniem klawiszy Shift (wielkie litery) i Alt (polskie znaki).
volatile int keyboard_text_mode = 0;
static volatile int shift_down = 0, alt_down = 0;

// Klawiatura USB podaje stan klawiszy-modyfikatorów w każdym raporcie (plik hid.c)
void keyboard_set_modifiers(int shift, int alt) {
    shift_down = shift;
    alt_down = alt;
}

// Kod klawisza (zestaw PS/2 nr 1) -> znak. Dwie tablice: bez Shifta i z Shiftem.
// Indeksem jest kod klawisza; zero oznacza "ten klawisz nie daje znaku".
static unsigned int scancode_to_char(unsigned char scancode) {
    static const char plain[0x3A]   = { 0, 0, '1','2','3','4','5','6','7','8','9','0','-','=', 0, 0,
                                        'q','w','e','r','t','y','u','i','o','p','[',']', 0, 0, 'a','s',
                                        'd','f','g','h','j','k','l',';','\'','`', 0, '\\','z','x','c','v',
                                        'b','n','m',',','.','/', 0, '*', 0, ' ' };
    static const char shifted[0x3A] = { 0, 0, '!','@','#','$','%','^','&','*','(',')','_','+', 0, 0,
                                        'Q','W','E','R','T','Y','U','I','O','P','{','}', 0, 0, 'A','S',
                                        'D','F','G','H','J','K','L',':','"','~', 0, '|','Z','X','C','V',
                                        'B','N','M','<','>','?', 0, '*', 0, ' ' };
    if (scancode >= 0x3A) return 0;
    unsigned int plain_char = (unsigned char)plain[scancode];

    // Alt + litera = polski znak (układ "polski programisty"). Kody Unicode: ą = 0x105 itd.
    if (alt_down) {
        static const struct { char letter; unsigned short lower, upper; } polish[9] = {
            { 'a', 0x105, 0x104 }, { 'c', 0x107, 0x106 }, { 'e', 0x119, 0x118 }, { 'l', 0x142, 0x141 }, { 'n', 0x144, 0x143 },
            { 'o', 0xF3, 0xD3 },   { 's', 0x15B, 0x15A }, { 'x', 0x17A, 0x179 }, { 'z', 0x17C, 0x17B }
        };
        for (int i = 0; i < 9; i++) {
            if (polish[i].letter == (char)plain_char) return shift_down ? polish[i].upper : polish[i].lower;
        }
    }
    return shift_down ? (unsigned char)shifted[scancode] : plain_char;
}

void keyboard_feed(unsigned char scancode) {
    // Modyfikatory: tu (i tylko tu) interesuje nas także PUSZCZENIE klawisza (kod z ustawionym bitem 7).
    // Klawiatura USB tędy ich nie przysyła - podaje stan wprost, funkcją keyboard_set_modifiers.
    if (scancode == 0x2A || scancode == 0x36) shift_down = 1;
    if (scancode == 0xAA || scancode == 0xB6) shift_down = 0;
    if (scancode == 0x38) alt_down = 1;
    if (scancode == 0xB8) alt_down = 0;
    if (scancode & 0x80) return;            // Każde inne puszczenie klawisza (i bajt-przedrostek 0xE0) pomijamy

    if (keyboard_text_mode) {
        // Trzy klawisze zachowują znaczenie "sterujące"; reszta staje się znakami
        if (scancode == 0x1C)      push_event(EV_MENU_ACCEPT);      // Enter
        else if (scancode == 0x01) push_event(EV_MENU_CANCEL);      // Esc
        else if (scancode == 0x0E) push_event(EV_MENU_DELETE);      // Backspace
        else {
            unsigned int character = scancode_to_char(scancode);
            if (character != 0) push_event(EV_CHAR_BASE + (int)character);
        }
        return;
    }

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
    else if (scancode == 0x39) push_event(EV_COMMAND);    // Spacja: wiersz rozkazów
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
    else if (scancode == 0x2B) push_event(EV_WINDOW_3);      // \ (ukośnik wsteczny)
    else if (scancode == 0x29) push_event(EV_THREADS_WINDOW); // ` (odwrócony apostrof)
    else if (scancode == 0x47) push_event(EV_SOUND_REPORT);  // Home
    else if (scancode == 0x49) push_event(EV_SOUND_TONE);    // PageUp
    else if (scancode == 0x51) push_event(EV_SOUND_FANFARE); // PageDown
    else if (scancode == 0x4F) push_event(EV_SOUND_COIN);    // End
    else if (scancode == 0x52) push_event(EV_SOUND_SWORD);   // Insert
    else if (scancode == 0x53) push_event(EV_SOUND_MUSIC);   // Delete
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
