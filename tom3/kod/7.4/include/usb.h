// --- PLIK: include/usb.h ---
// Warstwa USB: wszystko, co nie zależy od rodzaju kontrolera - wyliczanie urządzeń i deskryptory.
#ifndef USB_H_INCLUDED
#define USB_H_INCLUDED

// Standardowe prośby (pole bRequest) i rodzaje deskryptorów
#define USB_GET_DESCRIPTOR      6
#define USB_DESC_DEVICE         1
#define USB_DESC_CONFIGURATION  2
#define USB_DESC_STRING         3
#define USB_DESC_INTERFACE      4
#define USB_DESC_ENDPOINT       5
#define USB_DESC_HID            0x21

// DESKRYPTOR URZĄDZENIA: 18 bajtów, którymi urządzenie przedstawia się jako całość
typedef struct {
    unsigned char  length;              // Zawsze 18
    unsigned char  type;                // Zawsze 1
    unsigned short usb_version;         // Na przykład 0x0200 = USB 2.0
    unsigned char  device_class;        // 0 = "klasę podają interfejsy"
    unsigned char  device_subclass;
    unsigned char  device_protocol;
    unsigned char  max_packet_size;     // Rozmiar pakietu punktu końcowego nr 0
    unsigned short vendor_id;           // Numer producenta...
    unsigned short product_id;          // ...i wyrobu
    unsigned short device_version;
    unsigned char  manufacturer_string; // Numery napisów (0 = brak)
    unsigned char  product_string;
    unsigned char  serial_string;
    unsigned char  configurations;      // Ile konfiguracji ma urządzenie (prawie zawsze 1)
} __attribute__((packed)) UsbDeviceDescriptor;

#define USB_MAX_DEVICES     8
#define USB_MAX_INTERFACES  4
#define USB_MAX_ENDPOINTS   4
#define USB_CONFIG_BYTES    256

typedef struct {
    unsigned char address;              // Bit 7 = kierunek (1 = do komputera), bity 0-3 = numer
    unsigned char attributes;           // Bity 0-1: 0 sterujący, 1 izochroniczny, 2 masowy, 3 przerwaniowy
    unsigned short max_packet_size;
    unsigned char interval;
} UsbEndpoint;

typedef struct {
    unsigned char number;
    unsigned char interface_class;      // 3 = HID (urządzenia dla ludzi), 8 = pamięć masowa, 9 = koncentrator...
    unsigned char subclass;             // Dla HID: 1 = umie tryb rozruchowy
    unsigned char protocol;             // Dla HID: 1 = klawiatura, 2 = mysz
    unsigned short report_length;       // Dla HID: długość deskryptora raportu
    int endpoint_count;
    UsbEndpoint endpoints[USB_MAX_ENDPOINTS];
} UsbInterface;

typedef struct {
    int used;
    unsigned int port;                  // Port kontrolera (od 1)
    unsigned int slot;                  // Slot nadany przez kontroler
    unsigned int speed;
    unsigned int address;               // Adres na magistrali USB
    UsbDeviceDescriptor descriptor;
    char manufacturer[32];
    char product[32];
    unsigned char configuration_value;  // Tę liczbę trzeba podać w prośbie SET_CONFIGURATION
    unsigned char max_power;            // W jednostkach po 2 mA (urządzenia Super: po 8 mA)
    int interface_count;
    UsbInterface interfaces[USB_MAX_INTERFACES];
    unsigned int enumeration_ms;        // Ile trwało wyliczanie
} UsbDevice;

void usb_init();                        // Uruchamia wątek Kapitana Portu
void usb_port_event();                  // Wołane z przerwania kontrolera: "w którymś porcie coś się zmieniło"
void usb_report();                      // Część raportu spod klawisza W: lista urządzeń

#endif
