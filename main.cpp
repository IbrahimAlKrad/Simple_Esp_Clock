/*
  ESP32 + SH1106 OLED (I2C) + Open-Meteo (aktuelle Temperatur & Wettercode)
  Ziel: Standard-ESP32 (DevKit), I2C-Pins: SDA=21, SCL=22
  Anzeige: Uhrzeit groß, Temperatur + einfaches Symbol (ASCII), Datum optional

  Abhängigkeiten:
    - ESP32 Core für Arduino
    - U8g2 (arduino-cli lib install "U8g2")
    - ArduinoJson (arduino-cli lib install "ArduinoJson")
*/

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <time.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <ArduinoJson.h>

// ------------------------- Display (I2C / SH1106 ODER SSD1306) ------------
/* SH1106 (dein ursprüngliches Modul) */
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);

/* Wenn dein OLED ein SSD1306 ist, nimm stattdessen:
// U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
*/

// I2C-Pins (ESP32 DevKit)
constexpr int SDA_PIN = 8;
constexpr int SCL_PIN = 9;
constexpr uint8_t I2C_ADDR_7BIT = 0x3C;  // oft 0x3C, manchmal 0x3D

// ------------------------- WLAN-Zugangsdaten ------------------------------
const char* ssid     = "<YOUR-SSID>";
const char* password = "<Password>";


// ------------------------- Zeitzone (Deutschland) ------------------------
const char* tz = "CET-1CEST,M3.5.0,M10.5.0/3";

// ------------------------- Standort (Wolfenbüttel) ------------------------
constexpr double LAT = 52.1667;
constexpr double LON = 10.5333;
const char* ortName = "Wolfenbuettel";  // ohne Umlaut

// ------------------------- Wetter-Buffer & Intervalle ---------------------
String temperatur = "--.-°C";
String wetterSymbol = " ?";
unsigned long lastWeatherUpdate = 0;
constexpr unsigned long WEATHER_INTERVAL_MS = 10UL * 60UL * 1000UL; // 10 Min

// ------------------------- Mapping Wettercode -> ASCII-Symbol -------------
const char* mapWeatherCodeToSymbol(int code) {
  if (code == 0) return " *";                 // klar
  if (code == 1 || code == 2) return " +";    // leicht bewölkt
  if (code == 3) return " ~";                 // stark bewölkt
  if (code == 45 || code == 48) return " ~";  // Nebel/Reif
  if (code == 51 || code == 53 || code == 55) return " #"; // Niesel
  if (code == 56 || code == 57) return " #";               // gefr. Niesel
  if (code == 61 || code == 63 || code == 65) return " #"; // Regen
  if (code == 66 || code == 67) return " #";               // gefr. Regen
  if (code == 71 || code == 73 || code == 75) return " ^"; // Schnee
  if (code == 77) return " ^";                             // Schneekörner
  if (code == 80 || code == 81 || code == 82) return " #"; // Schauer
  if (code == 85 || code == 86) return " ^";               // Schneeschauer
  if (code == 95 || code == 96 || code == 99) return " !"; // Gewitter
  return " ?";
}

// ------------------------- Wetter holen (Open-Meteo) ----------------------
void holeTemperatur() {
  WiFiClientSecure client;
  client.setInsecure(); // Zertifikatsprüfung off (einfachste Variante)
  HTTPClient http;

  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(LAT, 4) +
               "&longitude=" + String(LON, 4) +
               "&current_weather=true";
  Serial.println(String("[WETTER] URL: ") + url);

  if (!http.begin(client, url)) {
    Serial.println("[WETTER] http.begin() fehlgeschlagen");
    temperatur = "--.-°C";
    wetterSymbol = " ?";
    return;
  }

  http.setUserAgent("ESP32-WeatherClock/1.0");
  http.setTimeout(8000);

  int httpCode = http.GET();
  Serial.printf("[WETTER] HTTP-Code: %d\n", httpCode);

  if (httpCode == HTTP_CODE_OK) {
    String payload = http.getString();

    StaticJsonDocument<768> doc;
    auto err = deserializeJson(doc, payload);
    if (err) {
      Serial.print("[WETTER] JSON-Fehler: ");
      Serial.println(err.c_str());
      temperatur = "--.-°C";
      wetterSymbol = " ?";
    } else {
      float t = doc["current_weather"]["temperature"] | NAN;
      int code = doc["current_weather"]["weathercode"] | -1;

      if (!isnan(t)) temperatur = String(t, 1) + "°C";
      else temperatur = "--.-°C";

      wetterSymbol = mapWeatherCodeToSymbol(code);
      Serial.printf("[WETTER] %.1f°C, code=%d, symbol='%s'\n", t, code, wetterSymbol.c_str());
    }
  } else {
    Serial.println("[WETTER] HTTP Fehler");
    temperatur = "--.-°C";
    wetterSymbol = " ?";
  }
  http.end();
}

// ------------------------- Setup ------------------------------------------
void setup() {
  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 1500) { delay(10); }

  // I2C initialisieren (ESP32 DevKit: SDA=21, SCL=22)
  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(100000);            // erstmal konservativ
  u8g2.setI2CAddress(I2C_ADDR_7BIT << 1); // U8g2 erwartet 8-bit Adresse
  u8g2.begin();

  // WLAN verbinden
  WiFi.begin(ssid, password);
  Serial.print("[WIFI] Verbinde mit WLAN");
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 60) {
    delay(250); Serial.print(".");
    tries++;
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println(" verbunden!");
    Serial.print("[WIFI] IP: "); Serial.println(WiFi.localIP());
  } else {
    Serial.println("\n[WIFI] Konnte nicht verbinden!");
  }

  // Zeit holen
  configTzTime(tz, "pool.ntp.org", "time.nist.gov");
  Serial.println("[TIME] Warte auf Zeit...");
  struct tm timeinfo;
  int timeTry = 0;
  while (!getLocalTime(&timeinfo) && timeTry < 40) {
    delay(250); Serial.print(".");
    timeTry++;
  }
  Serial.println(timeTry < 40 ? "\n[TIME] Zeit empfangen." : "\n[TIME] Zeitfehler.");

  // Erstes Wetter-Update
  holeTemperatur();
  lastWeatherUpdate = millis();
}

// ------------------------- Loop -------------------------------------------
void loop() {
  // Wetter alle 10 Minuten aktualisieren
  if (millis() - lastWeatherUpdate > WEATHER_INTERVAL_MS) {
    holeTemperatur();
    lastWeatherUpdate = millis();
  }

  // Zeit abfragen
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) {
    Serial.println("[TIME] getLocalTime() fehlgeschlagen");
    delay(1000);
    return;
  }

  char uhr[6];    // "HH:MM"
  char datum[11]; // "DD/MM/YYYY"
  strftime(uhr, sizeof(uhr), "%H:%M", &timeinfo);
  strftime(datum, sizeof(datum), "%d/%m/%Y", &timeinfo);

  // Anzeige
  u8g2.clearBuffer();
  u8g2.setFontMode(1);
  u8g2.setBitmapMode(1);

  // Uhrzeit groß oben
  u8g2.setFont(u8g2_font_profont29_tr);
  int uhrX = (128 - u8g2.getStrWidth(uhr)) / 2;
  u8g2.drawStr(uhrX, 22, uhr);

  // Temperatur + Symbol darunter
  String tempLine = temperatur + " " + wetterSymbol;
  u8g2.setFont(u8g2_font_profont29_tr);
  int tempX = (128 - u8g2.getStrWidth(tempLine.c_str())) / 2;
  u8g2.drawStr(tempX, 62, tempLine.c_str());

  // Optional: Datum unten klein
  // u8g2.setFont(u8g2_font_6x12_tr);
  // int dateX = (128 - u8g2.getStrWidth(datum)) / 2;
  // u8g2.drawStr(dateX, 62, datum);

  u8g2.sendBuffer();
  delay(1000);
}
