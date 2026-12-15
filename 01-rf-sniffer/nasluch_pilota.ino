#include <SPI.h>

// Piny podłączone do modułu E07-M1101D
const int PIN_SCK  = 12; 
const int PIN_MISO = 13; 
const int PIN_MOSI = 11; 
const int PIN_CSN  = 10; 
const int PIN_GDO0 = 5;  

enum StanOdbioru {
  CZEKAM_NA_PAUZE,
  ZBIERAM_RAMKE
};

volatile StanOdbioru stan = CZEKAM_NA_PAUZE;
volatile unsigned long czasPauzyStart = 0;
volatile unsigned long czasSyncLow    = 0;
volatile unsigned long czasy[85];
volatile int licznik = 0;
volatile unsigned long ostatniaZmiana = 0;
volatile bool ramkaGotowa = false;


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

void konfigurujRadio() {
  wyslijKomende(0x30); //reset układu
  delay(10);

  zapiszRejestr(0x02, 0x0D); // surowe dane na GDO0 (GPIO 5)
  zapiszRejestr(0x08, 0x32); // tryb asynchroniczny 
  zapiszRejestr(0x0D, 0x10); // 433.92 MHz
  zapiszRejestr(0x0E, 0xB0); // 433.92 MHz
  zapiszRejestr(0x0F, 0x71); // 433.92 MHz
  zapiszRejestr(0x10, 0x67); // 
  zapiszRejestr(0x11, 0x83); // próbkowanie OOK
  zapiszRejestr(0x12, 0x30); // 
  zapiszRejestr(0x18, 0x18); // autokalibracja przy starcie RX/TX
  zapiszRejestr(0x1B, 0x07); // pełna czułość odbiornika
  zapiszRejestr(0x1C, 0x00); // 
  zapiszRejestr(0x1D, 0x91); // 
  zapiszRejestr(0x22, 0x11); // 

  wyslijKomende(0x36); //
  wyslijKomende(0x3A); //
  wyslijKomende(0x34); // SRX - start nasłuchu
  delay(5);
}

// przerwanie filtrujące wyłącznie kompletne ramki 40-bitowe

void IRAM_ATTR odbierzImpuls() {
  if (ramkaGotowa) return;

  unsigned long teraz = micros();
  unsigned long dt = teraz - ostatniaZmiana;
  ostatniaZmiana = teraz;

  // Wykrycie przerwy > 2500 us
  if (dt >= 2500 && dt <= 25000) {
    // 79 lub 80 zmian stanu -> sukces
    if (stan == ZBIERAM_RAMKE && licznik >= 79 && licznik <= 81) {
      if (licznik == 79) {
        // uzupelnienie ostatniego stanu low
        czasy[79] = (czasy[78] > 520) ? 350 : 700;
        licznik = 80;
      }
      ramkaGotowa = true;
      stan = CZEKAM_NA_PAUZE;
      return;
    }

    //w przeciwnym razie początek nowej ramki
    czasPauzyStart = dt;
    czasSyncLow = 0;
    licznik = 0;
    stan = ZBIERAM_RAMKE;
    return;
  }

  if (stan == ZBIERAM_RAMKE) {
    
    if (licznik == 0 && dt > 1100 && dt < 2500) {
      czasSyncLow = dt;
      return;
    }

    //impulsy danych tego pilota mieszczą się w przedziale 180 - 1100 us (zmierzone prostym programem)
    if (dt >= 180 && dt <= 1100) {
      if (licznik < 82) {
        czasy[licznik] = dt;
        licznik++;
      } else {
        stan = CZEKAM_NA_PAUZE;
        licznik = 0;
      }
    } else {
      //impuls spoza zakresu  - przerywamy i czekamy na kolejną pauzę 
      stan = CZEKAM_NA_PAUZE;
      licznik = 0;
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(1500);

  pinMode(PIN_CSN, OUTPUT);
  digitalWrite(PIN_CSN, HIGH);
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_CSN);



  konfigurujRadio();

  pinMode(PIN_GDO0, INPUT);
  attachInterrupt(digitalPinToInterrupt(PIN_GDO0), odbierzImpuls, CHANGE);

  Serial.println("Nasluch gotowy: ");
}

void loop() {
  if (ramkaGotowa) {
    uint64_t kodHex = 0;
    for (int i = 0; i < 40; i++) {
      unsigned long pierwszy = czasy[i * 2];
      unsigned long drugi    = czasy[i * 2 + 1];
      kodHex <<= 1;
      if (pierwszy > drugi) {
        kodHex |= 1ULL;
      }
    }

    uint32_t gora = (uint32_t)(kodHex >> 8);
    uint8_t  dol  = (uint8_t)(kodHex & 0xFF);
    char buforHex[20];
    sprintf(buforHex, "0x%08lX%02X", (unsigned long)gora, dol);

    Serial.print("ODEBRANO KOD  40 bit: ");
    Serial.println(buforHex);

    Serial.print("Pauza startowa: ");
    Serial.print(czasPauzyStart);
    Serial.print("sync LOW: ");
    Serial.print(czasSyncLow);
    Serial.println(" us");

    Serial.print("Czasy 80 impulsow (us): ");
    for (int i = 0; i < 80; i++) {
      Serial.print(czasy[i]);
      if (i < 79) Serial.print(", ");
    }
    Serial.println("\n=========================================");

    delay(600);
    licznik = 0;
    ramkaGotowa = false;
  }
}