// --- PLIK: include/hid.h ---
// Klasa HID ("Human Interface Device") w trybie rozruchowym: klawiatura i mysz USB.
#ifndef HID_H_INCLUDED
#define HID_H_INCLUDED

#include "usb.h"

int  hid_attach(UsbDevice* device);     // Szuka w urządzeniu klawiatury lub myszy i zaczyna nasłuch; 1 = znaleziono
void hid_detach(UsbDevice* device);     // Urządzenie wyjęto
void hid_repeat();                      // Wołane w każdej klatce gry: powtarzanie przytrzymanego klawisza
void hid_report();                      // Część raportu spod klawisza W

#endif
