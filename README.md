# Sterownik rolet 433 MHz (ESP32-S3 + CC1101)

Projekt własnego sterownika do rolet Aluprof budowany od podstaw na mikrokontrolerze ESP32-S3 oraz module radiowym CC1101. Sniffer nie korzysta z gotowych bibliotek do obsługi sygnału radiowego. Powstał na bazie wbudowanego interfejsu `<SPI.h>`, konfiguracji rejestrów oraz przerwań sprzętowych.

Celem pierwszego etapu (folder `01-rf-sniffer`) było przechwycenie sygnału z oryginalnego pilota do sterowania roletami Aluprof DC313, zrozumienie jego budowy i wyciągnięcie dokładnych czasów impulsów, które w drugim etapie posłużyły do budowy nadajnika sterowanego przez stronę WWW.

## 1. Wykorzystany sprzęt

* Mikrokontroler: ESP32-S3 (logika 3,3 V)
* Moduł nadawczo-odbiorczy: E07-M1101D oparty na układzie CC1101 (Texas Instruments)
* Pilot: Aluprof DC313 (433,92 MHz)

W projekcie użyłem modułu E07-M1101D (CC1101) o maksymalnej mocy nadawczej 10 dBm. Moduł pracuje z napięciem 3,3 V, więc można go połączyć bezpośrednio z pinami ESP32-S3 bez dodatkowych konwerterów napięć. Układ działa w paśmie 433 MHz, które daje dobry zasięg wewnątrz budynku przy małym poborze prądu. Ponieważ z tej częstotliwości korzysta wiele prostych urządzeń domowych, jest tu sporo zakłóceń i program musi samodzielnie oddzielić właściwy sygnał od szumu.

![Prototyp układu na płytce stykowej](docs/uklad_przod.jpg)

## 2. Podłączenie modułu CC1101 do ESP32-S3

Układ CC1101 działa jak tłumacz fal radiowych na sygnał elektryczny. Mikrokontroler ESP32-S3 wysyła do niego ustawienia przez magistralę SPI (cztery przewody do przesyłania rozkazów i konfiguracji) oraz odbiera na żywo zdemodulowany sygnał przez pin GDO0.

| Pin CC1101 | Nazwa | Pin ESP32-S3 | Opis |
| :---: | :---: | :---: | :--- |
| 1 | GND | GND | Masa układu |
| 2 | VCC | 3V3 | Zasilanie 3,3 V |
| 3 | GDO0 | GPIO 5 | Wyjście surowego sygnału z radia (podpięte pod przerwania) |
| 4 | CSN | GPIO 10 | Wybór układu na magistrali SPI (stan niski aktywuje rozmowę) |
| 5 | SCK | GPIO 12 | Linia zegarowa SPI (narzuca tempo przesyłania bitów) |
| 6 | MOSI | GPIO 11 | Linia danych z ESP32-S3 do CC1101 (wysyłanie rozkazów) |
| 7 | MISO | GPIO 13 | Linia danych z CC1101 do ESP32-S3 (odbiór odpowiedzi) |
| 8 | GDO2 | niepodłączony | Dodatkowy pin przerwań (niewykorzystany) |

![Połączenie przewodów między ESP32-S3 a E07-M1101D](docs/uklad_polaczenia.jpg)

## 3. Etap 1: RF Sniffer (`01-rf-sniffer`)

Kod źródłowy: [`nasluch_pilota.ino`](01-rf-sniffer/nasluch_pilota.ino)

### Krok 1: Uruchomienie SPI i sprawdzenie, czy radio odpowiada

Na początku trzeba było nawiązać podstawową komunikację między ESP32-S3 a układem CC1101. W tym celu napisałem trzy proste funkcje obsługujące magistralę SPI (`wyslijKomende`, `zapiszRejestr` oraz `odczytajStatus`). Każda z nich działa tak samo: opuszcza pin `CSN` na stan niski (`LOW`), aby wybudzić moduł, przesyła bajty przez `SPI.transfer()` i na koniec podnosi `CSN` z powrotem na `HIGH`.

Pierwszym testem był odczyt rejestru statusu `0x31` (`VERSION`), w którym producent zapisał numer wersji układu (`0x14` lub `0x04` w zależności od rewizji). Na początku pojawiały się błędy odczytu — okazało się, że domyślne taktowanie zegara SPI (kilka MHz) jest zbyt szybkie dla zwykłych przewodów stykowych. Po obniżeniu zegara SPI do 1 MHz (`SPISettings(1000000, MSBFIRST, SPI_MODE0)`) układ zaczął stabilnie działać.

### Krok 2: Konfiguracja radia pod pilot Aluprof

Z dokumentacji technicznej układu CC1101 wybrałem rejestry potrzebne do ustawienia parametrów do odbioru prostych sygnałów z pilota:

* `0x30` (`SRES`) – reset układu przed wpisaniem nowych ustawień.
* `0x02` (`IOCFG0 = 0x0D`) – ustawia pin `GDO0` tak, aby wypuszczał na żywo surowe stany wysokie i niskie odebrane z radia.
* `0x08` (`PKTCTRL0 = 0x32`) – włącza tryb asynchroniczny (CC1101 oddaje czysty przebieg sygnału do ESP32).
* `0x0D`, `0x0E`, `0x0F` (`0x10`, `0xB0`, `0x71`) – ustawiają częstotliwość nośną na 433,92 MHz.
* `0x12` (`MDMCFG2 = 0x30`) – wybiera modulację ASK/OOK (nadawanie polega na włączaniu i wyłączaniu fali radiowej).
* `0x18` (`MCSM0 = 0x18`) – włącza automatyczną kalibrację częstotliwości w momencie przejścia radia w tryb odbioru.
* `0x10–0x22` – ustawiają szerokość pasma filtra odbiornika (~270 kHz) oraz automatyczną regulację wzmocnienia (AGC).

Po wyczyszczeniu bufora (`0x3A`) komenda `0x34` (`SRX`) przełącza moduł w tryb nasłuchu.

### Krok 3: Surowy pomiar czasów i analiza sygnału

Korzystając z danych przesyłanych na pin `GPIO 5`, napisałem prosty program z przerwaniem sprzętowym (`attachInterrupt` na zmianę stanu `CHANGE`, umieszczonym w szybkiej pamięci `IRAM_ATTR`), który za pomocą funkcji `micros()` mierzył czas trwania każdego impulsu i wypisywał go w konsoli.

Z tego etapu wyciągnąłem trzy główne obserwacje:

1. W modulacji ASK/OOK, gdy nikt nie naciska pilota, odbiornik maksymalnie podbija czułość i zbiera szum tła.
2. Gdy wciskałem przyciski na pilocie Aluprof DC313, wśród szumu zaczynały powtarzać się bardzo regularne ciągi liczb: długa przerwa na początku (ok. 4100–5900 µs), krótki impuls nagłówka (ok. 1450–1500 µs), a po nich seria impulsów o dwóch powtarzalnych długościach – krótkich (ok. 355 µs) i długich (ok. 715 µs).
3. Policzenie impulsów między kolejnymi długimi przerwami pokazało, że każda ramka składa się zawsze z 40 par impulsów. W każdej parze czas całkowity jest stały (~1070 µs), a zmienia się tylko kolejność: układ długi + krótki (~715 µs i ~355 µs) reprezentuje jeden stan logiczny, a krótki + długi (~355 µs i ~715 µs) drugi. Dodatkowo przerwanie zlicza 79 zmian stanu zamiast 80, ponieważ ostatni stan niski w ramce łączy się bezpośrednio z przerwą przed kolejnym powtórzeniem sygnału.

### Krok 4: Zbudowanie filtra i dekodera 40-bitowego

Znając dokładne czasy z pomiarów, napisałem w przerwaniu `odbierzImpuls()` prostą maszynę stanów (`enum StanOdbioru`), która całkowicie wycina szum tła:

1. `CZEKAM_NA_PAUZE` – program odrzuca wszystkie krótkie impulsy i czeka wyłącznie na przerwę synchronizującą o długości od `2500` do `25000 µs`. Dopiero jej wykrycie przełącza program w stan zbierania ramki.
2. `ZBIERAM_RAMKE` – program pomija drugą część nagłówka (`1100–2500 µs`), a następnie zapisuje do tablicy `czasy[]` tylko impulsy mieszczące się w przedziale `180–1100 µs` (z zapasem obejmującym zarówno 355 µs, jak i 715 µs). Jeśli pojawi się jakikolwiek impuls spoza tego przedziału, filtr uznaje go za zakłócenie, zeruje licznik i wraca do czekania na kolejną pauzę startową.
3. Domknięcie ramki – gdy po zebraniu 79–80 impulsów znów pojawi się długa przerwa kończąca transmisję, program uzupełnia brakujący 80. impuls na podstawie przedostatniego i wystawia flagę `ramkaGotowa = true`.

W pętli głównej `loop()` program bierze zebrane czasy parami (`czasy[i * 2]` oraz `czasy[i * 2 + 1]`). Jeśli pierwszy impuls w parze był dłuższy od drugiego, dopisuje do 64-bitowej zmiennej `kodHex` bit `1` (przez przesunięcie `kodHex <<= 1` i `kodHex |= 1ULL`), a jeśli krótszy — zostawia `0`. Ponieważ standardowe `Serial.print(..., HEX)` nie obsługuje liczb 64-bitowych i ucina zera wiodące, kod jest formatowany funkcją `sprintf` do pełnego zapisu szesnastkowego.

![Wynik działania sniffera w Serial Monitorze](docs/nasluch.png)

## 4. Wyniki analizy ramek z pilota Aluprof DC313

Zestawienie zdekodowanych ramek dla trzech przycisków jednego kanału pokazało dokładną strukturę protokołu:

| Przycisk na pilocie | Zdekodowany kod (40 bit) | Stałe ID kanału (32 bit) | Bajt rozkazu (8 bit) |
| :--- | :---: | :---: | :---: |
| GÓRA (UP) | `0xFBFDA20511` | `0xFBFDA205` | `0x11` |
| STOP | `0xFBFDA20555` | `0xFBFDA205` | `0x55` |
| DÓŁ (DOWN) | `0xFBFDA20533` | `0xFBFDA205` | `0x33` |

Pierwsze 32 bity (`0xFBFDA205`) są identyczne dla wszystkich przycisków i identyfikują konkretny kanał pilota. Ostatni bajt określa wykonywaną akcję (`0x11` – góra, `0x55` – stop, `0x33` – dół). Na podstawie tych informacji można odtworzyć i nadać sygnał.

## 5. Etap 2: Nadajnik i serwer WWW (`02-web-controller`)

Kod źródłowy: [`nadawanie_www.ino`](02-web-controller/nadawanie_www.ino)

Drugi etap projektu to wykorzystanie przechwyconych kodów do sterowania roletą. Dzięki obsłudze Wi-Fi przez układ ESP32 możliwe jest stworzenie prostej aplikacji webowej działającej jako pilot.

### Krok 1: Odwrócenie roli radia z odbiornika (RX) na nadajnik (TX)

Podłączenie przewodów między ESP32-S3 a modułem E07-M1101D pozostało bez zmian, ale zmieniła się rola pinu `GDO0` (`GPIO 5`). Teraz działa jak włącznik fali radiowej: stan wysoki (`HIGH`) włącza nadawanie na 433,92 MHz, a stan niski (`LOW`) wyłącza falę nośną.

W funkcji `konfigurujNadajnik()` zmieniły się trzy kluczowe elementy względem odbioru:

* `0x02` (`IOCFG0 = 0x2E`) – przełącza pin `GDO0` po stronie CC1101 w stan wysokiej impedancji (wejściowy).
* Tabela mocy `PATABLE` (`0x3E | 0x40`) oraz `0x22` (`FREND0 = 0x11`) – w modulacji ASK/OOK nadawanie polega na kluczowaniu mocy. Za pomocą zapisu seryjnego (bit `0x40`) wpisałem do tabeli mocy dwa poziomy: `0x00` pod indeksem 0 (całkowita cisza dla stanu niskiego) oraz `0xC0` pod indeksem 1 (maksymalna moc +10 dBm dla stanu wysokiego). Rejestr `FREND0` wskazuje układowi, aby przełączał się właśnie między tymi dwoma indeksami.
* `0x36` (`SIDLE`) – po zakończeniu konfiguracji radio zostaje w stanie czuwania. Nadajnika nie powinno się zostawiać włączonego na stałe, ponieważ ciągła fala nośna zagłuszałaby inne piloty 433 MHz w okolicy.

### Krok 2: Zamiana 40-bitowego kodu HEX z powrotem na mikrosekundy (`nadajSygnal`)

Na podstawie analizy ramek ze sniffera zaokrągliłem zmierzone wartości do czystych czasów protokołu: nagłówek startowy `4800 µs` (`HIGH`) i `1500 µs` (`LOW`), długi impuls `700 µs`, krótki impuls `350 µs` oraz przerwa między ramkami `9000 µs`.

Aby wysłać rozkaz, funkcja `nadajSygnal()` wykonuje następującą sekwencję:

1. Uruchomienie toru nadawczego: wysyła komendy `0x36` (`SIDLE`), `0x3B` (`SFTX` – czyszczenie bufora nadawczego) oraz `0x35` (`STX` – start nadawania), a następnie czeka `800 µs` na ustabilizowanie częstotliwości 433,92 MHz.
2. Wyłączenie przerwań (`noInterrupts()`): wysłanie pełnej sekwencji trwa około 250 ms. Na ten krótki czas blokuję przerwania procesora, aby działające w tle Wi-Fi nie przerwało programu w trakcie nadawania impulsu i nie rozciągnęło mikrosekund. Po nadaniu przerwania są natychmiast przywracane (`interrupts()`).
3. Odtworzenie bitów i 5 powtórzeń: oryginalny pilot powtarza tę samą ramkę kilka razy pod rząd dla pewności odbioru przez silnik rolety, dlatego pętla wysyła ramkę 5 razy. Wewnątrz każdego powtórzenia pętla `for (int bit = 39; bit >= 0; bit--)` wyciąga kolejne bity z liczby 64-bitowej od lewej do prawej za pomocą przesunięcia bitowego `(kod40Bit >> bit) & 1ULL`:
   * jeśli bit wynosi `1` – wystawia stan wysoki przez `700 µs`, a następnie niski przez `350 µs`,
   * jeśli bit wynosi `0` – wystawia stan wysoki przez `350 µs`, a następnie niski przez `700 µs`.
4. Wyłączenie nadajnika: po zakończeniu pętli pin `GDO0` wraca na `LOW`, a komenda `0x36` (`SIDLE`) natychmiast wyłącza nadajnik.

### Krok 3: Lokalny serwer WWW i przekierowanie HTTP 303

Zamiast zewnętrznego serwera cała aplikacja webowa działa bezpośrednio w pamięci ESP32-S3 przy użyciu wbudowanej biblioteki `<WebServer.h>` nasłuchującej na standardowym porcie `80`. W pętli głównej `loop()` wywoływana jest wyłącznie funkcja `server.handleClient()`, która odbiera zapytania z przeglądarki.

Interfejs w funkcji `obslugaStronyGlownej()` to lekki kod HTML dopasowany do ekranu telefonu (`meta name="viewport"`), wyświetlający trzy przyciski (`GÓRA`, `STOP`, `DÓŁ`) kierujące pod adresy `/up`, `/stop` oraz `/down`.

Po kliknięciu przycisku uruchamia się funkcja `wykonajRozkaz()`. Wysyła ona odpowiedni sygnał radiowy, a zamiast wyświetlać osobną podstronę akcji, odsyła do przeglądarki nagłówek `Location: /` wraz z kodem statusu HTTP `303` (See Other). Przeglądarka automatycznie wraca wtedy na stronę główną — dzięki temu przypadkowe odświeżenie strony w telefonie nie wysyła ponownie rozkazu do rolety.

### Krok 4: Dostęp przez przyjazną nazwę zamiast adresu IP (DNS i mDNS)

Domowy router przydziela urządzeniom adresy IP dynamicznie (przez DHCP), więc po restarcie płytki lub routera jej adres IP może się zmienić. Aby nie sprawdzać go za każdym razem w konsoli, zastosowałem dwa mechanizmy rozwiązywania nazw w sieci lokalnej:

1. Multicast DNS (`<ESPmDNS.h>` i `MDNS.begin("rolety")`): protokół mDNS pozwala urządzeniom w sieci domowej odnajdywać się bez udziału zewnętrznego serwera nazw. Gdy wpisuję w przeglądarce adres `http://rolety.local`, telefon lub komputer wysyła w sieć lokalną zapytanie grupowe, kto posługuje się tą nazwą. ESP32 nasłuchuje takich zapytań i odpowiada swoim aktualnym adresem IP. Dzięki temu strona otwiera się pod stałym adresem `http://rolety.local` niezależnie od tego, jaki numer IP przydzielił router.
2. Nazwa hosta w lokalnym DNS routera (`WiFi.setHostname("rolety")`): podczas łączenia z siecią Wi-Fi płytka przedstawia się routerowi jako `rolety`. Większość domowych routerów zapisuje tę nazwę w swojej wewnętrznej tablicy DNS, co na wielu urządzeniach pozwala otworzyć panel również po wpisaniu samego `http://rolety/`.

![Logi połączenia Wi-Fi i mDNS w konsoli](docs/konsola_www.png)

![Panel sterowania roletą w przeglądarce](docs/strona.png)

### Działanie układu w praktyce

https://github.com/user-attachments/assets/film_dzialanie.mp4

## 6. Wnioski z drugiego etapu

* **Dokładność czasów nadawania przy włączonym Wi-Fi:** Obsługa sieci Wi-Fi generuje w tle przerwania systemowe. Wyłączenie przerwań (`noInterrupts()`) na ułamek sekundy podczas generowania impulsów `delayMicroseconds()` sprawiło, że ramki nadawane przez CC1101 są identyczne z oryginałem i roleta reaguje za każdym razem.
* **Bezpieczne zarządzanie stanem TX:** Pilnowanie powrotu do stanu `SIDLE` (`0x36`) zarówno po inicjalizacji, jak i po każdym wysłaniu ramki zapobiega ciągłemu nadawaniu fali nośnej i zakłócaniu pracy oryginalnego pilota. Przebywanie w stanie SIDLE jest też bezpieczne dla samego modułu CC1101 i zużywa bardzo niewielkie ilości energii.
* **Przekierowanie HTTP 303 w sterowaniu sprzętem:** Oddzielenie adresu wykonującego akcję (`/up`, `/stop`, `/down`) od widoku strony głównej (`/`) za pomocą przekierowania `303` to prosty sposób na uniknięcie przypadkowego ponownego uruchomienia rolety przy odświeżeniu karty w przeglądarce.

## 7. Wykonane etapy i plany rozwoju

* [x] Połączenie sprzętowe i weryfikacja SPI z CC1101
* [x] Pomiar surowych czasów, napisanie filtra szumów i zdekodowanie 40-bitowych ramek
* [x] Implementacja trybu nadawania (TX) odtwarzającego zmierzone czasy impulsów
* [x] Stworzenie lokalnego serwera WWW na ESP32-S3 z obsługą mDNS (`http://rolety.local`)
* [ ] Rozbudowa interfejsu WWW o obsługę wielu kanałów (rolet) oraz sterowanie grupowe
* [ ] Dodanie harmonogramów (timerów) otwierania i zamykania zapisywanych w pamięci nieulotnej ESP32