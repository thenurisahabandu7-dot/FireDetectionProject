#include <DHT.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <UniversalTelegramBot.h>
#include <Firebase_ESP_Client.h>

#include "addons/TokenHelper.h"
#include "addons/RTDBHelper.h"

// -------- WIFI --------
const char* ssid = "ESP_32";
const char* password = "12345678";

// -------- TELEGRAM --------
#define BOT_TOKEN "YOUR_BOT_TOKEN"
#define CHAT_ID "YOUR_CHAT_ID"

WiFiClientSecure client;
UniversalTelegramBot bot(BOT_TOKEN, client);

// -------- FIREBASE --------
#define API_KEY "YOUR_API_KEY"
#define DATABASE_URL "https://your-project-id-default-rtdb.asia-southeast1.firebasedatabase.app/"

FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;

// -------- LCD --------
LiquidCrystal_I2C lcd(0x27, 16, 2);

// -------- DHT --------
#define DHTPIN 4
#define DHTTYPE DHT22
DHT dht(DHTPIN, DHTTYPE);

// -------- PINS --------
#define FLAME_PIN 5
#define GAS_PIN 34
#define RELAY_PIN 25
#define BUZZER_PIN 18
#define LED_RED 19
#define LED_YELLOW 23
#define LED_GREEN 2

#define GAS_MAX_ADC 3103
#define FIRE_ACTIVE LOW

// -------- STATES --------
bool manualPump = false;
bool pumpState = false;

bool fireSent = false;
bool gasSent = false;

// -------- TIMERS --------
unsigned long lastFirebase = 0;
unsigned long lastEventPush = 0;

// -------- STATE TRACK --------
String lastStateStr = "SAFE";

// -------- TELEGRAM --------
void handleTelegram() {
  int numNewMessages = bot.getUpdates(bot.last_message_received + 1);

  while (numNewMessages) {
    for (int i = 0; i < numNewMessages; i++) {

      String text = bot.messages[i].text;

      if (text == "/start") {
        bot.sendMessage(CHAT_ID,
          "🔥 Fire System\n\n/status\n/pump_on\n/pump_off", "");
      }

      if (text == "/status") {
        float t = dht.readTemperature();
        int gas = map(analogRead(GAS_PIN), 0, GAS_MAX_ADC, 0, 100);

        String msg = "Temp: " + String(t) +
                     "\nGas: " + String(gas) +
                     "\nPump: " + String(pumpState ? "ON" : "OFF");

        bot.sendMessage(CHAT_ID, msg, "");
      }

      if (text == "/pump_on") {
        manualPump = true;
        pumpState = true;
        bot.sendMessage(CHAT_ID, "Pump ON", "");
      }

      if (text == "/pump_off") {
        manualPump = false;
        pumpState = false;
        bot.sendMessage(CHAT_ID, "Pump OFF", "");
      }
    }

    numNewMessages = bot.getUpdates(bot.last_message_received + 1);
  }
}

// -------- STATE STRING --------
String getStateString(bool fire, int gas) {
  if (fire) return "FIRE";
  if (gas >= 30) return "GAS";
  return "SAFE";
}

// -------- EVENT LOGGER (FIXED) --------
void logEvent(String stateStr, float temp, int gas, bool pump) {

  // avoid spam
  if (stateStr == lastStateStr && millis() - lastEventPush < 30000) return;

  // only log if Firebase ready
  if (!Firebase.ready()) return;

  lastStateStr = stateStr;
  lastEventPush = millis();

  FirebaseJson json;
  json.set("state", stateStr);
  json.set("temp", temp);
  json.set("gas", gas);
  json.set("pump", pump);
  json.set("time", millis());

  if (!Firebase.RTDB.pushJSON(&fbdo, "/logs", &json)) {
    Serial.println("❌ Event push failed:");
    Serial.println(fbdo.errorReason());
  } else {
    Serial.println("✅ Event logged");
  }
}

void setup() {
  Serial.begin(115200);
  dht.begin();

  lcd.init();
  lcd.backlight();

  WiFi.begin(ssid, password);
  client.setInsecure();

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
  }

  // Firebase init
  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;
  config.token_status_callback = tokenStatusCallback;

  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);
  Firebase.signUp(&config, &auth, "", "");

  pinMode(FLAME_PIN, INPUT);
  pinMode(GAS_PIN, INPUT);
  pinMode(RELAY_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);

  pinMode(LED_RED, OUTPUT);
  pinMode(LED_YELLOW, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);

  digitalWrite(RELAY_PIN, HIGH);
  digitalWrite(LED_GREEN, HIGH);

  bot.sendMessage(CHAT_ID, "System Online", "");
}

void loop() {

  handleTelegram();

  bool fireDetected = (digitalRead(FLAME_PIN) == FIRE_ACTIVE);

  int gasRaw = analogRead(GAS_PIN);
  int gasPercent = map(gasRaw, 0, GAS_MAX_ADC, 0, 100);
  gasPercent = constrain(gasPercent, 0, 100);

  float temperature = dht.readTemperature();
  if (isnan(temperature)) temperature = 0;

  // pump control
  if (!manualPump) {
    if (fireDetected || temperature > 50) pumpState = true;
    else pumpState = false;
  }

  digitalWrite(RELAY_PIN, pumpState ? LOW : HIGH);

  // FIRE
  if (fireDetected || temperature > 50) {

    digitalWrite(BUZZER_PIN, HIGH);
    digitalWrite(LED_RED, HIGH);
    digitalWrite(LED_YELLOW, LOW);
    digitalWrite(LED_GREEN, LOW);

    if (!fireSent) {
      bot.sendMessage(CHAT_ID, "FIRE DETECTED", "");
      fireSent = true;
      gasSent = false;
    }

    lcd.setCursor(0, 0);
    lcd.print("FIRE ALERT     ");
  }

  // GAS
  else if (gasPercent >= 30) {

    digitalWrite(LED_RED, LOW);
    digitalWrite(LED_YELLOW, HIGH);
    digitalWrite(LED_GREEN, LOW);

    static unsigned long lastBeep = 0;
    if (millis() - lastBeep > 300) {
      digitalWrite(BUZZER_PIN, !digitalRead(BUZZER_PIN));
      lastBeep = millis();
    }

    if (!gasSent) {
      bot.sendMessage(CHAT_ID, "GAS DETECTED", "");
      gasSent = true;
      fireSent = false;
    }

    lcd.setCursor(0, 0);
    lcd.print("GAS ALERT      ");
  }

  // SAFE
  else {

    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(LED_RED, LOW);
    digitalWrite(LED_YELLOW, LOW);
    digitalWrite(LED_GREEN, HIGH);

    fireSent = false;
    gasSent = false;

    lcd.setCursor(0, 0);
    lcd.print("SAFE           ");
  }

  lcd.setCursor(0, 1);
  lcd.print("T:");
  lcd.print(temperature);
  lcd.print(" G:");
  lcd.print(gasPercent);
  lcd.print("   ");

  // -------- LIVE --------
  if (Firebase.ready() && millis() - lastFirebase > 10000) {
    lastFirebase = millis();

    Firebase.RTDB.setFloat(&fbdo, "/live/temp", temperature);
    Firebase.RTDB.setInt(&fbdo, "/live/gas", gasPercent);
    Firebase.RTDB.setBool(&fbdo, "/live/fire", fireDetected);
    Firebase.RTDB.setBool(&fbdo, "/live/pump", pumpState);
  }

  // -------- EVENTS --------
  String stateStr = getStateString(fireDetected, gasPercent);
  logEvent(stateStr, temperature, gasPercent, pumpState);
}