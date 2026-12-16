// --- PLIK: src/panic.c ---
// Kroniki Klęski: obsługa wyjątków procesora i ekran awarii

#include "io.h"
#include "idt.h"
#include "screen.h"
#include "text.h"
#include "kprintf.h"
#include "sound.h"
#include "panic.h"
#include "smp.h"
#include "vmm.h"
#include "task.h"
#include "process.h"

// Adresy 32 "łapaczy" wyjątków z pliku interrupts.asm
extern unsigned int exception_stubs[32];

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
}

// Jedna linia raportu: trafia jednocześnie na port szeregowy i na ekran
static int report_y;
static void report(const char* format, ...) {
    char line[200];
    va_list args;
    va_start(args, format);
    kvsnprintf(line, sizeof(line), format, args);
    va_end(args);

    kprintf("%s\n", line);
    if (backbuffer != 0) draw_text(40, report_y, line, 255, 255, 255);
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
    if (backbuffer != 0) {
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
    if (backbuffer != 0) swap_buffers_full();       // Cały obraz, bez porównywania: w czasie awarii nie ufamy niczemu
    while (1) {
        __asm__ volatile("hlt");
    }
}

// Ślad stosu: wędrujemy po łańcuchu zapisanych rejestrów EBP.
// Przy naszych opcjach kompilacji funkcja w C zaczyna się od "push ebp; mov ebp, esp", więc pod adresem [EBP]
// leży EBP funkcji wywołującej, a pod [EBP+4] - adres powrotu do niej.
// Parametr 'eip' to adres, od którego zaczynamy raport (0 = pomiń).
static void report_stack_trace(unsigned int eip, unsigned int ebp) {
    report("Ślad stosu (nazwy funkcji poda polecenie: addr2line -f -e build/kernel.elf ADRES):");
    if (eip != 0) report("    tu nastąpił wyjątek:  %p", eip);
    // Każdy wątek ma własny stos - pytamy, gdzie leży stos tego, który zawinił
    unsigned int stack_low, stack_high;
    task_stack_bounds(&stack_low, &stack_high);

    for (int depth = 0; depth < 8; depth++) {
        // Poprawny EBP musi wskazywać w głąb stosu wątku; wszystko inne to uszkodzony łańcuch
        if (ebp < stack_low || ebp >= stack_high || (ebp & 3) != 0) break;
        unsigned int* frame = (unsigned int*)ebp;
        unsigned int return_address = frame[1];
        if (return_address == 0) break;
        report("    wywołane z:           %p", return_address);
        ebp = frame[0];
    }
}

// Błąd strony (wyjątek 14) niesie dwie dodatkowe informacje:
//  - w rejestrze CR2 procesor zostawia adres, do którego program próbował sięgnąć,
//  - bity kodu błędu mówią, co dokładnie poszło nie tak.
static void report_page_fault(ExceptionFrame* f) {
    unsigned int address;
    __asm__ volatile("mov %%cr2, %0" : "=r" (address));

    report((f->err_code & 2) ? "Błąd strony: próba ZAPISU pod adres 0x%08x (rejestr CR2)"
                             : "Błąd strony: próba ODCZYTU spod adresu 0x%08x (rejestr CR2)", address);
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
    // wracamy: rozkaz iretd przywróci stan procesora i PONOWNIE wykona rozkaz, który zawiódł.
    if (f->int_no == 14) {
        unsigned int address;
        __asm__ volatile("mov %%cr2, %0" : "=r" (address));
        if (vmm_handle_page_fault(address, f->err_code)) return;
    }

    // Wyjątek w pierścieniu 3 to kłopot programu, nie jądra. Zabijamy winowajcę i gramy dalej.
    // (Dwa najmłodsze bity zapisanego CS mówią, w którym pierścieniu pracował przerwany kod.)
    if ((f->cs & 3) == 3 && process_current() != 0) {
        if (f->int_no == 14) {
            unsigned int address;
            __asm__ volatile("mov %%cr2, %0" : "=r" (address));
            process_kill_current((f->err_code & 2) ? "próba zapisu pod adres 0x%08x (instrukcja pod 0x%08x)"
                                                   : "próba odczytu spod adresu 0x%08x (instrukcja pod 0x%08x)", address, f->eip);
        }
        process_kill_current("wyjątek nr %d (%s) w instrukcji pod 0x%08x",
                             f->int_no, exception_names[f->int_no & 31], f->eip);
    }

    panic_screen_begin();

    report("Wyjątek nr %d: %s", f->int_no, exception_names[f->int_no & 31]);
    report("Kod błędu: 0x%08x", f->err_code);
    if (f->int_no == 14) report_page_fault(f);
    report_y += 10;
    report("Procesor zatrzymał się na instrukcji pod adresem EIP = 0x%08x", f->eip);
    report_y += 10;
    report("EAX=%08x  EBX=%08x  ECX=%08x  EDX=%08x", f->eax, f->ebx, f->ecx, f->edx);
    report("ESI=%08x  EDI=%08x  EBP=%08x  ESP=%08x", f->esi, f->edi, f->ebp, f->esp_before_pusha + 20);
    report("CS=%04x  EFLAGS=%08x", f->cs, f->eflags);
    if (f->cs & 3) {
        // Dwa najmłodsze bity CS to pierścień, w którym pracował przerwany kod
        report("Wyjątek nastąpił w PIERŚCIENIU 3 (program użytkownika); jego stos: SS=%04x ESP=%08x", f->user_ss, f->user_esp);
    }
    report_y += 10;
    report_stack_trace(f->eip, f->ebp);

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
