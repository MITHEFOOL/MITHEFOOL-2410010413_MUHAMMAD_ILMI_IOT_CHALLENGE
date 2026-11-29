/*****************************************************************
 * SISTEM KONTROL JARAK JAUH IoT  (Level 1 + 2 + 3 terintegrasi)
 * ESP32 (Wokwi) <-> broker.emqx.io:1883 <-> Node-RED Dashboard
 * NIM : 2410010413
 *
 * Fitur:
 *  - Baca DHT22 tiap 5 detik -> publish suhu
 *  - LED GPIO 2   : ON/OFF + kecerahan PWM (0-255)
 *  - Buzzer GPIO 4: ON/OFF
 *  - Servo GPIO 13: sudut 0-180
 *  - Alarm suhu > 35 C
 *  - Mode AUTO / MANUAL
 *  - Feedback status semua aktuator ke broker
 *****************************************************************/

#include <WiFi.h>
#include <PubSubClient.h>
#include "DHT.h"
#include <ESP32Servo.h>

// ===================== 1. KONFIGURASI =====================
#define NIM "2410010413"          // <-- NIM dipakai di semua topik

// Pin
#define PIN_DHT     15
#define PIN_LED      2
#define PIN_BUZZER   4
#define PIN_SERVO   13
#define DHTTYPE   DHT22

// WiFi bawaan Wokwi (tanpa password)
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";

// Broker publik EMQX (port 1883, TANPA TLS)
const char* MQTT_SERVER = "broker.emqx.io";
const int   MQTT_PORT   = 1883;

// ----- Topik UPLINK (ESP32 -> Node-RED) -----
const char* TOPIC_SUHU       = "iot/" NIM "/sensor/suhu";
const char* TOPIC_ALARM      = "iot/" NIM "/alarm/suhu";
const char* TOPIC_ST_LED     = "iot/" NIM "/status/led";
const char* TOPIC_ST_PWM     = "iot/" NIM "/status/pwm";
const char* TOPIC_ST_MODE    = "iot/" NIM "/status/mode";
const char* TOPIC_ST_BUZZER  = "iot/" NIM "/status/buzzer";
const char* TOPIC_ST_SERVO   = "iot/" NIM "/status/servo";

// ----- Topik DOWNLINK (Node-RED -> ESP32) -----
const char* TOPIC_CMD_LED    = "iot/" NIM "/aktuator/led";
const char* TOPIC_CMD_PWM    = "iot/" NIM "/aktuator/pwm";
const char* TOPIC_CMD_MODE   = "iot/" NIM "/mode";
const char* TOPIC_CMD_BUZZER = "iot/" NIM "/aktuator/buzzer";
const char* TOPIC_CMD_SERVO  = "iot/" NIM "/aktuator/servo";

const float         BATAS_SUHU = 35.0;   // batas alarm (derajat C)
const unsigned long INTERVAL   = 5000;   // kirim suhu tiap 5 detik

// ===================== 2. OBJEK & VARIABEL =====================
DHT dht(PIN_DHT, DHTTYPE);
WiFiClient espClient;
PubSubClient client(espClient);
Servo servoVent;

// Keadaan sistem saat ini
bool  ledOn      = false;   // saklar LED
int   ledPwm     = 255;     // kecerahan LED (0-255)
bool  modeAuto   = false;   // false = MANUAL, true = AUTO
bool  buzzerOn   = false;
int   servoAngle = 0;
float suhuTerakhir = NAN;   // suhu terakhir yang berhasil dibaca

unsigned long lastPublish = 0;

// Untuk membunyikan buzzer (Wokwi butuh sinyal bolak-balik agar bunyi)
unsigned long lastBuzzToggle = 0;
bool buzzLevel = false;

// ===================== 3. FUNGSI BANTU PWM LED =====================
// Kompatibel ESP32 Arduino core 3.x (terbaru) maupun 2.x (lama)
void ledPwmSetup() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(PIN_LED, 5000, 8);      // pin, frekuensi 5 kHz, resolusi 8 bit (0-255)
#else
  ledcSetup(0, 5000, 8);             // channel 0, 5 kHz, 8 bit
  ledcAttachPin(PIN_LED, 0);
#endif
}

void ledPwmWrite(int duty) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(PIN_LED, duty);          // core 3.x: tulis berdasarkan nomor PIN
#else
  ledcWrite(0, duty);                // core 2.x: tulis berdasarkan nomor CHANNEL
#endif
}

// ===================== 4. FUNGSI PUBLISH STATUS =====================
// Status dikirim dengan retain=true supaya Node-RED langsung dapat
// nilai terakhir saat dashboard dibuka / di-deploy ulang.
void pub(const char* topic, String isi) {
  client.publish(topic, isi.c_str(), true);
}

// ===================== 5. FUNGSI AKTUATOR =====================
// --- LED: nyala jika saklar ON, kecerahan sesuai nilai PWM ---
void terapkanLed() {
  int duty = ledOn ? ledPwm : 0;
  ledPwmWrite(duty);
  pub(TOPIC_ST_LED, ledOn ? "ON" : "OFF");   // feedback status LED
  pub(TOPIC_ST_PWM, String(ledPwm));         // feedback nilai PWM
  Serial.printf("[LED] %s | PWM=%d | duty=%d\n", ledOn ? "ON" : "OFF", ledPwm, duty);
}

// --- Buzzer ---
void setBuzzer(bool on) {
  buzzerOn = on;
  if (!on) digitalWrite(PIN_BUZZER, LOW);
  pub(TOPIC_ST_BUZZER, on ? "ON" : "OFF");
  Serial.printf("[BUZZER] %s\n", on ? "ON" : "OFF");
}

// --- Servo ---
void setServo(int sudut) {
  servoAngle = constrain(sudut, 0, 180);
  servoVent.write(servoAngle);
  pub(TOPIC_ST_SERVO, String(servoAngle));
  Serial.printf("[SERVO] sudut=%d\n", servoAngle);
}

// --- Mode ---
void publishMode() {
  pub(TOPIC_ST_MODE, modeAuto ? "AUTO" : "MANUAL");
}

// --- Logika MODE AUTO: suhu > 35 -> buzzer ON + servo 90; selain itu mati + servo 0 ---
void kontrolOtomatis() {
  if (isnan(suhuTerakhir)) return;           // belum ada data suhu
  bool panas = suhuTerakhir > BATAS_SUHU;
  setBuzzer(panas);
  setServo(panas ? 90 : 0);
}

// Kirim ulang semua status (dipakai setelah connect ke broker)
void publishSemuaStatus() {
  terapkanLed();
  publishMode();
  pub(TOPIC_ST_BUZZER, buzzerOn ? "ON" : "OFF");
  pub(TOPIC_ST_SERVO, String(servoAngle));
}

// ===================== 6. CALLBACK: PERINTAH MASUK DARI NODE-RED =====================
void callback(char* topic, byte* payload, unsigned int length) {
  // Ubah payload (byte) menjadi String
  String pesan = "";
  for (unsigned int i = 0; i < length; i++) pesan += (char)payload[i];
  pesan.trim();
  pesan.toUpperCase();
  Serial.printf("[MQTT TERIMA] %s = %s\n", topic, pesan.c_str());

  // ---- Perintah LED ON/OFF ----
  if (strcmp(topic, TOPIC_CMD_LED) == 0) {
    if (pesan == "ON")       ledOn = true;
    else if (pesan == "OFF") ledOn = false;
    terapkanLed();
  }
  // ---- Perintah kecerahan PWM ----
  else if (strcmp(topic, TOPIC_CMD_PWM) == 0) {
    ledPwm = constrain(pesan.toInt(), 0, 255);
    terapkanLed();
  }
  // ---- Perintah ganti MODE ----
  else if (strcmp(topic, TOPIC_CMD_MODE) == 0) {
    if (pesan == "AUTO") {
      modeAuto = true;
      kontrolOtomatis();      // langsung sesuaikan dengan suhu terakhir
    } else if (pesan == "MANUAL") {
      modeAuto = false;       // aktuator tetap di posisi terakhir
    }
    publishMode();
    Serial.printf("[MODE] %s\n", modeAuto ? "AUTO" : "MANUAL");
  }
  // ---- Perintah BUZZER (hanya jika MANUAL) ----
  else if (strcmp(topic, TOPIC_CMD_BUZZER) == 0) {
    if (modeAuto) {
      Serial.println("[BUZZER] Diabaikan: mode AUTO aktif");
      pub(TOPIC_ST_BUZZER, buzzerOn ? "ON" : "OFF");   // koreksi tampilan dashboard
    } else {
      setBuzzer(pesan == "ON");
    }
  }
  // ---- Perintah SERVO (hanya jika MANUAL) ----
  else if (strcmp(topic, TOPIC_CMD_SERVO) == 0) {
    if (modeAuto) {
      Serial.println("[SERVO] Diabaikan: mode AUTO aktif");
      pub(TOPIC_ST_SERVO, String(servoAngle));
    } else {
      setServo(pesan.toInt());
    }
  }
}

// ===================== 7. KONEKSI WIFI & MQTT =====================
void connectWiFi() {
  Serial.print("Menghubungkan WiFi");
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);       // channel 6 = standar Wokwi-GUEST
  while (WiFi.status() != WL_CONNECTED) {
    delay(300);
    Serial.print(".");
  }
  Serial.println("\nWiFi terhubung!");
}

void reconnectMQTT() {
  while (!client.connected()) {
    Serial.print("Menghubungkan ke broker MQTT...");
    // Client ID acak agar tidak bentrok dengan mahasiswa lain
    String clientId = String("esp32-") + NIM + "-" + String(random(0xffff), HEX);
    if (client.connect(clientId.c_str())) {
      Serial.println(" berhasil!");
      // Subscribe semua topik perintah
      client.subscribe(TOPIC_CMD_LED);
      client.subscribe(TOPIC_CMD_PWM);
      client.subscribe(TOPIC_CMD_MODE);
      client.subscribe(TOPIC_CMD_BUZZER);
      client.subscribe(TOPIC_CMD_SERVO);
      publishSemuaStatus();
    } else {
      Serial.printf(" gagal (rc=%d), coba lagi 2 detik\n", client.state());
      delay(2000);
    }
  }
}

// ===================== 8. BACA SUHU & KIRIM =====================
void bacaDanKirimSuhu() {
  float t = dht.readTemperature();
  if (isnan(t)) {
    Serial.println("[DHT22] Gagal membaca sensor!");
    return;
  }
  suhuTerakhir = t;

  // Uplink: nilai suhu (angka)
  client.publish(TOPIC_SUHU, String(t, 1).c_str());
  Serial.printf("[SUHU] %.1f C dipublish\n", t);

  // Uplink: status alarm
  if (t > BATAS_SUHU) {
    pub(TOPIC_ALARM, "BAHAYA");
    Serial.println("[ALARM] BAHAYA: suhu > 35 C");
  } else {
    pub(TOPIC_ALARM, "AMAN");
  }

  // Mode AUTO: aktuator mengikuti suhu
  if (modeAuto) kontrolOtomatis();
}

// ===================== 9. BUZZER (BUNYI) =====================
// Menghasilkan gelombang kotak ~1 kHz tanpa delay agar MQTT tetap jalan
void handleBuzzer() {
  if (!buzzerOn) return;
  unsigned long now = micros();
  if (now - lastBuzzToggle >= 500) {
    lastBuzzToggle = now;
    buzzLevel = !buzzLevel;
    digitalWrite(PIN_BUZZER, buzzLevel);
  }
}

// ===================== 10. SETUP & LOOP =====================
void setup() {
  Serial.begin(115200);
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);

  dht.begin();

  // Servo dipasang DULU agar timer-nya tidak bentrok dengan PWM LED
  ESP32PWM::allocateTimer(0);
  ESP32PWM::allocateTimer(1);
  servoVent.setPeriodHertz(50);              // servo standar 50 Hz
  servoVent.attach(PIN_SERVO, 500, 2400);
  servoVent.write(0);

  ledPwmSetup();
  ledPwmWrite(0);

  connectWiFi();
  client.setServer(MQTT_SERVER, MQTT_PORT);
  client.setCallback(callback);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();
  if (!client.connected()) reconnectMQTT();
  client.loop();                             // wajib dipanggil terus: cek pesan masuk

  unsigned long now = millis();
  if (now - lastPublish >= INTERVAL) {       // timer 5 detik tanpa delay()
    lastPublish = now;
    bacaDanKirimSuhu();
  }

  handleBuzzer();
}
