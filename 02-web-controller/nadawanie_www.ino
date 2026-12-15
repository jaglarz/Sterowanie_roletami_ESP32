#include <SPI.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>

// dane sieci wifi
const char* SSID  = //do uzupelnienia
const char* HASLO = //do uzupelnienia

//piny modułu E07-M1101D
const int PIN_SCK  = 12;
const int PIN_MISO = 13;
const int PIN_MOSI = 11;
const int PIN_CSN  = 10;
const int PIN_GDO0 = 5;

//przechwycone 40-bitowe kody pilota 
const uint64_t KOD_GORA = 0xFBFDA20511ULL;
const uint64_t KOD_STOP = 0xFBFDA20555ULL;
const uint64_t KOD_DOL  = 0xFBFDA20533ULL;

//zmierzone czasy impulsów ze sniffera
const int SYNC_HIGH_US     = 4800;
const int SYNC_LOW_US      = 1500;
const int BIT_DLUGI_US     = 700;
const int BIT_KROTKI_US    = 350;
const int PAUZA_RAMKI_US   = 9000;
const int LICZBA_POWTORZEN = 5;

// nasluchiwanie na porcie 80
WebServer server(80);


// warstwa radiowa : komunikacja SPI z CC1101 

void wyslijKomende(byte komenda) {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_CSN, LOW);
  delayMicroseconds(10);
  SPI.transfer(komenda);
  delayMicroseconds(10);
  digitalWrite(PIN_CSN, HIGH);
  SPI.endTransaction();
}

void zapiszRejestr(byte adres, byte wartosc) {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_CSN, LOW);
  delayMicroseconds(10);
  SPI.transfer(adres);
  SPI.transfer(wartosc);
  delayMicroseconds(10);
  digitalWrite(PIN_CSN, HIGH);
  SPI.endTransaction();
}

byte odczytajStatus(byte adres) {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_CSN, LOW);
  delayMicroseconds(10);
  SPI.transfer(adres | 0xC0);
  byte wynik = SPI.transfer(0x00);
  delayMicroseconds(10);
  digitalWrite(PIN_CSN, HIGH);
  SPI.endTransaction();
  return wynik;
}

void ustawMocNadawania() {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_CSN, LOW);
  delayMicroseconds(10);
  SPI.transfer(0x3E | 0x40); // Burst write do PATABLE
  SPI.transfer(0x00);        // Indeks 0: cisza (LOW)
  SPI.transfer(0xC0);        // Indeks 1: pełna moc +10 dBm (HIGH)
  delayMicroseconds(10);
  digitalWrite(PIN_CSN, HIGH);
  SPI.endTransaction();
}

void konfigurujNadajnik() {
  wyslijKomende(0x30); //reset
  delay(10);

zapiszRejestr(0x02, 0x2E); // Ustawia nóżkę GDO0 jako wejście – ESP32 może teraz sterować nadajnikiem jak włącznikiem
  zapiszRejestr(0x08, 0x32); // Wyłącza pakowanie danych w ramki – układ nadaje w eter dokładnie w tym momencie, gdy GDO0 ma stan wysoki
  zapiszRejestr(0x0D, 0x10); // Ustawienie częstotliwości 433,92 MHz (pierwsza część liczby)
  zapiszRejestr(0x0E, 0xB0); // Ustawienie częstotliwości 433,92 MHz (druga część liczby)
  zapiszRejestr(0x0F, 0x71); // Ustawienie częstotliwości 433,92 MHz (trzecia część liczby)
  zapiszRejestr(0x12, 0x30); // Nadawanie przez włączanie i wyłączanie fali (modulacja OOK, jak latarka)
  zapiszRejestr(0x18, 0x18); // Układ sam dostraja częstotliwość za każdym razem przed startem nadawania
  zapiszRejestr(0x22, 0x11); // Stan niski na GDO0 = cisza w eterze (indeks 0), stan wysoki = pełna moc (indeks 1 z PATABLE)

  ustawMocNadawania();
  wyslijKomende(0x36);       // SIDLE czyli przejscie radia w stan czuwania
}

void nadajSygnal(uint64_t kod40Bit) {
  digitalWrite(PIN_GDO0, LOW);

  wyslijKomende(0x36); // SIDLE
  wyslijKomende(0x3B); // SFTX
  wyslijKomende(0x35); //start nadajnika
  delayMicroseconds(800);

  noInterrupts(); //przerwania na czas nadawania aby inne procesy nie zaburzały czasów

  for (int powtorzenie = 0; powtorzenie < LICZBA_POWTORZEN; powtorzenie++) {
    //nagłówek synchronizujący
    digitalWrite(PIN_GDO0, HIGH);
    delayMicroseconds(SYNC_HIGH_US);
    digitalWrite(PIN_GDO0, LOW);
    delayMicroseconds(SYNC_LOW_US);

    // 40 bitów danych od najstarszego (39) do najmłodszego (0)
    for (int bit = 39; bit >= 0; bit--) {
      bool jedynka = (kod40Bit >> bit) & 1ULL;
      if (jedynka) {
        digitalWrite(PIN_GDO0, HIGH);
        delayMicroseconds(BIT_DLUGI_US);
        digitalWrite(PIN_GDO0, LOW);
        delayMicroseconds(BIT_KROTKI_US);
      } else {
        digitalWrite(PIN_GDO0, HIGH);
        delayMicroseconds(BIT_KROTKI_US);
        digitalWrite(PIN_GDO0, LOW);
        delayMicroseconds(BIT_DLUGI_US);
      }
    }

    //przerwa między powtórzeniami
    digitalWrite(PIN_GDO0, LOW);
    delayMicroseconds(PAUZA_RAMKI_US);
  }

  interrupts(); //rzywracamy przerwania

  digitalWrite(PIN_GDO0, LOW);
  wyslijKomende(0x36); //SIDLE
}

//obsługa strony WWW

void obslugaStronyGlownej() {
  String html = "<!DOCTYPE html><html lang='pl'><head><meta charset='UTF-8'>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
  html += "<title>Sterowanie roletą</title>";
  html += "<style>";
  html += "body{font-family:sans-serif;text-align:center;margin-top:40px;background:#f4f4f9;}";
  html += ".karta{display:inline-block;background:#fff;padding:25px 35px;border-radius:12px;box-shadow:0 2px 10px rgba(0,0,0,0.1);}";
  html += "button{display:block;width:220px;margin:12px auto;font-size:20px;padding:15px;cursor:pointer;border:none;border-radius:8px;color:#fff;}";
  html += ".up{background:black;} .stop{background:black;} .down{background:black;}";
  html += "button:active{opacity:0.8;}";
  html += "</style></head><body>";
  html += "<div class='karta'>";
  html += "<h2>Roleta pokój1</h2>";
  html += "<a href='/up' style='text-decoration:none'><button class='up'>▲ GÓRA</button></a>";
  html += "<a href='/stop' style='text-decoration:none'><button class='stop'>■ STOP</button></a>";
  html += "<a href='/down' style='text-decoration:none'><button class='down'>▼ DÓŁ</button></a>";
  html += "</div></body></html>";

  server.send(200, "text/html", html);
}

void wykonajRozkaz(uint64_t kod, String nazwa) {
  nadajSygnal(kod);
  
  // Przekierowanie 303 wraca na stronę główną
  server.sendHeader("Location", "/");
  server.send(303);
}

void setup() {
  Serial.begin(115200);
  delay(1500);

  pinMode(PIN_CSN, OUTPUT);
  digitalWrite(PIN_CSN, HIGH);
  pinMode(PIN_GDO0, OUTPUT);
  digitalWrite(PIN_GDO0, LOW);

  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_CSN);

  byte wersja = odczytajStatus(0x31);
  if (wersja != 0x14 && wersja != 0x04) {
    Serial.println("Brak polaczenia z CC1101.");
    while (1);
  }

  konfigurujNadajnik();

  Serial.print("Laczenie z Wi-Fi");
  WiFi.setHostname("rolety");
  WiFi.begin(SSID, HASLO);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("\nPolaczono z Wi-Fi!");
  Serial.print("Adres IP: http://");
  Serial.println(WiFi.localIP());

  if (MDNS.begin("rolety")) {
    Serial.println("Adres mDNS: http://rolety.local");
  }

  server.on("/",     obslugaStronyGlownej);
  server.on("/up",   []() { wykonajRozkaz(KOD_GORA, "GÓRA"); });
  server.on("/stop", []() { wykonajRozkaz(KOD_STOP, "STOP"); });
  server.on("/down", []() { wykonajRozkaz(KOD_DOL,  "DÓŁ"); });
  server.begin();
}

void loop() {
  server.handleClient();
}