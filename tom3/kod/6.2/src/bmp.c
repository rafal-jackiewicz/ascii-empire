// --- PLIK: src/bmp.c ---
// Czytnik plików BMP. To jeden z najprostszych formatów graficznych: dwa nagłówki, a po nich
// surowe piksele, linia po linii. Trzy rzeczy potrafią jednak zaskoczyć:
//   1. linie są zwykle zapisane OD DOŁU do góry,
//   2. każda linia jest dopełniona zerami do wielokrotności 4 bajtów,
//   3. składowe koloru idą w kolejności niebieska, zielona, czerwona.

#include "kprintf.h"
#include "heap.h"
#include "vfs.h"
#include "bmp.h"

#define BMP_MAX_SIDE   4096                 // Większych obrazów nie przyjmujemy
#define BMP_MAX_BYTES  (16 * 1024 * 1024)   // ...ani plików dłuższych niż 16 MB

// Wczytuje cały plik do pamięci ze sterty. Zwraca wskaźnik (do zwolnienia przez free) albo 0.
static unsigned char* read_whole_file(const char* path, unsigned int* size) {
    int fd = vfs_open(path, O_READ);
    if (fd < 0) { kprintf("BMP: nie ma pliku %s\n", path); return 0; }
    int length = vfs_size(fd);
    if (length < (int)(sizeof(BmpFileHeader) + sizeof(BmpInfoHeader)) || length > BMP_MAX_BYTES) {
        kprintf("BMP: plik %s ma podejrzany rozmiar (%d bajtów)\n", path, length);
        vfs_close(fd);
        return 0;
    }
    unsigned char* data = (unsigned char*)malloc((unsigned int)length);
    if (data == 0) { kprintf("BMP: brak pamięci na plik %s\n", path); vfs_close(fd); return 0; }

    int done = 0;
    while (done < length) {                 // Odczyt może oddawać plik po kawałku
        int got = vfs_read(fd, data + done, (unsigned int)(length - done));
        if (got <= 0) break;
        done += got;
    }
    vfs_close(fd);
    if (done != length) { kprintf("BMP: plik %s urwał się po %d bajtach\n", path, done); free(data); return 0; }
    *size = (unsigned int)length;
    return data;
}

int image_load_bmp(const char* path, Image* image) {
    image->pixels = 0;
    image->width = image->height = 0;

    unsigned int size;
    unsigned char* data = read_whole_file(path, &size);
    if (data == 0) return 0;

    const BmpFileHeader* file = (const BmpFileHeader*)data;
    const BmpInfoHeader* info = (const BmpInfoHeader*)(data + sizeof(BmpFileHeader));
    const char* problem = 0;

    // Plik pochodzi z zewnątrz. Zanim skorzystamy z jakiejkolwiek liczby, sprawdzamy ją -
    // od szerokości i wysokości zależy, ile pamięci przydzielimy i jak daleko będziemy czytać.
    int top_down = info->height < 0;
    int width = info->width, height = top_down ? -info->height : info->height;
    unsigned int bytes_per_pixel = info->bits_per_pixel / 8;
    if (file->signature[0] != 'B' || file->signature[1] != 'M') problem = "to nie jest plik BMP (brak liter BM)";
    else if (info->header_size < 40) problem = "nieznana odmiana nagłówka";
    else if (info->planes != 1) problem = "pole 'planes' musi być równe 1";
    else if (info->bits_per_pixel != 24 && info->bits_per_pixel != 32) problem = "obsługujemy tylko 24 i 32 bity na piksel";
    else if (info->compression != 0 && !(info->compression == 3 && info->bits_per_pixel == 32)) problem = "plik jest skompresowany";
    else if (width < 1 || height < 1 || width > BMP_MAX_SIDE || height > BMP_MAX_SIDE) problem = "podejrzane wymiary";

    // Długość jednej linii w pliku: piksele dopełnione do wielokrotności 4 bajtów
    unsigned int row_bytes = 0;
    if (problem == 0) {
        row_bytes = ((unsigned int)width * bytes_per_pixel + 3) & ~3u;
        if (file->data_offset < sizeof(BmpFileHeader) + info->header_size || file->data_offset > size ||
            row_bytes * (unsigned int)height > size - file->data_offset) {
            problem = "plik jest krótszy, niż zapowiada nagłówek";
        }
    }
    if (problem != 0) {
        kprintf("BMP: %s: %s\n", path, problem);
        free(data);
        return 0;
    }

    Pixel* pixels = (Pixel*)malloc((unsigned int)width * (unsigned int)height * sizeof(Pixel));
    if (pixels == 0) { kprintf("BMP: brak pamięci na obraz %dx%d\n", width, height); free(data); return 0; }

    for (int y = 0; y < height; y++) {
        // Która linia PLIKU zawiera linię y obrazu? Przy zapisie od dołu - liczona od końca.
        int file_row = top_down ? y : (height - 1 - y);
        const unsigned char* in = data + file->data_offset + (unsigned int)file_row * row_bytes;
        Pixel* out = pixels + y * width;
        for (int x = 0; x < width; x++) {
            unsigned int b = in[0], g = in[1], r = in[2];
            Pixel color = RGB(r, g, b);
            if (bytes_per_pixel == 4) {
                // Plik 32-bitowy ma czwartą składową: "alfa", czyli krycie. Uznajemy dwa stany.
                out[x] = in[3] >= 128 ? (color | PIXEL_OPAQUE) : 0;
            } else {
                // Plik 24-bitowy nie ma krycia - umawiamy się, że jaskrawy róż znaczy "przezroczyste"
                out[x] = (r == 255 && g == 0 && b == 255) ? 0 : (color | PIXEL_OPAQUE);
            }
            in += bytes_per_pixel;
        }
    }
    unsigned int bits = info->bits_per_pixel;   // Zapamiętujemy PRZED zwolnieniem: 'info' wskazuje do wnętrza 'data'
    free(data);                                 // Surowy plik nie jest już potrzebny

    image->width = width;
    image->height = height;
    image->pixels = pixels;
    kprintf("BMP: %s wczytany: %dx%d, %u bitów na piksel, linie %s, %u bajtów na linię w pliku\n", path, width, height,
            bits, top_down ? "od góry" : "od dołu", row_bytes);
    return 1;
}

void image_free(Image* image) {
    if (image->pixels != 0) free(image->pixels);
    image->pixels = 0;
    image->width = image->height = 0;
}

// PRZYCINANIE: wspólne dla obu funkcji rysujących. Zawęża wycinek tak, by mieścił się
// i w obrazie źródłowym, i w oknie przycinania. Zwraca 0, gdy nic nie zostało do narysowania.
static int clip(const Image* image, int* sx, int* sy, int* w, int* h, int* dx, int* dy) {
    if (image->pixels == 0) return 0;
    if (*sx < 0) { *w += *sx; *dx -= *sx; *sx = 0; }
    if (*sy < 0) { *h += *sy; *dy -= *sy; *sy = 0; }
    if (*sx + *w > image->width) *w = image->width - *sx;
    if (*sy + *h > image->height) *h = image->height - *sy;
    if (*dx < clip_x0) { int cut = clip_x0 - *dx; *w -= cut; *sx += cut; *dx = clip_x0; }
    if (*dy < clip_y0) { int cut = clip_y0 - *dy; *h -= cut; *sy += cut; *dy = clip_y0; }
    if (*dx + *w > clip_x1) *w = clip_x1 - *dx;
    if (*dy + *h > clip_y1) *h = clip_y1 - *dy;
    return *w > 0 && *h > 0;
}

void draw_image_part(const Image* image, int sx, int sy, int w, int h, int dx, int dy) {
    if (!clip(image, &sx, &sy, &w, &h, &dx, &dy)) return;
    screen_damage(dx, dy, w, h);
    for (int row = 0; row < h; row++) {
        const Pixel* in = image->pixels + (sy + row) * image->width + sx;
        Pixel* out = backbuffer + (dy + row) * screen_width + dx;
        for (int col = 0; col < w; col++) {
            Pixel p = in[col];
            if (p & PIXEL_OPAQUE) out[col] = p & 0x00FFFFFF;        // Przezroczyste zostawiają to, co było pod spodem
        }
    }
}

void draw_image_part_tinted(const Image* image, int sx, int sy, int w, int h, int dx, int dy, int r, int g, int b) {
    if (!clip(image, &sx, &sy, &w, &h, &dx, &dy)) return;
    screen_damage(dx, dy, w, h);
    for (int row = 0; row < h; row++) {
        const Pixel* in = image->pixels + (sy + row) * image->width + sx;
        Pixel* out = backbuffer + (dy + row) * screen_width + dx;
        for (int col = 0; col < w; col++) {
            Pixel p = in[col];
            if (!(p & PIXEL_OPAQUE)) continue;
            unsigned int pr = (p >> 16) & 0xFF, pg = (p >> 8) & 0xFF, pb = p & 0xFF;
            if (pr == pg && pg == pb) {
                // Szarość: jej jasność (0-255) skaluje kolor właściciela. Biały daje pełną barwę, ciemnoszary - cień.
                out[col] = RGB(r * pr / 255, g * pr / 255, b * pr / 255);
            } else {
                out[col] = p & 0x00FFFFFF;
            }
        }
    }
}
