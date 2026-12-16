// --- PLIK: kernel.c ---
#include "font.h" // Dołączamy nasze tekturowe szablony

// Zmienne globalne dla ekranu (aby funkcja rysująca miała do nich dostęp)
int width = 1024;
int height = 768;
int bytes_per_pixel = 3;
volatile unsigned char *vram; // Wskaźnik na pamięć ekranu

// Funkcja malująca szablon (matrycę 8x16) w danym miejscu ekranu (pos_x, pos_y)
void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b) {
    // Pętla przechodząca przez 16 wierszy (wysokość litery)
    for (int row = 0; row < 16; row++) {
        unsigned char row_data = bitmap[row]; // Bierzemy jeden wiersz szablonu (1 bajt)
        
        // Pętla przechodząca przez 8 kolumn (szerokość litery)
        for (int col = 0; col < 8; col++) {
            
            // Operacja bitowa: sprawdzamy, czy bit na danej pozycji (od lewej) to 1.
            // (128 to binarnie 10000000. Przesuwamy jedynkę w prawo o wartość 'col').
            if (row_data & (128 >> col)) {
                
                // Jeśli bit to 1, malujemy piksel na podany kolor!
                // Najpierw wyliczamy jego dokładny adres na ekranie
                int pixel_x = pos_x + col;
                int pixel_y = pos_y + row;
                int offset = (pixel_y * width + pixel_x) * bytes_per_pixel;
                
                // VESA (1024x768x24) używa formatu BGR (Blue, Green, Red)
                vram[offset]     = b; // Niebieski
                vram[offset + 1] = g; // Zielony
                vram[offset + 2] = r; // Czerwony
            }
            // Jeśli bit to 0, po prostu ignorujemy (tektura szablonu chroni tło).
        }
    }
}

void main() {
    // 1. Odbieramy adres LFB od Bootloadera
    unsigned int *lfb_pointer_address = (unsigned int *)0x5000;
    vram = (volatile unsigned char *)(*lfb_pointer_address);

    // 2. Malujemy Ocean (Tło mapy)
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            int offset = (y * width + x) * bytes_per_pixel;
            vram[offset]     = 200;  // Blue
            vram[offset + 1] = 50;   // Green
            vram[offset + 2] = 0;    // Red
        }
    }

    // 3. Ożywiamy naszą grę! 
    // Rysujemy Osadnika (S) w okolicach środka ekranu (X=500, Y=300) na żółto (R=255, G=255, B=0)
    draw_symbol(500, 300, font_S, 255, 255, 0);
    
    // Rysujemy Miasto (⌂) nieco obok (X=520, Y=300) na biało (R=255, G=255, B=255)
    draw_symbol(520, 300, font_City, 255, 255, 255);

    // Nieskończona pętla utrzymująca działanie gry
    while(1) {}
}
