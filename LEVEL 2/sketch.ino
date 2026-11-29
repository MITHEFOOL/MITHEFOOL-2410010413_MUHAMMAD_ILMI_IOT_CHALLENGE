/*****************************************************************
 * LEVEL 2 (MENENGAH) - Sistem Kontrol Jarak Jauh IoT
 * ESP32 (Wokwi) <-> broker.emqx.io:1883 <-> Node-RED
 * NIM : 2410010413
 *
 * Fitur (Level 1 +):
 *  - Kecerahan LED diatur lewat PWM 0-255 (slider)
 *  - Alarm ke broker jika suhu > 35 C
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
const char* MQTT_SERVER = "broker.emqx.io";
const int   MQTT_PORT   = 1883;

// Topik uplink (ESP32 -> Node-RED)
const char* TOPIC_SUHU   = "iot/" NIM "/sensor/suhu";
const char* TOPIC_ALARM  = "iot/" NIM "/alarm/suhu";
const char* TOPIC_ST_LED = "iot/" NIM "/status/led";
const char* TOPIC_ST_PWM = "iot/" NIM "/status/pwm";
// Topik downlink (Node-RED -> ESP32)
const char* TOPIC_CMD_LED = "iot/" NIM "/aktuator/led";
const char* TOPIC_CMD_PWM = "iot/" NIM "/aktuator/pwm";

const float         BATAS_SUHU = 35.0;
const unsigned long INTERVAL   = 5000;

DHT dht(PIN_DHT, DHTTYPE);
WiFiClient espClient;
PubSubClient client(espClient);

bool ledOn  = false;   // saklar LED
int  ledPwm = 255;     // kecerahan 0-255
unsigned long lastPublish = 0;

// ---- PWM LED: kompatibel ESP32 Arduino core 3.x (terbaru) & 2.x ----
void ledPwmSetup() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(PIN_LED, 5000, 8);    // pin, 5 kHz, 8 bit (0-255)
#else
  ledcSetup(0, 5000, 8);
  ledcAttachPin(PIN_LED, 0);
#endif
}

void ledPwmWrite(int duty) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(PIN_LED, duty);
#else
  ledcWrite(0, duty);
#endif
}

// LED nyala jika saklar ON, terang sesuai nilai PWM; lalu kirim feedback
void terapkanLed() {
  int duty = ledOn ? ledPwm : 0;
  ledPwmWrite(duty);
  client.publish(TOPIC_ST_LED, ledOn ? "ON" : "OFF", true);
  client.publish(TOPIC_ST_PWM, String(ledPwm).c_str(), true);
  Serial.printf("[LED] %s | PWM=%d | duty=%d\n", ledOn ? "ON" : "OFF", ledPwm, duty);
}

void callback(char* topic, byte* payload, unsigned int length) {
  String pesan = "";
  for (unsigned int i = 0; i < length; i++) pesan += (char)payload[i];
  pesan.trim();
  pesan.toUpperCase();
  Serial.printf("[MQTT TERIMA] %s = %s\n", topic, pesan.c_str());

  if (strcmp(topic, TOPIC_CMD_LED) == 0) {
    if (pesan == "ON")       ledOn = true;
    else if (pesan == "OFF") ledOn = false;
    terapkanLed();
  }
  else if (strcmp(topic, TOPIC_CMD_PWM) == 0) {
    ledPwm = constrain(pesan.toInt(), 0, 255);
    terapkanLed();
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
      client.subscribe(TOPIC_CMD_PWM);
      terapkanLed();
    } else {
      Serial.printf(" gagal (rc=%d), coba lagi 2 detik\n", client.state());
      delay(2000);
    }
  }
}

void setup() {
  Serial.begin(115200);
  dht.begin();
  ledPwmSetup();
  ledPwmWrite(0);
  connectWiFi();
  client.setServer(MQTT_SERVER, MQTT_PORT);
  client.setCallback(callback);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();
  if (!client.connected()) reconnectMQTT();
  client.loop();

  unsigned long now = millis();
  if (now - lastPublish >= INTERVAL) {
    lastPublish = now;
    float t = dht.readTemperature();
    if (isnan(t)) {
      Serial.println("[DHT22] Gagal membaca sensor!");
      return;
    }
    client.publish(TOPIC_SUHU, String(t, 1).c_str());
    Serial.printf("[SUHU] %.1f C dipublish\n", t);

    // Alarm: BAHAYA jika suhu > 35 C, selain itu AMAN
    if (t > BATAS_SUHU) {
      client.publish(TOPIC_ALARM, "BAHAYA", true);
      Serial.println("[ALARM] BAHAYA: suhu > 35 C");
    } else {
      client.publish(TOPIC_ALARM, "AMAN", true);
    }
  }
}
