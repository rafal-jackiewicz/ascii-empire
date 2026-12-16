// --- PLIK: kernel.c ---
// Główny plik logiki naszego nowego "ASCII Empire".

void main() {
    // 1. Deklaracja wskaźnika (pointera) na początek pamięci wideo.
    // Używamy słowa "volatile" (ulotny), aby powiedzieć kompilatorowi C: 
    // "Nigdy nie ignoruj ani nie optymalizuj tej zmiennej, ona celuje w fizyczny sprzęt!".
    volatile char *video_memory = (volatile char*) 0xB8000;
    
    // 2. Wiadomość powitalna do wypisania (nasz łańcuch znaków)
    const char *message = "Witaj Wodzu!";
    
    int i = 0;  // Licznik dla liter w naszym słowie (message)
    int j = 0;  // Licznik dla bajtów w pamięci sprzętowej wideo (video_memory)
    
    // 3. Pętla rysująca
    // Tablice znaków (łańcuchy tekstowe) w języku C kończą się ukrytym bajtem o wartości 0 (zapisywanym '\0').
    while (message[i] != 0) {
        // Zapisujemy pojedynczą literę (kod ASCII) do pierwszego bajtu kafelka
        video_memory[j] = message[i];
        
        // Zapisujemy kolor do drugiego bajtu kafelka
        // W standardzie VGA kolor 0x05 to fioletowy (Magenta) tekst na czarnym (0x00) tle.
        video_memory[j + 1] = 0x05;
        
        i++;        // Przejdź do następnej litery z naszego słowa ("W", potem "i", "t"...)
        j += 2;     // Przejdź o DWA kroki dalej w pamięci graficznej 
                    // (bo z każdym znakiem zużywamy 2 bajty: literę + kolor)
    }
    
    // Kiedy procesor skończy rysować, wraca do pliku kernel_entry.asm
    // i zostaje uwięziony w bezpiecznej, nieskończonej pętli.
    return;
}
