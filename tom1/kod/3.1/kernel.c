// --- PLIK: kernel.c ---
// Główny plik logiki naszego nowego "ASCII Empire".

void main() {
    // 1. Odbieramy "kartkę z biurka"
    // Deklarujemy wskaźnik na adres 0x5000, gdzie Bootloader zostawił adres LFB
    unsigned int *lfb_pointer_address = (unsigned int *)0x5000;
    
    // Odczytujemy samą wartość, która tam leży (prawdziwy adres pamięci wideo)
    unsigned int lfb_address = *lfb_pointer_address;

    // 2. Tworzymy wskaźnik, którym będziemy malować po ekranie.
    // Typ 'unsigned char' oznacza pojedynczy bajt (wartości 0-255).
    volatile unsigned char *vram = (volatile unsigned char *)lfb_address;

    // 3. Parametry naszego nowego świata (Tryb 0x118 to 1024x768)
    int width = 1024;
    int height = 768;
    int bytes_per_pixel = 3; // Tryb 0x118 to w QEMU 24 bity = 3 bajty/piksel.
                             // Jeśli zamiast oceanu widzisz skośne pasy, Twoja maszyna
                             // używa 32 bitów — zmień tę wartość na 4.

    // 4. Pętla rysująca Ocean
    // Przechodzimy przez każdy wiersz (y) i każdą kolumnę (x)
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            
            // Wyliczamy, w którym miejscu w pamięci zaczyna się nasz konkretny piksel
            int offset = (y * width + x) * bytes_per_pixel;
            
            // Format to BGR (Blue, Green, Red)
            vram[offset]     = 200;  // Niebieski (mocno widoczny, by stworzyć kolor Oceanu)
            vram[offset + 1] = 50;   // Zielony
            vram[offset + 2] = 0;    // Czerwony
        }
    }

    // Zamrażamy grę w nieskończonej pętli
    while(1) {}
}
