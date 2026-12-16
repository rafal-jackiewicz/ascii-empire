// --- PLIK: include/panic.h ---
#ifndef PANIC_H_INCLUDED
#define PANIC_H_INCLUDED

// Stan procesora zapisany na stosie w chwili wyjątku.
// Kolejność pól odpowiada DOKŁADNIE kolejności, w jakiej wartości trafiły na stos
// (patrz exc_common w pliku interrupts.asm) - od ostatnio odłożonej.
typedef struct {
    unsigned int es, ds;        // Segmenty danych przerwanego kodu (odkłada nasz "łapacz")
    unsigned int edi, esi, ebp, esp_before_pusha, ebx, edx, ecx, eax;  // Rozkaz pusha
    unsigned int int_no;        // Numer wyjątku (odkłada nasz "łapacz")
    unsigned int err_code;      // Kod błędu (odkłada procesor albo nasz "łapacz" jako 0)
    unsigned int eip, cs, eflags;                                      // Odkłada procesor
    unsigned int user_esp, user_ss;     // Tylko gdy wyjątek zastał procesor w pierścieniu 3
} ExceptionFrame;

void exceptions_init();                    // Wpisuje 32 wyjątki procesora do IDT
void exception_handler_c(ExceptionFrame* frame);
void panic(const char* message);           // Awaryjne zatrzymanie systemu z komunikatem
void panicf(const char* format, ...);      // To samo, ale komunikat składamy jak w kprintf

#endif
