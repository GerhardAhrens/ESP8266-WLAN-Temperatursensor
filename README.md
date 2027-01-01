# ESP8266 Temparatur Modul

![License](https://img.shields.io/badge/License-MIT-blue.svg)
![Arduino IDE](https://img.shields.io/badge/Arduino%20IDE-2.0.3-white.svg)
![Version](https://img.shields.io/badge/Version-1.0.2026.0-yellow.svg)

# Projekt
Dieses Demo dient zum ersten bekannt machen mit der Familie der ESP32 Controller. Durch die erstellen Firmware ist es möglich die Daten des Temperatur Sensor über eine Web-URL abzufragen.

## Bilder zum Aufbau zum ESP8266 und DS18B20

<img src="Controler_Aufbau_A.jpg" style="width:500px;"/>
<img src="Controler_Aufbau_B.jpg" style="width:500px;"/>
<img src="Controler_Aufbau_C.jpg" style="width:500px;"/>

## Daten über die Webseite abrufen
### Aufruf URL
  Webseiten:
    http://esp8266-temp01/		(Standardtitel: HOME Temperaturmodul)
    http://esp8266-temp01/?title=Keller%20Temperaturmodul
    http://esp8266-temp01/?title=Garten%20Temperatur
    http://esp8266-temp01/?title=Keller&offset=3.0

### Ergebnis der Webseite
<img src="WebSite.png" style="width:500px;"/>

### Erstellen und Anzeigen von JSON Inhalt
  JSON-API Aufruf:
    http://esp8266-temp01/api/temperature
	  http://esp8266-temp01/api/status 
	
  Result:
  {"sensor_ok":true,"temperature":16.44,"unit":"C","time_synced":true,"date":"29.12.2026","time":"12:41"}
  {"sensor_ok":true,"temperature":16.38,"unit":"C","time_synced":true,"date":"29.12.2026","time":"12:42","wifi_connected":true,"wifi_status":"Verbunden","ssid":"AVM-HOME","ip":"192.168.178.65","rssi_dbm":-62}
