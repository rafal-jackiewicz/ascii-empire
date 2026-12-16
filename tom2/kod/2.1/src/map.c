// --- PLIK: src/map.c ---
// Mapa świata: kontynent

#include "screen.h"
#include "map.h"

// i półwysep schodzący na południe. Między nimi leży zatoka (Ocean), którą trzeba obejść.
void draw_land() {
    fill_rect(60, 60, 660, 160, LAND_R, LAND_G, LAND_B);   // Pas północny:  x 60..719,  y 60..219
    fill_rect(460, 220, 260, 220, LAND_R, LAND_G, LAND_B); // Półwysep:      x 460..719, y 220..439
}
