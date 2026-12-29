#include <Arduino.h>
#include <EEPROM.h>

// Platform-specific WiFi includes
#ifdef ESP32
  #include <WiFi.h>
  #include <WiFiClient.h>
  #include <WiFiClientSecure.h>
  #include <HTTPClient.h>
#elif defined(ESP8266)
  #include <ESP8266WiFi.h>
  #include <WiFiClientSecureBearSSL.h>
  #include <ESP8266HTTPClient.h>
#endif

#include <NTPClient.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include "dto.h"
#include "pt63xx.h"
#include <sys/time.h>
#include "WebRoot/html_page.h"
#include "WebRoot/scripts.h"
#include "WebRoot/styles.h"
#include "WebRoot/images.h"
#include <time.h>
#include <math.h>
#ifdef ESP32
  #include <esp_sntp.h>
#else
  #include <sntp.h>
#endif

// Platform-specific includes
#ifdef ESP32
  #include <Update.h>
#elif defined(ESP8266)
  #include <Updater.h>
#endif

#include "FastLED.h"
#include <Wire.h>
#include "RV8803.h"
#include "HDC2010.h"

// Project-specific modules
#include "led_effects.h"
#include "display_utils.h"
#include "network_utils.h"
#include "command_processor.h"

// Platform-specific pin definitions
#ifdef ESP32
  #define LED_HTTP 16
  #define LED_WIFI 17
  #define INV_ENABLE 21
  #define LED_STRIP_PIN 33
  #define USR_BTN 4
  #define I2C_SDA 23
  #define I2C_SCL 22
  #define VFD_DATA_PIN 27
#elif defined(ESP8266)
  // WARNING: Adjust pins according to your hardware!
  // Hardware SPI pins (used by VFD): MOSI=D7, MISO=D6, SCK=D5 - DO NOT USE for other purposes!
  // Hardware I2C pins (used by RTC/sensors): SDA=D2, SCL=D1
  // #define LED_HTTP D0      // GPIO16 - NOT USED (no hardware connection)
  // #define LED_WIFI D3      // GPIO0 (boot pin, has pull-up) - NOT USED
  // #define INV_ENABLE D8    // GPIO15 (boot pin, has pull-down) - NOT USED
  //#define LED_STRIP_PIN D4 // GPIO2 (boot pin, has pull-up, built-in LED)
  // #define USR_BTN D3       // GPIO0 (shared with LED_WIFI, boot/flash button) - NOT USED
  #define I2C_SDA 4       // GPIO4 (hardware I2C SDA)
  #define I2C_SCL 5       // GPIO5 (hardware I2C SCL)
  //#define VFD_DATA_PIN D8  // GPIO16 (SPI CS/latch pin)
  #define LED_STRIP_PIN 15
  #define VFD_DATA_PIN 16
#endif

#define VFD_EN

PT63XX vfd(VFD_DATA_PIN, IV18);
CRGB leds[LED_STRIP_MAX_NUM_LEDS];

RV8803 rtc;
HDC2010 tempHumiditySensor;
bool rtcAvailable = false;
bool tempSensorAvailable = false;

struct tm timeinfo;
bool blinkingDot = false;
SystemSetup sysSetupStruc;

bool offlineMode = false;
bool wifiFallback = false; // AP mode only because the saved network was unreachable
uint32_t errorShownAt = 0;

WiFiServer serverConfigured(80);
WiFiUDP *ntpUDP = nullptr;
NTPClient *timeClient = nullptr;

#define NTP_UPDATE_INTERVAL 216000000
#define NTP_RETRY_INTERVAL 60000

uint32_t ntpUpdateInterval = NTP_RETRY_INTERVAL;
uint32_t ntpUpdateTimer = 0;
bool currencyRefreshRequested = false;


// Same order as the list on the web page
const char *ntpServers[NTP_SERVER_COUNT] = {"pool.ntp.org", "time.google.com", "time.cloudflare.com",
                                            "time.windows.com", "time.nist.gov"};

bool screeenUpdateRestricted = false;

float sensorTemp = NAN;
int sensorPress = -1;
int sensorHum = -1;
float weatherTemp = NAN;
int weatherHum = -1;
float currencyEUR = NAN;
float currencyUSD = NAN;
float currencyBTC = NAN;
char weatherCond[16] = "--";

int currentScreenIndex = 0;
uint32_t screenSwitchTimer = 0;

void updateSensors();
void syncRTCTime();

static const uint32_t LOCAL_SENSOR_UPDATE_MS = 10000;
static const uint32_t SENSOR_PROBE_MS = 60000;
static const uint32_t FETCH_RETRY_MS = 5UL * 60UL * 1000UL;
static const uint32_t WIFI_RETRY_MS = 2UL * 60UL * 1000UL;
static const uint32_t WIFI_CONNECT_MS = 15000;
static const uint32_t WEATHER_UPDATE_MS = 15UL * 60UL * 1000UL;
static const uint32_t CURRENCY_UPDATE_MS = 30UL * 60UL * 1000UL;

// Default glyphs for the default segment map, used when the EEPROM table is blank
static const uint32_t defaultCharTable[96] PROGMEM = {
  0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000,
  0x000, 0x000, 0x000, 0x000, 0x004, 0x040, 0x004, 0x000,
  0x3B8, 0x120, 0x358, 0x368, 0x1E0, 0x2E8, 0x2F8, 0x320,
  0x3F8, 0x3E8, 0x004, 0x000, 0x000, 0x000, 0x000, 0x000,
  0x000, 0x3F0, 0x0F8, 0x298, 0x178, 0x2D8, 0x2D0, 0x000,
  0x1F0, 0x000, 0x000, 0x000, 0x098, 0x000, 0x070, 0x3B8,
  0x3D0, 0x000, 0x000, 0x2E8, 0x0D8, 0x1B8, 0x000, 0x000,
  0x000, 0x1E8, 0x000, 0x000, 0x000, 0x000, 0x3C0, 0x000,
  0x000, 0x3F0, 0x0F8, 0x058, 0x178, 0x2D8, 0x2D0, 0x000,
  0x0F0, 0x000, 0x000, 0x000, 0x098, 0x000, 0x070, 0x078,
  0x3D0, 0x000, 0x000, 0x000, 0x0D8, 0x038, 0x000, 0x000,
  0x000, 0x1E8, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000
};

// Erased EEPROM reads as 0xFFFFFFFF, which would light every segment
void sanitizeCharTable(uint32_t *table)
{
  for (int i = 0; i < 96; i++) {
    if (table[i] > 0xFFFFFF) table[i] = 0;
  }
}

// Local time must be configured even offline: the I2C RTC stores local time
void applyTimezone()
{
  char tz[16];
  snprintf(tz, sizeof(tz), "UTC%+d", -sysSetupStruc.ntpTimeZone); // POSIX sign is inverted
  setenv("TZ", tz, 1);
  tzset();
}

// (Re)apply NTP settings; safe to call at any time
void configureNtp()
{
  if (offlineMode || !sysSetupStruc.ntpEN) {
    #ifdef ESP32
      #if ESP_IDF_VERSION_MAJOR >= 5
        esp_sntp_stop();
      #else
        sntp_stop();
      #endif
    #else
      sntp_stop();
    #endif
    applyTimezone();
    return;
  }

  const char *server = ntpServers[sysSetupStruc.ntpServerIndex];
  if (timeClient == nullptr) {
    ntpUDP = new WiFiUDP();
    // Offset stays 0: settimeofday() needs UTC, the timezone is applied by configTime()
    timeClient = new NTPClient(*ntpUDP, server, 0, NTP_UPDATE_INTERVAL);
    timeClient->begin();
  } else {
    timeClient->setPoolServerName(server);
  }
  configTime(sysSetupStruc.ntpTimeZone * 3600, 0, server);
}

bool syncNtpNow()
{
  // update() returns false until its interval elapses, so force the request
  if (offlineMode || !sysSetupStruc.ntpEN || timeClient == nullptr || !timeClient->forceUpdate()) {
    return false;
  }

  struct timeval tv = { .tv_sec = (time_t)timeClient->getEpochTime(), .tv_usec = 0 };
  settimeofday(&tv, NULL);
  if (rtcAvailable) {
    rtc.setFromSystemTime();
  }
  return true;
}

bool isInternetAvailable()
{
  return !offlineMode && WiFi.status() == WL_CONNECTED;
}

String getConfiguredCurrencyCode()
{
  String currency = sysSetupStruc.myCurrency;
  currency.trim();
  currency.toUpperCase();

  if (currency.length() != 3) {
    currency = "UAH";
  }

  return currency;
}

float extractFloatValue(const String& source)
{
  String numeric = "";
  bool started = false;
  bool hasDecimalPoint = false;

  for (size_t index = 0; index < source.length(); index++) {
    char current = source.charAt(index);

    if (!started && (current == '+' || current == '-')) {
      numeric += current;
      started = true;
      continue;
    }

    if (current >= '0' && current <= '9') {
      numeric += current;
      started = true;
      continue;
    }

    if (started && current == '.' && !hasDecimalPoint) {
      numeric += current;
      hasDecimalPoint = true;
      continue;
    }

    if (started) {
      break;
    }
  }

  if (numeric.length() == 0 || numeric == "+" || numeric == "-") {
    return NAN;
  }

  return numeric.toFloat();
}

String normalizeWeatherCondition(const String& source)
{
  String condition = source;
  condition.trim();
  condition.toUpperCase();

  condition.replace("PATCHY RAIN NEARBY", "RAIN NEAR");
  condition.replace("PARTLY CLOUDY", "P CLOUDY");
  condition.replace("LIGHT DRIZZLE", "DRIZZLE");
  condition.replace("LIGHT RAIN", "L RAIN");
  condition.replace("MODERATE RAIN", "M RAIN");
  condition.replace("HEAVY RAIN", "H RAIN");
  condition.replace("THUNDERY OUTBREAKS IN NEARBY", "THUNDER");
  condition.replace("OVERCAST", "OVRCAST");

  if (condition.length() == 0) {
    condition = "--";
  }

  if (condition.length() >= sizeof(weatherCond)) {
    condition = condition.substring(0, sizeof(weatherCond) - 1);
  }

  return condition;
}

bool httpGetText(const String& url, String& response)
{
  HTTPClient http;
  http.setTimeout(5000);

#ifdef ESP32
  WiFiClientSecure client;
  client.setInsecure();
  if (!http.begin(client, url)) {
    Serial.print("HTTP begin failed: ");
    Serial.println(url);
    return false;
  }
#else
  BearSSL::WiFiClientSecure client;
  client.setInsecure();
  if (!http.begin(client, url)) {
    Serial.print("HTTP begin failed: ");
    Serial.println(url);
    return false;
  }
#endif

  int httpCode = http.GET();
  if (httpCode <= 0) {
    Serial.print("HTTP GET failed for ");
    Serial.print(url);
    Serial.print(" code=");
    Serial.println(httpCode);
    http.end();
    return false;
  }

  if (httpCode != HTTP_CODE_OK) {
    Serial.print("Unexpected HTTP code for ");
    Serial.print(url);
    Serial.print(": ");
    Serial.println(httpCode);
    http.end();
    return false;
  }

  response = http.getString();
  http.end();
  return true;
}

bool fetchWeatherData()
{
  String payload;
  if (!httpGetText("https://wttr.in/?m&format=%25t|%25C|%25h", payload)) {
    return false;
  }

  payload.trim();
  int separatorIndex = payload.indexOf('|');
  if (separatorIndex < 0) {
    Serial.println("Weather payload parse error: missing separator");
    return false;
  }

  float parsedTemperature = extractFloatValue(payload.substring(0, separatorIndex));
  if (isnan(parsedTemperature)) {
    Serial.println("Weather payload parse error: invalid temperature");
    return false;
  }

  int humidityIndex = payload.indexOf('|', separatorIndex + 1);
  float parsedHumidity = humidityIndex < 0 ? NAN : extractFloatValue(payload.substring(humidityIndex + 1));
  String parsedCondition = normalizeWeatherCondition(
      payload.substring(separatorIndex + 1, humidityIndex < 0 ? payload.length() : humidityIndex));

  weatherTemp = parsedTemperature;
  weatherHum = isnan(parsedHumidity) ? -1 : (int)parsedHumidity;
  parsedCondition.toCharArray(weatherCond, sizeof(weatherCond));

  Serial.print("Weather updated: ");
  Serial.print(weatherTemp, 1);
  Serial.print("C, ");
  Serial.println(weatherCond);

  return true;
}

bool fetchBitcoinRate(const String& currencyCode, float usdToLocalRate)
{
  String payload;
  String url = "https://api.coinbase.com/v2/prices/BTC-" + currencyCode + "/spot";

  if (!httpGetText(url, payload) && currencyCode != "USD") {
    if (!httpGetText("https://api.coinbase.com/v2/prices/BTC-USD/spot", payload)) {
      return false;
    }

    DynamicJsonDocument fallbackDoc(512);
    if (deserializeJson(fallbackDoc, payload) != DeserializationError::Ok) {
      return false;
    }

    float btcUsd = String((const char*)(fallbackDoc["data"]["amount"] | "")).toFloat();
    if (btcUsd <= 0.0f || isnan(btcUsd)) {
      return false;
    }

    currencyBTC = btcUsd * usdToLocalRate;
    return true;
  }

  DynamicJsonDocument doc(512);
  if (deserializeJson(doc, payload) != DeserializationError::Ok) {
    return false;
  }

  float amount = String((const char*)(doc["data"]["amount"] | "")).toFloat();
  if (amount <= 0.0f || isnan(amount)) {
    return false;
  }

  currencyBTC = amount;
  return true;
}

bool fetchCurrencyRates()
{
  String currencyCode = getConfiguredCurrencyCode();
  String payload;
  if (!httpGetText("https://open.er-api.com/v6/latest/USD", payload)) {
    return false;
  }

  DynamicJsonDocument filter(256);
  filter["result"] = true;
  JsonObject ratesFilter = filter.createNestedObject("rates");
  ratesFilter["EUR"] = true;
  ratesFilter["USD"] = true;
  ratesFilter[currencyCode] = true;

  DynamicJsonDocument doc(2048);
  DeserializationError error = deserializeJson(doc, payload, DeserializationOption::Filter(filter));
  if (error) {
    Serial.print("Currency JSON parse failed: ");
    Serial.println(error.c_str());
    return false;
  }

  const char* result = doc["result"] | "error";
  if (strcmp(result, "success") != 0) {
    Serial.println("Currency API returned non-success status");
    return false;
  }

  float usdToLocal = doc["rates"][currencyCode].as<float>();
  float usdToEur = doc["rates"]["EUR"].as<float>();
  if (usdToLocal <= 0.0f || usdToEur <= 0.0f) {
    Serial.println("Currency API returned invalid rates");
    return false;
  }

  currencyUSD = usdToLocal;
  currencyEUR = usdToLocal / usdToEur;

  if (!fetchBitcoinRate(currencyCode, usdToLocal)) {
    Serial.println("BTC rate update failed, keeping previous BTC value");
  }

  Serial.print("Currency updated in ");
  Serial.print(currencyCode);
  Serial.print(": EUR=");
  Serial.print(currencyEUR, 2);
  Serial.print(", USD=");
  Serial.print(currencyUSD, 2);
  Serial.print(", BTC=");
  Serial.println(currencyBTC, 2);

  return true;
}

void initDefaultConfig()
{
  memset(&sysSetupStruc.ssid, 0, sizeof(sysSetupStruc.ssid));
  memset(&sysSetupStruc.pass, 0, sizeof(sysSetupStruc.pass));

  sysSetupStruc.ntpEN = 1; 
  sysSetupStruc.ntpServerIndex = 0;
  sysSetupStruc.ntpTimeZone = 0;

  strcpy(sysSetupStruc.displayFormat[0], "h *HH* *MM*");
  sysSetupStruc.displayFormatTime[0] = 3;
  sysSetupStruc.displayFormatEnable[0] = true;
  sysSetupStruc.displayFormatBlink[0] = true;
  
  strcpy(sysSetupStruc.displayFormat[1], "t *TEMP* ^C");
  sysSetupStruc.displayFormatTime[1] = 2;
  sysSetupStruc.displayFormatEnable[1] = true;
  sysSetupStruc.displayFormatBlink[1] = false;
  
  strcpy(sysSetupStruc.displayFormat[2], "p *HUM* ^i");
  sysSetupStruc.displayFormatTime[2] = 2;
  sysSetupStruc.displayFormatEnable[2] = true;
  sysSetupStruc.displayFormatBlink[2] = false;
  

  sysSetupStruc.blinkMask = 0x80;
  sysSetupStruc.blinkPosition = 4;
  sysSetupStruc.screenDirection = false;  // Normal direction by default
  sysSetupStruc.screenDriver = PT6315_DIG12_SEG16; // Default to PT6315: 12 digits x 16 segments
  sysSetupStruc.screenType = 0; // Default to clock

  sysSetupStruc.sensorPressure = true;
  sysSetupStruc.sensorTemperature = true;
  sysSetupStruc.sensorAutoBrightness = false;
  sysSetupStruc.sensorWeatherApi = true;
  sysSetupStruc.sensorCurrency = true;
  strcpy(sysSetupStruc.myCurrency, "UAH");  // Default currency
  
  sysSetupStruc.displayBrightness = 1;
  sysSetupStruc.ambLightColr[0] = 22;  // r
  sysSetupStruc.ambLightColr[1] = 254; // g
  sysSetupStruc.ambLightColr[2] = 80;  // b
  sysSetupStruc.ambLightBrightness = 255;
  sysSetupStruc.ledCount = 4;
  sysSetupStruc.ledEffect = 0;  // Default to Solid Color
  sysSetupStruc.ambLightEnable = 1;
  sysSetupStruc.screenDemoMode = 0;
  sysSetupStruc.FirstStart = 55;
  
  EEPROM.put(0, sysSetupStruc);
  EEPROM.commit();
}

void setup()
{
  #ifdef ESP32
    pinMode(LED_HTTP, OUTPUT);
    pinMode(LED_WIFI, OUTPUT);
    pinMode(INV_ENABLE, OUTPUT);
    digitalWrite(INV_ENABLE, LOW); // Enable inverter power
    pinMode(USR_BTN, INPUT_PULLUP);
  #endif
  pinMode(LED_STRIP_PIN, OUTPUT);
  
  // Initialize I2C
  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(100000); // 100kHz for stability

  sysSetupStruc.ntpServerIndex = 0;
  sysSetupStruc.ntpTimeZone = 0;
  
  Serial.begin(115200);
  delay(100);  // Wait for serial to stabilize
  
  Serial.println("\n\n=== Lumen Clock Engine Starting ===");
  Serial.print("SystemSetup structure size: ");
  Serial.print(sizeof(sysSetupStruc));
  Serial.println(" bytes");

  #ifdef ESP32
    for (int i = 0; i < 2; i++)
    {
      digitalWrite(LED_WIFI, HIGH);
      delay(200);
      digitalWrite(LED_WIFI, LOW);
      delay(200);
    }
  #endif
  
  // Load EEPROM settings before initializing VFD
  // ESP8266 needs larger EEPROM size
  #ifdef ESP8266
    EEPROM.begin(4096);  // Use maximum EEPROM size for ESP8266
  #else
    EEPROM.begin(sizeof(sysSetupStruc) + 1);
  #endif
  
  EEPROM.get(0, sysSetupStruc);
  
  // Validate EEPROM data integrity
  // Ensure ssid and pass are null-terminated to prevent strlen() overflow
  sysSetupStruc.ssid[31] = '\0';
  sysSetupStruc.pass[63] = '\0';
  
  // Check if this is first start - do this BEFORE using any fields!
  #ifdef ESP32
    if (digitalRead(USR_BTN) == LOW)
    {
      sysSetupStruc.FirstStart = 1;  // Force reconfiguration
    }
  #endif
  
  // Initialize default config if needed (BEFORE using any struct fields!)
  if (sysSetupStruc.FirstStart != 55)
  {
    Serial.println("First start detected. Initializing default configuration...");
    initDefaultConfig();
    // Config is now in memory, but also saved to EEPROM in initDefaultConfig()
    // Reload from EEPROM to ensure consistency
    EEPROM.get(0, sysSetupStruc);
    sysSetupStruc.ssid[31] = '\0';
    sysSetupStruc.pass[63] = '\0';
    
    #ifdef ESP32
      digitalWrite(LED_HTTP, HIGH);
    #endif
    // SSID is now empty, so AP mode starts below once display and LEDs are ready
  }
  
  // At this point, struct is guaranteed to have valid data
  Serial.println("Configuration loaded.");
  
  // Additional validation: check if SSID length is reasonable
  size_t ssidLen = strlen(sysSetupStruc.ssid);
  size_t passLen = strlen(sysSetupStruc.pass);
  if (ssidLen > 32 || passLen > 64) {
    Serial.println("WARNING: String data corrupted, clearing...");
    memset(sysSetupStruc.ssid, 0, sizeof(sysSetupStruc.ssid));
    memset(sysSetupStruc.pass, 0, sizeof(sysSetupStruc.pass));
  }
  
  // Validate and clamp values to safe ranges
  if (sysSetupStruc.ledCount == 0 || sysSetupStruc.ledCount > LED_STRIP_MAX_NUM_LEDS) {
    Serial.print("WARNING: Invalid LED count (");
    Serial.print(sysSetupStruc.ledCount);
    Serial.println("), using default: 4");
    sysSetupStruc.ledCount = 4;
  }
  
  if (sysSetupStruc.displayBrightness > 7) {
    Serial.println("WARNING: Invalid display brightness, using default: 1");
    sysSetupStruc.displayBrightness = 1;
  }
  
  if (sysSetupStruc.screenDriver >= PT63XX_DRIVER_COUNT) {
    Serial.println("WARNING: Invalid screen driver, using default: PT6315 12x16");
    sysSetupStruc.screenDriver = PT6315_DIG12_SEG16;
  }
  if (sysSetupStruc.ntpServerIndex >= NTP_SERVER_COUNT) sysSetupStruc.ntpServerIndex = 0;
  if (sysSetupStruc.ntpTimeZone < -12 || sysSetupStruc.ntpTimeZone > 14) sysSetupStruc.ntpTimeZone = 0;
  if (sysSetupStruc.ledEffect > 7) sysSetupStruc.ledEffect = 0;
  for (int i = 0; i < 3; i++) {
    sysSetupStruc.displayFormat[i][sizeof(sysSetupStruc.displayFormat[i]) - 1] = '\0';
    if (sysSetupStruc.displayFormatTime[i] == 0) sysSetupStruc.displayFormatTime[i] = 2;
  }
  sysSetupStruc.myCurrency[3] = '\0';
  
  // Initialize VFD with saved screen driver settings
  vfd.begin(sysSetupStruc.screenDriver);
  vfd.setScreenDirection(sysSetupStruc.screenDirection);
  vfd.clearDisplay();
   
  delay(200);
  #ifdef ESP32
    digitalWrite(INV_ENABLE, HIGH);
  #endif
  
  // Copy custom char data
  sanitizeCharTable(sysSetupStruc.customCharData);
  bool blankTable = true;
  for (int i = 0; i < 96; i++) {
    if (sysSetupStruc.customCharData[i] != 0) blankTable = false;
  }
  if (blankTable) {
    memcpy_P(sysSetupStruc.customCharData, defaultCharTable, sizeof(defaultCharTable));
  }
  memcpy(customCharData, sysSetupStruc.customCharData, sizeof(customCharData));

  // Scan I2C bus for diagnostics
  scanI2C();

  // Initialize RTC if enabled in config
  // RTC hierarchy:
  // 1. Try to use external I2C RTC (RV8803) - more accurate, battery backup
  // 2. Fallback to ESP32 built-in RTC if I2C RTC not available
  // Both are synchronized with NTP when online
  applyTimezone(); // before reading local time from the RTC
  Serial.print("Initializing RTC... ");
  rtcAvailable = rtc.begin(Wire);
  if (rtcAvailable) {
    Serial.println("OK (I2C RV8803)");
    if (rtc.lostPower()) {
      Serial.println("RTC lost power: its time is ignored until it is set again");
    }
    // Load time from I2C RTC on startup
    rtc.updateSystemTime();
  } else {
    Serial.println("I2C RTC not found - using ESP32 built-in RTC");
    // ESP32 RTC will be used by default (time() calls)
    // Time will be set from NTP when online or manually via DATETIME command
  }
  
  // Initialize temperature/humidity sensor (also when disabled, so it can be enabled later)
  Serial.print("Initializing HDC2010... ");
  tempSensorAvailable = tempHumiditySensor.begin(Wire);
  Serial.println(tempSensorAvailable ? "OK" : "Not found");
  
  FastLED.addLeds<WS2811, LED_STRIP_PIN, GRB>(leds, LED_STRIP_MAX_NUM_LEDS).setCorrection( TypicalLEDStrip );
  //FastLED.addLeds<WS2812B, LED_STRIP_PIN>(leds, sysSetupStruc.ledCount);
  FastLED.setBrightness(sysSetupStruc.ambLightBrightness);
  
  // Initialize LED effects
  initLEDEffects(leds, sysSetupStruc.ledCount);
  
  // Start LED animation in separate FreeRTOS task
  startLEDAnimationTask();

  vfd.writeStringUniverslaChrTab(" HELLO", 0);
  Serial.println("System Setup Data:");
  Serial.print("FirstStart: ");
  Serial.println(sysSetupStruc.FirstStart);
  Serial.print("SSID: ");
  Serial.println(sysSetupStruc.ssid);
  Serial.print("SSID LENGTH:  ");
  Serial.println(strlen(sysSetupStruc.ssid));
  Serial.print("PASS LENGTH:  ");
  Serial.println(strlen(sysSetupStruc.pass));
  #ifdef ESP32
    digitalWrite(LED_HTTP, LOW);

    for (int i = 0; i < 3; i++)
    {
      digitalWrite(LED_WIFI, HIGH);
      delay(200);
      digitalWrite(LED_WIFI, LOW);
      delay(200);
    }
  #endif
  Serial.println("Setup complete.");
  
  // Skip WiFi setup if already in offline mode (e.g., FirstStart)
  if (!offlineMode) {
    // Check if SSID is valid before attempting connection
    size_t ssidLen = strlen(sysSetupStruc.ssid);
    bool validSSID = (ssidLen > 0 && ssidLen <= 32);
    
    Serial.println("\n=== WiFi Setup Check ===");
    Serial.print("SSID length: ");
    Serial.println(ssidLen);
    Serial.print("SSID valid: ");
    Serial.println(validSSID ? "YES" : "NO");
    
    if (!validSSID) {
    Serial.println("========================\n");
    Serial.println("[ERROR] SSID is empty or invalid!");
    Serial.println("SSID must be 1-32 characters long.");
    Serial.println("Starting AP mode for configuration...");
    
    vfd.writeStringUniverslaChrTab("NO-SSID", 1);
    delay(1000);
    
    #ifdef ESP32
      digitalWrite(LED_WIFI, LOW);
      digitalWrite(LED_HTTP, HIGH);
    #endif
    offlineMode = true;
    
    setSystemState(STATE_AP_MODE);
    startAPMode();
    
    // If RTC is available, use it for time in offline mode
    // If I2C RTC not available, ESP32 built-in RTC is used automatically
    if (rtcAvailable) {
      rtc.updateSystemTime();
      Serial.println("Time loaded from I2C RTC");
    } else {
      Serial.println("Using ESP32 built-in RTC (set time manually via web interface)");
    }
  } else {
    Serial.println("========================\n");
    Serial.print("Attempting to connect to: ");
    Serial.println(sysSetupStruc.ssid);
    Serial.println("Connecting to WiFi...");
    #ifdef ESP32
      digitalWrite(LED_WIFI, HIGH);
    #endif

    // Set LED state to connecting
    setSystemState(STATE_WIFI_CONNECTING);
    
    WiFi.mode(WIFI_STA);
    WiFi.begin(sysSetupStruc.ssid, sysSetupStruc.pass);

    int attempts = 0;
    const int maxAttempts = 20;

    while (WiFi.status() != WL_CONNECTED && attempts < maxAttempts)
    {
      delay(500);
      Serial.print(".");
      attempts++;
    }

    if (WiFi.status() != WL_CONNECTED)
    {
      Serial.println("\nWiFi connection failed! Starting AP mode...");
      #ifdef ESP32
        digitalWrite(LED_WIFI, LOW);
        digitalWrite(LED_HTTP, HIGH);
      #endif
      offlineMode = true;
      wifiFallback = true;
      
      setSystemState(STATE_AP_MODE);
      startAPMode();
      
      // If RTC is available, use it for time in offline mode
      // If I2C RTC not available, ESP32 built-in RTC is used automatically
      if (rtcAvailable) {
        rtc.updateSystemTime();
        Serial.println("Time loaded from I2C RTC");
      } else {
        Serial.println("Using ESP32 built-in RTC (set time manually via web interface)");
      }
    }
    else
    {
      Serial.println("\nWiFi connected.");
      offlineMode = false;
      
      // Show connection success animation for 1.5 seconds
      setSystemState(STATE_WIFI_CONNECTED);
      delay(1500);
    }
  }
  }  // End of if (!offlineMode)
  
  #ifdef ESP32
    digitalWrite(LED_WIFI, LOW);
    digitalWrite(LED_HTTP, LOW);
  #endif
  Serial.print("IP Address: ");
  Serial.println(WiFi.localIP());
  serverConfigured.begin();

  // Configure NTP only if not in offline mode
  configureNtp();
  if (!offlineMode && sysSetupStruc.ntpEN) {
    Serial.print("NTP server: ");
    Serial.println(ntpServers[sysSetupStruc.ntpServerIndex]);
    Serial.println("Performing initial NTP sync...");
    bool synced = false;
    for (int retries = 0; retries < 5 && !synced; retries++) {
      synced = syncNtpNow();
      if (!synced) delay(1000);
    }
    
    ntpUpdateTimer = millis();
    ntpUpdateInterval = synced ? NTP_UPDATE_INTERVAL : NTP_RETRY_INTERVAL;
    if (synced) {
      Serial.println("Initial NTP sync successful!");
    } else {
      Serial.println("Initial NTP sync failed! Will retry in loop.");
      setSystemState(STATE_ERROR);
      delay(2000);  // Show error indication for 2 seconds
      setSystemState(STATE_NORMAL);
    }
  } else {
    Serial.println("NTP disabled");
  }

  // Display IP address on VFD
  vfd.writeStringUniverslaChrTab("                ", 0);
  if (!offlineMode) {
    IPAddress ip = WiFi.localIP();
    char ipPart[7];
    sprintf(ipPart, "-%d", ip[0]);
    vfd.writeStringUniverslaChrTab(ipPart, 0);
    delay(500);
    sprintf(ipPart, "-%d", ip[1]);
    vfd.writeStringUniverslaChrTab(ipPart, 0);
    delay(500);
    sprintf(ipPart, "-%03d", ip[2]);
    vfd.writeStringUniverslaChrTab(ipPart, 0);
    delay(500);
    sprintf(ipPart, "-%03d", ip[3]);
    vfd.writeStringUniverslaChrTab(ipPart, 0);
    delay(500);
  } else {
    vfd.writeStringUniverslaChrTab("OFFLINE", 0);
    delay(2000);
  }
  vfd.setBlinkCharData(sysSetupStruc.blinkMask, sysSetupStruc.blinkPosition);
  
  // Always set to normal mode at the end of setup
  // This ensures user LED effects are active regardless of online/offline mode
  setSystemState(STATE_NORMAL);
  Serial.println("Setup complete - LED effects switched to user configuration");
}
uint32_t screenUpdateTimer = 0;

// Local temperature/humidity sensor (optional, may appear or vanish at any time)
void updateLocalSensor() {
  static uint32_t lastRead = 0;
  static uint32_t lastProbe = 0;
  static uint8_t failures = 0;

  if (!sysSetupStruc.sensorTemperature) {
    sensorTemp = NAN;
    sensorHum = -1;
    return;
  }

  if (!tempSensorAvailable) {
    if (millis() - lastProbe >= SENSOR_PROBE_MS) {
      lastProbe = millis();
      tempSensorAvailable = tempHumiditySensor.begin(Wire);
    }
    return;
  }

  if (lastRead != 0 && millis() - lastRead < LOCAL_SENSOR_UPDATE_MS) return;
  lastRead = millis();

  float temp, hum;
  if (tempHumiditySensor.read(temp, hum)) {
    failures = 0;
    sensorTemp = temp;
    sensorHum = (int)hum;
    
    Serial.print("Sensor: Temp=");
    Serial.print(sensorTemp);
    Serial.print("C, Humidity=");
    Serial.print(sensorHum);
    Serial.println("%");
  } else if (++failures >= 3) {
    failures = 0;
    tempSensorAvailable = false; // shows "--" and probes again later
    sensorTemp = NAN;
    sensorHum = -1;
    Serial.println("Sensor lost");
  }
}

// Update sensor readings
void updateSensors() {
  static uint32_t lastWeatherUpdate = 0, weatherInterval = 0, lastWeatherOk = 0;
  static uint32_t lastCurrencyUpdate = 0, currencyInterval = 0, lastCurrencyOk = 0;

  updateLocalSensor();

  // Do not keep showing old values forever when the network or the service is gone
  if (!sysSetupStruc.sensorWeatherApi || millis() - lastWeatherOk > 3 * WEATHER_UPDATE_MS) {
    weatherTemp = NAN;
    weatherHum = -1;
    strcpy(weatherCond, "--");
  }
  if (!sysSetupStruc.sensorCurrency || millis() - lastCurrencyOk > 3 * CURRENCY_UPDATE_MS) {
    currencyEUR = currencyUSD = currencyBTC = NAN;
  }
  if (!sysSetupStruc.sensorWeatherApi) weatherInterval = 0;
  if (!sysSetupStruc.sensorCurrency) currencyInterval = 0;
  if (currencyRefreshRequested) {
    currencyRefreshRequested = false;
    currencyInterval = 0;
    currencyEUR = currencyUSD = currencyBTC = NAN;
  }

  if (!isInternetAvailable()) {
    return;
  }

  if (sysSetupStruc.sensorWeatherApi && millis() - lastWeatherUpdate >= weatherInterval) {
    lastWeatherUpdate = millis();
    if (fetchWeatherData()) {
      lastWeatherOk = millis();
      weatherInterval = WEATHER_UPDATE_MS;
    } else {
      weatherInterval = FETCH_RETRY_MS;
      Serial.println("Weather update failed, will retry");
    }
  }

  if (sysSetupStruc.sensorCurrency && millis() - lastCurrencyUpdate >= currencyInterval) {
    lastCurrencyUpdate = millis();
    if (fetchCurrencyRates()) {
      lastCurrencyOk = millis();
      currencyInterval = CURRENCY_UPDATE_MS;
    } else {
      currencyInterval = FETCH_RETRY_MS;
      Serial.println("Currency update failed, will retry");
    }
  }
}

// In fallback AP mode keep trying the saved network (e.g. the router boots slower than the clock)
void retryWiFiFromAP() {
  static uint32_t lastAttempt = 0;
  static bool connecting = false;

  if (!wifiFallback) return;

  if (!connecting) {
    if (millis() - lastAttempt < WIFI_RETRY_MS) return;
    lastAttempt = millis();
    if (WiFi.softAPgetStationNum() > 0) return; // somebody is configuring the clock
    Serial.println("Retrying the saved WiFi network...");
    WiFi.mode(WIFI_AP_STA);
    WiFi.begin(sysSetupStruc.ssid, sysSetupStruc.pass);
    connecting = true;
  } else if (WiFi.status() == WL_CONNECTED) {
    connecting = false;
    wifiFallback = false;
    offlineMode = false;
    stopAPMode();
    Serial.print("WiFi connected. IP Address: ");
    Serial.println(WiFi.localIP());
    configureNtp();
    ntpUpdateTimer = millis();
    ntpUpdateInterval = 2000;
  } else if (millis() - lastAttempt > WIFI_CONNECT_MS) {
    connecting = false;
    WiFi.disconnect();
    WiFi.mode(WIFI_AP);
  }
}

// Sync time with I2C RTC (if available)
void syncRTCTime() {
  static uint32_t lastRTCSync = 0;
  
  // Every hour: NTP-disciplined system time -> RTC, otherwise RTC -> system time
  if (rtcAvailable && millis() - lastRTCSync > 3600000) {
    lastRTCSync = millis();
    
    if (!offlineMode && sysSetupStruc.ntpEN) {
      time_t now = time(nullptr);
      struct tm current;
      localtime_r(&now, &current);
      if (current.tm_year + 1900 >= 2024) {
        rtc.setFromSystemTime();
        Serial.println("I2C RTC updated from system time");
      }
    } else if (rtc.updateSystemTime()) {
      Serial.println("System time updated from I2C RTC");
    }
  }
}

void loop()
{
  #ifdef ESP8266
    ESP.wdtFeed();
  #endif
  
  // For ESP8266, update LED effects in main loop (no FreeRTOS task)
  #ifdef ESP8266
    static uint32_t lastLedUpdate = 0;
    if (millis() - lastLedUpdate >= 20) {  // 50Hz update rate
      updateLEDEffect();
      lastLedUpdate = millis();
    }
  #endif
  
  if (millis() - screenUpdateTimer > 500)
  {
    screenUpdateTimer = millis();
    blinkingDot = !blinkingDot;
    
    time_t now;
    time(&now);
    localtime_r(&now, &timeinfo);

    // Auto-brightness control based on time
    if (sysSetupStruc.sensorAutoBrightness) {
      int hour = timeinfo.tm_hour;
      // Night mode: 21:00 - 7:00 = brightness 1, otherwise = 7
      uint8_t autoBrightness = (hour >= 21 || hour < 7) ? 1 : 7;
      vfd.setBrightness(autoBrightness);
    } else {
      // Use manual brightness setting
      vfd.setBrightness(sysSetupStruc.displayBrightness);
    }

    if (!screeenUpdateRestricted)
    {
      if (!sysSetupStruc.displayFormatEnable[currentScreenIndex] ||
          millis() - screenSwitchTimer > (sysSetupStruc.displayFormatTime[currentScreenIndex] * 1000UL)) {
        screenSwitchTimer = millis();
        
        int startIndex = currentScreenIndex;
        do {
          currentScreenIndex = (currentScreenIndex + 1) % 3;
        } while (!sysSetupStruc.displayFormatEnable[currentScreenIndex] && currentScreenIndex != startIndex);
      }
      
      if (sysSetupStruc.displayFormatEnable[currentScreenIndex] && strlen(sysSetupStruc.displayFormat[currentScreenIndex]) > 0) {
        String displayText = parseDisplayFormat(
          String(sysSetupStruc.displayFormat[currentScreenIndex]), 
          timeinfo, 
          // *TEMP* / *HUM*: local sensor first, otherwise the Weather API if the user enabled it
          isnan(sensorTemp) ? weatherTemp : sensorTemp, sensorPress,
          sensorHum < 0 ? weatherHum : sensorHum,
          weatherTemp, weatherCond,
          currencyEUR, currencyUSD, currencyBTC
        );
        
          vfd.blinkState(sysSetupStruc.displayFormatBlink[currentScreenIndex] ? blinkingDot : 0, sysSetupStruc.displayFormatBlink[currentScreenIndex]);
        
        vfd.writeStringUniverslaChrTab(displayText.c_str(), 0);
      } else {
        vfd.writeStringUniverslaChrTab("", 0); // nothing enabled: blank, not a frozen picture
      }
    }
  }

  retryWiFiFromAP();

  if (errorShownAt != 0 && millis() - errorShownAt > 2000) {
    errorShownAt = 0;
    if (getSystemState() == STATE_ERROR) setSystemState(STATE_NORMAL);
  }

  // Only update NTP if online and NTP client is initialized
  if (sysSetupStruc.ntpEN && isInternetAvailable() && timeClient != nullptr &&
      millis() - ntpUpdateTimer > ntpUpdateInterval)
  {
    ntpUpdateTimer = millis();
    Serial.println("Updating time from NTP server...");
    bool synced = syncNtpNow();
    Serial.println(synced ? "NTP update successful" : "NTP update failed!");
    ntpUpdateInterval = synced ? NTP_UPDATE_INTERVAL : NTP_RETRY_INTERVAL;
    if (!synced) {
      setSystemState(STATE_ERROR); // indication only, the clock keeps running
      errorShownAt = millis() | 1;
    }
  }

  // Update sensors
  updateSensors();
  
  // Sync RTC time
  syncRTCTime();

  // Handle AP mode DNS requests if active (for captive portal)
  if (isAPModeActive()) {
    getDNSServer().processNextRequest();
    yield();  // Allow WiFi stack to process
  }

  WiFiClient client = serverConfigured.available();
  if (client)
  {
    if (offlineMode) {
      Serial.println("New AP client connected");
    }
    
    // The server handles one client at a time and the clock stands still meanwhile,
    // so a silent connection (browsers open spare ones) is dropped quickly
    uint32_t timeout = offlineMode ? 10000 : 5000;
    uint32_t idleTimeout = offlineMode ? 3000 : 1000;
    client.setTimeout(timeout);
    
    String currentLine = "";
    String header = "";
    header.reserve(512);  // Pre-allocate memory to avoid fragmentation
    uint32_t startTime = millis();
    uint32_t lastByteTime = startTime;
    
    while (client.connected())
    {
      // Timeout check
      if (millis() - startTime > timeout || millis() - lastByteTime > idleTimeout) {
        break;
      }
      
      if (client.available())
      {
        char c = client.read();
        lastByteTime = millis();
        header += c;
        if (header.length() > 4096) break;

        if (c == '\n')
        {
          if (currentLine.length() == 0)
          {
            if (header.indexOf("GET /") >= 0){
              int endOfFirstLine = header.indexOf('\r');
              if (endOfFirstLine == -1) endOfFirstLine = header.indexOf('\n');
              String requestLine = header.substring(0, endOfFirstLine);
              if (requestLine.indexOf("WIFI:SAVE") >= 0) requestLine = "GET /cmd=WIFI:SAVE=<hidden>";
              Serial.println(requestLine);
            }
            
            // Process HTTP command
            processHTTPCommand(client, header, vfd, rtc, tempHumiditySensor, rtcAvailable, screeenUpdateRestricted);
            break;
          }
          else
          {
            currentLine = "";
          }
        }
        else if (c != '\r')
        {
          currentLine += c;
        }
      }
      else
      {
        delay(1);
      }
    }
    
    // Ensure all data is sent before closing
    client.flush();
    delay(1);  // Give WiFi stack time to finish transmission
    client.stop();
    
    if (offlineMode) {
      delay(10);  // Small delay in AP mode for stability
    }
  }
}
