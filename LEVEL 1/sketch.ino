/*****************************************************************
 * LEVEL 1 (DASAR) - Sistem Kontrol Jarak Jauh IoT
 * ESP32 (Wokwi) <-> broker.emqx.io:1883 <-> Node-RED
 * NIM : 2410010413
 *
 * Fitur:
 *  - Baca DHT22 tiap 5 detik -> publish suhu
 *  - LED GPIO 2 dikontrol ON/OFF dari dashboard
 *  - ESP32 mengirim feedback status LED
 *****************************************************************/

#include <WiFi.h>
#include <PubSubClient.h>
#include "DHT.h"

#define NIM "2410010413"

#define PIN_DHT 15
#define PIN_LED  2
#define DHTTYPE DHT22

const char* WIFI_SSID   = "Wokwi-GUEST";
const char* WIFI_PASS   = "";
const char* MQTT_SERVER = "broker.emqx.io";   // broker wajib EMQX
const int   MQTT_PORT   = 1883;               // tanpa TLS

// Topik
const char* TOPIC_SUHU    = "iot/" NIM "/sensor/suhu";   // ESP32 -> Node-RED
const char* TOPIC_ST_LED  = "iot/" NIM "/status/led";    // ESP32 -> Node-RED (feedback)
const char* TOPIC_CMD_LED = "iot/" NIM "/aktuator/led";  // Node-RED -> ESP32

const unsigned long INTERVAL = 5000;   // 5 detik

DHT dht(PIN_DHT, DHTTYPE);
WiFiClient espClient;
PubSubClient client(espClient);

bool ledOn = false;
unsigned long lastPublish = 0;

// Kirim status LED ke broker (retain agar dashboard langsung dapat nilai terakhir)
void publishStatusLed() {
  client.publish(TOPIC_ST_LED, ledOn ? "ON" : "OFF", true);
}

// Dipanggil otomatis saat ada pesan masuk dari topik yang di-subscribe
void callback(char* topic, byte* payload, unsigned int length) {
  String pesan = "";
  for (unsigned int i = 0; i < length; i++) pesan += (char)payload[i];
  pesan.trim();
  pesan.toUpperCase();
  Serial.printf("[MQTT TERIMA] %s = %s\n", topic, pesan.c_str());

  if (strcmp(topic, TOPIC_CMD_LED) == 0) {
    if (pesan == "ON")       ledOn = true;
    else if (pesan == "OFF") ledOn = false;
    digitalWrite(PIN_LED, ledOn ? HIGH : LOW);   // nyalakan / matikan LED
    publishStatusLed();                          // feedback ke Node-RED
    Serial.printf("[LED] %s\n", ledOn ? "ON" : "OFF");
  }
}

void connectWiFi() {
  Serial.print("Menghubungkan WiFi");
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  while (WiFi.status() != WL_CONNECTED) {
    delay(300);
    Serial.print(".");
  }
  Serial.println("\nWiFi terhubung!");
}

void reconnectMQTT() {
  while (!client.connected()) {
    Serial.print("Menghubungkan ke broker MQTT...");
    String clientId = String("esp32-") + NIM + "-" + String(random(0xffff), HEX);
    if (client.connect(clientId.c_str())) {
      Serial.println(" berhasil!");
      client.subscribe(TOPIC_CMD_LED);
      publishStatusLed();
    } else {
      Serial.printf(" gagal (rc=%d), coba lagi 2 detik\n", client.state());
      delay(2000);
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  dht.begin();
  connectWiFi();
  client.setServer(MQTT_SERVER, MQTT_PORT);
  client.setCallback(callback);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();
  if (!client.connected()) reconnectMQTT();
  client.loop();   // cek pesan masuk

  unsigned long now = millis();
  if (now - lastPublish >= INTERVAL) {
    lastPublish = now;
    float t = dht.readTemperature();
    if (isnan(t)) {
      Serial.println("[DHT22] Gagal membaca sensor!");
    } else {
      client.publish(TOPIC_SUHU, String(t, 1).c_str());
      Serial.printf("[SUHU] %.1f C dipublish\n", t);
    }
  }
}
