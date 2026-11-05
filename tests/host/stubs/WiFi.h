#pragma once
typedef enum { WIFI_MODE_NULL, WIFI_MODE_STA, WIFI_MODE_AP, WIFI_MODE_APSTA } wifi_mode_t;
struct WiFiT { wifi_mode_t m; bool conn=false; int rssi=-55; wifi_mode_t getMode(){return m;} bool isConnected(){return conn;} int8_t RSSI(){return rssi;} int ch=6, stations=0; uint8_t channel(){return ch;} uint8_t softAPgetStationNum(){return stations;} };
extern WiFiT WiFi;
