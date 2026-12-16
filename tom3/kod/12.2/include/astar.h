// --- PLIK: include/astar.h ---
#ifndef ASTAR_H_INCLUDED
#define ASTAR_H_INCLUDED

int calculate_heuristic(int x1, int y1, int x2, int y2);
int find_path_astar(int start_x, int start_y, int target_x, int target_y, int* next_x, int* next_y);

#endif
