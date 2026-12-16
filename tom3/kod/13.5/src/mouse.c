// --- PLIK: src/mouse.c ---
// Sterownik myszy PS/2

#include "io.h"
#include "mouse.h"
#include "screen.h"
#include "irqchip.h"
#include "kprintf.h"

// ZMIENNE GLOBALNE DLA MYSZY
volatile int mouse_x = 512;         // Kursor startuje w okolicach środka ekranu
volatile int mouse_y = 384;
volatile int mouse_buttons = 0;     // Bit 0 = lewy przycisk, bit 1 = prawy, bit 2 = środkowy (1 = wciśnięty)
unsigned char mouse_bytes[3]; // Tablica trzymająca nasze 3 strony telegramu
int mouse_cycle = 0;        // Licznik stron (od 0 do 2)

// Pomocnicza funkcja do czekania na gotowość portu klawiatury/myszy
void mouse_wait(unsigned char type) {
    int time_out = 100000;
    if (type == 0) {
        while (time_out--) { if ((port_byte_in(0x64) & 1) == 1) return; }
    } else {
        while (time_out--) { if ((port_byte_in(0x64) & 2) == 0) return; }
    }
}

// SKRZYNKA UKŁADU 8042 (rozdział 13.2)
// Klawiatura i mysz PS/2 dzielą jeden układ i JEDNĄ skrzynkę na bajty (port 0x60). Dopóki ktoś
// nie odbierze bajtu, następny nie przyjdzie - ani z klawiatury, ani z myszy.
// Wyrzuca wszystko, co czeka w skrzynce; zwraca liczbę wyrzuconych bajtów.
int ps2_drain() {
    int dropped = 0;
    for (int i = 0; i < 64 && (port_byte_in(0x64) & 1); i++) { port_byte_in(0x60); dropped++; }
    return dropped;
}

// INICJALIZACJA UKŁADU 8042 I MYSZY
// Do rozdziału 12.6 ta funkcja pytała układ o bajt ustawień i brała pierwszy bajt, jaki pojawił się
// w skrzynce, za odpowiedź. Na prawdziwym laptopie wyszło, co się dzieje, gdy w skrzynce leży już
// co innego - na przykład kod klawisza naciśniętego podczas startu. Kod klawisza trafiał wtedy do
// układu jako "ustawienia" i - zależnie od klawisza - wyłączał przerwanie klawiatury albo ją samą.
// Mysz działała, klawiatura milczała do wyłączenia komputera.
// Porządna kolejność: 1. zatrzymaj oba urządzenia, 2. opróżnij skrzynkę, 3. dopiero pytaj,
// 4. ustaw bity, na których nam zależy, zamiast ufać temu, co było, 5. włącz urządzenia.
void mouse_init() {
    unsigned char status;

    // 1. Zatrzymujemy klawiaturę (0xAD) i mysz (0xA7): od tej chwili nic nowego nie wpadnie do skrzynki
    mouse_wait(1);
    port_byte_out(0x64, 0xAD);
    mouse_wait(1);
    port_byte_out(0x64, 0xA7);

    // 2. Wyrzucamy to, co zdążyło się nazbierać
    int dropped = ps2_drain();

    // 3. Bajt ustawień: teraz pierwszy bajt w skrzynce NA PEWNO jest odpowiedzią na nasze pytanie
    mouse_wait(1);
    port_byte_out(0x64, 0x20); // Komenda "Czytaj stan"
    mouse_wait(0);
    status = port_byte_in(0x60);

    // 4. Bity, których potrzebujemy:
    //      bit 0 = przerwanie klawiatury (IRQ1), bit 1 = przerwanie myszy (IRQ12)      - włączone
    //      bit 4 = "zegar klawiatury wyłączony", bit 5 = "zegar myszy wyłączony"       - zgaszone
    //      bit 6 = tłumaczenie kodów klawiszy na stary zestaw, którego uczy tom 1      - włączone
    unsigned char wanted = (unsigned char)((status | 0x43) & ~0x30);
    mouse_wait(1);
    port_byte_out(0x64, 0x60); // Komenda "Zapisz stan"
    mouse_wait(1);
    port_byte_out(0x60, wanted);
    kprintf("PS/2: w skrzynce układu czekało %d bajtów (wyrzucone); bajt ustawień 0x%02x -> 0x%02x\n", dropped, status, wanted);

    // 5. Włączamy klawiaturę (0xAE) i mysz (0xA8)
    mouse_wait(1);
    port_byte_out(0x64, 0xAE);
    mouse_wait(1);
    port_byte_out(0x64, 0xA8);

    // C. Wyślij komendę domyślnych ustawień bezpośrednio do myszy
    mouse_wait(1);
    port_byte_out(0x64, 0xD4); // D4 oznacza "Następny bajt idzie do myszy, nie do klawiatury"
    mouse_wait(1);
    port_byte_out(0x60, 0xF6); // F6 = Użyj ustawień domyślnych
    mouse_wait(0);
    port_byte_in(0x60);        // Zignoruj odpowiedź sprzętu (ACK)

    // D. Włącz strumieniowanie pakietów! Od teraz mysz zacznie dzwonić!
    mouse_wait(1);
    port_byte_out(0x64, 0xD4);
    mouse_wait(1);
    port_byte_out(0x60, 0xF4); // F4 = Włącz nadawanie
    mouse_wait(0);
    port_byte_in(0x60);        // Zignoruj ACK
}

// PRZESUNIĘCIE KURSORA - wspólne dla myszy PS/2 i USB (hid.c). Oś Y rośnie w dół, jak na ekranie.
void mouse_move(int delta_x, int delta_y) {
    mouse_x += delta_x;
    mouse_y += delta_y;

    // Limity brzegowe, żeby kursor nie wyleciał z ekranu (jego rozmiar znamy z informacji o trybie)
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_x > screen_width - 8) mouse_x = screen_width - 8;
    if (mouse_y < 0) mouse_y = 0;
    if (mouse_y > screen_height - 16) mouse_y = screen_height - 16;
}

// REAKCJA NA DZWONEK MYSZY (IRQ12 / IDT 44)
void mouse_handler_c() {
    unsigned char status = port_byte_in(0x64);
    
    // Upewniamy się, że to na pewno mysz wrzuciła list, a nie klawiatura
    if (status & 0x20) {
        // Czytamy bieżący fragment telegramu (bajt 0, 1 lub 2)
        mouse_bytes[mouse_cycle] = port_byte_in(0x60);

        // Synchronizacja: w PIERWSZYM bajcie pakietu bit nr 3 (wartość 8) jest zawsze
        // ustawiony. Jeśli go nie ma, to zgubiliśmy rytm - odrzucamy bajt i czekamy dalej.
        if (mouse_cycle == 0 && (mouse_bytes[0] & 0x08) == 0) {
            irq_done(12);
            return;
        }
        mouse_cycle++;

        // Gdy uzbieramy całą paczkę (3 strony), składamy wiadomość!
        if (mouse_cycle == 3) {
            mouse_cycle = 0; // Resetujemy licznik dla kolejnego ruchu

            // Pamiętaj: pierwsza strona (mouse_bytes[0]) ma bity znaków (+/-)
            // Strona druga [1] to oś X, strona trzecia [2] to oś Y
            
            // Magiczna matematyka wektorów przesunięcia (tzw. delta)
            // Bity 4 i 5 pierwszego bajtu to znaki (+/-) dla X i Y. Odejmując 256,
            // gdy bit znaku jest ustawiony, dostajemy liczbę ze znakiem z zakresu -256..255.
            int delta_x = mouse_bytes[1] - ((mouse_bytes[0] << 4) & 0x100);
            int delta_y = mouse_bytes[2] - ((mouse_bytes[0] << 3) & 0x100);

            mouse_move(delta_x, -delta_y);      // Odwracamy oś Y (mysz PS/2 liczy "w górę" inaczej niż monitor)
            mouse_buttons = mouse_bytes[0] & 0x07;  // Trzy najmłodsze bity pierwszego bajtu to przyciski
        }
    }

    // Niezwykle ważne: potwierdzenie obsługi. O to, które układy trzeba "uciszyć", martwi się irqchip.c.
    irq_done(12);
}
