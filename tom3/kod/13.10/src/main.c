// --- PLIK: src/main.c ---
// Serce Imperium: inicjalizacja i pętla gry

#include "io.h"
#include "idt.h"
#include "screen.h"
#include "timer.h"
#include "sound.h"
#include "heap.h"
#include "ata.h"
#include "fat16.h"
#include "pci.h"
#include "msi.h"
#include "net.h"
#include "e1000.h"
#include "rtl.h"
#include "trade.h"
#include "ip.h"
#include "udp.h"
#include "lobby.h"
#include "tcp.h"
#include "chat.h"
#include "dns.h"
#include "scores.h"
#include "cpuid.h"
#include "bootinfo.h"
#include "map.h"
#include "astar.h"
#include "events.h"
#include "keyboard.h"
#include "mouse.h"
#include "font.h"
#include "game.h"
#include "serial.h"
#include "kprintf.h"
#include "console.h"
#include "panic.h"
#include "multiboot.h"
#include "memory.h"
#include "text.h"
#include "pmm.h"
#include "vmm.h"
#include "slab.h"
#include "units.h"
#include "task.h"
#include "beacons.h"
#include "enemies.h"
#include "monitor.h"
#include "taxes.h"
#include "sync.h"
#include "economy.h"
#include "deadlock.h"
#include "gdt.h"
#include "process.h"
#include "syscall.h"
#include "modules.h"
#include "vfs.h"
#include "savegame.h"
#include "block.h"
#include "archive.h"
#include "ahci.h"
#include "xhci.h"
#include "usb.h"
#include "hid.h"
#include "tiles.h"
#include "panel.h"
#include "wm.h"
#include "palace.h"
#include "ac97.h"
#include "audio.h"
#include "acpi.h"
#include "irqchip.h"
#include "nvme.h"
#include "hda.h"
#include "hpet.h"
#include "rtc.h"
#include "smp.h"

volatile int gold = 100; // Skarbiec Wodza

// Od kiedy złoto dopisuje także wątek mennicy, każda zmiana skarbca idzie przez tę funkcję.
// "gold = gold + amount" to znane nam trzy kroki - pod spinlockiem stają się nierozdzielne.
static Spinlock gold_lock = SPINLOCK_INIT;
void gold_add(int amount) {
    spin_lock(&gold_lock);
    gold = gold + amount;
    spin_unlock(&gold_lock);
}

// Globalny stan gry. Zmienia go WYŁĄCZNIE pętla główna.
GameState state;

// =====================================================================
// SERCE IMPERIUM (Main - Pętla Główna Gry)
// =====================================================================

void fat_test_start();      // Test systemu plików (plik fat_test.c)

// WĄTEK-ZACHŁANNY (klawisz Z): przez trzy sekundy liczy i ani razu nie oddaje procesora.
// Tak zachowuje się każdy program, który "na chwilę" wpadł w długą pętlę.
// Od rozdziału 7.2 nie musi być uprzejmy: procesor odbiera mu zegar.
static void greedy_thread(void* arg) {
    (void)arg;
    unsigned int end_tick = global_ticks + 300;
    volatile unsigned int work = 0;
    while (global_ticks < end_tick) {
        work++;                         // Udajemy ciężkie obliczenia
    }
}

// Tryb bezpieczny: gra startuje bez dysku i bez sieci (parametr "safe" w menu GRUB-a)
int safe_mode = 0;
// WYŁĄCZNIKI (rozdział 12.2): każdy parametr startowy pomija jedną część sprzętu. Na obcym
// komputerze to podstawowe narzędzie diagnozy: jeśli z "nousb" jądro startuje, a bez - nie,
// to wiemy, w którym sterowniku szukać. Parametr "safe" włącza cztery pierwsze naraz.
static int no_disk = 0;     // "nodisk":  nie szukaj dysków (ani ATA, ani SATA)
static int no_net = 0;      // "nonet":   nie szukaj karty sieciowej
static int no_usb = 0;      // "nousb":   nie ruszaj kontrolera USB
static int no_sound = 0;    // "nosound": nie szukaj karty dźwiękowej
static int no_smp = 0;      // "nosmp":   nie budź pozostałych procesorów
static int no_dhcp = 0;     // Parametr "nodhcp": adres sieciowy wpisany na stałe zamiast przydzielonego
int pic_mode = 0;           // 1 = parametr startowy "pic": zostań przy starym układzie przerwań

// Czy w napisie z parametrami startowymi występuje podane słowo (oddzielone spacjami)?
static int cmdline_has(const char* cmdline, const char* word) {
    const char* p = cmdline;
    while (*p != 0) {
        while (*p == ' ') p++;                      // Pomijamy odstępy
        const char* w = word;
        while (*w != 0 && *p == *w) { p++; w++; }   // Porównujemy litera po literze
        if (*w == 0 && (*p == ' ' || *p == 0)) return 1;
        while (*p != 0 && *p != ' ') p++;           // Przeskakujemy do końca tego słowa
    }
    return 0;
}

void main(unsigned int magic, void* boot_data) {
    // 0. Goniec z Wieściami: od tej chwili jądro może pisać dziennik na port szeregowy
    serial_init();
    kprintf("\n=== ASCII Empire: jądro startuje ===\n");

    // 1. Kto nas wczytał? Są dwie drogi i każda zostawia inną umówioną liczbę:
    //    GRUB (start z BIOS-u) - liczbę 0x2BADB002 i strukturę Multiboot,
    //    nasz program ładujący (start z UEFI) - liczbę 0xAE64B007 i gotowy List Polecający.
    //    Obie drogi kończą się tym samym: wypełnioną strukturą boot_info. Dalej jądro nie pyta, skąd przyszło.
    int ok;
    if (magic == MULTIBOOT_BOOTLOADER_MAGIC) ok = boot_from_multiboot((const MultibootInfo*)boot_data);
    else if (magic == BOOT_ENTRY_MAGIC)      ok = boot_from_loader((const BootInfo*)boot_data);
    else {
        kprintf("BŁĄD: jądra nie wczytał ani GRUB, ani nasz program ładujący (liczba startowa 0x%08x)\n", magic);
        return;     // Wracamy do kernel_entry.asm, który zatrzyma procesor
    }
    if (!ok) return;
    kprintf("Program rozruchowy: %s (%s)\n", boot_info.loader_name,
            magic == BOOT_ENTRY_MAGIC ? "start z UEFI, od początku w trybie 64-bitowym" : "start z BIOS-u, przez tryb 32-bitowy");
    if (boot_info.firmware_vendor[0] != 0)
        kprintf("Firmware: %s, wersja %u.%u; specyfikacja UEFI %u.%u\n", boot_info.firmware_vendor,
                boot_info.firmware_revision >> 16, boot_info.firmware_revision & 0xFFFF,
                boot_info.uefi_revision >> 16, (boot_info.uefi_revision & 0xFFFF) / 10);
    if (boot_info.regions_dropped != 0)
        kprintf("BŁĄD: mapa pamięci nie zmieściła się w liście od programu ładującego - pominięto %u obszarów (część pamięci RAM przepadła)\n",
                boot_info.regions_dropped);

    // 2. Ekran: adres i parametry bufora ramki
    kprintf("Ekran: %ux%u, %u bitów na piksel, %u bajtów na linię, adres %p\n",
            boot_info.width, boot_info.height, boot_info.bits_per_pixel, boot_info.pitch, (void*)boot_info.framebuffer);
    uptr framebuffer_physical = boot_info.framebuffer;

    // Miara Płótna: nie zakładamy już żadnego konkretnego trybu. Sprawdzamy, czy ten, który
    // dostaliśmy, da się obsłużyć, i zapamiętujemy jego parametry (plik screen.c).
    if (!screen_init(&boot_info)) {
        kprintf("BŁĄD: tego trybu graficznego nie umiemy obsłużyć\n");
        return;
    }
    // Tablica Ogłoszeń: od tej linii dziennik widać także na ekranie. Parametr "slow" każe jej
    // pisać powoli (100 ms na linię) - żeby dało się czytać albo filmować start na prawdziwym sprzęcie.
    console_early_init(&boot_info, cmdline_has(boot_info.cmdline, "slow"));
    screen_report();
    cpuid_init();                                   // Kim jest procesor i czy umie tryb 64-bitowy
    cpuid_report();

    // 3. Parametry startowe: słowa dopisane w menu GRUB-a za nazwą pliku jądra (albo w pliku rozruch.txt)
    kprintf("Parametry startowe: \"%s\"\n", boot_info.cmdline);
    safe_mode = cmdline_has(boot_info.cmdline, "safe");
    pic_mode = cmdline_has(boot_info.cmdline, "pic");
    no_dhcp = cmdline_has(boot_info.cmdline, "nodhcp");
    no_disk = safe_mode || cmdline_has(boot_info.cmdline, "nodisk");
    no_net = safe_mode || cmdline_has(boot_info.cmdline, "nonet");
    no_usb = safe_mode || cmdline_has(boot_info.cmdline, "nousb");
    no_sound = safe_mode || cmdline_has(boot_info.cmdline, "nosound");
    no_smp = cmdline_has(boot_info.cmdline, "nosmp");
    msi_forbidden = cmdline_has(boot_info.cmdline, "nomsi");    // Przerwania PCI po staremu, liniami (rozdział 12.4)
    if (safe_mode) kprintf("TRYB BEZPIECZNY: pomijam dysk i sieć\n");
    if (no_disk || no_net || no_usb || no_sound || no_smp)
        kprintf("Wyłączniki: dyski %s, sieć %s, USB %s, dźwięk %s, dodatkowe procesory %s\n",
                no_disk ? "POMIJAM" : "tak", no_net ? "POMIJAM" : "tak", no_usb ? "POMIJAM" : "tak",
                no_sound ? "POMIJAM" : "tak", no_smp ? "POMIJAM" : "tak");

    // 4. Spis Ziem i Księgi Katastralne: mapa pamięci trafia do zarządcy ramek.
    memory_map_report();
    pmm_init();

    // Zapis łączony dla pamięci ekranu (rozdział 13.1); parametr "nowc" zostawia ją tak, jak dało firmware -
    // po to, żeby różnicę dało się ZMIERZYĆ (klawisz / pokazuje czas przenoszenia klatki na ekran).
    write_combine_on = pat_init(!cmdline_has(boot_info.cmdline, "nowc"));

    // Wielka Iluzja: docelowe tablice stron. Dopiero teraz ekran dostaje adres wirtualny.
    volatile unsigned char* card_memory = (volatile unsigned char *)vmm_init(framebuffer_physical, screen.framebuffer_bytes);
    console_set_framebuffer(card_memory);           // Tablica Ogłoszeń pisze odtąd przez docelowe tablice stron
    vram = card_memory + screen.origin_bytes;       // Gra rysuje w swoim prostokącie (zwykle to cały ekran - patrz screen_init)

    // Moduły: pliki, które program rozruchowy wczytał razem z jądrem
    modules_init();

    // Sterta: nowy Geodeta sam bierze ramki od zarządcy, kiedy ich potrzebuje
    init_heap();

    // Dwa Stany: nowa GDT z segmentami użytkownika i TSS (stara, z kernel_entry.asm, idzie w odstawkę)
    gdt_init();

    // Rozdwojenie Jaźni: dotychczasowy przebieg jądra staje się wątkiem nr 0
    tasking_init();

    // Koszary dla jednostek + szybki wyścig "koszary kontra malloc" do dziennika
    units_init();
    slab_benchmark();

    // Brudnopis: 4 bajty na piksel, niezależnie od formatu karty
    unsigned int backbuffer_bytes = (unsigned int)screen_width * (unsigned int)screen_height * sizeof(Pixel);
    backbuffer = (Pixel*)malloc(backbuffer_bytes);
    if (backbuffer == 0) panic("Za mało pamięci RAM na brudnopis ekranu");
    kprintf("Ekran: bufor ramki pod adresem %p, brudnopis pod %p (%u KB)\n", vram, backbuffer, backbuffer_bytes / 1024);
    // Drugi bufor tej samej wielkości: kopia tego, co widać na ekranie. Bez niego gra też działa -
    // po prostu wysyła zawsze cały obraz - więc brak pamięci nie jest tu powodem do paniki.
    shown = (Pixel*)malloc(backbuffer_bytes);
    if (shown == 0) kprintf("Ekran: brak pamięci na kopię ekranu - każda klatka będzie wysyłana w całości\n");

    // 6. Książka Procedur (IDT)
    idt_reg.base = (uptr) &idt;
    idt_reg.limit = 256 * sizeof(struct idt_entry) - 1;
    exceptions_init();                     // Wyjątki procesora 0-31
    set_idt_gate(32, (uptr)isr32); // Zegar
    set_idt_gate(33, (uptr)isr33); // Klawiatura
    set_idt_gate(44, (uptr)isr44); // Mysz
    set_idt_gate(50, (uptr)isr50); // Dzwonek testowy
    syscall_init();                        // Brama 0x80: wywołania systemowe

    // Rada Starszych i Nowy Herold: pytamy BIOS, z czego zbudowany jest komputer, i na tej
    // podstawie wybieramy układ przerwań. Parametr startowy "pic" wymusza stary układ.
    acpi_init();
    irqchip_init(!pic_mode);
    __asm__ volatile("lidt (%0)" : : "r" (&idt_reg));

    // 7. Sprzęt: mysz, zegar, odblokowanie linii IRQ0, IRQ1, IRQ2 (kaskada) oraz IRQ12
    mouse_init();
    init_timer(100);
    irq_enable(0);          // Zegar
    irq_enable(1);          // Klawiatura
    irq_enable(12);         // Mysz
    // Bajt, który wpadł do skrzynki między włączeniem urządzeń a odblokowaniem przerwań, nie zgłosi się
    // już sam (przerwanie "zboczem" minęło) - a dopóki leży, blokuje następne. Opróżniamy skrzynkę raz jeszcze.
    ps2_drain();
    __asm__ volatile("sti");

    // Zegar Mistrza: precyzyjny licznik HPET, a potem przesiadka z układu PIT na licznik Local APIC
    hpet_init();
    if (lapic_timer_start(100)) kprintf("Zegar systemowy: licznik Local APIC, %u jednostek na tyknięcie; układ PIT wyciszony\n", lapic_timer_counts_per_tick);
    else                        kprintf("Zegar systemowy: układ PIT (100 Hz)\n");

    stopwatch_calibrate();              // Ile cykli procesora ma milisekunda?
    calendar_init();                    // Która godzina? Pytamy układ RTC - raz, na starcie
    if (no_smp) kprintf("Procesory: parametr \"nosmp\" - pracuje tylko procesor startowy\n");
    else smp_init();                    // Rada Wojenna: budzimy pozostałe procesory

    // Wielka Mapa: milion pól, ale ani jednej ramki na zapas (patrz map.c)
    world_init();

    // Spis Inwentarza: jedno porządne przejrzenie magistrali PCI, zanim ruszy pierwszy sterownik.
    // Raport od razu - na obcym komputerze chcemy go mieć na ekranie, ZANIM cokolwiek może się zawiesić.
    pci_scan();
    pci_report(0);

    // 8. Dysk i sieć
    bcache_init();                                  // Pamięć Skryby (i wątek, który ją opróżnia)
    // Dysk NVMe (rozdział 13.3). Parametr "nodisk" pomija go jak każdy dysk - chyba że obok stoi "nvme":
    // na prawdziwym komputerze chcemy móc przedstawić się dyskowi, nie ruszając kontrolera SATA.
    if (!no_disk || cmdline_has(boot_info.cmdline, "nvme")) nvme_init();

    if (!no_disk) {
        ata_init();
        ahci_init();
        // System plików rozmawia z "urządzeniem blokowym" i nie obchodzi go, które to.
        // Jeśli w komputerze jest dysk SATA, wybieramy jego; jeśli nie - stary dysk ATA.
        if (ahci_disk_ready)  disk = &ahci_device;
        else if (dysk_gotowy) disk = &ata_device;
        init_fat16();                               // Czy dysk jest sformatowany jako FAT16?
    }

    // Wspólny Język: dwa systemy plików pod jednym dachem
    vfs_init();
    vfs_mount("/boot", &modfs);                     // Moduły od GRUB-a (programy użytkownika)
    if (fat_gotowy) vfs_mount("/dysk", &fat16_fs);  // Dysk z zapisami gry

    // Gobeliny: grafika gry z pliku. Pliki są już dostępne, więc możemy wczytać atlas kafelków.
    tiles_init();
    fonts_init();                                   // Pismo: czcionki z plików PSF
    wm_demo_init();                                 // Okna Pałacu: Dyplomacja, Miasto, Kancelaria
    palace_init();                                  // ...oraz Wątki, Pole i pytanie o zakończenie
    logwin_init();                                  // ...i Dziennik: historia dziennika jądra (rozkaz "dziennik")
    kprintf("Dysk: %s, system plików FAT16: %s, zapis: %s\n", disk ? disk->name : "brak", fat_gotowy ? "tak" : "nie",
            bcache_writes_allowed() ? "dozwolony (dysk z nazwą ASCIIEMPIRE)" : "ZABLOKOWANY");
    // Parametr "awaria": próbna awaria w połowie startu - żeby zobaczyć, jak wygląda na Tablicy Ogłoszeń
    if (cmdline_has(boot_info.cmdline, "awaria")) panic("Próbna awaria podczas startu (parametr \"awaria\")");
    if (!no_net) {
        net_init();                                 // Poczta Królewska: bufory i wątek poczmistrza...
        e1000_init();                               // ...karta sieciowa...
        if (!siec_gotowa) rtl_init();               // ...albo jej krewna z innej rodziny: Realtek (rozdział 13.7)...
        arp_init();                                 // ...tłumacz adresów...
        ip_init();                                  // ...koperty z adresami...
        icmp_init();                                // ...wiadomości służbowe (ping)...
        udp_init();                                 // ...porty...
        tcp_init();                                 // ...niezawodne połączenia...
        tcp_services_init();                        // ...z serwerem echa na porcie 7...
        dhcp_init(!no_dhcp);                          // ...adres z sieci (chyba że parametr "nodhcp")...
        dns_init();                                 // ...książka adresowa (DNS)...
        scores_init();                              // ...tablica wyników z serwera WWW...
        chat_init();                                // ...Sala Narad: czat na porcie 5000...
        lobby_init();                               // ...i lobby: spis graczy w sieci (potrzebuje adresu karty)
        trade_init();                               // ...i handel złotem
    }
    if (!no_usb) {
        xhci_init();                                // Port Dalekomorski: kontroler USB...
        usb_init();                                 // ...i jego Kapitan, który wita urządzenia
    }
    if (!no_sound) ac97_init();                     // Orkiestra Dworska: karta dźwiękowa
    hda_prefer_headphones = cmdline_has(boot_info.cmdline, "sluchawki");
    if (!no_sound) hda_init();                      // ...i jej nowsza krewna: HD Audio (rozdział 13.5)
    audio_init();                                   // Orkiestra: dźwięki z plików WAV (pliki i karta są już gotowe)
    if (siec_gotowa) {
        play_sound(600); sleep(5);
        play_sound(800); sleep(5);
        stop_sound();
    }

    // 9. Ustawienia startowe gry
    if (!siec_gotowa) kprintf("Sieć: brak karty\n");
    kprintf("Inicjalizacja zakończona po %u tyknięciach zegara. Zaczynamy grę!\n", global_ticks);

    // Archiwum Gracza: katalog na zapisy i scenariusz z pliku tekstowego
    Scenario scenario;
    archive_init();
    if (scenario_load("/dysk/SCENARIO.TXT", &scenario)) {
        kprintf("Scenariusz \"%s\": złoto %d, Osadnik na polu (%d, %d), wojownicy %d, ziarno świata %d\n",
                scenario.name, scenario.gold, scenario.settler_x, scenario.settler_y, scenario.warriors, scenario.seed);
        game_message("Scenariusz: %s", scenario.name);
    } else {
        kprintf("Scenariusz: brak pliku /dysk/SCENARIO.TXT - gra z ustawieniami domyślnymi\n");
    }
    gold = scenario.gold;
    world_seed = (unsigned int)scenario.seed;       // Musi być ustawione, zanim powstanie pierwszy region mapy

    state.magic_number = 0x415343; // Magiczna pieczęć "ASC"
    state.osadnik_x = scenario.settler_x;
    state.osadnik_y = scenario.settler_y;
    state.miasto_aktywne = 0;      // Gracz nie założył jeszcze własnego miasta

    int osadnik_visible = 1;
    unsigned int last_blink_tick = global_ticks;

    // Wojownicy ze scenariusza stają wokół Stolicy
    if (scenario.warriors > 0) units_recruit_horde(scenario.warriors, CAPITAL_X, CAPITAL_Y);

    // Barbarzyńcy i ich myśliciel (plik enemies.c)
    enemies_init();

    // Kopalnia i mennica: dwa wątki, które od teraz zarabiają dla nas złoto
    economy_start();
    unsigned int last_wander_tick = global_ticks;

    // Trzy wieże sygnałowe: trzy nowe wątki
    beacons_start(CAPITAL_X, CAPITAL_Y);

    // Koniec ogłoszeń: od pierwszej klatki ekran należy do gry. Dziennik zostaje w pamięci (rozkaz "dziennik").
    console_stop();

    // Pomiar płynności: najdłuższa klatka z ostatnich pięciu sekund
    unsigned long long frame_start = read_cycle_counter();
    unsigned int longest_frame_ms = 0, shown_frame_ms = 0;
    unsigned int frame_window_tick = global_ticks;

    // MAGIA HARMONII ROZPOCZYNA SIĘ TUTAJ
    while(1) {
        // Ile trwała poprzednia klatka (razem z czasem, który zabrały inne wątki)?
        unsigned int frame_ms = stopwatch_ms(frame_start);
        frame_start = read_cycle_counter();
        if (frame_ms > longest_frame_ms) longest_frame_ms = frame_ms;
        if (global_ticks - frame_window_tick >= 500) {
            kprintf("[%u] Najdłuższa klatka w ostatnich 5 s: %u ms (A* %s, runda %u ms)\n", global_ticks, longest_frame_ms,
                    ai_is_threaded() ? "w wątku" : "w pętli gry", ai_round_ms());
            shown_frame_ms = longest_frame_ms;
            longest_frame_ms = 0;
            frame_window_tick = global_ticks;
        }

        // --- FAZA 1: PRZETWARZANIE LOGIKI I ZDARZEŃ ---
        hid_repeat();            // Klawiatura USB nie powtarza przytrzymanego klawisza sama - robimy to za nią
        int event = pop_event(); // Ściągamy karteczkę od Kelnera
        while (event != 0) {
            // Okna Pałacu: gdy fokus ma pole tekstowe, znaki i trzy klawisze sterujące należą do niego
            if (event >= EV_CHAR_BASE) {
                wm_char((unsigned int)(event - EV_CHAR_BASE));
                event = pop_event();
                continue;
            }
            if (wm_text_focus() && (event == EV_MENU_ACCEPT || event == EV_MENU_DELETE || event == EV_MENU_CANCEL)) {
                if (event == EV_MENU_ACCEPT) wm_key_enter();
                if (event == EV_MENU_DELETE) wm_key_backspace();
                if (event == EV_MENU_CANCEL) wm_key_escape();
                event = pop_event();
                continue;
            }
            // Pytanie "Zakończyć?" leży na wierzchu: Enter znaczy "tak", Esc - "nie"
            if (palace_quit_open() && (event == EV_MENU_ACCEPT || event == EV_MENU_CANCEL)) {
                if (event == EV_MENU_ACCEPT) palace_confirm_quit();
                else wm_close_top();
                event = pop_event();
                continue;
            }
            // Gdy otwarty jest ekran archiwum, klawisze należą do niego, nie do gry
            if (archive_is_open()) {
                archive_handle_event(event);
                event = pop_event();
                continue;
            }
            // Ruch Osadnika: o jedno pole, i tylko tam, gdzie da się wejść
            int step_x = 0, step_y = 0;
            if (event == EV_MOVE_UP)    step_y = -1;
            if (event == EV_MOVE_DOWN)  step_y = 1;
            if (event == EV_MOVE_LEFT)  step_x = -1;
            if (event == EV_MOVE_RIGHT) step_x = 1;
            if ((step_x != 0 || step_y != 0) && is_walkable(state.osadnik_x + step_x, state.osadnik_y + step_y)) {
                state.osadnik_x += step_x;
                state.osadnik_y += step_y;
                camera_show(state.osadnik_x, state.osadnik_y);   // Kamera idzie za Osadnikiem
            }

            if (event == EV_BUILD_CITY) {
                // Nowe miasto powstaje tam, gdzie stoi Osadnik
                state.miasto_x = state.osadnik_x;
                state.miasto_y = state.osadnik_y;
                state.miasto_aktywne = 1;
                sound_effect(SOUND_FANFARE, 1000, 15);      // Nowe miasto: fanfara
            }
            if (event == EV_RECRUIT) {
                // Każde naciśnięcie R to nowy wojownik przy bramie Stolicy
                unit_recruit(CAPITAL_X + 1, CAPITAL_Y);
                sound_effect(SOUND_SWORD, 400, 10);         // Rekrut: szczęk miecza
            }
            if (event == EV_HORDE) {
                units_recruit_horde(300, CAPITAL_X, CAPITAL_Y);   // Pospolite ruszenie!
                beep(400, 10);
            }
            if (event == EV_DISBAND) units_disband();
            if (event == EV_SAVE) {
                // Każde naciśnięcie S to NOWY plik w katalogu zapisów
                int ok = archive_save_new();
                if (ok) sound_effect(SOUND_COIN, 800, 10);
                else { kprintf("[%u] Zapis gry: BŁĄD\n", global_ticks); beep(150, 10); }
            }
            if (event == EV_LOAD) archive_open();       // Ekran wyboru zapisu
            if (event == EV_COMMAND) wm_command_line();     // Spacja: wiersz rozkazów w Kancelarii
            if (event == EV_TRADE && siec_gotowa && gold >= 50) {
                // Klawisz T: 50 sztuk złota dla pierwszego gracza z lobby; gdy lobby puste - po staremu, do wszystkich
                if (lobby_count() > 0) lobby_give(1, 50); else trade_send_gold();
                beep(500, 10);
            }

            // Dwa klawisze do celowego wywracania systemu (test Kronik Klęski)
            if (event == EV_TEST_DIV0) {
                volatile int zero = 0;          // "volatile", żeby kompilator nie policzył tego za nas
                kprintf("[%u] Test: dzielę przez zero...\n", global_ticks);
                gold = gold / zero;
            }
            if (event == EV_TEST_PMM) pmm_self_test();   // Klawisz M: test zarządcy ramek
            if (event == EV_TEST_HEAP) heap_stress_test();       // Klawisz F
            if (event == EV_TEST_VMM) vmm_test_two_addresses();   // Klawisz P
            // Programy użytkownika: nazwa to nazwa pliku z katalogu /boot/programs/ na płycie
            if (event == EV_USER_1) process_spawn("wedrowiec", PARENT_NONE);
            if (event == EV_USER_2) process_spawn("bunt_cli", PARENT_NONE);
            if (event == EV_USER_3) process_spawn("szpieg", PARENT_NONE);
            if (event == EV_USER_4) process_spawn("bunt_jadro", PARENT_NONE);
            if (event == EV_USER_5) process_spawn("bunt_null", PARENT_NONE);
            if (event == EV_USER_7) process_spawn("zepsuty", PARENT_NONE);
            if (event == EV_USER_8) process_spawn("bunt_kod", PARENT_NONE);
            if (event == EV_USER_9) process_spawn("ostrozny", PARENT_NONE);
            if (event == EV_USER_MINUS) process_spawn("agresywny", PARENT_NONE);
            if (event == EV_LIST_FILES) {                                           // Klawisz F1
                vfs_list("/boot");
                vfs_list("/dysk");
            }
            if (event == EV_FILE_TEST) fat_test_start();                            // Klawisz F2
            if (event == EV_AHCI_REPORT) ahci_report();                              // Klawisz F5
            if (event == EV_DISK_RACE) disk_race_start();                            // Klawisz F6
            if (event == EV_ACPI_REPORT) acpi_report();                              // Klawisz F8
            if (event == EV_IRQ_REPORT) irqchip_report();                            // Klawisz F9
            if (event == EV_CLOCK_REPORT) clocks_report();                           // Klawisz F10
            if (event == EV_CALENDAR) calendar_report();                             // Klawisz F11
            if (event == EV_CPU_REPORT) smp_report();                                // Klawisz F12
            if (event == EV_WORKERS) workers_start();                                // Klawisz C
            if (event == EV_USB_REPORT) { xhci_report(); usb_report(); }                            // Klawisz W
            if (event == EV_WINDOW_1) wm_demo_toggle(0);                             // Klawisz [
            if (event == EV_WINDOW_2) wm_demo_toggle(1);                             // Klawisz ]
            if (event == EV_WINDOW_3) wm_demo_toggle(2);                             // Klawisz ukośnik wsteczny
            if (event == EV_WINDOWS_REPORT) wm_report();                             // Klawisz ,
            if (event == EV_PARTIAL) screen_toggle_mode();                           // Klawisz .
            if (event == EV_FONT_DEMO) font_demo_toggle();                           // Klawisz '
            if (event == EV_TILES_TOGGLE) tiles_toggle();                            // Klawisz ;
            if (event == EV_SCREEN_REPORT) {                                         // Klawisz /
                screen_stats_report();
                kprintf("      mapa: średnio %u pól odmalowanych na klatkę (z %d widocznych)\n", map_tiles_per_frame(), view_tiles_x * view_tiles_y);
            }
            if (event == EV_USB_PROBE) xhci_probe_start();                           // Klawisz A
            if (event == EV_SPREAD) smp_toggle_spread();                             // Klawisz V
            if (event == EV_TLB_DEMO) tlb_demo_start();                              // Klawisz I
            if (event == EV_COUNCIL) council_start();                                // Klawisz E
            if (event == EV_QUIT) palace_ask_quit();                                 // Klawisz Q
            if (event == EV_SOUND_REPORT) { audio_report(); palace_toggle_orchestra(); }    // Klawisz Home: raport i okno miksera
            if (event == EV_SOUND_TONE) audio_play(SOUND_TONE);                      // Klawisz PageUp
            if (event == EV_SOUND_FANFARE) audio_play(SOUND_FANFARE);                // Klawisz PageDown
            if (event == EV_SOUND_COIN) audio_play(SOUND_COIN);                      // Klawisz End
            if (event == EV_SOUND_SWORD) audio_play(SOUND_SWORD);                    // Klawisz Insert
            if (event == EV_SOUND_MUSIC) audio_music(!audio_music_playing());        // Klawisz Delete: muzyka wł./wył.
            if (event == EV_THREADS_WINDOW) palace_toggle_threads();                 // Klawisz `
            if (event == EV_MENU_CANCEL) wm_close_top();                             // Esc: zamknij okno na wierzchu
            if (event == EV_LEAGUE) process_spawn("liga", PARENT_NONE);              // Klawisz F7
            if (event == EV_CACHE_TOGGLE) bcache_set_enabled(!bcache_is_enabled());  // Klawisz F4
            if (event == EV_SCRIBE) process_spawn("kronikarz", PARENT_NONE);         // Klawisz F3
            if (event == EV_TOURNAMENT) process_spawn("turniej", PARENT_NONE);       // Klawisz =
            if (event == EV_CLEANUP_TEST) process_cleanup_test();                   // Klawisz Tab
            if (event == EV_USER_MEMORY) processes_report_memory();
            if (event == EV_DEADLOCK) deadlock_demo_start();       // Klawisz Y
            if (event == EV_TAXES) taxes_start();                  // Klawisz K
            if (event == EV_INVADE) enemies_invade();              // Klawisz J
            if (event == EV_AI_MODE) ai_toggle_mode();             // Klawisz G
            if (event == EV_GREEDY) task_create("zachłanny", greedy_thread, 0);    // Klawisz Z
            if (event == EV_TEST_OVERFLOW) {
                // Klasyka: bufor na 8 znaków, a imię ma ich więcej. Pętla kopiuje "do zera".
                const char* long_name = "Barbarossa Rudobrody";
                char* name = (char*)malloc(8);
                kprintf("[%u] Test: kopiuję %s do bufora na 8 znaków...\n", global_ticks, long_name);
                int i = 0;
                while (long_name[i] != 0) { name[i] = long_name[i]; i++; }
                name[i] = 0;
                free(name);         // Dopiero tutaj Strażnik zauważy martwego wartownika
            }
            if (event == EV_TEST_DOUBLE) {
                int* treasure = (int*)malloc(sizeof(int) * 4);
                treasure[0] = 1000;
                free(treasure);
                kprintf("[%u] Test: po zwolnieniu skarb ma wartość 0x%08x; zwalniam drugi raz...\n", global_ticks, treasure[0]);
                free(treasure);     // Ten sam wskaźnik zwolniony po raz drugi
            }
            if (event == EV_TEST_NULL) {
                // Klasyczny błąd: wskaźnik, który "na nic nie wskazuje", użyty jak prawdziwy
                Unit* nobody = 0;
                kprintf("[%u] Test: wpisuję pozycję jednostki przez pusty wskaźnik...\n", global_ticks);
                nobody->x = 42;
            }
            if (event == EV_TEST_UD) {
                kprintf("[%u] Test: wykonuję nieistniejący rozkaz...\n", global_ticks);
                __asm__ volatile("ud2");        // Rozkaz, który z definicji nie istnieje
            }

            event = pop_event(); // Bierzemy następną karteczkę, dopóki są
        }

        // Poczta przychodząca. Już nie zaglądamy do karty co klatkę: ramki odbiera wątek poczmistrza,
        // a nam zostawia tylko gotową kwotę.
        scores_poll();                  // Tablica wyników pobrana w tle? Pokaż jej okno.
        int received_gold = trade_take_received();
        if (received_gold > 0) {
            kprintf("[%u] Odebrano %d sztuk złota z sieci\n", global_ticks, received_gold);
            gold_add(received_gold);   // SĄSIAD PRZYSŁAŁ ZŁOTO!
            sound_effect(SOUND_COIN, 1500, 15);
        }

        // Obsługa czasu: uciszanie dźwięku i animacja migania (co pół sekundy = 50 tyknięć zegara)
        update_sound();
        if (global_ticks - last_blink_tick >= 50) {
            heap_check();           // Patrol Strażników: dwa razy na sekundę obchód całej sterty
            osadnik_visible = !osadnik_visible;
            last_blink_tick = global_ticks;
        }

        wm_update();                    // Okna: przeciąganie i kliknięcia
        palace_update();                // Kliknięcia, których nie przyjęło żadne okno, trafiają do mapy
        // Kamera jedzie za kursorem przy krawędzi ekranu - ale nie wtedy, gdy kursor właśnie ciągnie okno
        if (!wm_dragging()) camera_follow_mouse();

        // Armia: cztery razy na sekundę każdy wojownik robi losowy krok.
        if (global_ticks - last_wander_tick >= 25) {
            last_wander_tick = global_ticks;
            units_wander();
        }
        // Barbarzyńcy: walka i ruch. To, KTO liczy im drogę, zależy od trybu (klawisz G).
        enemies_update();

        // --- FAZA 2: RYSOWANIE W UKRYCIU (ZA KURTYNĄ) ---
        screen_frame_begin();             // Stoper klatki (raport pod klawiszem /)
        // Krok A: mapa zakrywa cały ekran oprócz paska stanu, więc osobne czyszczenie
        // brudnopisu nie jest już potrzebne - wystarczy zamalować sam pasek.
        map_set_season(season_now());     // Paleta terenu według kalendarza gry
        draw_world();
        fill_rect(0, view_pixels_y, screen_width, screen_height - view_pixels_y, 20, 20, 40);

        // Krok B: obiekty na mapie
        draw_object_on_tile(CAPITAL_X, CAPITAL_Y, SPRITE_CAPITAL, 0, font_City, 255, 255, 255); // Stolica

        if (state.miasto_aktywne) { // Miasto założone przez gracza
            draw_object_on_tile(state.miasto_x, state.miasto_y, SPRITE_CITY, 0, font_City, 255, 255, 255);
        }

        units_draw();   // Pomarańczowi wojownicy z koszar
        beacons_draw(); // Wieże sygnałowe - o tym, czy świecą, decydują ich wątki

        if (osadnik_visible) { // Migający Osadnik w aktualnej pozycji
            draw_object_on_tile(state.osadnik_x, state.osadnik_y, SPRITE_SETTLER, 0, font_S, 255, 255, 0);
        }

        enemies_draw(); // Krwiożercze AI na czerwono!
        processes_draw(); // Wysłannik programu użytkownika

        panel_draw();   // Panel boczny: tura, data, skarbiec, miniatura

        if (siec_gotowa) { // Ikona sieci
            if (tiles_active()) tiles_draw_sprite(SPRITE_NETWORK, 8, 8, 0, 0, 0, 0);
            else                draw_symbol(12, 8, font_Network, 255, 0, 255);
        }


        // Pasek stanu na dole ekranu - wreszcie możemy pisać tekstem!
        // Dwa wiersze: w górnym pamięć, w dolnym gra
        char status[160];
        HeapStats heap;
        heap_get_stats(&heap);
        ksnprintf(status, sizeof(status), "Wolne ramki: %u z %u   Regiony: %u z %u   Sterta: %u KB zajęte z %u KB, fragmentacja %u%%",
                  pmm_free_count(), pmm_total_count(), world_discovered_count(), WORLD_REGION_COUNT,
                  heap.used_bytes / 1024, heap.heap_bytes / 1024, heap_fragmentation(&heap));
        draw_text(16, view_pixels_y, status, 255, 255, 255);
        ksnprintf(status, sizeof(status), "Armia: %u   Złoto: %d   Ruda: %d/%d   Czas: %u s   Klatka: %u ms   A*: %s, %u ms   Programy: %u, ich osady: %u",
                  units_count(), gold, economy_ore_in_store(), STORE_CAPACITY, global_ticks / 100,
                  longest_frame_ms > shown_frame_ms ? longest_frame_ms : shown_frame_ms,
                  ai_is_threaded() ? "w wątku" : "w pętli", ai_round_ms(), process_count(), process_total_settlements());
        draw_text(16, view_pixels_y + 16, status, 255, 255, 255);
        if (safe_mode) draw_text(screen_width - 144, view_pixels_y + 16, "TRYB BEZPIECZNY", 255, 215, 0);

        archive_draw();         // Ekran archiwum (jeśli otwarty)
        font_demo_draw();       // Próba pisma (jeśli włączona)
        palace_draw_selection(); // Ramka wokół wskazanego pola
        wm_draw();              // Okna - nad mapą i panelami, pod kursorem myszy
        draw_game_message();    // Komunikat od któregoś z wątków

        // Zawsze rysuj Mysz NA SAMEJ GÓRZE wszystkiego
        draw_symbol(mouse_x, mouse_y, font_Cursor, 0, 255, 0);

        // --- FAZA 3: PODNIESIENIE KURTYNY ---
        // Wszystko narysowane na brudnopisie? Przenieś to naraz na monitor (z pomiarem czasu)!
        screen_present();

        // Krótka drzemka: czekamy na następne tyknięcie zegara (najwyżej 100 klatek na sekundę)
        sleep(1);
    }
}
