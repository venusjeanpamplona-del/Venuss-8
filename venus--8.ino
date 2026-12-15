
#define ENABLE_USER_AUTH
#define ENABLE_DATABASE

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <FirebaseClient.h>
#include <DHT.h>
#include <LittleFS.h>
#include <WebServer.h>
#include <Preferences.h>
#include <time.h>
#include <esp_sntp.h>

#define ENABLE_SMTP
#define ENABLE_DEBUG
#include <ReadyMail.h>

#include "secrets.h"

// ============================================================
// FIREBASE / EMAIL / WIFI SETTINGS
// ============================================================

#define DATABASE_URL "https://venusjean-253b5-default-rtdb.europe-west1.firebasedatabase.app"

const char* AP_SSID = "venus esp";
const char* SMTP_HOST = "smtp.gmail.com";
const uint16_t SMTP_PORT = 465;

// ============================================================
// HARDWARE PINS
// ============================================================

#define DHT_PIN 4
#define DHT_TYPE DHT11
#define PIR_PIN 27
#define LED1_PIN 25
#define LED2_PIN 26

#define LED_ON HIGH
#define LED_OFF LOW
#define PIR_ACTIVE HIGH

// ============================================================
// TIMING
// ============================================================

const unsigned long SAMPLE_INTERVAL_MS = 10000;
const unsigned long CONTROL_SYNC_INTERVAL_MS = 1000;
const unsigned long EMAIL_SETTINGS_SYNC_MS = 10000;
const uint32_t NTP_SYNC_INTERVAL_MS = 15000;

const long GMT_OFFSET_SEC = 8L * 60L * 60L;
const int DAYLIGHT_OFFSET_SEC = 0;

// ============================================================
// OBJECTS
// ============================================================

DHT dht(DHT_PIN, DHT_TYPE);
WebServer server(80);
Preferences preferences;

WiFiClientSecure ssl_client;
using AsyncClient = AsyncClientClass;
AsyncClient aClient(ssl_client);

WiFiClientSecure smtp_ssl_client;
SMTPClient smtp(smtp_ssl_client);

UserAuth user_auth(API_KEY, USER_EMAIL, USER_PASSWORD);
FirebaseApp app;
RealtimeDatabase Database;

// ============================================================
// STATE
// ============================================================

bool manualLed1 = false;
bool manualLed2 = false;

bool motionDetected = false;

bool led1State = false;
bool led2State = false;

bool manualControlInitialized = false;

bool led1StatusPublished = false;
bool led2StatusPublished = false;
bool motionStatusPublished = false;

bool lastPublishedLed1 = false;
bool lastPublishedLed2 = false;
bool lastPublishedMotion = false;

struct EmailSettings {
  bool emailEnabled = false;
  bool motionAlertEnabled = true;

  String recipientEmail = "";

  float temperatureLow = 20.0;
  float temperatureHigh = 35.0;

  float humidityLow = 30.0;
  float humidityHigh = 80.0;
};

EmailSettings emailSettings;

bool tempLowAlertActive = false;
bool tempHighAlertActive = false;
bool humidityLowAlertActive = false;
bool humidityHighAlertActive = false;

unsigned long lastSampleMs = 0;
unsigned long lastControlSyncMs = 0;
unsigned long lastEmailSettingsSyncMs = 0;

// ============================================================
// TIME HELPERS
// ============================================================

bool isValidEpoch(time_t epoch) {
  return epoch >= 1704067200;
}

String dateFromEpoch(time_t epoch) {
  struct tm timeinfo;
  localtime_r(&epoch, &timeinfo);

  char buffer[16];
  strftime(buffer, sizeof(buffer), "%Y-%m-%d", &timeinfo);

  return String(buffer);
}

String timeFromEpoch(time_t epoch) {
  struct tm timeinfo;
  localtime_r(&epoch, &timeinfo);

  char buffer[16];
  strftime(buffer, sizeof(buffer), "%H:%M:%S", &timeinfo);

  return String(buffer);
}

String getCurrentTimestamp() {
  time_t now = time(nullptr);

  if (!isValidEpoch(now)) {
    return "Time unavailable";
  }

  return dateFromEpoch(now) + " " + timeFromEpoch(now);
}

void initializeTime() {
  Serial.println("[NTP] Configuring Philippine Time UTC+8...");

  configTime(
    GMT_OFFSET_SEC,
    DAYLIGHT_OFFSET_SEC,
    "pool.ntp.org",
    "time.google.com"
  );

  sntp_set_sync_interval(NTP_SYNC_INTERVAL_MS);
  sntp_restart();

  struct tm timeinfo;

  if (getLocalTime(&timeinfo, 15000)) {
    time_t now = time(nullptr);

    Serial.println(
      "[NTP] Synchronized: " +
      dateFromEpoch(now) + " " + timeFromEpoch(now)
    );
  } else {
    Serial.println("[NTP WARNING] Initial time sync not available yet.");
  }
}

// ============================================================
// FILE SERVER
// ============================================================

void handleFile(String path, String contentType) {
  if (!LittleFS.exists(path)) {
    server.send(404, "text/plain", "File not found: " + path);

    Serial.println("[FILE ERROR] Missing: " + path);
    return;
  }

  File file = LittleFS.open(path, "r");

  server.streamFile(file, contentType);

  file.close();
}

// ============================================================
// WIFI PORTAL
// ============================================================

void startWiFiPortal() {
  Serial.println("[Wi-Fi] Starting venus WiFi portal...");

  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);

  if (!WiFi.softAP(AP_SSID)) {
    Serial.println("[Wi-Fi ERROR] AP failed. Restarting.");

    delay(3000);
    ESP.restart();

    return;
  }

  Serial.print("[Wi-Fi] Connect to AP: ");
  Serial.println(AP_SSID);

  Serial.print("[Wi-Fi] Open http://");
  Serial.println(WiFi.softAPIP());

  server.on("/", HTTP_GET, []() {
    handleFile("/wifi.html", "text/html");
  });

  server.on("/save", HTTP_POST, []() {
    String ssid = server.arg("ssid");
    String password = server.arg("pass");

    ssid.trim();

    if (ssid.isEmpty()) {
      server.send(
        400,
        "text/plain",
        "WiFi network name is required."
      );
      return;
    }

    if (!password.isEmpty() && password.length() < 8) {
      server.send(
        400,
        "text/plain",
        "WiFi password must be at least 8 characters."
      );
      return;
    }

    preferences.begin("wifi", false);

    preferences.putString("ssid", ssid);
    preferences.putString("password", password);

    preferences.end();

    server.send(
      200,
      "text/html",
      "<!DOCTYPE html><html><head>"
      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
      "<title>WiFi Saved</title></head>"
      "<body style='font-family:Arial;text-align:center;padding:40px;"
      "background:#fff0f6;color:#c02670'>"
      "<h2>WiFi Settings Saved!</h2>"
      "<p>venus ESP32 is restarting. Please wait.</p>"
      "</body></html>"
    );

    delay(1800);
    ESP.restart();
  });

  server.onNotFound([]() {
    server.sendHeader(
      "Location",
      "http://192.168.4.1/",
      true
    );

    server.send(302, "text/plain", "");
  });

  server.begin();

  while (true) {
    server.handleClient();
    delay(2);
  }
}

void initializeWiFi() {
  preferences.begin("wifi", true);

  String savedSSID =
    preferences.getString("ssid", "");

  String savedPassword =
    preferences.getString("password", "");

  preferences.end();

  if (savedSSID.isEmpty()) {
    startWiFiPortal();
    return;
  }

  WiFi.mode(WIFI_STA);

  WiFi.begin(
    savedSSID.c_str(),
    savedPassword.c_str()
  );

  unsigned long started = millis();

  while (
    WiFi.status() != WL_CONNECTED &&
    millis() - started < 20000
  ) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[Wi-Fi] Connection failed. Opening portal.");

    startWiFiPortal();
    return;
  }

  Serial.print("[Wi-Fi] Connected. IP: ");
  Serial.println(WiFi.localIP());
}

// ============================================================
// FIREBASE INITIALIZATION AND SENSOR UPLOAD
// ============================================================

void initializeFirebase() {
  ssl_client.setInsecure();

  initializeApp(
    aClient,
    app,
    getAuth(user_auth)
  );

  app.getApp<RealtimeDatabase>(Database);

  Database.url(DATABASE_URL);

  Serial.println("[Firebase] Initialization started.");
}

bool uploadReading(float temperature, float humidity) {
  if (
    WiFi.status() != WL_CONNECTED ||
    !app.ready()
  ) {
    return false;
  }

  time_t now = time(nullptr);

  if (!isValidEpoch(now)) {
    Serial.println("[TIME] Invalid timestamp; sensor upload skipped.");
    return false;
  }

  String path =
    "/ESP32_Data/" +
    dateFromEpoch(now) + "/" +
    timeFromEpoch(now);

  String json =
    "{\"temperature\":" + String(temperature, 2) +
    ",\"humidity\":" + String(humidity, 2) + "}";

  bool ok = Database.set<object_t>(
    aClient,
    path,
    object_t(json)
  );

  if (!ok) {
    Serial.printf(
      "[Firebase] Sensor upload error %d: %s\n",
      aClient.lastError().code(),
      aClient.lastError().message().c_str()
    );
  }

  return ok;
}

// ============================================================
// EMAIL SETTINGS FROM FIREBASE
// ============================================================

float readFloatSetting(
  const String& path,
  float defaultValue
) {
  String raw = Database.get<String>(aClient, path);

  int errorCode = aClient.lastError().code();

  if (
    errorCode != 0 ||
    raw.isEmpty() ||
    raw == "null"
  ) {
    Database.set<float>(
      aClient,
      path,
      defaultValue
    );

    return defaultValue;
  }

  return raw.toFloat();
}

bool readBoolSetting(
  const String& path,
  bool defaultValue
) {
  String raw = Database.get<String>(aClient, path);

  int errorCode = aClient.lastError().code();

  if (
    errorCode != 0 ||
    raw.isEmpty() ||
    raw == "null"
  ) {
    Database.set<bool>(
      aClient,
      path,
      defaultValue
    );

    return defaultValue;
  }

  raw.trim();
  raw.toLowerCase();

  return raw == "true" || raw == "1";
}

String readStringSetting(
  const String& path,
  const String& defaultValue
) {
  String raw = Database.get<String>(aClient, path);

  int errorCode = aClient.lastError().code();

  if (
    errorCode != 0 ||
    raw.isEmpty() ||
    raw == "null"
  ) {
    Database.set<String>(
      aClient,
      path,
      defaultValue
    );

    return defaultValue;
  }

  return raw;
}

void syncEmailSettings() {
  if (
    !app.ready() ||
    WiFi.status() != WL_CONNECTED
  ) {
    return;
  }

  emailSettings.emailEnabled =
    readBoolSetting(
      "/emailSettings/emailEnabled",
      false
    );

  emailSettings.motionAlertEnabled =
    readBoolSetting(
      "/emailSettings/motionAlertEnabled",
      true
    );

  emailSettings.recipientEmail =
    readStringSetting(
      "/emailSettings/recipientEmail",
      ""
    );

  emailSettings.temperatureLow =
    readFloatSetting(
      "/emailSettings/temperatureLow",
      20.0
    );

  emailSettings.temperatureHigh =
    readFloatSetting(
      "/emailSettings/temperatureHigh",
      35.0
    );

  emailSettings.humidityLow =
    readFloatSetting(
      "/emailSettings/humidityLow",
      30.0
    );

  emailSettings.humidityHigh =
    readFloatSetting(
      "/emailSettings/humidityHigh",
      80.0
    );

  if (
    emailSettings.temperatureLow >=
    emailSettings.temperatureHigh
  ) {
    Serial.println(
      "[EMAIL SETTINGS WARNING] Invalid temperature limits."
    );
  }

  if (
    emailSettings.humidityLow >=
    emailSettings.humidityHigh ||
    emailSettings.humidityLow < 0 ||
    emailSettings.humidityHigh > 100
  ) {
    Serial.println(
      "[EMAIL SETTINGS WARNING] Invalid humidity limits."
    );
  }

  Serial.println("[EMAIL SETTINGS] Synchronized from Firebase.");
}

// ============================================================
// READYMAIL SMTP
// ============================================================

void smtpStatusCallback(SMTPStatus status) {
  Serial.printf(
    "[ReadyMail] %s\n",
    status.text.c_str()
  );
}

bool canSendEmail() {
  return
    emailSettings.emailEnabled &&
    emailSettings.recipientEmail.length() > 3 &&
    WiFi.status() == WL_CONNECTED &&
    isValidEpoch(time(nullptr));
}

void sendEmailAlert(
  const String& subject,
  const String& body
) {
  if (!canSendEmail()) {
    Serial.println(
      "[EMAIL] Not sent: disabled, missing recipient, WiFi, or time."
    );

    return;
  }

  smtp_ssl_client.setInsecure();

  Serial.println("[EMAIL] Connecting to Gmail SMTP...");

  smtp.connect(
    SMTP_HOST,
    SMTP_PORT,
    smtpStatusCallback
  );

  if (!smtp.isConnected()) {
    Serial.println("[EMAIL ERROR] SMTP connection failed.");
    return;
  }

  smtp.authenticate(
    GMAIL_SENDER_EMAIL,
    GMAIL_APP_PASSWORD,
    readymail_auth_password
  );

  if (!smtp.isAuthenticated()) {
    Serial.println("[EMAIL ERROR] Gmail authentication failed.");
    return;
  }

  SMTPMessage message;

  message.headers.add(
    rfc822_from,
    "venus ESP32 <" + String(GMAIL_SENDER_EMAIL) + ">"
  );

  message.headers.add(
    rfc822_to,
    emailSettings.recipientEmail
  );

  message.headers.add(
    rfc822_subject,
    subject
  );

  message.text.body(body);

  message.timestamp = time(nullptr);

  smtp.send(message);

  Serial.println(
    "[EMAIL] Send request submitted to ReadyMail."
  );
}

// ============================================================
// LED STATUS EMAIL
// ============================================================

String boolText(bool value) {
  return value ? "TRUE (ON)" : "FALSE (OFF)";
}

void sendLedStatusEmail(
  const String& eventName
) {
  if (!emailSettings.emailEnabled) {
    Serial.println("[EMAIL] LED status email disabled.");
    return;
  }

  String body = "";

  body += "venus ACTIVITY 8 MONITORING SYSTEM\n\n";

  body += "EVENT: " + eventName + "\n\n";

  body += "PIR SENSOR STATUS: ";

  if (motionDetected) {
    body += "TRUE (MOTION DETECTED)\n";
  } else {
    body += "FALSE (NO MOTION)\n";
  }

  body += "\nACTUAL LED STATUS\n";

  body += "LED 1: ";
  body += boolText(led1State);
  body += "\n";

  body += "LED 2: ";
  body += boolText(led2State);
  body += "\n";

  body += "\nMANUAL LED SETTINGS\n";

  body += "Manual LED 1: ";
  body += boolText(manualLed1);
  body += "\n";

  body += "Manual LED 2: ";
  body += boolText(manualLed2);
  body += "\n";

  body += "\nTIME: ";
  body += getCurrentTimestamp();

  body += "\n\nvenus Activity 8 Email Notification.";

  Serial.println("[EMAIL] Preparing LED status notification...");

  Serial.printf(
    "[LED STATUS] PIR: %s | LED1: %s | LED2: %s\n",
    motionDetected ? "TRUE" : "FALSE",
    led1State ? "TRUE" : "FALSE",
    led2State ? "TRUE" : "FALSE"
  );

  sendEmailAlert(
    eventName + " - venus Activity 8",
    body
  );
}

// ============================================================
// THRESHOLD ALERT LOGIC
// ============================================================

void checkThresholdAlerts(
  float temperature,
  float humidity
) {
  if (!emailSettings.emailEnabled) {
    return;
  }

  if (
    emailSettings.temperatureLow >=
    emailSettings.temperatureHigh ||
    emailSettings.humidityLow >=
    emailSettings.humidityHigh
  ) {
    return;
  }

  String stamp = getCurrentTimestamp();

  // TEMPERATURE LOW

  if (
    temperature < emailSettings.temperatureLow &&
    !tempLowAlertActive
  ) {
    tempLowAlertActive = true;

    sendEmailAlert(
      "Temperature LOW Alert - venus ESP32",

      "LOW TEMPERATURE ALERT\n\n"
      "Current temperature: " +
      String(temperature, 1) +
      " C\nLow threshold: " +
      String(emailSettings.temperatureLow, 1) +
      " C\nTime: " + stamp
    );
  }

  if (
    temperature >= emailSettings.temperatureLow
  ) {
    tempLowAlertActive = false;
  }

  // TEMPERATURE HIGH

  if (
    temperature > emailSettings.temperatureHigh &&
    !tempHighAlertActive
  ) {
    tempHighAlertActive = true;

    sendEmailAlert(
      "Temperature HIGH Alert - venus ESP32",

      "HIGH TEMPERATURE ALERT\n\n"
      "Current temperature: " +
      String(temperature, 1) +
      " C\nHigh threshold: " +
      String(emailSettings.temperatureHigh, 1) +
      " C\nTime: " + stamp
    );
  }

  if (
    temperature <= emailSettings.temperatureHigh
  ) {
    tempHighAlertActive = false;
  }

  // HUMIDITY LOW

  if (
    humidity < emailSettings.humidityLow &&
    !humidityLowAlertActive
  ) {
    humidityLowAlertActive = true;

    sendEmailAlert(
      "Humidity LOW Alert - venus ESP32",

      "LOW HUMIDITY ALERT\n\n"
      "Current humidity: " +
      String(humidity, 1) +
      " %\nLow threshold: " +
      String(emailSettings.humidityLow, 1) +
      " %\nTime: " + stamp
    );
  }

  if (
    humidity >= emailSettings.humidityLow
  ) {
    humidityLowAlertActive = false;
  }

  // HUMIDITY HIGH

  if (
    humidity > emailSettings.humidityHigh &&
    !humidityHighAlertActive
  ) {
    humidityHighAlertActive = true;

    sendEmailAlert(
      "Humidity HIGH Alert - venus ESP32",

      "HIGH HUMIDITY ALERT\n\n"
      "Current humidity: " +
      String(humidity, 1) +
      " %\nHigh threshold: " +
      String(emailSettings.humidityHigh, 1) +
      " %\nTime: " + stamp
    );
  }

  if (
    humidity <= emailSettings.humidityHigh
  ) {
    humidityHighAlertActive = false;
  }
}

// ============================================================
// DHT11 SAMPLING
// ============================================================

void sampleSensor() {
  float temperature = dht.readTemperature();
  float humidity = dht.readHumidity();

  if (
    isnan(temperature) ||
    isnan(humidity)
  ) {
    Serial.println(
      "[DHT11 ERROR] Failed to read sensor. Check wiring."
    );

    return;
  }

  Serial.printf(
    "\n[SENSOR] Temperature: %.1f C | Humidity: %.1f %%\n",
    temperature,
    humidity
  );

  if (!isValidEpoch(time(nullptr))) {
    Serial.println("[TIME] Waiting for valid NTP time.");
    return;
  }

  uploadReading(temperature, humidity);

  checkThresholdAlerts(
    temperature,
    humidity
  );
}

// ============================================================
// LED OUTPUTS AND PIR
// ============================================================

void applyLedOutputs() {
  bool newLed1 =
    motionDetected || manualLed1;

  bool newLed2 =
    motionDetected || manualLed2;

  if (newLed1 != led1State) {
    led1State = newLed1;

    digitalWrite(
      LED1_PIN,
      led1State ? LED_ON : LED_OFF
    );

    Serial.printf(
      "[LED 1] %s\n",
      led1State ? "ON" : "OFF"
    );
  }

  if (newLed2 != led2State) {
    led2State = newLed2;

    digitalWrite(
      LED2_PIN,
      led2State ? LED_ON : LED_OFF
    );

    Serial.printf(
      "[LED 2] %s\n",
      led2State ? "ON" : "OFF"
    );
  }
}

// ============================================================
// PIR EMAIL NOTIFICATIONS
// ============================================================

void readPirSensor() {
  bool currentMotion =
    digitalRead(PIR_PIN) == PIR_ACTIVE;

  if (currentMotion == motionDetected) {
    return;
  }

  motionDetected = currentMotion;

  if (motionDetected) {

    Serial.println("[PIR] MOTION DETECTED!");

    applyLedOutputs();

    Serial.printf(
      "[PIR STATUS] LED1: %s | LED2: %s\n",
      led1State ? "TRUE" : "FALSE",
      led2State ? "TRUE" : "FALSE"
    );

    if (
      emailSettings.emailEnabled &&
      emailSettings.motionAlertEnabled
    ) {
      sendLedStatusEmail(
        "MOTION DETECTED"
      );
    }

  } else {

    Serial.println(
      "[PIR] NO MOTION. Returning to manual LED settings."
    );

    applyLedOutputs();

    Serial.printf(
      "[PIR STATUS] LED1: %s | LED2: %s\n",
      led1State ? "TRUE" : "FALSE",
      led2State ? "TRUE" : "FALSE"
    );

    if (
      emailSettings.emailEnabled &&
      emailSettings.motionAlertEnabled
    ) {
      sendLedStatusEmail(
        "MOTION CLEARED - NO MOTION"
      );
    }
  }
}

// ============================================================
// FIREBASE STATUS PUBLISHING
// ============================================================

void publishMotionStatus() {
  if (!app.ready()) {
    return;
  }

  if (
    !motionStatusPublished ||
    lastPublishedMotion != motionDetected
  ) {
    bool ok = Database.set<bool>(
      aClient,
      "/Motion_Status/detected",
      motionDetected
    );

    if (ok) {
      lastPublishedMotion = motionDetected;
      motionStatusPublished = true;
    }
  }
}

void publishLedStatuses() {
  if (!app.ready()) {
    return;
  }

  if (
    !led1StatusPublished ||
    lastPublishedLed1 != led1State
  ) {
    bool ok = Database.set<bool>(
      aClient,
      "/LED_Status/LED1",
      led1State
    );

    if (ok) {
      lastPublishedLed1 = led1State;
      led1StatusPublished = true;
    }
  }

  if (
    !led2StatusPublished ||
    lastPublishedLed2 != led2State
  ) {
    bool ok = Database.set<bool>(
      aClient,
      "/LED_Status/LED2",
      led2State
    );

    if (ok) {
      lastPublishedLed2 = led2State;
      led2StatusPublished = true;
    }
  }
}

// ============================================================
// MANUAL LED CONTROL SYNC
// ============================================================

void syncManualLedControls() {
  if (
    WiFi.status() != WL_CONNECTED ||
    !app.ready()
  ) {
    return;
  }

  bool led1Command = Database.get<bool>(
    aClient,
    "/LED_Control/LED1"
  );

  if (aClient.lastError().code() != 0) {
    return;
  }

  bool led2Command = Database.get<bool>(
    aClient,
    "/LED_Control/LED2"
  );

  if (aClient.lastError().code() != 0) {
    return;
  }

  bool changed =
    (led1Command != manualLed1) ||
    (led2Command != manualLed2);

  manualLed1 = led1Command;
  manualLed2 = led2Command;

  applyLedOutputs();

  if (!manualControlInitialized) {
    manualControlInitialized = true;

    Serial.println(
      "[MANUAL LED] Initial settings synchronized."
    );

    return;
  }

  if (changed) {
    Serial.println(
      "[MANUAL LED] Settings changed."
    );

    Serial.printf(
      "[MANUAL LED] LED1: %s | LED2: %s\n",
      manualLed1 ? "TRUE" : "FALSE",
      manualLed2 ? "TRUE" : "FALSE"
    );

    if (emailSettings.emailEnabled) {
      sendLedStatusEmail(
        "MANUAL LED SETTINGS CHANGED"
      );
    }
  }
}

// ============================================================
// LOCAL WEBSITE ROUTES
// ============================================================

void setupWebRoutes() {

  server.on("/", HTTP_GET, []() {
    handleFile("/index.html", "text/html");
  });

  server.on("/style.css", HTTP_GET, []() {
    handleFile("/style.css", "text/css");
  });

  server.on("/app.js", HTTP_GET, []() {
    handleFile("/app.js", "application/javascript");
  });

  server.on("/wifi.html", HTTP_GET, []() {
    handleFile("/wifi.html", "text/html");
  });

  // LED STATUS

  server.on("/led-status", HTTP_GET, []() {

    String json = "{";

    json += "\"LED1\":";
    json += led1State ? "true" : "false";

    json += ",\"LED2\":";
    json += led2State ? "true" : "false";

    json += ",\"manualLED1\":";
    json += manualLed1 ? "true" : "false";

    json += ",\"manualLED2\":";
    json += manualLed2 ? "true" : "false";

    json += ",\"motion\":";
    json += motionDetected ? "true" : "false";

    json += "}";

    server.send(
      200,
      "application/json",
      json
    );
  });

  // MANUAL LED CONTROL

  server.on("/led", HTTP_GET, []() {

    if (
      !server.hasArg("led") ||
      !server.hasArg("state")
    ) {
      server.send(
        400,
        "application/json",
        "{\"success\":false,\"message\":\"Missing parameters\"}"
      );

      return;
    }

    int ledNumber =
      server.arg("led").toInt();

    String state =
      server.arg("state");

    state.toLowerCase();

    if (
      (ledNumber != 1 && ledNumber != 2) ||
      (state != "on" && state != "off")
    ) {
      server.send(
        400,
        "application/json",
        "{\"success\":false,\"message\":\"Invalid parameters\"}"
      );

      return;
    }

    bool newState = state == "on";

    bool changed = false;

    if (ledNumber == 1) {
      changed = manualLed1 != newState;
      manualLed1 = newState;
    } else {
      changed = manualLed2 != newState;
      manualLed2 = newState;
    }

    applyLedOutputs();

    if (changed) {

      manualControlInitialized = true;

      Serial.printf(
        "[MANUAL LED] LED1: %s | LED2: %s\n",
        manualLed1 ? "TRUE" : "FALSE",
        manualLed2 ? "TRUE" : "FALSE"
      );

      if (emailSettings.emailEnabled) {
        sendLedStatusEmail(
          "MANUAL LED SETTINGS CHANGED"
        );
      }
    }

    bool firebaseSaved = false;

    if (app.ready()) {

      String path =
        ledNumber == 1
        ? "/LED_Control/LED1"
        : "/LED_Control/LED2";

      firebaseSaved = Database.set<bool>(
        aClient,
        path,
        newState
      );
    }

    String json = "{\"success\":true,\"led\":";
    json += String(ledNumber);

    json += ",\"manualState\":\"";
    json += state;
    json += "\"";

    json += ",\"actualState\":";

    json += (
      ledNumber == 1
      ? (led1State ? "true" : "false")
      : (led2State ? "true" : "false")
    );

    json += ",\"firebaseSaved\":";
    json += firebaseSaved ? "true" : "false";

    json += "}";

    server.send(
      200,
      "application/json",
      json
    );
  });

  server.onNotFound([]() {
    server.send(
      404,
      "text/plain",
      "404 - Page not found"
    );
  });

  server.begin();

  Serial.println("[WEB SERVER] Started.");
}

// ============================================================
// LITTLEFS
// ============================================================

void initializeLittleFS() {

  if (!LittleFS.begin(true)) {
    Serial.println("[LittleFS ERROR] Mount failed.");
    return;
  }

  Serial.println("[LittleFS] Mounted.");

  Serial.println(
    LittleFS.exists("/index.html")
    ? "index.html FOUND"
    : "index.html MISSING"
  );

  Serial.println(
    LittleFS.exists("/style.css")
    ? "style.css FOUND"
    : "style.css MISSING"
  );

  Serial.println(
    LittleFS.exists("/app.js")
    ? "app.js FOUND"
    : "app.js MISSING"
  );

  Serial.println(
    LittleFS.exists("/wifi.html")
    ? "wifi.html FOUND"
    : "wifi.html MISSING"
  );
}

// ============================================================
// SETUP
// ============================================================

void setup() {

  Serial.begin(115200);
  delay(1000);

  Serial.println("\n======================================");
  Serial.println(" venus ACTIVITY 8");
  Serial.println(" DHT11 + PIR + TWO LEDs + EMAIL ALERTS");
  Serial.println("======================================");

  pinMode(LED1_PIN, OUTPUT);
  pinMode(LED2_PIN, OUTPUT);

  digitalWrite(LED1_PIN, LED_OFF);
  digitalWrite(LED2_PIN, LED_OFF);

  pinMode(PIR_PIN, INPUT);

  motionDetected =
    digitalRead(PIR_PIN) == PIR_ACTIVE;

  dht.begin();

  initializeLittleFS();

  initializeWiFi();

  initializeTime();

  initializeFirebase();

  setupWebRoutes();

  Serial.println("[SYSTEM] Activity 8 ready.");

  Serial.print("[WEBSITE] http://");
  Serial.println(WiFi.localIP());

  Serial.println(
    "[PINS] DHT11 GPIO4 | PIR GPIO27 | LED1 GPIO25 | LED2 GPIO26"
  );

  Serial.println("[TIME] Philippine Time UTC+8");

  Serial.println("[SENSOR] Sample interval: 10 seconds");
}

// ============================================================
// LOOP
// ============================================================

void loop() {

  app.loop();

  server.handleClient();

  // READ PIR

  readPirSensor();

  // PUBLISH STATUS

  if (app.ready()) {
    publishMotionStatus();
    publishLedStatuses();
  }

  // SYNC MANUAL LED CONTROLS

  if (
    millis() - lastControlSyncMs >=
    CONTROL_SYNC_INTERVAL_MS
  ) {
    lastControlSyncMs = millis();

    syncManualLedControls();

    publishLedStatuses();
    publishMotionStatus();
  }

  // SYNC EMAIL SETTINGS

  if (
    millis() - lastEmailSettingsSyncMs >=
    EMAIL_SETTINGS_SYNC_MS
  ) {
    lastEmailSettingsSyncMs = millis();

    syncEmailSettings();
  }

  // READ DHT11

  if (
    millis() - lastSampleMs >=
    SAMPLE_INTERVAL_MS
  ) {
    lastSampleMs = millis();

    sampleSensor();
  }

  delay(2);
}
