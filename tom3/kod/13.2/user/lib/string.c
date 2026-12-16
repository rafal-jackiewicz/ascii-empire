// --- PLIK: user/lib/string.c ---
// Elementarz: napisy i pamięć

#include "ae.h"

int ae_strlen(const char* text) {
    int length = 0;
    while (text[length] != 0) length++;
    return length;
}

void ae_memset(void* destination, int value, unsigned int size) {
    unsigned char* bytes = (unsigned char*)destination;
    for (unsigned int i = 0; i < size; i++) bytes[i] = (unsigned char)value;
}

int ae_abs(int value) {
    return value < 0 ? -value : value;
}
