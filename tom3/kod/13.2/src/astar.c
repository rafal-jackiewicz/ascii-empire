// --- PLIK: src/astar.c ---
// Sztuczna inteligencja: algorytm A*

#include "slab.h"
#include "map.h"
#include "astar.h"

// =====================================================================
// SZTUCZNA INTELIGENCJA (Pełny Algorytm Szukania Ścieżki A*)
// =====================================================================

// Pełna struktura pojedynczego kafelka mapy dla AI
typedef struct AStarNode {
    int x;
    int y;
    int g_cost;               // Koszt od startu do tego punktu
    int h_cost;               // Przewidywany koszt do celu (Heurystyka)
    int f_cost;               // Całkowity koszt (g + h)
    struct AStarNode* parent; // Wskaźnik wstecz do odtworzenia pełnej ścieżki
    struct AStarNode* next;   // Wskaźnik do tworzenia listy łączonej (Open/Closed List)
} AStarNode;

// Węzły A* to tysiące jednakowych, krótko żyjących obiektów - idealni lokatorzy koszar
static SlabCache* node_cache = 0;

static AStarNode* node_alloc() {
    if (node_cache == 0) node_cache = slab_cache_create("węzły A*", sizeof(AStarNode));
    return (AStarNode*)slab_alloc(node_cache);
}

// Oblicza odległość "Manhattan" (suma różnic w poziomie i w pionie, bez skosów)
int calculate_heuristic(int x1, int y1, int x2, int y2) {
    int dx = x1 > x2 ? x1 - x2 : x2 - x1;
    int dy = y1 > y2 ? y1 - y2 : y2 - y1;
    return (dx + dy) * 10;
}

// Najwyżej tyle pól zbada jedno poszukiwanie. Na mapie z milionem pól trzeba
// umieć się poddać - inaczej szukanie drogi na inny kontynent zamroziłoby grę.
#define ASTAR_MAX_NODES 6000

// Silnik A*. Szuka drogi lądem ze startu do celu i zapisuje w (*next_x, *next_y)
// PIERWSZY krok tej drogi. Zwraca 1, gdy droga istnieje, 0 gdy cel jest nieosiągalny.
// Współrzędne to numery pól mapy; o tym, którędy da się przejść, decyduje is_walkable() z map.c.
int find_path_astar(int start_x, int start_y, int target_x, int target_y, int* next_x, int* next_y) {
    AStarNode* open_list = 0;   // Węzły do sprawdzenia
    AStarNode* closed_list = 0; // Węzły już zbadane
    AStarNode* final_node = 0;  // Węzeł, w którym dotarliśmy do celu

    // Początkowy węzeł bierzemy z koszar
    AStarNode* start_node = node_alloc();
    if (start_node == 0) return 0;   // Brak pamięci: Barbarzyńca stoi w miejscu
    start_node->x = start_x;
    start_node->y = start_y;
    start_node->g_cost = 0;
    start_node->h_cost = calculate_heuristic(start_x, start_y, target_x, target_y);
    start_node->f_cost = start_node->g_cost + start_node->h_cost;
    start_node->parent = 0;
    start_node->next = 0;

    open_list = start_node;
    int nodes = 1;              // Ile węzłów już utworzyliśmy

    while (open_list != 0) {
        // Znajdujemy węzeł o najniższym koszcie f_cost na liście otwartej
        AStarNode* current = open_list;
        AStarNode* prev = 0;
        AStarNode* best = open_list;
        AStarNode* best_prev = 0;

        while (current != 0) {
            if (current->f_cost < best->f_cost) {
                best = current;
                best_prev = prev;
            }
            prev = current;
            current = current->next;
        }

        current = best;

        // Warunek sukcesu: stoimy na polu sąsiadującym z celem (albo na samym celu)
        if (calculate_heuristic(current->x, current->y, target_x, target_y) < 20) {
            final_node = current;
            break;
        }

        // Usuwamy z Open List
        if (best_prev != 0) {
            best_prev->next = current->next;
        } else {
            open_list = current->next;
        }

        // Dodajemy do Closed List
        current->next = closed_list;
        closed_list = current;

        // Limit wyczerpany: uznajemy, że drogi nie ma
        if (nodes >= ASTAR_MAX_NODES) break;

        // Badamy 4 kierunki sąsiadów (Góra, Dół, Lewo, Prawo) - po jednym polu
        int dx[4] = {0, 0, -1, 1};
        int dy[4] = {-1, 1, 0, 0};

        for (int i = 0; i < 4; i++) {
            int new_x = current->x + dx[i];
            int new_y = current->y + dy[i];

            // Ocean i góry to przeszkody - ignorujemy ten kierunek
            if (!is_walkable(new_x, new_y)) continue;

            // Sprawdzamy czy sąsiad nie jest już na liście zamkniętej
            int in_closed = 0;
            AStarNode* cl_node = closed_list;
            while (cl_node != 0) {
                if (cl_node->x == new_x && cl_node->y == new_y) {
                    in_closed = 1;
                    break;
                }
                cl_node = cl_node->next;
            }
            if (in_closed == 1) continue;

            // Sprawdzamy czy sąsiad jest już na liście otwartej
            int in_open = 0;
            AStarNode* op_node = open_list;
            while (op_node != 0) {
                if (op_node->x == new_x && op_node->y == new_y) {
                    in_open = 1;
                    // Jeśli znaleźliśmy lepszą drogę do tego samego węzła, aktualizujemy koszty
                    if (current->g_cost + 10 < op_node->g_cost) {
                        op_node->g_cost = current->g_cost + 10;
                        op_node->f_cost = op_node->g_cost + op_node->h_cost;
                        op_node->parent = current;
                    }
                    break;
                }
                op_node = op_node->next;
            }

            // Jeśli całkowicie nowy kafelek - dodajemy do kolejki sprawdzania
            if (in_open == 0) {
                AStarNode* neighbor = node_alloc();
                if (neighbor == 0) continue;   // Brak pamięci: pomijamy tego sąsiada
                neighbor->x = new_x;
                neighbor->y = new_y;
                neighbor->parent = current; // Bardzo ważne, pamięta skąd przyszedł!
                neighbor->g_cost = current->g_cost + 10;
                neighbor->h_cost = calculate_heuristic(new_x, new_y, target_x, target_y);
                neighbor->f_cost = neighbor->g_cost + neighbor->h_cost;
                neighbor->next = open_list;
                open_list = neighbor;
                nodes++;
            }
        }
    }

    // Odtwarzanie ścieżki: cofamy się po wskaźnikach 'parent' od celu aż do węzła,
    // którego rodzicem jest start. To jest właśnie pierwszy krok, jaki należy wykonać.
    int found = 0;
    if (final_node != 0) {
        AStarNode* step = final_node;
        while (step->parent != 0 && step->parent->parent != 0) {
            step = step->parent;
        }
        *next_x = step->x;
        *next_y = step->y;
        found = 1;
    }

    // Sprzątanie po Geodecie: oddajemy pamięć WSZYSTKICH węzłów z obu list,
    // inaczej każde wywołanie zostawiałoby w koszarach setki porzuconych prycz (wyciek pamięci!)
    AStarNode* tmp;
    while (open_list != 0)   { tmp = open_list->next;   slab_free(node_cache, open_list);   open_list = tmp; }
    while (closed_list != 0) { tmp = closed_list->next; slab_free(node_cache, closed_list); closed_list = tmp; }

    return found;
}
