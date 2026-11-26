/**
 * ============================================================================
 * Project: Door Monitor Node - Dual Sensor (Limit + Reed Switch) with Heartbeat
 * Target Board: Wemos D1 Mini (ESP8266)
 * ============================================================================
 * 
 * Hardware Connections:
 * - Pin D6 (GPIO 12)       : Limit Switch NC terminal (COM to GND) [PRIORITY]
 * - Pin D5 (GPIO 14)       : Reed Switch terminal 1 (Other lead to GND)
 * - LED_BUILTIN (Pin D4/G2): Onboard Blue LED (Active-LOW heartbeat indicator)
 * 
 * Logic:
 * - Limit Switch (D6): Pressed (Closed) = HIGH | Released (Open) = LOW
 * - Reed Switch  (D5): Magnet Near (Closed) = LOW | Magnet Away (Open) = HIGH
 * - Heartbeat        : 50ms pulse every 5000ms
 * ============================================================================
 */

#include <ESP8266WiFi.h>
#include <WiFiClientSecure.h>

// ================= USER CONFIGURATION =================
const char* ssid     = "TP-LINK_91BB";
const char* password = "84676597";

const char* botToken = "8785748539:AAFNpVk93P8IAzwFZrR1ZfodrOyk6ORLaXU";
const char* chatID   = "8980018730";
// ======================================================

// Hardware Pin Definitions
const int LIMIT_PIN       = D6;          // GPIO 12 on Wemos D1 Mini (Primary/Priority)
const int REED_PIN        = D5;          // GPIO 14 on Wemos D1 Mini (Secondary)
const int HEARTBEAT_LED   = LED_BUILTIN; // GPIO 2 (D4), Active-LOW on ESP8266

// Combined System States
enum DoorSystemState {
  STATE_BOTH_CLOSED = 0,          // Limit: Closed (HIGH), Reed: Closed (LOW)
  STATE_BOTH_OPEN = 1,            // Limit: Open (LOW),   Reed: Open (HIGH)
  STATE_MISMATCH_LIMIT_OPEN = 2,  // Limit: Open (LOW),   Reed: Closed (LOW)  -> Priority: OPEN + Discrepancy
  STATE_MISMATCH_REED_OPEN = 3    // Limit: Closed (HIGH), Reed: Open (HIGH) -> Priority: CLOSED + Discrepancy
};

DoorSystemState lastStableState;
DoorSystemState lastRawState;

// Debounce & Settling Timers
unsigned long lastDebounceTime = 0;
const unsigned long DEBOUNCE_DELAY_MS = 250;   // Fast confirmation when both switches agree
const unsigned long MISMATCH_DELAY_MS = 2500;  // Longer grace window for mechanical travel skew

// Non-blocking Heartbeat Timers
unsigned long lastHeartbeatTime = 0;
const unsigned long HEARTBEAT_INTERVAL_MS = 5000; // Blink every 5 seconds
const unsigned long HEARTBEAT_PULSE_MS    = 50;   // 50ms quick flash
bool heartbeatLedState = false;

// Evaluate combined switch readings with Limit Switch priority
DoorSystemState evaluateDoorState() {
  bool limitOpen = (digitalRead(LIMIT_PIN) == LOW);  // NC opens to LOW when door opens
  bool reedOpen  = (digitalRead(REED_PIN)  == HIGH); // Reed opens to HIGH when magnet moves away

  if (!limitOpen && !reedOpen) {
    return STATE_BOTH_CLOSED;
  } else if (limitOpen && reedOpen) {
    return STATE_BOTH_OPEN;
  } else if (limitOpen && !reedOpen) {
    return STATE_MISMATCH_LIMIT_OPEN;
  } else {
    return STATE_MISMATCH_REED_OPEN;
  }
}

// Wi-Fi Connection Manager
void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  Serial.printf("\nConnecting to Wi-Fi: %s", ssid);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 30) {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWi-Fi Connected!");
    Serial.print("IP Address: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.printf("\nWi-Fi Connection Failed! Status: %d\n", WiFi.status());
  }
}

// Direct Telegram Message Dispatcher
bool sendTelegramAlert(const String& message) {
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
    if (WiFi.status() != WL_CONNECTED) return false;
  }

  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(8000);

  if (!client.connect("api.telegram.org", 443)) {
    Serial.println("Telegram connection failed!");
    return false;
  }

  // URL-encode special characters
  String encodedMsg = "";
  for (size_t i = 0; i < message.length(); i++) {
    char c = message.charAt(i);
    if (isalnum(c)) {
      encodedMsg += c;
    } else if (c == ' ') {
      encodedMsg += "%20";
    } else {
      char hex[4];
      sprintf(hex, "%%%02X", (uint8_t)c);
      encodedMsg += hex;
    }
  }

  String url = "/bot" + String(botToken) + "/sendMessage?chat_id=" + String(chatID) + "&text=" + encodedMsg;
  client.print(String("GET ") + url + " HTTP/1.1\r\n" +
               "Host: api.telegram.org\r\n" +
               "Connection: close\r\n\r\n");

  unsigned long timeout = millis();
  while (client.connected() || client.available()) {
    if (client.available()) {
      client.readStringUntil('\n');
    }
    if (millis() - timeout > 4000) break;
  }
  client.stop();
  Serial.println("Alert dispatched to Telegram.");
  return true;
}

// Non-blocking LED Heartbeat Handler
void handleHeartbeat() {
  unsigned long currentMillis = millis();

  if (!heartbeatLedState) {
    // Check if 5 seconds elapsed to turn the pulse ON
    if (currentMillis - lastHeartbeatTime >= HEARTBEAT_INTERVAL_MS) {
      lastHeartbeatTime = currentMillis;
      heartbeatLedState = true;
      digitalWrite(HEARTBEAT_LED, LOW); // Active-LOW: turn ON
    }
  } else {
    // Check if the short flash duration (50ms) has completed
    if (currentMillis - lastHeartbeatTime >= HEARTBEAT_PULSE_MS) {
      heartbeatLedState = false;
      digitalWrite(HEARTBEAT_LED, HIGH); // Active-LOW: turn OFF
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== Door Monitor Node Starting ===");

  // Pin Configurations
  pinMode(LIMIT_PIN, INPUT_PULLUP);
  pinMode(REED_PIN, INPUT_PULLUP);
  pinMode(HEARTBEAT_LED, OUTPUT);
  digitalWrite(HEARTBEAT_LED, HIGH); // Start with onboard LED OFF

  connectWiFi();

  // Read initial physical position
  lastStableState = evaluateDoorState();
  lastRawState    = lastStableState;

  // Send boot notification
  sendTelegramAlert("Door Monitor Hub Online & Armed!");
  Serial.println("System Armed. Monitoring Limit (D6) & Reed (D5) switches...\n");
}

void loop() {
  // Service the 5-second LED flash without blocking execution
  handleHeartbeat();

  DoorSystemState currentReading = evaluateDoorState();

  // Reset timer whenever raw combined state changes
  if (currentReading != lastRawState) {
    lastRawState = currentReading;
    lastDebounceTime = millis();
  }

  // Use longer grace period if switches disagree; fast debounce if they agree
  bool isMismatch = (currentReading == STATE_MISMATCH_LIMIT_OPEN || currentReading == STATE_MISMATCH_REED_OPEN);
  unsigned long requiredStableTime = isMismatch ? MISMATCH_DELAY_MS : DEBOUNCE_DELAY_MS;

  // Trigger action once state remains stable past the required window
  if ((millis() - lastDebounceTime) > requiredStableTime && currentReading != lastStableState) {
    lastStableState = currentReading;

    switch (currentReading) {
      case STATE_BOTH_OPEN:
        Serial.println("Door Opened Event Detected (Both Switches Confirmed)!");
        sendTelegramAlert("🚨 Alert: Door has been opened!");
        break;

      case STATE_BOTH_CLOSED:
        Serial.println("Door Closed Event Detected (Both Switches Confirmed).");
        sendTelegramAlert("Door has been closed now.");
        break;

      case STATE_MISMATCH_LIMIT_OPEN:
        Serial.println("Discrepancy: Limit Switch OPEN, Reed Switch CLOSED!");
        sendTelegramAlert("🚨 Alert: Door has been opened! (Sensor Mismatch: Limit switch triggered OPEN, but Reed switch still reads CLOSED - check magnet/reed sensor)");
        break;

      case STATE_MISMATCH_REED_OPEN:
        Serial.println("Discrepancy: Limit Switch CLOSED, Reed Switch OPEN!");
        sendTelegramAlert("⚠️ Sensor Discrepancy: Door is CLOSED (Limit switch active), but Reed switch reads OPEN - check magnet alignment or reed wiring.");
        break;
    }
  }
}