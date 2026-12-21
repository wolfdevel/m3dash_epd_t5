/*
  m3dash Touch-Client für das LilyGO T5 4,7" E-Paper (960x540, ESP32-S3 oder ESP32) mit Touch (GT911 oder L58).

  - Holt /epaper/<kurzname>.bin vom m3dash (1 Bit je Pixel, 64.800 Byte) und zeigt es an. Hat sich das Bild
    nicht geändert (ETag gleich), antwortet m3dash mit 304 und das Display bleibt, wie es ist.
  - Antippen: Der Sketch schickt nur die Stelle (x, y) an /epaper/<kurzname>/touch. m3dash sucht die Taste bzw.
    den Schalter dort und sendet den Befehl per MQTT, wie ein Schalter im Browser. Welche Tasten es gibt,
    steht nur im Dashboard (Elemente "button" und "switch"), der Sketch muss nichts davon wissen.
    Als Rückmeldung wird die getroffene Taste sofort schwarz, kurz danach baut er das Bild neu auf.
  - MQTT (optional, MQTT_AKTIV): <topic>/status "online"/"offline" (Last Will) und alle SENSOR_SEKUNDEN ein
    JSON wie bei Tasmota an <topic>/tele/SENSOR mit Akkuspannung und WLAN-Signal:
      {"Time":"2026-12-06T21:40:00","Battery":{"Voltage":4.08},"Wifi":{"RSSI":-61}}
    <topic> ist die Client-ID "m3dash_epd_t5-<Chip-ID>", außer MQTT_TOPIC ist gesetzt.
  - Läuft dauerhaft (kein Deep Sleep), WLAN und MQTT verbinden sich bei Abbruch neu.
  - Beim Einschalten stehen die Startmeldungen auf dem Display, bis das erste Bild da ist.
  - OTA-Update über WLAN (Arduino-IDE: Werkzeuge -> Port -> Netzwerkport "m3dash-epd-t5-<Chip-ID>").
    Passwort aus cy_ota_cfg.h. Während des Updates zeigt das Display "OTA-Update" und einen Fortschrittsbalken,
    der alle OTA_SCHRITT_PROZENT ein Stück wächst, am Ende "fertig" bzw. den Fehler.
    Dafür braucht es ein Partition Scheme MIT OTA (siehe unten), "Huge APP" hat keinen Platz dafür.

  Arduino-IDE:
    Boardpaket "esp32" von Espressif in Version 2.0.x (empfohlen 2.0.17; 3.x geht mit LilyGo-EPD47 nicht)
    Bibliotheken: "LilyGo EPD47" (mit "Install all": SensorLib, Button2, ArduinoJson), "PubSubClient"
    T5 4,7" S3: Board "ESP32S3 Dev Module", PSRAM "OPI PSRAM", Flash Size "16MB", USB CDC On Boot "Enabled",
                Partition Scheme "16M Flash (3MB APP/9.9MB FATFS)"
    T5 4,7" (ESP32, V2.3): Board "ESP32 Wrover Module", PSRAM "Enabled",
                Partition Scheme "Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)"
  Touch: GT911 (neuere Panels) und L58 (ältere Panels zum V2.3) werden automatisch erkannt.

  Eigene Dateien (nicht im Repository, siehe .gitignore):
    cy_wifi_cfg.h          wifi_ssid, wifi_pass
    cy_mqtt3_cfg.h         mqtt_server (#define), mqtt_user, mqtt_pass   (nur mit MQTT_AKTIV 1)
    cy_ota_cfg.h           ota_pass (Passwort für OTA-Updates; nicht nötig mit OTA_AKTIV 0)
    m3dash_epd_t5_cfg.h    BILD_URL und Einstellungen, Vorlage: m3dash_epd_t5_cfg.h.example
*/
#ifndef BOARD_HAS_PSRAM
#error "PSRAM einschalten: Werkzeuge -> PSRAM -> OPI PSRAM (S3) bzw. Enabled (ESP32)"
#endif

#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <time.h>
#include "epd_driver.h"
#include "firasans.h"
#include "utilities.h"
#include <TouchDrvGT911.hpp>
#include "touch.h"              // älteres Touch-Panel mit Chip L58 (in LilyGo-EPD47 enthalten)
#include "cy_wifi_cfg.h"

#if __has_include("m3dash_epd_t5_cfg.h")
#include "m3dash_epd_t5_cfg.h"
#else
#error "m3dash_epd_t5_cfg.h fehlt: m3dash_epd_t5_cfg.h.example kopieren, umbenennen und ausfüllen"
#endif

// Standardwerte, falls m3dash_epd_t5_cfg.h sie nicht setzt
#ifndef INTERVALL_SEKUNDEN
#define INTERVALL_SEKUNDEN 60        // wie oft das Bild geprüft wird (unverändert = kein Neuzeichnen)
#endif
#ifndef NACHHOLEN_SEKUNDEN
#define NACHHOLEN_SEKUNDEN 5         // nach dem Antippen zusätzlich nach so vielen Sekunden noch einmal holen
#endif
#ifndef MQTT_AKTIV
#define MQTT_AKTIV 1                 // 0 = ohne MQTT (dann ist cy_mqtt3_cfg.h nicht nötig)
#endif
#ifndef SENSOR_SEKUNDEN
#define SENSOR_SEKUNDEN 300          // wie oft Akku/WLAN per MQTT gemeldet werden
#endif
#ifndef MQTT_PORT
#define MQTT_PORT 1883
#endif
#ifndef ZEITZONE
#define ZEITZONE "CET-1CEST,M3.5.0,M10.5.0/3"   // Europe/Vienna, für "Time" im JSON
#endif
#ifndef NTP_SERVER
#define NTP_SERVER "pool.ntp.org"
#endif
#ifndef LOESCH_ZYKLEN
#define LOESCH_ZYKLEN 6              // Schwarz/Weiß-Durchgänge vor jedem neuen Bild (mehr = weniger Geisterbild)
#endif
#ifndef DISPLAY_AUFFRISCHEN
#define DISPLAY_AUFFRISCHEN 0        // 1 = beim Start ca. 40 s lang einbrennte Reste ausputzen (wie LilyGO "screen_repair")
#endif
#ifndef TOUCH_SPIEGELN_X
#define TOUCH_SPIEGELN_X false        // falls Antippen links/rechts vertauscht trifft: true
#endif
#ifndef TOUCH_SPIEGELN_Y
#define TOUCH_SPIEGELN_Y true         // falls Antippen oben/unten vertauscht trifft: umdrehen
#endif

#ifndef OTA_AKTIV
#define OTA_AKTIV 1                  // 0 = ohne OTA-Update (dann ist cy_ota_cfg.h nicht nötig)
#endif
#ifndef OTA_SCHRITT_PROZENT
#define OTA_SCHRITT_PROZENT 10       // Fortschrittsbalken am Display alle x Prozent verlängern
#endif

#if OTA_AKTIV
#include <ArduinoOTA.h>
#include "cy_ota_cfg.h"              // const char* ota_pass = "...";
#endif

#if MQTT_AKTIV
#include <PubSubClient.h>
#include "cy_mqtt3_cfg.h"
WiFiClient mqttNetz;
PubSubClient mqtt(mqttNetz);
#endif

const int BREITE = EPD_WIDTH, HOEHE = EPD_HEIGHT;     // 960 x 540
const size_t BILD_BYTES = BREITE / 8 * HOEHE;          // 64.800 Byte, 1 Bit je Pixel, 1 = weiß
const size_t PUFFER_BYTES = BREITE / 2 * HOEHE;        // 259.200 Byte, 4 Bit je Pixel (0 = schwarz, 15 = weiß)

uint8_t* bild = nullptr;        // zuletzt geholtes Bild (1 Bit), im PSRAM
uint8_t* puffer = nullptr;      // Graustufen-Puffer für den Treiber, im PSRAM
uint8_t* markierung = nullptr;  // ganzes Bild weiß, nur die angetippte Taste schwarz (Rückmeldung)

TouchDrvGT911 touch;            // neuere Panels: GT911 (0x14 oder 0x5D)
TouchClass touchL58;            // ältere Panels zum T5 V2.3: L58 (0x5A)
enum { KEIN_TOUCH, GT911, L58 } touchTyp = KEIN_TOUCH;
bool gedrueckt = false;          // Finger liegt auf (nur das erste Berühren zählt)
unsigned long letzterTouchCheck = 0, letzteBeruehrung = 0;

String etag;                     // ETag des zuletzt gezeigten Bildes
String touchUrl;                 // aus BILD_URL: ".../kurzname.bin?token=…" -> ".../kurzname/touch?token=…"
unsigned long letztesBild = 0, letzterSensor = 0, letzterMqttVersuch = 0;
unsigned long nachholenUm = 0;          // geplanter Abruf nach dem Antippen (millis), 0 = keiner
bool ersterDurchlauf = true;
String clientId;                 // "m3dash_epd_t5-<Chip-ID>"
String basisTopic;
String hostname;                 // "m3dash-epd-t5-<Chip-ID>" (Netzwerkport in der Arduino-IDE)
unsigned long bildErzwingenUm = 0;      // nach einem OTA-Fehler das Dashboard wieder zeigen (millis), 0 = nein

void mqttSchleife() {
#if MQTT_AKTIV
  mqtt.loop();
#endif
}

// --- Startmeldungen: seriell und, bis das erste Bild da ist, auf dem Display -------------------
const int LOG_ZEILEN = 11;       // FiraSans: ca. 48 px Zeilenabstand, 540 px Höhe
const int LOG_ZEILENHOEHE = 48;
int logAnzahl = 0;
bool startPhase = true;          // false, sobald das erste Bild angezeigt wurde
bool displayGeloescht = false;

void meldung(const String& text) {
  Serial.println(text);
  if (!startPhase) return;
  // Schrift kennt Umlaute nicht sicher: umschreiben
  String z = text;
  z.replace("ä", "ae"); z.replace("ö", "oe"); z.replace("ü", "ue");
  z.replace("Ä", "Ae"); z.replace("Ö", "Oe"); z.replace("Ü", "Ue"); z.replace("ß", "ss");
  epd_poweron();
  if (!displayGeloescht || logAnzahl == LOG_ZEILEN) {   // Seite voll: von oben neu beginnen
    epd_clear();
    displayGeloescht = true;
    logAnzahl = 0;
  }
  int32_t x = 20, y = 50 + logAnzahl * LOG_ZEILENHOEHE;
  writeln((GFXfont*)&FiraSans, z.c_str(), &x, &y, NULL);  // NULL = direkt aufs Display
  epd_poweroff();
  logAnzahl++;
}

String ohneToken(const String& url) {     // Adresse ohne ?token=... für die Anzeige
  String u = url;
  int q = u.indexOf('?');
  if (q >= 0) u = u.substring(0, q);
  if (u.startsWith("http://")) u = u.substring(7);
  return u;
}

// --- WLAN ----------------------------------------------------------------------------------
bool wlanVerbinden() {
  if (WiFi.status() == WL_CONNECTED) return true;
  meldung(String("WLAN ") + wifi_ssid + " ...");
  WiFi.begin(wifi_ssid, wifi_pass);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - start > 20000) { meldung("WLAN FEHLER, neuer Versuch"); return false; }
    delay(200);
  }
  meldung("WLAN ok, IP " + WiFi.localIP().toString() + ", Signal " + String(WiFi.RSSI()) + " dBm");
  return true;
}

// --- MQTT ----------------------------------------------------------------------------------
void mqttVerbinden() {
#if MQTT_AKTIV
  if (mqtt.connected() || WiFi.status() != WL_CONNECTED) return;
  if (millis() - letzterMqttVersuch < 10000 && letzterMqttVersuch != 0) return;  // nicht im Dauerfeuer
  letzterMqttVersuch = millis();
  String status = basisTopic + "/status";
  if (mqtt.connect(clientId.c_str(), mqtt_user, mqtt_pass, status.c_str(), 0, true, "offline")) {
    mqtt.publish(status.c_str(), "online", true);
    meldung(String("MQTT ok (") + mqtt_server + ")");
  } else {
    // 4 = Benutzer/Passwort falsch, 5 = nicht berechtigt, -2 = Broker nicht erreichbar
    meldung("MQTT FEHLER, Status " + String(mqtt.state()));
  }
#endif
}

float akkuSpannung() {
  // Der Spannungsteiler am Akku hängt an der Display-Stromversorgung: kurz einschalten
  epd_poweron();
  delay(10);
  uint32_t mv = analogReadMilliVolts(BATT_PIN);
  epd_poweroff();
  return mv * 2 / 1000.0;   // Teiler 1:2
}

void sensorSenden() {
#if MQTT_AKTIV
  float v = akkuSpannung();
  if (!mqtt.connected()) return;
  char zeit[24] = "";
  time_t jetzt = time(nullptr);
  if (jetzt > 1600000000) strftime(zeit, sizeof(zeit), "%Y-%m-%dT%H:%M:%S", localtime(&jetzt));
  char json[160];
  snprintf(json, sizeof(json), "{\"Time\":\"%s\",\"Battery\":{\"Voltage\":%.2f},\"Wifi\":{\"RSSI\":%d}}",
           zeit, v, (int)WiFi.RSSI());
  String topic = basisTopic + "/tele/SENSOR";
  mqtt.publish(topic.c_str(), json);
  Serial.printf("  %s %s\n", topic.c_str(), json);
#endif
}

// --- Zeichnen ------------------------------------------------------------------------------
// 1-Bit-Bild (8 Pixel je Byte, höchstes Bit links, 1 = weiß) in den 4-Bit-Puffer übertragen.
// Im Puffer liegt das linke Pixel eines Bytes im unteren Halbbyte.
void bildInPuffer() {
  for (int y = 0; y < HOEHE; y++) {
    const uint8_t* q = bild + y * (BREITE / 8);
    uint8_t* z = puffer + y * (BREITE / 2);
    for (int bx = 0; bx < BREITE / 8; bx++) {
      uint8_t b = q[bx];
      for (int k = 0; k < 8; k += 2) {
        uint8_t links = (b & (0x80 >> k)) ? 0x0F : 0x00;
        uint8_t rechts = (b & (0x40 >> k)) ? 0xF0 : 0x00;
        *z++ = links | rechts;
      }
    }
  }
}

void allesZeichnen() {
  epd_poweron();
  // E-Paper zeichnet nur dunkler: erst mehrmals schwarz/weiß, das nimmt auch Geisterbilder heraus
  epd_clear_area_cycles(epd_full_screen(), LOESCH_ZYKLEN, 50);
  epd_draw_grayscale_image(epd_full_screen(), puffer);
  epd_poweroff();
}

// Rückmeldung beim Antippen: die Taste schwarz machen. Teil-Aktualisierungen (epd_clear_area) hinterlassen auf
// dem ED047 Flecken in den Spalten darüber, daher wird das ganze Bild geschickt: überall weiß (= keine
// Änderung, das Panel zeichnet nur dunkler), nur in der Taste schwarz. Danach kommt ohnehin ein voller Neuaufbau.
// Rechteck im Puffer "markierung" schwarz machen (vorher memset(markierung, 0xFF, ...) = alles weiß)
void markierungRechteck(int x, int y, int w, int h) {
  int x1 = max(0, x), y1 = max(0, y), x2 = min(BREITE, x + w), y2 = min(HOEHE, y + h);
  for (int yy = y1; yy < y2; yy++) {
    uint8_t* z = markierung + yy * (BREITE / 2);
    for (int xx = x1; xx < x2; xx++) z[xx / 2] &= (xx & 1) ? 0x0F : 0xF0;  // Pixel auf 0 = schwarz
  }
}

void markierungZeigen() {
  epd_poweron();
  epd_draw_grayscale_image(epd_full_screen(), markierung);
  epd_poweroff();
}

void tasteMarkieren(int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  memset(markierung, 0xFF, PUFFER_BYTES);
  markierungRechteck(x, y, w, h);
  markierungZeigen();
}

void displayAuffrischen() {
  // wie das LilyGO-Beispiel "screen_repair": lange schwarz, lange weiß
  meldung("Display auffrischen (ca. 40 s) ...");
  Rect_t alles = epd_full_screen();
  epd_poweron();
  epd_clear();
  for (int i = 0; i < 20; i++) { epd_push_pixels(alles, 50, 0); delay(500); }
  epd_clear();
  for (int i = 0; i < 40; i++) { epd_push_pixels(alles, 50, 1); delay(500); }
  epd_clear();
  epd_poweroff();
  displayGeloescht = false;
}

// --- OTA-Update ----------------------------------------------------------------------------
#if OTA_AKTIV
// Das Panel zeichnet ohne Löschen nur dunkler. Daher: beim Start einmal löschen, Überschrift und leeren
// Balken zeichnen, danach je Schritt nur das neue Stück des Balkens schwarz dazu (wie die Tasten-Rückmeldung).
const int OTA_BX = 80, OTA_BY = 260, OTA_BB = 800, OTA_BH = 60;   // Fortschrittsbalken
bool otaGestartet = false;       // ArduinoOTA.begin() erst, wenn das WLAN steht
bool otaBildschirm = false;      // OTA-Bildschirm ist aufgebaut
int otaSchritt = 0;              // bisher gezeichneter Fortschritt (in OTA_SCHRITT_PROZENT)

void otaText(int x, int y, const String& text) {
  int32_t cx = x, cy = y;
  epd_poweron();
  writeln((GFXfont*)&FiraSans, text.c_str(), &cx, &cy, NULL);  // NULL = direkt aufs Display
  epd_poweroff();
}

void otaBildschirmAufbauen() {
  epd_poweron();
  epd_clear();
  epd_poweroff();
  otaText(OTA_BX, 120, "OTA-Update  " + hostname);
  otaText(OTA_BX, 200, "wird geladen ...");
  memset(markierung, 0xFF, PUFFER_BYTES);      // Rahmen des Balkens, 4 px dick
  markierungRechteck(OTA_BX, OTA_BY, OTA_BB, 4);
  markierungRechteck(OTA_BX, OTA_BY + OTA_BH - 4, OTA_BB, 4);
  markierungRechteck(OTA_BX, OTA_BY, 4, OTA_BH);
  markierungRechteck(OTA_BX + OTA_BB - 4, OTA_BY, 4, OTA_BH);
  markierungZeigen();
  otaText(OTA_BX, OTA_BY + OTA_BH + 50, "0 %");
  otaText(OTA_BX + OTA_BB - 110, OTA_BY + OTA_BH + 50, "100 %");
  otaBildschirm = true;
  otaSchritt = 0;
}

void otaBalken(int prozent) {    // Balken bis prozent füllen (nur das neue Stück)
  int innen = OTA_BB - 16;
  int von = innen * otaSchritt * OTA_SCHRITT_PROZENT / 100;
  int bis = innen * constrain(prozent, 0, 100) / 100;
  if (bis <= von) return;
  memset(markierung, 0xFF, PUFFER_BYTES);
  markierungRechteck(OTA_BX + 8 + von, OTA_BY + 8, bis - von, OTA_BH - 16);
  markierungZeigen();
}

void otaStarten() {
  if (otaGestartet) return;
  ArduinoOTA.setHostname(hostname.c_str());
  ArduinoOTA.setPassword(ota_pass);
  ArduinoOTA.onStart([]() {
    Serial.println("OTA-Update startet");
    otaBildschirmAufbauen();
  });
  ArduinoOTA.onProgress([](unsigned int fertig, unsigned int gesamt) {
    int prozent = gesamt ? (int)(fertig * 100ULL / gesamt) : 0;
    int schritt = prozent / OTA_SCHRITT_PROZENT;
    if (schritt <= otaSchritt || prozent >= 100) return;   // 100 % zeigt onEnd
    Serial.printf("OTA %d %%\n", prozent);
    otaBalken(schritt * OTA_SCHRITT_PROZENT);
    otaSchritt = schritt;
  });
  ArduinoOTA.onEnd([]() {
    Serial.println("OTA-Update fertig, Neustart");
    otaBalken(100);
    otaText(OTA_BX, OTA_BY + OTA_BH + 120, "fertig, Neustart ...");
  });
  ArduinoOTA.onError([](ota_error_t fehler) {
    const char* text = "unbekannter Fehler";
    switch (fehler) {
      case OTA_AUTH_ERROR:    text = "Passwort falsch"; break;
      case OTA_BEGIN_ERROR:   text = "kein Platz (Partition Scheme mit OTA?)"; break;
      case OTA_CONNECT_ERROR: text = "Verbindung fehlgeschlagen"; break;
      case OTA_RECEIVE_ERROR: text = "Empfang abgebrochen"; break;
      case OTA_END_ERROR:     text = "Abschluss fehlgeschlagen"; break;
      default: break;
    }
    Serial.printf("OTA FEHLER %u: %s\n", fehler, text);
    if (!otaBildschirm) otaBildschirmAufbauen();   // z.B. Passwort falsch: kam vor onStart
    otaText(OTA_BX, OTA_BY + OTA_BH + 120, String("FEHLER: ") + text);
    otaText(OTA_BX, OTA_BY + OTA_BH + 170, "altes Programm laeuft weiter");
    bildErzwingenUm = millis() + 15000;   // Fehler 15 s stehen lassen, dann wieder das Dashboard
    if (bildErzwingenUm == 0) bildErzwingenUm = 1;
  });
  ArduinoOTA.begin();
  otaGestartet = true;
  meldung("OTA bereit: " + hostname);
}
#endif

void otaHandle() {
#if OTA_AKTIV
  if (otaGestartet) ArduinoOTA.handle();
#endif
}

// --- Bild vom m3dash -----------------------------------------------------------------------
bool liesGenau(WiFiClient* s, uint8_t* ziel, size_t anzahl) {
  size_t gelesen = 0;
  unsigned long start = millis();
  while (gelesen < anzahl && millis() - start < 15000) {
    int n = s->read(ziel + gelesen, anzahl - gelesen);
    if (n > 0) { gelesen += n; start = millis(); } else { delay(5); }
    mqttSchleife();  // MQTT-Verbindung während der Übertragung am Leben halten
  }
  return gelesen == anzahl;
}

// Liefert true, wenn ein neues Bild gezeichnet wurde
bool bildHolen() {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(15000);
  http.begin(client, BILD_URL);
  const char* kopf[] = {"ETag", "X-Image-Size"};
  http.collectHeaders(kopf, 2);
  if (etag.length()) http.addHeader("If-None-Match", etag);

  if (startPhase) meldung("Bild " + ohneToken(BILD_URL) + " ...");
  int code = http.GET();
  Serial.printf("HTTP %d\n", code);
  bool neu = false;
  if (code == 200 && http.getSize() == (int)BILD_BYTES) {
    if (liesGenau(http.getStreamPtr(), bild, BILD_BYTES)) {
      bildInPuffer();
      allesZeichnen();
      etag = http.header("ETag");
      Serial.println("Bild aktualisiert");
      startPhase = false;  // ab jetzt zeigt das Display das Dashboard
      neu = true;
    } else {
      meldung("Bild: Uebertragung abgebrochen");
    }
  } else if (code == 304) {
    Serial.println("Bild unveraendert");
  } else if (code == 403) {
    meldung("Bild: HTTP 403, Token falsch");
  } else if (code == 404) {
    meldung("Bild: HTTP 404, Kurzname falsch");
  } else if (code == 200) {
    // Im Dashboard muss "width": 960, "height": 540 stehen (oder 540 x 960 mit "rotate": 90)
    meldung("Bild: falsche Groesse " + http.header("X-Image-Size") + ", noetig 960x540");
  } else if (code < 0) {
    meldung("Bild: m3dash nicht erreichbar");
  } else {
    meldung("Bild: HTTP " + String(code));
  }
  http.end();
  return neu;
}

// --- Touch ---------------------------------------------------------------------------------
void touchStarten() {
  Wire.begin(BOARD_SDA, BOARD_SCL);
  // Touch-Chip aufwecken, falls er schläft
  pinMode(TOUCH_INT, OUTPUT);
  digitalWrite(TOUCH_INT, HIGH);
  delay(10);
  // GT911: Adresse hängt vom Startzustand ab (0x14 oder 0x5D); L58 (älteres Panel): 0x5A
  uint8_t adresse = 0;
  const uint8_t kandidaten[] = {0x14, 0x5D, 0x5A};
  for (uint8_t a : kandidaten) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { adresse = a; break; }
  }
  if (adresse == 0) { meldung("Touch FEHLER: kein Touch-Chip an I2C (SDA " + String(BOARD_SDA) + ", SCL " + String(BOARD_SCL) + ")"); return; }
  if (adresse == 0x5A) {
    pinMode(TOUCH_INT, INPUT_PULLUP);
    if (!touchL58.begin(Wire, adresse)) { meldung("Touch FEHLER: L58 startet nicht"); return; }
    touchTyp = L58;
    meldung("Touch ok (L58 0x5a)");
    return;
  }
  touch.setPins(-1, TOUCH_INT);
  if (!touch.begin(Wire, adresse, BOARD_SDA, BOARD_SCL)) { meldung("Touch FEHLER: GT911 startet nicht"); return; }
  touch.setMaxCoordinates(BREITE, HOEHE);
  touch.setSwapXY(true);
  touch.setMirrorXY(TOUCH_SPIEGELN_X, TOUCH_SPIEGELN_Y);
  touchTyp = GT911;
  meldung("Touch ok (GT911 0x" + String(adresse, HEX) + ")");
}

void angetippt(int x, int y) {
  Serial.printf("Touch %d,%d\n", x, y);
  if (startPhase || WiFi.status() != WL_CONNECTED) return;
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(8000);
  http.begin(client, touchUrl);
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  int code = http.POST("x=" + String(x) + "&y=" + String(y));
  String antwort = http.getString();
  http.end();
  Serial.printf("  HTTP %d %s\n", code, antwort.c_str());
  if (code == 403) { Serial.println("  Schalten nicht erlaubt: \"touch\": true im Block \"epaper\" setzen"); return; }
  if (code < 0 || antwort.indexOf("\"hit\":null") >= 0 || antwort.indexOf("\"hit\": null") >= 0) return;   // keine Taste getroffen

  // Antwort enthält "box":{"h":74,"w":180,"x":198,"y":374} (Reihenfolge egal)
  auto zahl = [&](const char* name) -> int {
    String k = String("\"") + name + "\":";
    int b = antwort.indexOf("\"box\"");
    int p = b < 0 ? -1 : antwort.indexOf(k, b);
    return p < 0 ? -1 : antwort.substring(p + k.length()).toInt();
  };
  int bx = zahl("x"), by = zahl("y"), bw = zahl("w"), bh = zahl("h");
  int warten = 1500;
  int p = antwort.indexOf("\"redraw_ms\":");
  if (p >= 0) warten = antwort.substring(p + 12).toInt();
  if (bw > 0 && bh > 0) tasteMarkieren(bx, by, bw, bh);     // sofort sichtbar: Taste schwarz

  // Rückmeldung abwarten (Schalter melden ihren neuen Zustand per MQTT), dann Bild neu holen
  unsigned long bis = millis() + warten;
  while ((long)(bis - millis()) > 0) { mqttSchleife(); otaHandle(); delay(20); }
  if (!bildHolen()) allesZeichnen();   // Bild unverändert (z.B. Rollo-Taste): altes Bild ohne Markierung zeigen
  letztesBild = millis();
  nachholenUm = millis() + NACHHOLEN_SEKUNDEN * 1000UL;   // falls die Rückmeldung länger dauert
  if (nachholenUm == 0) nachholenUm = 1;
}

// Liefert true, wenn gerade ein Finger aufliegt, mit Display-Koordinaten in x/y
bool touchLesen(int& x, int& y) {
  if (touchTyp == GT911) {
    int16_t tx[1], ty[1];
    if (touch.getPoint(tx, ty, 1) == 0) return false;
    x = tx[0]; y = ty[0];
    return true;
  }
  if (touchTyp == L58) {
    if (!digitalRead(TOUCH_INT) || !touchL58.scanPoint()) return false;
    uint16_t tx, ty;
    touchL58.getPoint(tx, ty, 0);
    x = tx; y = HOEHE - ty;               // L58 zählt y von unten (wie im LilyGO-Beispiel)
    if (TOUCH_SPIEGELN_X) x = BREITE - 1 - x;
    if (!TOUCH_SPIEGELN_Y) y = HOEHE - 1 - y;
    return true;
  }
  return false;
}

void touchPruefen() {
  if (touchTyp == KEIN_TOUCH || millis() - letzterTouchCheck < 50) return;
  letzterTouchCheck = millis();
  int x, y;
  if (!touchLesen(x, y)) {
    // erst nach 300 ms ohne Berührung gilt der Finger als abgehoben (L58 meldet nicht jedes Mal)
    if (millis() - letzteBeruehrung > 300) gedrueckt = false;
    return;
  }
  letzteBeruehrung = millis();
  if (gedrueckt) return;               // Finger liegt noch auf: nicht wiederholen
  gedrueckt = true;
  angetippt(x, y);
  letzteBeruehrung = millis();         // Zeit fürs Senden und Zeichnen nicht als Loslassen werten
}

// -------------------------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println();

  bild = (uint8_t*)ps_malloc(BILD_BYTES);
  puffer = (uint8_t*)ps_malloc(PUFFER_BYTES);
  markierung = (uint8_t*)ps_malloc(PUFFER_BYTES);
  if (!bild || !puffer || !markierung) {
    while (true) { Serial.println("PSRAM fehlt: Werkzeuge -> PSRAM einschalten"); delay(2000); }
  }
  memset(puffer, 0xFF, PUFFER_BYTES);
  epd_init();
  if (DISPLAY_AUFFRISCHEN) displayAuffrischen();

  uint64_t mac = ESP.getEfuseMac();   // wie die Chip-ID beim ESP8266: die letzten 3 Byte der MAC-Adresse
  char id[8];
  snprintf(id, sizeof(id), "%02x%02x%02x", (unsigned)((mac >> 24) & 0xFF), (unsigned)((mac >> 32) & 0xFF),
           (unsigned)((mac >> 40) & 0xFF));
  clientId = String("m3dash_epd_t5-") + id;
#ifdef OTA_HOSTNAME
  hostname = OTA_HOSTNAME;
#else
  hostname = String("m3dash-epd-t5-") + id;   // Bindestriche: "_" ist im Hostnamen nicht erlaubt
#endif
#ifdef MQTT_TOPIC
  basisTopic = MQTT_TOPIC;
#else
  basisTopic = clientId;              // der Broker erlaubt Schreiben nur unter der eigenen Client-ID
#endif
  meldung("m3dash_epd_t5 startet, ID " + clientId);

  touchUrl = BILD_URL;
  int p = touchUrl.indexOf(".bin");
  if (p < 0) meldung("BILD_URL muss auf .bin?token=... enden");
  else touchUrl = touchUrl.substring(0, p) + "/touch" + touchUrl.substring(p + 4);

  touchStarten();

  WiFi.setHostname(hostname.c_str());   // so heißt er auch im Router (vor WiFi.mode setzen)
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
#if MQTT_AKTIV
  mqtt.setServer(mqtt_server, MQTT_PORT);
  mqtt.setBufferSize(512);
#endif
  configTzTime(ZEITZONE, NTP_SERVER);   // Uhrzeit für "Time" im JSON
}

void loop() {
  if (!wlanVerbinden()) { delay(5000); return; }
#if OTA_AKTIV
  otaStarten();
#endif
  otaHandle();
  mqttVerbinden();
  mqttSchleife();
  touchPruefen();
  otaHandle();

  unsigned long jetzt = millis();
  // nach einem OTA-Fehler: Dashboard bzw. Startmeldungen wieder zeichnen
  if (bildErzwingenUm && (long)(jetzt - bildErzwingenUm) >= 0) {
    bildErzwingenUm = 0;
#if OTA_AKTIV
    otaBildschirm = false;
#endif
    if (startPhase) displayGeloescht = false;          // nächste Meldung beginnt auf leerer Seite
    else { etag = ""; ersterDurchlauf = true; }        // ohne ETag schickt m3dash das Bild sicher neu
  }
  if (ersterDurchlauf || jetzt - letzterSensor >= SENSOR_SEKUNDEN * 1000UL) {
    letzterSensor = jetzt;
    sensorSenden();
  }
  // solange noch kein Bild da ist, alle 30 s neu versuchen, danach im eingestellten Intervall
  unsigned long bildIntervall = startPhase ? 30000UL : INTERVALL_SEKUNDEN * 1000UL;
  bool nachholen = nachholenUm && (long)(jetzt - nachholenUm) >= 0;
  if (ersterDurchlauf || nachholen || jetzt - letztesBild >= bildIntervall) {
    nachholenUm = 0;
    letztesBild = jetzt;
    bildHolen();
  }
  ersterDurchlauf = false;
  delay(10);
}
