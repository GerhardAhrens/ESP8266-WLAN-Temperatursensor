/*
  WLAN-Temperatursensor mit ESP8266 und DS18B20
  ------------------------------------------------
  Hardware:
    ESP8266-Board mit ESP-12F
    DS18B20-Adapter:
      DAT  -> D2 / GPIO4
      VCC  -> 3V3
      GND  -> GND

  Der Adapter auf dem Foto hat einen Widerstand mit Aufdruck "472"
  (= 4,7 kOhm). Damit ist der Pull-up-Widerstand normalerweise bereits
  vorhanden.

  Versorgung:
    ESP8266 über USB-C mit 5 V versorgen.
    Sensor über den 3V3-Pin des ESP8266 versorgen.

  Bibliotheken (Arduino-Bibliotheksverwalter):
    - OneWire
    - DallasTemperature

  Im ESP8266-Boardpaket enthalten:
    - ESP8266WiFi
    - ESP8266WebServer

  Webseiten:
    http://esp8266-temp01/		(Standardtitel: HOME Temperaturmodul)
    http://esp8266-temp01/?title=Keller%20Temperaturmodul
    http://esp8266-temp01/?title=Garten%20Temperatur
    http://esp8266-temp01/?title=Keller&offset=3.0

  JSON-API Aufruf:
    http://esp8266-temp01/api/temperature
	  http://esp8266-temp01/api/status 
	
  Result:
  {"sensor_ok":true,"temperature":16.44,"unit":"C","time_synced":true,"date":"29.12.2026","time":"12:41"}
  {"sensor_ok":true,"temperature":16.38,"unit":"C","time_synced":true,"date":"29.12.2026","time":"12:42","wifi_connected":true,"wifi_status":"Verbunden","ssid":"AVM-HOME","ip":"192.168.178.65","rssi_dbm":-62}
*/

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <math.h>
#include <time.h>

// -----------------------------------------------------------------------------
// Konfiguration
// Die persönlichen Werte stehen in config.h und müssen dort nur einmal
// eingetragen werden. Die Datei sollte nicht in Git eingecheckt werden.
// -----------------------------------------------------------------------------

#include "config.h"

// Standardtitel, wenn in der URL kein gueltiger title-Parameter angegeben ist.
constexpr char DEFAULT_MODULE_TITLE[] = "HOME Temperaturmodul";
constexpr size_t MAX_TITLE_LENGTH = 80;

// Versionsnummer wird in config.h festgelegt.

// -----------------------------------------------------------------------------
// DS18B20
// D2 entspricht beim ESP8266 GPIO4.
// Die numerische GPIO-Angabe funktioniert auch bei generischer Boardauswahl.
// -----------------------------------------------------------------------------

constexpr uint8_t SENSOR_GPIO = 4;

OneWire oneWire(SENSOR_GPIO);
DallasTemperature sensors(&oneWire);

// -----------------------------------------------------------------------------
// Webserver und Zeitsteuerung
// -----------------------------------------------------------------------------

ESP8266WebServer server(80);

constexpr unsigned long MEASUREMENT_INTERVAL_MS = 5000;
constexpr unsigned long CONVERSION_TIME_MS      = 750;   // DS18B20 bei 12 Bit
constexpr unsigned long WIFI_RETRY_INTERVAL_MS  = 15000;
constexpr unsigned long CLOCK_PRINT_INTERVAL_MS = 60000;

// Deutschland: MEZ (UTC+1), MESZ (UTC+2), automatische Sommerzeit.
constexpr char TIME_ZONE_INFO[] = "CET-1CEST,M3.5.0,M10.5.0/3";
constexpr char NTP_SERVER_1[] = "pool.ntp.org";
constexpr char NTP_SERVER_2[] = "time.google.com";

float temperatureC = NAN;
bool sensorAvailable = false;
bool conversionPending = false;
bool ipPrinted = false;
bool timeConfigured = false;
bool clockWasPrinted = false;

// Zuletzt ueber die Webseiten-URL gesetzter Offset (nur Diagnoseanzeige).
float activeTemperatureOffset = 0.0f;

unsigned long conversionStartedAt = 0;
unsigned long lastMeasurementStartedAt = 0;
unsigned long lastWifiAttemptAt = 0;
unsigned long lastClockPrintAt = 0;

// -----------------------------------------------------------------------------
// Temperaturmessung
// -----------------------------------------------------------------------------

void startTemperatureConversion() {
  sensors.requestTemperatures();  // startet die Messung; blockiert nicht
  conversionStartedAt = millis();
  lastMeasurementStartedAt = conversionStartedAt;
  conversionPending = true;
}

void processTemperatureConversion() {
  if (!conversionPending) {
    return;
  }

  if (millis() - conversionStartedAt < CONVERSION_TIME_MS) {
    return;
  }

  conversionPending = false;

  const float value = sensors.getTempCByIndex(0);

  if (value == DEVICE_DISCONNECTED_C || value < -55.0f || value > 125.0f) {
    sensorAvailable = false;
    temperatureC = NAN;
    Serial.println(F("FEHLER: DS18B20 nicht erreichbar oder Messwert ungueltig."));
    return;
  }

  temperatureC = value;
  sensorAvailable = true;

  Serial.print(F("Temperatur: "));
  Serial.print(temperatureC, 2);
  Serial.println(F(" °C"));
}

// -----------------------------------------------------------------------------
// Datum und Uhrzeit (NTP)
// -----------------------------------------------------------------------------

bool getFormattedDateTime(char* dateBuffer, size_t dateSize,
                          char* timeBuffer, size_t timeSize) {
  const time_t now = time(nullptr);

  // Ein plausibles Datum liegt nach dem Jahr 2023.
  if (now < 1704067200) {
    return false;
  }

  struct tm localTimeInfo;
  if (localtime_r(&now, &localTimeInfo) == nullptr) {
    return false;
  }

  strftime(dateBuffer, dateSize, "%d.%m.%Y", &localTimeInfo);
  strftime(timeBuffer, timeSize, "%H:%M:%S", &localTimeInfo);
  return true;
}

void printClockIfDue() {
  char dateBuffer[11] = {};
  char timeBuffer[9] = {};

  if (!getFormattedDateTime(dateBuffer, sizeof(dateBuffer),
                            timeBuffer, sizeof(timeBuffer))) {
    return;
  }

  if (!clockWasPrinted ||
      millis() - lastClockPrintAt >= CLOCK_PRINT_INTERVAL_MS) {
    Serial.print(F("Datum: "));
    Serial.print(dateBuffer);
    Serial.print(F(" | Uhrzeit: "));
    Serial.println(timeBuffer);

    clockWasPrinted = true;
    lastClockPrintAt = millis();
  }
}

// -----------------------------------------------------------------------------
// WLAN
// -----------------------------------------------------------------------------

void startWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.hostname(HOSTNAME);

  Serial.print(F("Verbinde mit WLAN: "));
  Serial.println(WIFI_SSID);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  lastWifiAttemptAt = millis();
}

const char* getWiFiStatusText(wl_status_t status) {
  switch (status) {
    case WL_CONNECTED:       return "Verbunden";
    case WL_NO_SSID_AVAIL:   return "SSID nicht gefunden";
    case WL_CONNECT_FAILED:  return "Verbindung fehlgeschlagen (Passwort pruefen)";
    case WL_IDLE_STATUS:     return "WLAN im Leerlauf / Verbindung wird aufgebaut";
    case WL_DISCONNECTED:    return "Nicht verbunden";
    case WL_SCAN_COMPLETED:  return "WLAN-Suche abgeschlossen";
    case WL_CONNECTION_LOST: return "Verbindung verloren";
    default:                 return "Unbekannter WLAN-Status";
  }
}

void printWiFiDiagnostics() {
  const wl_status_t status = WiFi.status();

  Serial.println(F("System-Diagnose:"));
  Serial.print(F("  Version: "));
  Serial.println(VERSION);
  Serial.print(F("  Temperatur-Offset: "));
  Serial.print(activeTemperatureOffset, 2);
  Serial.println(F(" °C"));

  Serial.print(F("WLAN-Diagnose: "));
  Serial.println(getWiFiStatusText(status));

  if (status == WL_CONNECTED) {
    Serial.print(F("  SSID: "));
    Serial.println(WiFi.SSID());
    Serial.print(F("  IP-Adresse: http://"));
    Serial.println(WiFi.localIP());
    Serial.print(F("  Signalstaerke: "));
    Serial.print(WiFi.RSSI());
    Serial.println(F(" dBm"));
  }
}

void maintainWiFi() {
  const wl_status_t status = WiFi.status();

  if (status == WL_CONNECTED) {
    if (!ipPrinted) {
      Serial.println();
      Serial.println(F("WLAN verbunden."));
      printWiFiDiagnostics();
      Serial.print(F("Hostname (falls mDNS im Netz funktioniert): http://"));
      Serial.print(HOSTNAME);
      Serial.println(F(".local/"));
      ipPrinted = true;
    }

    if (!timeConfigured) {
      configTime(TIME_ZONE_INFO, NTP_SERVER_1, NTP_SERVER_2);
      timeConfigured = true;
      Serial.println(F("NTP-Zeitsynchronisierung gestartet."));
    }

    printClockIfDue();
    return;
  }

  // Bei Verbindungsverlust die erfolgreiche Ausgabe zuruecksetzen.
  if (ipPrinted) {
    Serial.println(F("WLAN-Verbindung wurde unterbrochen."));
    ipPrinted = false;
  }

  // Diagnose und neuer Verbindungsversuch in festem Intervall.
  if (millis() - lastWifiAttemptAt >= WIFI_RETRY_INTERVAL_MS) {
    Serial.println();
    Serial.println(F("WLAN nicht verbunden - Diagnose folgt."));
    printWiFiDiagnostics();
    Serial.print(F("Neuer Verbindungsversuch mit SSID: "));
    Serial.println(WIFI_SSID);

    WiFi.disconnect();
    delay(50);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    lastWifiAttemptAt = millis();
  }
}

// -----------------------------------------------------------------------------
// URL-Parameter: Temperatur-Offset
// -----------------------------------------------------------------------------

// Liest "offset" als Dezimalzahl. Fehlt der Parameter oder ist er ungueltig,
// wird 0.0 °C verwendet. Zur Sicherheit wird der Bereich auf +/-20 °C begrenzt.
float getTemperatureOffsetFromRequest() {
  if (!server.hasArg("offset")) {
    return 0.0f;
  }

  const String parameter = server.arg("offset");

  if (parameter.length() == 0) {
    return 0.0f;
  }

  char* end = nullptr;
  const float value = strtof(parameter.c_str(), &end);

  if (end == parameter.c_str() ||
      *end != '\0' ||
      !isfinite(value) ||
      value < -20.0f ||
      value > 20.0f) {
    return 0.0f;
  }

  return value;
}

float getCorrectedTemperature(float offset) {
  return sensorAvailable ? temperatureC + offset : NAN;
}

// -----------------------------------------------------------------------------
// HTTP-Endpunkte
// -----------------------------------------------------------------------------

String escapeHtml(const char* value) {
  String escaped;
  if (value == nullptr) return escaped;

  for (const char* p = value; *p != '\0'; ++p) {
    switch (*p) {
      case '&':  escaped += F("&amp;");  break;
      case '<':  escaped += F("&lt;");   break;
      case '>':  escaped += F("&gt;");   break;
      case '\"': escaped += F("&quot;"); break;
      case '\'': escaped += F("&#39;");  break;
      default:   escaped += *p;          break;
    }
  }
  return escaped;
}

void handleRoot() {
  // ESP8266WebServer dekodiert URL-kodierte Parameter automatisch.
  // Beispiele:
  // /?title=Keller%20Temperaturmodul
  // /?title=Keller&offset=2.5
  const float temperatureOffset = getTemperatureOffsetFromRequest();
  activeTemperatureOffset = temperatureOffset;

  Serial.print(F("Webseitenaufruf - Temperatur-Offset: "));
  Serial.print(activeTemperatureOffset, 2);
  Serial.println(F(" °C"));

  String requestedTitle = server.arg("title");
  requestedTitle.trim();

  if (requestedTitle.length() == 0) {
    requestedTitle = DEFAULT_MODULE_TITLE;
  } else if (requestedTitle.length() > MAX_TITLE_LENGTH) {
    requestedTitle.remove(MAX_TITLE_LENGTH);
  }

  String html;
  html.reserve(1800);

  html += F(
    "<!doctype html><html lang='de'><head>"
    "<meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width, initial-scale=1'>"
    "<meta name='color-scheme' content='light'>"
    "<title>WLAN-Temperatursensor</title>"
    "<style>"
    "body{font-family:Arial,sans-serif;background:#edf1f5;margin:0;padding:28px 12px;text-align:center;color:#222}"
    ".card{max-width:420px;margin:auto;background:#fff;border-radius:16px;padding:26px 18px;box-shadow:0 3px 16px #0002}"
    ".temp{font-size:clamp(42px,12vw,64px);font-weight:bold;color:#1685cc;margin:28px 0}"
    ".status{color:#555;font-size:15px}.datetime{margin-top:18px;color:#444;font-size:16px;line-height:1.7}"
    ".info{font-size:16px;color:#555;margin:8px 0 0}"
    "</style>"
    "<script>"
    "const temperatureOffset="
  );
  html += String(temperatureOffset, 2);
  html += F(
    ";"
    "async function updateTemperature(){"
    "try{const r=await fetch('/api/temperature?offset='+temperatureOffset,{cache:'no-store'});"
    "if(!r.ok)throw new Error('HTTP '+r.status);"
    "const d=await r.json();"
    "document.getElementById('temp').textContent=d.sensor_ok?d.temperature.toFixed(2)+' °C':'-- °C';"
    "document.getElementById('status').textContent=d.sensor_ok?'Sensor OK':'Sensor nicht erreichbar';"
    "document.getElementById('date').textContent=d.time_synced?d.date:'Warte auf Zeitsynchronisierung';"
    "document.getElementById('clock').textContent=d.time_synced?d.time:'--:--:--';"
    "}catch(e){document.getElementById('status').textContent='Verbindungsfehler';}}"
    "window.addEventListener('load',()=>{updateTemperature();setInterval(updateTemperature,5000);});"
    "</script></head><body><main class='card'>"
    "<h1>"
  );

  html += escapeHtml(requestedTitle.c_str());

  html += F(
    "</h1>"
    "<div class='temp' id='temp'>-- °C</div>"
    "<div class='status' id='status'>Initialisierung ...</div>"
    "<div class='datetime'>"
    "<div><strong id='date'>--.--.----</strong> &nbsp; <strong id='clock'>--:--:--</strong></div>"
    "</div>"
    "<p class='info'>DS18B20 · Aktualisierung alle 5 Sekunden</p>"
    "<p class='info'>Version: "
  );

  html += escapeHtml(VERSION);

  html += F(
    "</p>"
    "</main></body></html>"
  );

  server.send(200, "text/html; charset=utf-8", html);
}

void handleTemperatureApi() {
  const float temperatureOffset = getTemperatureOffsetFromRequest();
  const float correctedTemperature = getCorrectedTemperature(temperatureOffset);

  char dateBuffer[11] = {};
  char timeBuffer[9] = {};
  const bool timeSynced = getFormattedDateTime(
    dateBuffer, sizeof(dateBuffer), timeBuffer, sizeof(timeBuffer));

  String json;
  json.reserve(180);

  json += F("{\"sensor_ok\":");
  json += sensorAvailable ? F("true") : F("false");
  json += F(",\"temperature\":");

  if (sensorAvailable) {
    json += String(correctedTemperature, 2);
  } else {
    json += F("null");
  }

  json += F(",\"unit\":\"C\",\"time_synced\":");
  json += timeSynced ? F("true") : F("false");
  json += F(",\"date\":\"");
  if (timeSynced) json += dateBuffer;
  json += F("\",\"time\":\"");
  if (timeSynced) json += timeBuffer;
  json += F("\"}");

  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json; charset=utf-8", json);
}

String escapeJson(const String& value) {
  String escaped;
  escaped.reserve(value.length() + 8);

  for (size_t i = 0; i < value.length(); ++i) {
    const char c = value[i];
    switch (c) {
      case '\"': escaped += F("\\\""); break;
      case '\\': escaped += F("\\\\"); break;
      case '\b': escaped += F("\\b"); break;
      case '\f': escaped += F("\\f"); break;
      case '\n': escaped += F("\\n"); break;
      case '\r': escaped += F("\\r"); break;
      case '\t': escaped += F("\\t"); break;
      default:
        if (static_cast<uint8_t>(c) < 0x20) {
          escaped += F("?");
        } else {
          escaped += c;
        }
        break;
    }
  }
  return escaped;
}

void handleStatusApi() {
  const float temperatureOffset = getTemperatureOffsetFromRequest();
  const float correctedTemperature = getCorrectedTemperature(temperatureOffset);

  char dateBuffer[11] = {};
  char timeBuffer[9] = {};
  const bool timeSynced = getFormattedDateTime(
    dateBuffer, sizeof(dateBuffer), timeBuffer, sizeof(timeBuffer));

  const bool wifiConnected = (WiFi.status() == WL_CONNECTED);
  const String ssid = wifiConnected ? escapeJson(WiFi.SSID()) : String();
  const String ipAddress = wifiConnected ? WiFi.localIP().toString() : String();

  String json;
  json.reserve(320);

  json += F("{\"sensor_ok\":");
  json += sensorAvailable ? F("true") : F("false");
  json += F(",\"temperature\":");
  if (sensorAvailable) {
    json += String(correctedTemperature, 2);
  } else {
    json += F("null");
  }

  json += F(",\"unit\":\"C\",\"time_synced\":");
  json += timeSynced ? F("true") : F("false");
  json += F(",\"date\":\"");
  if (timeSynced) json += dateBuffer;
  json += F("\",\"time\":\"");
  if (timeSynced) json += timeBuffer;

  json += F("\",\"wifi_connected\":");
  json += wifiConnected ? F("true") : F("false");
  json += F(",\"wifi_status\":\"");
  json += getWiFiStatusText(WiFi.status());
  json += F("\",\"ssid\":\"");
  json += ssid;
  json += F("\",\"ip\":\"");
  json += ipAddress;
  json += F("\",\"rssi_dbm\":");
  if (wifiConnected) {
    json += String(WiFi.RSSI());
  } else {
    json += F("null");
  }
  json += F("}");

  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json; charset=utf-8", json);
}

void handleNotFound() {
  server.send(404, "text/plain; charset=utf-8",
              "Nicht gefunden. Aufruf: /, /api/temperature oder /api/status");
}

// -----------------------------------------------------------------------------
// Arduino-Setup
// -----------------------------------------------------------------------------

void setup() {
  Serial.begin(115200);
  delay(100);

  Serial.println();
  Serial.println(F("================================"));
  Serial.println(F(" ESP8266 WLAN-Temperaturmodul"));
  Serial.print(F(" Version: "));
  Serial.println(VERSION);
  Serial.println(F("================================"));

  sensors.begin();
  sensors.setResolution(12);
  sensors.setWaitForConversion(false);

  Serial.print(F("Gefundene DS18B20-Sensoren beim Start: "));
  Serial.println(sensors.getDeviceCount());

  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/temperature", HTTP_GET, handleTemperatureApi);
  server.on("/api/status", HTTP_GET, handleStatusApi);
  server.onNotFound(handleNotFound);
  server.begin();

  Serial.println(F("HTTP-Webserver gestartet (Port 80)."));

  startWiFi();
  startTemperatureConversion();
}

// -----------------------------------------------------------------------------
// Arduino-Hauptschleife
// -----------------------------------------------------------------------------

void loop() {
  server.handleClient();
  maintainWiFi();

  processTemperatureConversion();

  if (!conversionPending &&
      millis() - lastMeasurementStartedAt >= MEASUREMENT_INTERVAL_MS) {
    startTemperatureConversion();
  }

  yield();
}
