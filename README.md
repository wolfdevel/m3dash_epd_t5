# m3dash_epd_t5

Touch-Client für [m3dash](https://github.com/wolfdevel/m3dash) auf dem **LilyGO T5 4,7" E-Paper** (960×540,
ESP32 (V2.3) oder ESP32-S3, Touch-Chip GT911 oder L58, wird automatisch erkannt). Das Display zeigt das Schwarz-Weiß-Bild eines m3dash-Dashboards
(`/epaper/<kurzname>.bin?token=…`) und schaltet per Antippen.

![Beispiel 960×540](docs/beispiel-960x540.png)

So funktioniert es:

- Das Bild (64.800 Byte, 1 Bit je Pixel) kommt alle `INTERVALL_SEKUNDEN`. m3dash liefert ein ETag: ist das Bild
  unverändert, antwortet der Server mit 304 und das Display flackert nicht.
- Antippen: Der Sketch schickt nur die Stelle (`x`, `y`) an `/epaper/<kurzname>/touch?token=…`. m3dash sucht dort
  die Taste bzw. den Schalter (Elemente `button` und `switch` im Block `"epaper"`) und sendet den Befehl per MQTT,
  genau wie ein Schalter im Browser. Die Tasten legt man also nur im Dashboard fest, nicht im Sketch.
- Rückmeldung: Die getroffene Taste wird sofort schwarz. Nach `redraw_ms` (vom Server, Standard 1,5 s) holt der
  Sketch das Bild neu, und nach `NACHHOLEN_SEKUNDEN` noch einmal, falls die Rückmeldung per MQTT länger braucht.
- MQTT (abschaltbar): `<topic>/status` (`online`, bei Abbruch `offline` per Last Will, retained) und alle
  `SENSOR_SEKUNDEN` ein JSON wie bei Tasmota an `<topic>/tele/SENSOR`:
  `{"Time":"2026-12-06T21:40:00","Battery":{"Voltage":4.08},"Wifi":{"RSSI":-61}}`.
  `<topic>` ist die Client-ID `m3dash_epd_t5-<Chip-ID>` (steht beim Start auf dem Display).
- Startmeldungen (WLAN, Touch, MQTT, Bildabruf) stehen auf dem Display, bis das erste Bild da ist. Fehler im
  Klartext, z.B. „Bild: HTTP 403, Token falsch“ oder „Bild: falsche Groesse 400x300, noetig 960x540“.
- Läuft dauerhaft (kein Deep Sleep), also am besten mit USB-Netzteil betreiben.

## Einrichten

Siehe Schritt-für-Schritt-Anleitung im PR bzw. kurz:

1. Arduino-IDE: Boardpaket **esp32 von Espressif, Version 2.0.17** (3.x funktioniert mit der LilyGO-Bibliothek
   nicht). Bibliotheken: **LilyGo EPD47** („Install all“, holt SensorLib, Button2, ArduinoJson) und **PubSubClient**.
2. Werkzeuge-Einstellungen:

   | | T5 4,7" **S3** | T5 4,7" ESP32 (V2.3) |
   |---|---|---|
   | Board | ESP32S3 Dev Module | ESP32 Wrover Module |
   | PSRAM | **OPI PSRAM** | **Enabled** |
   | Flash Size | 16MB (128Mb) | 16MB (128Mb) |
   | Partition Scheme | 16M Flash (3MB APP/9.9MB FATFS) | Huge APP (3MB No OTA) |
   | USB CDC On Boot | Enabled | – |
   | USB Mode | Hardware CDC and JTAG | – |

3. Zugangsdaten und Einstellungen (alle bleiben lokal, `.gitignore`):
   - WLAN: `cy_wifi_cfg.h` mit `wifi_ssid` und `wifi_pass`.
   - MQTT: `cy_mqtt3_cfg.h` mit `#define mqtt_server "…"`, `mqtt_user` und `mqtt_pass` (nicht nötig mit
     `#define MQTT_AKTIV 0`).
   - `m3dash_epd_t5_cfg.h.example` nach `m3dash_epd_t5_cfg.h` kopieren und `BILD_URL` eintragen.

   `cy_wifi_cfg.h` und `cy_mqtt3_cfg.h` können im Sketch-Ordner oder unter `~/Arduino/libraries` liegen.
4. In m3dash ein Dashboard mit Block `"epaper"` anlegen: `"width": 960, "height": 540`, ein `token` und
   `"touch": true` (sonst lehnt m3dash das Schalten vom Display ab). Vorlage: `examples/epaper-t5-touch.json`
   in m3dash. Hochkant: `"width": 540, "height": 960, "rotate": 90` (oder 270), der Touch rechnet mit.
5. Hochladen. Die Startmeldung „Touch ok (GT911 …)“ bzw. „Touch ok (L58 …)“ zeigt, welcher Touch-Chip erkannt wurde. Trifft das Antippen gespiegelt, `TOUCH_SPIEGELN_X` bzw. `TOUCH_SPIEGELN_Y` in der Config umdrehen.

Der Ordner muss beim Öffnen in der Arduino-IDE `m3dash_epd_t5` heißen (wie die `.ino`-Datei), das passt beim
Klonen dieses Repositorys automatisch.

Geisterbilder und Einbrennen: Vor jedem neuen Bild läuft das Display `LOESCH_ZYKLEN`-mal schwarz/weiß
(Standard 6). Sind Reste alter Bilder eingebrannt, einmal mit `#define DISPLAY_AUFFRISCHEN 1` hochladen: beim Start
läuft dann etwa 40 Sekunden lang das Ausputzen aus dem LilyGO-Beispiel „screen_repair“. Danach die Zeile wieder
auskommentieren und neu hochladen. Hilft das nicht genug, kann man es mehrmals wiederholen.

Die T5 E-Paper **S3 Pro** (andere Platine und anderer Treiber) wird von diesem Sketch nicht unterstützt.
