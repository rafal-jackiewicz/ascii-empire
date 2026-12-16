// --- PLIK: include/sound.h ---
#ifndef SOUND_H_INCLUDED
#define SOUND_H_INCLUDED

void play_sound(unsigned int frequency);
void stop_sound();
void beep(unsigned int frequency, int ticks);  // Dźwięk w tle (nie zatrzymuje gry)
void update_sound();                           // Wołać co klatkę: ucisza dźwięk po czasie

#endif
