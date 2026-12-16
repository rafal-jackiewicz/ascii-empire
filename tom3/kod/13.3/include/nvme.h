// --- PLIK: include/nvme.h ---
// Dysk NVMe (rozdział 13.3): uruchomienie kontrolera i jego wizytówka
#ifndef NVME_H
#define NVME_H
#include "types.h"

typedef struct {
    int present;                    // 1 = kontroler uruchomiony i przedstawił się
    char model[41];
    char firmware[9];
    unsigned int namespaces;        // Najwyższy dopuszczalny numer "przestrzeni nazw" (dysku logicznego)
    unsigned int max_transfer_shift;// Największa przesyłka: 2^n stron (0 = bez ograniczenia)
    u64 sectors;                    // Rozmiar pierwszej przestrzeni nazw
    unsigned int sector_size;
} NvmeInfo;

extern NvmeInfo nvme_info;
void nvme_init();                   // Szuka kontrolera, uruchamia go i wypisuje, co o sobie powiedział
void nvme_report();                 // Rozkaz "nvme"

#endif
