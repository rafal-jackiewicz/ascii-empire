// --- PLIK: src/panic.c ---
// Kroniki Klęski: obsługa wyjątków procesora i ekran awarii

#include "io.h"
#include "idt.h"
#include "screen.h"
#include "text.h"
#include "kprintf.h"
#include "console.h"
#include "sound.h"
#include "panic.h"
#include "smp.h"
#include "vmm.h"
#include "task.h"
#include "process.h"

// Adresy 32 "łapaczy" wyjątków z pliku interrupts.asm
extern uptr exception_stubs[32];

// Nazwy wyjątków procesora x86 (numery 0-31 zastrzegł Intel)
static const char* exception_names[32] = {
    "Dzielenie przez zero",                  //  0  #DE
    "Pułapka debuggera",                     //  1  #DB
    "Przerwanie niemaskowalne (NMI)",        //  2
    "Punkt wstrzymania (breakpoint)",        //  3  #BP
    "Przepełnienie (overflow)",              //  4  #OF
    "Przekroczenie zakresu (bound)",         //  5  #BR
    "Nieznany rozkaz procesora",             //  6  #UD
    "Koprocesor niedostępny",                //  7  #NM
    "Podwójny błąd",                         //  8  #DF
    "Przekroczenie segmentu koprocesora",    //  9
    "Błędny segment TSS",                    // 10  #TS
    "Segment nieobecny",                     // 11  #NP
    "Błąd segmentu stosu",                   // 12  #SS
    "Naruszenie ochrony (General Protection)", // 13  #GP
    "Błąd strony (Page Fault)",              // 14  #PF
    "Zarezerwowany",                         // 15
    "Błąd koprocesora x87",                  // 16  #MF
    "Błąd wyrównania",                       // 17  #AC
    "Błąd sprzętowy (Machine Check)",        // 18  #MC
    "Błąd obliczeń SIMD",                    // 19  #XM
    "Wyjątek wirtualizacji",                 // 20  #VE
    "Błąd ochrony przepływu sterowania",     // 21  #CP
    "Zarezerwowany", "Zarezerwowany", "Zarezerwowany", "Zarezerwowany",
    "Zarezerwowany", "Zarezerwowany", "Zarezerwowany", "Zarezerwowany",
    "Zarezerwowany", "Zarezerwowany"
};

void exceptions_init() {
    for (int i = 0; i < 32; i++) {
        set_idt_gate(i, exception_stubs[i]);
    }
    // Podwójny błąd (nr 8) obsługujemy na stosie awaryjnym nr 1 z TSS (patrz gdt.c):
    // skoro do niego doszło, zwykłemu stosowi nie można już ufać.
    set_idt_gate_ist(8, 1);
}

// Na czym rysować ekran awarii? Jeśli awaria nastąpiła podczas startu, Tablica Ogłoszeń jest
// jeszcze aktywna: raport trafi na nią razem z resztą dziennika i będzie widać, CO jądro robiło
// tuż przed awarią. Czerwony ekran rysujemy tylko wtedy, gdy ekran należy już do gry.
static int use_backbuffer() { return backbuffer != 0 && !console_active(); }

// Jedna linia raportu: trafia jednocześnie na port szeregowy i na ekran
static int report_y;
static void report(const char* format, ...) PRINTF_LIKE(1, 2);
static void report(const char* format, ...) {
    char line[200];
    va_list args;
    va_start(args, format);
    kvsnprintf(line, sizeof(line), format, args);
    va_end(args);

    kprintf("%s\n", line);
    if (use_backbuffer()) draw_text(40, report_y, line, 255, 255, 255);
    report_y += 20;
}

// Przygotowanie ekranu awarii: ciemnoczerwone tło i tytuł
static void panic_screen_begin() {
    __asm__ volatile("cli");     // Od teraz nic nie może nam przerwać
    smp_stop_others();           // ...także pozostałe procesory: zatrzymujemy je, zanim coś jeszcze zepsują
    kprintf_emergency = 1;       // ...i żadna blokada nie może nas zatrzymać
    stop_sound();

    // Jeśli awaria nastąpiła, zanim powstał brudnopis, zostaje nam sam dziennik. (Dawniej rysowaliśmy
    // wtedy wprost po pamięci karty - ale brudnopis ma teraz własny format pikseli, inny niż karta.)
    if (use_backbuffer()) {
        fill_rect(0, 0, screen_width, screen_height, 110, 0, 0);
        draw_text(40, 40, "=== KRONIKI KLĘSKI ===", 255, 215, 0);
    }
    kprintf("\n=== KRONIKI KLĘSKI ===\n");
    report_y = 80;

    // Który wątek zawinił?
    Task* task = task_current();
    if (task != 0) report("Wątek nr %u (\"%s\")", task->id, task->name);
}

// Zakończenie: pokazujemy raport i zatrzymujemy procesor na zawsze
static void panic_screen_end() {
    report_y += 20;
    report("System został zatrzymany. Uruchom maszynę ponownie.");
    if (use_backbuffer()) swap_buffers_full();       // Cały obraz, bez porównywania: w czasie awarii nie ufamy niczemu
    while (1) {
        __asm__ volatile("hlt");
    }
}

// Ślad stosu: wędrujemy po łańcuchu zapisanych rejestrów RBP.
// Każda funkcja w C zaczyna się od "push rbp; mov rbp, rsp", więc pod adresem [RBP]
// leży RBP funkcji wywołującej, a pod [RBP+8] - adres powrotu do niej.
// Parametr 'rip' to adres, od którego zaczynamy raport (0 = pomiń).
static void report_stack_trace(uptr rip, uptr rbp) {
    report("Ślad stosu (nazwy funkcji poda polecenie: addr2line -f -e build/kernel.elf ADRES):");
    if (rip != 0) report("    tu nastąpił wyjątek:  %p", (void*)rip);

    // Każdy wątek ma własny stos - pytamy, gdzie leży stos tego, który zawinił
    uptr stack_low, stack_high;
    task_stack_bounds(&stack_low, &stack_high);

    for (int depth = 0; depth < 8; depth++) {
        // Poprawny RBP musi wskazywać w głąb stosu wątku; wszystko inne to uszkodzony łańcuch
        if (rbp < stack_low || rbp >= stack_high || (rbp & 7) != 0) break;
        uptr* frame = (uptr*)rbp;
        uptr return_address = frame[1];
        if (return_address == 0) break;
        report("    wywołane z:           %p", (void*)return_address);
        rbp = frame[0];
    }
}

static uptr read_cr2(void) {
    uptr address;
    __asm__ volatile("mov %%cr2, %0" : "=r" (address));
    return address;
}

// Błąd strony (wyjątek 14) niesie dwie dodatkowe informacje:
//  - w rejestrze CR2 procesor zostawia adres, do którego program próbował sięgnąć,
//  - bity kodu błędu mówią, co dokładnie poszło nie tak.
static void report_page_fault(ExceptionFrame* f) {
    uptr address = read_cr2();
    // Bit 4 kodu błędu: procesor nie czytał danych, tylko POBIERAŁ ROZKAZ do wykonania
    report((f->err_code & 16) ? "Błąd strony: próba WYKONANIA rozkazu spod adresu %p (rejestr CR2)"
           : (f->err_code & 2) ? "Błąd strony: próba ZAPISU pod adres %p (rejestr CR2)"
                               : "Błąd strony: próba ODCZYTU spod adresu %p (rejestr CR2)", (void*)address);
    report("Przyczyna: %s",
           (f->err_code & 1) ? "strona istnieje, ale nie wolno tego z nią robić"
                             : "pod tym adresem nie ma żadnej strony");
    if (address < 4096) {
        report("Adres leży na stronie zerowej - to niemal na pewno pusty wskaźnik (NULL)!");
    }
}

// Tu lądują wszystkie 32 wyjątki procesora
void exception_handler_c(ExceptionFrame* f) {
    // Błąd strony dajemy najpierw zarządcy pamięci wirtualnej. Jeśli go naprawi, po prostu
    // wracamy: rozkaz iretq przywróci stan procesora i PONOWNIE wykona rozkaz, który zawiódł.
    if (f->int_no == 14) {
        if (vmm_handle_page_fault(read_cr2(), (unsigned int)f->err_code)) return;
    }

    // Wyjątek w pierścieniu 3 to kłopot programu, nie jądra. Zabijamy winowajcę i gramy dalej.
    // (Dwa najmłodsze bity zapisanego CS mówią, w którym pierścieniu pracował przerwany kod.)
    if ((f->cs & 3) == 3 && process_current() != 0) {
        if (f->int_no == 14) {
            process_kill_current((f->err_code & 16) ? "próba wykonania rozkazu spod adresu %p - to strona z danymi (instrukcja pod %p)"
                                 : (f->err_code & 2) ? "próba zapisu pod adres %p (instrukcja pod %p)"
                                                     : "próba odczytu spod adresu %p (instrukcja pod %p)", (void*)read_cr2(), (void*)f->rip);
        }
        process_kill_current("wyjątek nr %d (%s) w instrukcji pod %p",
                             (int)f->int_no, exception_names[f->int_no & 31], (void*)f->rip);
    }

    panic_screen_begin();
    report("Wyjątek nr %d: %s", (int)f->int_no, exception_names[f->int_no & 31]);
    report("Kod błędu: 0x%08x", (unsigned int)f->err_code);
    if (f->int_no == 14) report_page_fault(f);
    report_y += 10;
    report("Procesor zatrzymał się na instrukcji pod adresem RIP = %p", (void*)f->rip);
    report_y += 10;
    // Szesnaście rejestrów po 64 bity: raport ma dwa razy więcej linii i dwa razy dłuższe liczby
    report("RAX=%p  RBX=%p  RCX=%p", (void*)f->rax, (void*)f->rbx, (void*)f->rcx);
    report("RDX=%p  RSI=%p  RDI=%p", (void*)f->rdx, (void*)f->rsi, (void*)f->rdi);
    report("RBP=%p  RSP=%p  R8 =%p", (void*)f->rbp, (void*)f->rsp, (void*)f->r8);
    report("R9 =%p  R10=%p  R11=%p", (void*)f->r9, (void*)f->r10, (void*)f->r11);
    report("R12=%p  R13=%p  R14=%p", (void*)f->r12, (void*)f->r13, (void*)f->r14);
    report("R15=%p  CS=%04x  SS=%04x  RFLAGS=%08x", (void*)f->r15, (unsigned int)f->cs, (unsigned int)f->ss, (unsigned int)f->rflags);
    if (f->cs & 3) {
        // Dwa najmłodsze bity CS to pierścień, w którym pracował przerwany kod
        report("Wyjątek nastąpił w PIERŚCIENIU 3 (program użytkownika)");
    }
    report_y += 10;
    report_stack_trace(f->rip, f->rbp);
    panic_screen_end();
}

// Zatrzymanie na własne życzenie jądra ("tego się nie da naprawić")
void panic(const char* message) {
    unsigned int ebp;
    __asm__ volatile("mov %%ebp, %0" : "=r" (ebp));

    panic_screen_begin();
    report("Panika jądra: %s", message);
    report_y += 10;
    report_stack_trace(0, ebp);
    panic_screen_end();
}

// Panika z komunikatem składanym z kawałków (jak kprintf)
void panicf(const char* format, ...) {
    static char message[160];
    va_list args;
    va_start(args, format);
    kvsnprintf(message, sizeof(message), format, args);
    va_end(args);
    panic(message);
}
