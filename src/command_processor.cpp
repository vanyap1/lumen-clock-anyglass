#include "command_processor.h"
#include "display_utils.h"
#include "led_effects.h"
#include "network_utils.h"
#include <EEPROM.h>
#include <ArduinoJson.h>

#ifdef ESP32
  #include <Update.h>
#elif defined(ESP8266)
  #include <Updater.h>
#endif

#include <NTPClient.h>
#include <sys/time.h>
#include <Wire.h>
#include "FastLED.h"
#include "WebRoot/html_page.h"
#include "WebRoot/scripts.h"
#include "WebRoot/styles.h"
#include "WebRoot/images.h"

extern SystemSetup sysSetupStruc;
extern char weatherCond[16];
extern bool offlineMode;
extern const char *ntpServers[];
extern NTPClient *timeClient;
extern WiFiUDP *ntpUDP;
extern uint32_t customCharData[96];
extern CRGB leds[];
extern bool currencyRefreshRequested;
void sanitizeCharTable(uint32_t *table);
void configureNtp();
bool syncNtpNow();
extern float sensorTemp;
extern int sensorPress;
extern int sensorHum;
extern float weatherTemp;
extern int weatherHum;
extern float currencyEUR;
extern float currencyUSD;
extern float currencyBTC;

void sendHTTPHeader(WiFiClient& client, int statusCode, const char* contentType) {
  switch (statusCode) {
    case 200:
      client.println("HTTP/1.1 200 OK");
      break;
    case 400:
      client.println("HTTP/1.1 400 Bad Request");
      break;
    case 404:
      client.println("HTTP/1.1 404 Not Found");
      break;
    case 500:
      client.println("HTTP/1.1 500 Internal Server Error");
      break;
    case 501:
      client.println("HTTP/1.1 501 Not Implemented");
      break;
    default:
      client.println("HTTP/1.1 200 OK");
      break;
  }
  client.print("Content-type:");
  client.println(contentType);
  client.println("Connection: close");
  client.println();
}

void sendHTTPHeaderWithLength(WiFiClient& client, int statusCode, const char* contentType, size_t contentLength) {
  switch (statusCode) {
    case 200:
      client.println("HTTP/1.1 200 OK");
      break;
    case 400:
      client.println("HTTP/1.1 400 Bad Request");
      break;
    case 404:
      client.println("HTTP/1.1 404 Not Found");
      break;
    case 500:
      client.println("HTTP/1.1 500 Internal Server Error");
      break;
    default:
      client.println("HTTP/1.1 200 OK");
      break;
  }
  client.print("Content-type:");
  client.println(contentType);
  client.print("Content-Length: ");
  client.println(contentLength);
  client.println("Connection: close");
  client.println();
}

void sendOKResponse(WiFiClient& client, const char* message) {
  sendHTTPHeader(client, 200, "text/plain");
  client.println(message);
}

void sendJSONHeader(WiFiClient& client) {
  sendHTTPHeader(client, 200, "application/json");
}

void sendHTMLHeader(WiFiClient& client) {
  sendHTTPHeader(client, 200, "text/html");
}

void sendCSSHeader(WiFiClient& client) {
  sendHTTPHeader(client, 200, "text/css");
}

void sendJSHeader(WiFiClient& client) {
  sendHTTPHeader(client, 200, "text/javascript");
}

void sendBinaryHeader(WiFiClient& client, const char* contentType) {
  sendHTTPHeader(client, 200, contentType);
}

void sendErrorResponse(WiFiClient& client, int statusCode, const char* message) {
  sendHTTPHeader(client, statusCode, "text/plain");
  client.println(message);
}

bool processHTTPCommand(WiFiClient& client, String& header, 
                       PT63XX& vfd, RV8803& rtc, HDC2010& tempHumiditySensor,
                       bool rtcAvailable, bool& screeenUpdateRestricted) {
  
  // Route on the request line only: other headers (Referer etc.) must not match commands
  int lineEnd = header.indexOf('\r');
  if (lineEnd < 0) lineEnd = header.indexOf('\n');
  String headerFields = header.substring(lineEnd);
  header.remove(lineEnd);
  
  // Handle captive portal detection requests from various platforms
  if (offlineMode) {
    // Check for captive portal detection URLs
    if (header.indexOf("GET /generate_204") >= 0 ||      // Android
        header.indexOf("GET /gen_204") >= 0 ||            // Android alternative
        header.indexOf("GET /hotspot-detect.html") >= 0 || // iOS/macOS
        header.indexOf("GET /library/test/success.html") >= 0 || // iOS alternative
        header.indexOf("GET /connecttest.txt") >= 0 ||     // Windows
        header.indexOf("GET /ncsi.txt") >= 0 ||            // Windows
        header.indexOf("GET /redirect") >= 0 ||            // Generic
        header.indexOf("GET /success.txt") >= 0 ||         // Various devices
        header.indexOf("GET /canonical.html") >= 0) {      // Ubuntu
      
      Serial.print("Captive portal request: ");
      String path = header.substring(header.indexOf("GET ") + 4, header.indexOf(" HTTP"));
      Serial.println(path);
      
      // For connecttest.txt, return text response
      if (header.indexOf("/connecttest.txt") >= 0 || header.indexOf("/ncsi.txt") >= 0) {
        client.println("HTTP/1.1 200 OK");
        client.println("Content-Type: text/plain");
        client.println("Content-Length: 22");
        client.println("Connection: close");
        client.println();
        client.print("Microsoft Connect Test");
        client.flush();
        return true;
      }
      
      // For success.txt, return OK
      if (header.indexOf("/success.txt") >= 0) {
        client.println("HTTP/1.1 200 OK");
        client.println("Content-Type: text/plain");
        client.println("Content-Length: 7");
        client.println("Connection: close");
        client.println();
        client.print("success");
        client.flush();
        return true;
      }
      
      // For Android generate_204, return proper response
      if (header.indexOf("/generate_204") >= 0 || header.indexOf("/gen_204") >= 0) {
        client.println("HTTP/1.1 302 Found");
        client.println("Location: http://192.168.4.1/");
        client.println("Cache-Control: no-cache, no-store, must-revalidate");
        client.println("Connection: close");
        client.println();
        client.flush();
        return true;
      }
      
      // For all others, redirect to main page
      client.println("HTTP/1.1 302 Found");
      client.println("Location: http://192.168.4.1/");
      client.println("Cache-Control: no-cache");
      client.println("Connection: close");
      client.println();
      client.flush();
      return true;
    }
  }
  
  if (header.indexOf("GET /cmd=GET:SETTINGS?") >= 0) {
    sendJSONHeader(client);

    StaticJsonDocument<1024> jsonDoc;
    
    JsonObject wifi = jsonDoc.createNestedObject("wifi");
    wifi["ssid"] = sysSetupStruc.ssid;
    wifi["security"] = 0; // WPA2
    
    JsonObject ntp = jsonDoc.createNestedObject("ntp");
    ntp["server"] = sysSetupStruc.ntpServerIndex;
    ntp["enabled"] = sysSetupStruc.ntpEN ? true : false;
    
    // Send timezone as hour offset (-12..+12)
    jsonDoc["timezone"] = sysSetupStruc.ntpTimeZone;
    JsonArray formats = jsonDoc.createNestedArray("formats");
    for (int i = 0; i < 3; i++) {
      JsonObject format = formats.createNestedObject();
      format["text"] = sysSetupStruc.displayFormat[i];
      format["time"] = sysSetupStruc.displayFormatTime[i];
      format["enabled"] = sysSetupStruc.displayFormatEnable[i];
      format["blink"] = sysSetupStruc.displayFormatBlink[i];
    }
    
    JsonObject blink = jsonDoc.createNestedObject("blink");
    char maskStr[16];
    sprintf(maskStr, "0x%X", sysSetupStruc.blinkMask);
    blink["mask"] = maskStr;
    blink["position"] = sysSetupStruc.blinkPosition;
    blink["screenDriver"] = sysSetupStruc.screenDriver;
    blink["screenDirection"] = sysSetupStruc.screenDirection;

    JsonObject sensors = jsonDoc.createNestedObject("sensors");
    sensors["pressure"] = sysSetupStruc.sensorPressure;
    sensors["temperature"] = sysSetupStruc.sensorTemperature;
    sensors["autobrightness"] = sysSetupStruc.sensorAutoBrightness;
    sensors["weatherapi"] = sysSetupStruc.sensorWeatherApi;
    sensors["currency"] = sysSetupStruc.sensorCurrency;
    
    jsonDoc["myCurrency"] = sysSetupStruc.myCurrency;
    
    JsonObject display = jsonDoc.createNestedObject("display");
    display["brightness"] = sysSetupStruc.displayBrightness;

    JsonObject led = jsonDoc.createNestedObject("led");
    
    JsonObject ledColor = led.createNestedObject("color");
    ledColor["r"] = sysSetupStruc.ambLightColr[0];
    ledColor["g"] = sysSetupStruc.ambLightColr[1];
    ledColor["b"] = sysSetupStruc.ambLightColr[2];
    
    led["brightness"] = sysSetupStruc.ambLightBrightness;
    led["count"] = sysSetupStruc.ledCount;
    led["effect"] = sysSetupStruc.ledEffect;
    
    String jsonResponse;
    serializeJson(jsonDoc, jsonResponse);
    client.println(jsonResponse);
    return true;
  }
  
  else if (header.indexOf("POST /cmd=FIRMWARE") >= 0) {
    #ifdef ESP32
      Serial.println("Starting OTA firmware update...");
      
      int contentLength = 0;
      int headerStart = headerFields.indexOf("Content-Length: ");
      if (headerStart != -1) {
        headerStart += 16; 
        int headerEnd = headerFields.indexOf('\r', headerStart);
        if (headerEnd == -1) headerEnd = headerFields.indexOf('\n', headerStart);
        String lengthStr = headerFields.substring(headerStart, headerEnd);
        contentLength = lengthStr.toInt();
      }

      Serial.print("Expected firmware size: ");
      Serial.print(contentLength);
      Serial.println(" bytes");
      
      if (contentLength > 0) {
        if (!Update.begin(contentLength)) {
          Serial.println("Not enough space for OTA update");
          sendErrorResponse(client, 500, "Not enough space");
        } else {
          size_t written = 0;
          uint8_t buffer[4096]; // Increased buffer size for faster OTA
          uint32_t lastChunkTime = millis();
          
          while (written < (size_t)contentLength && client.connected()) {
            size_t available = client.available();
            if (available) {
              size_t toRead = min(available, sizeof(buffer));
              size_t bytesRead = client.read(buffer, toRead);
              lastChunkTime = millis();
              
              if (Update.write(buffer, bytesRead) != bytesRead) {
                Serial.println("Write error during OTA update");
                Update.abort();
                break;
              }
              
              written += bytesRead;
              
              if (written % 10240 == 0 || written == (size_t)contentLength) {
                Serial.print("Progress: ");
                Serial.print((written * 100) / contentLength);
                Serial.println("%");
              }
            } else {
              if (millis() - lastChunkTime > 15000) {
                Serial.println("OTA upload timed out while waiting for data");
                Update.abort();
                break;
              }
              delay(2);
            }
          }
          
          if (written == (size_t)contentLength) {
            if (Update.end(true)) {
              Serial.println("OTA update completed successfully");

              const char* successMessage = "Firmware updated successfully. Device will reboot now.";
              sendHTTPHeaderWithLength(client, 200, "text/plain", strlen(successMessage) + 2);
              client.println(successMessage);
              client.flush();
              client.stop();

              screeenUpdateRestricted = true;
              vfd.clearDisplay();
              vfd.writeStringUniverslaChrTab("UPDATED", 0);

              delay(1800);
              ESP.restart();
            } else {
              Serial.print("Update end error: ");
              Serial.println(Update.getError());
              
              sendHTTPHeader(client, 500, "text/plain");
              client.print("Update error: ");
              client.println(Update.getError());
            }
          } else {
            Serial.println("Incomplete firmware upload");
            
            sendErrorResponse(client, 400, "Incomplete firmware data");
          }
        }
      } else {
        sendErrorResponse(client, 400, "Invalid content length");
      }
    #else
      // ESP8266 - OTA not supported via web interface
      Serial.println("OTA firmware update not supported on ESP8266");
      sendErrorResponse(client, 501, "OTA update not supported on this controller");
    #endif
    return true;
  }
  
  else if (header.indexOf("POST /cmd=LOAD") >= 0) {
    Serial.println("Receiving character table data...");
    
    // Receive into a temporary buffer so a broken upload cannot damage the current table
    uint32_t received[96];
    const int expectedBytes = sizeof(received);
    int lengthPos = headerFields.indexOf("Content-Length: ");
    int declared = (lengthPos >= 0) ? headerFields.substring(lengthPos + 16).toInt() : -1;
    int bytesRead = 0;
    
    unsigned long startTime = millis();
    while (declared == expectedBytes && bytesRead < expectedBytes && (millis() - startTime < 5000)) {
      if (client.available()) {
        ((uint8_t*)received)[bytesRead++] = client.read();
      }
    }
    
    if (bytesRead == expectedBytes) {
      sanitizeCharTable(received);
      memcpy(sysSetupStruc.customCharData, received, sizeof(received));
      memcpy(customCharData, received, sizeof(received));
      EEPROM.put(0, sysSetupStruc);
      EEPROM.commit();
      
      Serial.println("Character table loaded successfully");
      sendOKResponse(client, "Character table loaded successfully");
    } else {
      Serial.println("Character table rejected: wrong size");
      sendErrorResponse(client, 400, "Error: character table must be exactly 384 bytes");
    }
    return true;
  }
  
  else if (header.indexOf("POST /submit") >= 0) {
    String requestBody = "";
    while (client.available()) {
      char c = client.read();
      requestBody += c;
    }
    Serial.println(requestBody);
    StaticJsonDocument<500> jsonDoc;
    deserializeJson(jsonDoc, requestBody);
    if (jsonDoc.containsKey("demoConf")) {
      sysSetupStruc.screenDemoMode = jsonDoc["demoConf"];
    }
    if (jsonDoc.containsKey("ntpServer")) {
      int index = jsonDoc["ntpServer"];
      if (index >= 0 && index < NTP_SERVER_COUNT) sysSetupStruc.ntpServerIndex = index;
    }
    if (jsonDoc.containsKey("timezone")) {
      sysSetupStruc.ntpTimeZone = constrain((int)jsonDoc["timezone"], -12, 14);
    }
    configureNtp();
    syncNtpNow();
    if (jsonDoc.containsKey("manualTime")) {
      sysSetupStruc.ntpEN = (jsonDoc["manualTime"] == "on") ? 1 : 0;
    }
    if (jsonDoc.containsKey("ambiLightColor")) {
      String color = jsonDoc["ambiLightColor"];
      sysSetupStruc.ambLightColr[0] = strtol(color.substring(1, 3).c_str(), NULL, 16);
      sysSetupStruc.ambLightColr[1] = strtol(color.substring(3, 5).c_str(), NULL, 16);
      sysSetupStruc.ambLightColr[2] = strtol(color.substring(5, 7).c_str(), NULL, 16);
    }
    if (jsonDoc.containsKey("brightness")) {
      sysSetupStruc.ambLightBrightness = jsonDoc["brightness"];
    }
    if (jsonDoc.containsKey("ambiLight")) {
      sysSetupStruc.ambLightEnable = (jsonDoc["ambiLight"] == "on") ? 1 : 0;
    }
    EEPROM.put(0, sysSetupStruc);
    EEPROM.commit();
    sendOKResponse(client, "Settings updated");
    return true;
  }
  else if (header.indexOf("GET / ") >= 0) {
    screeenUpdateRestricted = false;
    
    // Small delay to ensure client is ready (helps with captive portal detection)
    delay(10);
    
    // Check if client is still connected before sending
    if (!client.connected()) {
      Serial.println("Client disconnected before sending response");
      return false;
    }
    
    // Calculate content length once
    #ifdef ESP8266
      size_t contentLength = strlen_P(index_html);
    #else
      size_t contentLength = strlen(index_html);
    #endif
    sendHTTPHeaderWithLength(client, 200, "text/html", contentLength);
    
    // Use smaller chunks in offline/AP mode for better mobile device compatibility
    #ifdef ESP8266
      // ESP8266: Read from PROGMEM using a buffer
      const size_t chunkSize = offlineMode ? 512 : 1024;  // Smaller buffer for ESP8266
      uint8_t buffer[chunkSize];
      size_t remaining = contentLength;
      size_t offset = 0;
      
      while (remaining > 0 && client.connected()) {
        size_t toRead = (remaining > chunkSize) ? chunkSize : remaining;
        memcpy_P(buffer, index_html + offset, toRead);
        size_t sent = client.write(buffer, toRead);
        
        if (sent == 0) {
          Serial.println("Client disconnected during transfer");
          break;
        }
        
        offset += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
          if (offlineMode) delay(5);
        }
      }
    #else
      // ESP32: Direct pointer access
      const char* ptr = index_html;
      size_t remaining = contentLength;
      const size_t chunkSize = offlineMode ? 512 : 2048;
      
      while (remaining > 0 && client.connected()) {
        size_t toSend = (remaining > chunkSize) ? chunkSize : remaining;
        size_t sent = client.write((const uint8_t*)ptr, toSend);
        
        if (sent == 0) {
          Serial.println("Client disconnected during transfer");
          break;
        }
        
        ptr += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
          if (offlineMode) delay(5);
        }
      }
    #endif
    
    if (remaining == 0) {
      client.flush();
    }
    return true;
  }
  else if (header.indexOf("GET /chargen") >= 0) {
    delay(10);
    
    if (!client.connected()) {
      Serial.println("Client disconnected before sending chargen");
      return false;
    }
    
    #ifdef ESP8266
      size_t contentLength = strlen_P(charGen);
    #else
      size_t contentLength = strlen(charGen);
    #endif
    sendHTTPHeaderWithLength(client, 200, "text/html", contentLength);
    
    #ifdef ESP8266
      // ESP8266: Read from PROGMEM using a buffer
      const size_t chunkSize = offlineMode ? 512 : 1024;
      uint8_t buffer[chunkSize];
      size_t remaining = contentLength;
      size_t offset = 0;
      
      while (remaining > 0 && client.connected()) {
        size_t toRead = (remaining > chunkSize) ? chunkSize : remaining;
        memcpy_P(buffer, charGen + offset, toRead);
        size_t sent = client.write(buffer, toRead);
        
        if (sent == 0) break;
        
        offset += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
          if (offlineMode) delay(1);
        }
      }
    #else
      // ESP32: Direct pointer access
      const char* ptr = charGen;
      size_t remaining = contentLength;
      const size_t chunkSize = offlineMode ? 512 : 2048;
      
      while (remaining > 0 && client.connected()) {
        size_t toSend = (remaining > chunkSize) ? chunkSize : remaining;
        size_t sent = client.write((const uint8_t*)ptr, toSend);
        
        if (sent == 0) break;
        
        ptr += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
          if (offlineMode) delay(1);
        }
      }
    #endif
    client.flush();
    return true;
  }
  
  else if (header.indexOf("GET /styles.css") >= 0) {
    delay(10);
    
    if (!client.connected()) {
      return false;
    }
    
    #ifdef ESP8266
      size_t contentLength = strlen_P(commonStyles);
    #else
      size_t contentLength = strlen(commonStyles);
    #endif
    sendHTTPHeaderWithLength(client, 200, "text/css", contentLength);
    
    #ifdef ESP8266
      const size_t chunkSize = offlineMode ? 512 : 1024;
      uint8_t buffer[chunkSize];
      size_t remaining = contentLength;
      size_t offset = 0;
      
      while (remaining > 0 && client.connected()) {
        size_t toRead = (remaining > chunkSize) ? chunkSize : remaining;
        memcpy_P(buffer, commonStyles + offset, toRead);
        size_t sent = client.write(buffer, toRead);
        
        if (sent == 0) break;
        
        offset += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
          if (offlineMode) delay(5);
        }
      }
    #else
      const char* ptr = commonStyles;
      size_t remaining = contentLength;
      const size_t chunkSize = offlineMode ? 512 : 2048;
      
      while (remaining > 0 && client.connected()) {
        size_t toSend = (remaining > chunkSize) ? chunkSize : remaining;
        size_t sent = client.write((const uint8_t*)ptr, toSend);
        
        if (sent == 0) break;
        
        ptr += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
          if (offlineMode) delay(5);
        }
      }
    #endif
    
    if (remaining == 0) {
      client.flush();
    }
    return true;
  }
  
  else if (header.indexOf("GET /commonRest.js") >= 0) {
    delay(10);
    
    if (!client.connected()) {
      return false;
    }
    
    #ifdef ESP8266
      size_t contentLength = strlen_P(commonRest);
    #else
      size_t contentLength = strlen(commonRest);
    #endif
    sendHTTPHeaderWithLength(client, 200, "text/javascript", contentLength);
    
    #ifdef ESP8266
      const size_t chunkSize = offlineMode ? 512 : 1024;
      uint8_t buffer[chunkSize];
      size_t remaining = contentLength;
      size_t offset = 0;
      
      while (remaining > 0 && client.connected()) {
        size_t toRead = (remaining > chunkSize) ? chunkSize : remaining;
        memcpy_P(buffer, commonRest + offset, toRead);
        size_t sent = client.write(buffer, toRead);
        
        if (sent == 0) break;
        
        offset += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
          if (offlineMode) delay(5);
        }
      }
    #else
      const char* ptr = commonRest;
      size_t remaining = contentLength;
      const size_t chunkSize = offlineMode ? 512 : 2048;
      
      while (remaining > 0 && client.connected()) {
        size_t toSend = (remaining > chunkSize) ? chunkSize : remaining;
        size_t sent = client.write((const uint8_t*)ptr, toSend);
        
        if (sent == 0) break;
        
        ptr += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
          if (offlineMode) delay(5);
        }
      }
    #endif
    
    if (remaining == 0) {
      client.flush();
    }
    return true;
  }
  
  else if (header.indexOf("GET /favicon.ico") >= 0) {
    delay(10);
    
    if (!client.connected()) {
      return false;
    }
    
    client.println("HTTP/1.1 200 OK");
    client.println("Content-type:image/x-icon");
    client.print("Content-Length: ");
    client.println(sizeof(favicon_ico));
    client.println("Connection: close");
    client.println("Content-Transfer-Encoding: binary");
    client.println();
    
    // Send favicon in chunks for better stability
    #ifdef ESP8266
      const size_t chunkSize = 512;
      uint8_t buffer[chunkSize];
      size_t remaining = sizeof(favicon_ico);
      size_t offset = 0;
      
      while (remaining > 0 && client.connected()) {
        size_t toRead = (remaining > chunkSize) ? chunkSize : remaining;
        memcpy_P(buffer, favicon_ico + offset, toRead);
        size_t sent = client.write(buffer, toRead);
        
        if (sent == 0) break;
        
        offset += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
        }
      }
    #else
      const uint8_t* ptr = (const uint8_t*)favicon_ico;
      size_t remaining = sizeof(favicon_ico);
      const size_t chunkSize = 512;
      
      while (remaining > 0 && client.connected()) {
        size_t toSend = (remaining > chunkSize) ? chunkSize : remaining;
        size_t sent = client.write(ptr, toSend);
        
        if (sent == 0) break;
        
        ptr += sent;
        remaining -= sent;
        
        if (remaining > 0) {
          yield();
        }
      }
    #endif
    
    if (remaining == 0) {
      client.flush();
    }
    return true;
  }
  
  else if (header.indexOf("GET /cmd=GET_DEVICE_INFO") >= 0) {
    sendHTTPHeader(client, 200, "text/plain");
    uint32_t uptime = millis() / 1000;
    String deviceInfo = String(WiFi.localIP().toString()) + "," +
                        String(80) + "," +
                        String(8080) + "," +
                        "v2.0," +
                        String(uptime / 86400) + "," +
                        String((uptime / 3600) % 24) + "," +
                        String((uptime / 60) % 60) + "," +
                        String(uptime % 60) + "," +
                        String(offlineMode ? "OFFLINE" : "READY");
    client.println(deviceInfo);
    return true;
  }
  
  else if (header.indexOf("GET /cmd=DUMP?") >= 0) {
    client.println("HTTP/1.1 200 OK");
    client.println("Content-type:application/octet-stream");
    client.println("Content-Disposition: attachment; filename=\"chartab.bin\"");
    client.println("Connection: close");
    client.println();
    
    client.write((const uint8_t*)sysSetupStruc.customCharData, sizeof(sysSetupStruc.customCharData));
    
    Serial.println("Custom character table dumped (384 bytes)");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=SEG?") >= 0) {
    sendHTTPHeader(client, 200, "text/plain");
    String dumpData = "";
    if (sysSetupStruc.segmentsBitMask[0] == 0xFF) {
      // Default mapping for 8-segment display (PT6315)
      dumpData = "t0,x,x,x,x,x,x,x,x,x,x,x,x,x,x,a,b,f,g,c,e,d,dp,x,x";
    } else {
      for (int i = 0; i < 96 && sysSetupStruc.segmentsBitMask[i] != '\0'; i++) {
        char byte = (char)sysSetupStruc.segmentsBitMask[i];
        if ((uint8_t)byte == 0xFF) {
          dumpData += 'x';
        } else {
          dumpData += byte;
        }
      }
    }

    Serial.print("SEG response: ");
    Serial.println(dumpData);

    client.println(dumpData);
    return true;
  }
  
  else if (header.indexOf("GET /cmd=SEG=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=SEG=") + strlen("GET /cmd=SEG=");
    String params = header.substring(paramStart, header.indexOf(" ", paramStart));
    params.trim();

    Serial.print("Received SEG command with params: ");
    Serial.println(params);
    
    int len = params.length();
    if (len > 95) len = 95; 
    for (int i = 0; i < len; i++) {
      sysSetupStruc.segmentsBitMask[i] = (uint8_t)params[i];
    }

    sysSetupStruc.segmentsBitMask[len] = '\0';

    EEPROM.put(0, sysSetupStruc);
    EEPROM.commit();

    Serial.print("Segment bitmask updated. Total bytes: ");
    Serial.println(len);

    sendOKResponse(client, "Segment bitmask updated");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=CLOCK") >= 0) {
    screeenUpdateRestricted = false;
    sendOKResponse(client, "Switched to CLOCK mode");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=RESTART") >= 0) {
    sendOKResponse(client, "Restarting device...");
    delay(1000);
    ESP.restart();
    return true;
  }
  
  else if (header.indexOf("GET /cmd=TEXT") >= 0) {
    screeenUpdateRestricted = true;
    int paramStart = header.indexOf("GET /cmd=TEXT") + strlen("GET /cmd=TEXT");
    String textToDisplay = header.substring(paramStart, header.indexOf(" ", paramStart));
    textToDisplay.trim();

    if (textToDisplay.startsWith("%20") || textToDisplay.startsWith(" ")) {
      textToDisplay = textToDisplay.substring(textToDisplay.startsWith("%20") ? 3 : 1);
    }
    
    textToDisplay = urlDecode(textToDisplay);
    
    Serial.print("Displaying text: ");
    Serial.println(textToDisplay);
    vfd.blinkState(0, 0);
    vfd.writeStringUniverslaChrTab(textToDisplay.c_str(), 0);
    sendOKResponse(client, "Text displayed");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=WIFI:SCAN") >= 0) {
    Serial.println("WiFi networks scan requested");
    
    // Check if we need to rescan or use cached results
    bool forceRescan = (header.indexOf("force=1") >= 0);
    int cachedCount = getStoredNetworksCount();
    
    Serial.print("Cached networks count: ");
    Serial.println(cachedCount);
    Serial.print("Force rescan: ");
    Serial.println(forceRescan ? "YES" : "NO");
    
    if (forceRescan || cachedCount == 0) {
      Serial.println("Performing new WiFi scan...");
      SystemState previousState = getSystemState();
      setSystemState(STATE_SCANNING);
      
      scanAndStoreNetworks();
      
      setSystemState(previousState);
    } else {
      Serial.println("Using cached WiFi scan results");
    }
    
    int n = getStoredNetworksCount();
    Serial.print("Networks to send: ");
    Serial.println(n);
    
    sendJSONHeader(client);
    
    client.print("[");
    for (int i = 0; i < n; i++) {
      if (i > 0) client.print(",");
      WiFiScanResult network = getStoredNetwork(i);
      client.print("{\"ssid\":\"");
      String ssidJson = network.ssid;
      ssidJson.replace("\\", "\\\\");
      ssidJson.replace("\"", "\\\"");
      client.print(ssidJson);
      client.print("\",\"rssi\":");
      client.print(network.rssi);
      client.print(",\"secure\":");
      client.print(network.secure ? "true" : "false");
      client.print("}");
    }
    client.print("]");
    client.flush();
    
    Serial.println("WiFi scan results sent");
    
    return true;
  }
  
  else if (header.indexOf("GET /cmd=CHARSET") >= 0) {
    screeenUpdateRestricted = true;
    int paramStart = header.indexOf("GET /cmd=CHARSET") + strlen("GET /cmd=CHARSET");
    String params = header.substring(paramStart, header.indexOf(" ", paramStart));
    params.trim();
    
    if (params.startsWith(",")) {
      params = params.substring(1);
    }
    
    int firstComma = params.indexOf(",");
    int secondComma = params.indexOf(",", firstComma + 1);
    if (firstComma != -1 && secondComma != -1) {
      String posStr = params.substring(0, firstComma);
      String asciiStr = params.substring(firstComma + 1, secondComma);
      String segStr = params.substring(secondComma + 1);
      int position = posStr.toInt();
      int asciiCode = strtol(asciiStr.c_str(), NULL, 16);
      long segments = strtol(segStr.c_str(), NULL, 16);
      Serial.print("Setting char in custom table at pos ");;
      Serial.print(position);
      Serial.print(" with ASCII code ");
      Serial.print(asciiCode);
      Serial.print(" and segments 0x");
      Serial.println(segStr);
      if (asciiCode < 32 || asciiCode > 127) {
        sendErrorResponse(client, 400, "ASCII code must be 0x20..0x7F");
        return true;
      }
      vfd.setCharToCustomTable(asciiCode, segments);
      
      memcpy(sysSetupStruc.customCharData, customCharData, sizeof(customCharData));
      EEPROM.put(0, sysSetupStruc);
      EEPROM.commit();

      sendOKResponse(client, "Character set in custom table");
    } else {
      sendErrorResponse(client, 400, "Invalid parameters");
    }
    return true;
  }
  
  else if (header.indexOf("GET /cmd=CHARTEST") >= 0) {
    screeenUpdateRestricted = true;
    int paramStart = header.indexOf("GET /cmd=CHARTEST") + strlen("GET /cmd=CHARTEST");
    String params = header.substring(paramStart, header.indexOf(" ", paramStart));
    params.trim();
    
    if (params.startsWith(",")) {
      params = params.substring(1);
    }
    
    int firstComma = params.indexOf(",");
    int secondComma = params.indexOf(",", firstComma + 1);
    if (firstComma != -1 && secondComma != -1) {
      String posStr = params.substring(0, firstComma);
      String asciiStr = params.substring(firstComma + 1, secondComma);
      String segStr = params.substring(secondComma + 1);
      int position = posStr.toInt();
      int asciiCode = strtol(asciiStr.c_str(), NULL, 16);
      long segments = strtol(segStr.c_str(), NULL, 16);
      Serial.print("Defining char at pos ");;
      Serial.print(position);
      Serial.print(" with ASCII code ");
      Serial.print(asciiCode);
      Serial.print(" and segments 0x");
      Serial.println(segStr);
      if (position < 0 || position >= vfd.getDigitCount()) {
        sendErrorResponse(client, 400, "Position is outside of the display");
        return true;
      }
      vfd.blinkState(0, 0); // show the glyph exactly as drawn
      vfd.writeRawData(position, segments);

      sendOKResponse(client, "Character defined and displayed");
    } else {
      sendErrorResponse(client, 400, "Invalid parameters");
    }
    return true;
  }
  
  
  
  else if (header.indexOf("GET /cmd=WIFI:SAVE=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=WIFI:SAVE=") + strlen("GET /cmd=WIFI:SAVE=");
    String params = header.substring(paramStart, header.indexOf(" ", paramStart));
    // Split before decoding; the password itself may contain commas
    int firstComma = params.indexOf(",");
    int secondComma = params.lastIndexOf(",");
    if (secondComma == firstComma) secondComma = -1;
    
    if (firstComma != -1 && secondComma != -1) {
      String ssid = urlDecode(params.substring(0, firstComma));
      String password = urlDecode(params.substring(firstComma + 1, secondComma));
      
      Serial.print("Saving SSID: ");
      Serial.println(ssid);
      Serial.print("Password length: ");
      Serial.println(password.length());
      
      ssid.toCharArray(sysSetupStruc.ssid, sizeof(sysSetupStruc.ssid));
      password.toCharArray(sysSetupStruc.pass, sizeof(sysSetupStruc.pass));
      sysSetupStruc.FirstStart = 55;  // Mark as configured
      
      EEPROM.put(0, sysSetupStruc);
      EEPROM.commit();
      
      Serial.println("WiFi settings saved to EEPROM");
      
      sendOKResponse(client, "WiFi settings saved. Device will restart...");
      client.flush();
      client.stop();
      
      Serial.println("Restarting in 2 seconds...");
      delay(2000);
      ESP.restart();
    } else {
      Serial.println("Invalid WIFI:SAVE parameters!");
      sendErrorResponse(client, 400, "Invalid parameters");
    }
    return true;
  }
  
  else if (header.indexOf("GET /cmd=DATETIME,") >= 0) {
    int paramStart = header.indexOf("GET /cmd=DATETIME,") + strlen("GET /cmd=DATETIME,");
    String params = header.substring(paramStart, header.indexOf(" ", paramStart));
    
    int year, month, day, hour, minute, second;
    if (sscanf(params.c_str(), "%d,%d,%d,%d,%d,%d", &year, &month, &day, &hour, &minute, &second) == 6) {
      struct tm manualTime = {};
      manualTime.tm_year = year - 1900;
      manualTime.tm_mon = month - 1;
      manualTime.tm_mday = day;
      manualTime.tm_hour = hour;
      manualTime.tm_min = minute;
      manualTime.tm_sec = second;
      
      time_t t = mktime(&manualTime);
      // mktime() normalises impossible dates, so compare the result with the input
      if (year < 2024 || year > 2099 || month < 1 || month > 12 || manualTime.tm_mday != day ||
          hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        sendErrorResponse(client, 400, "Date or time is out of range (years 2024..2099)");
        return true;
      }
      struct timeval now = { .tv_sec = t, .tv_usec = 0 };
      settimeofday(&now, NULL);  // Sets both ESP32 RTC and system time
      
      // Sync I2C RTC if available
      // ESP32 built-in RTC is already set by settimeofday()
      if (rtcAvailable) {
        rtc.setFromSystemTime();
        Serial.println("I2C RTC updated with manual time");
      } else {
        Serial.println("ESP32 built-in RTC updated with manual time");
      }
      
      Serial.println("Manual time set");
      
      sendOKResponse(client, (sysSetupStruc.ntpEN && !offlineMode)
          ? "Time set, but NTP sync is enabled and will overwrite it"
          : "Time set successfully");
    } else {
      sendErrorResponse(client, 400, "Invalid date format");
    }
    return true;
  }
  
  else if (header.indexOf("GET /cmd=NTP:SERVER=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=NTP:SERVER=") + strlen("GET /cmd=NTP:SERVER=");
    String value = header.substring(paramStart, header.indexOf(" ", paramStart));
    
    int index = value.toInt();
    if (index < 0 || index >= NTP_SERVER_COUNT) {
      sendErrorResponse(client, 400, "Invalid NTP server index");
      return true;
    }
    sysSetupStruc.ntpServerIndex = index;
    configureNtp();
    syncNtpNow();
    
    EEPROM.put(0, sysSetupStruc);
    EEPROM.commit();
    
    Serial.print("NTP server set to: ");
    Serial.println(sysSetupStruc.ntpServerIndex);
    
    sendOKResponse(client, "NTP server updated");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=NTP:ENABLE=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=NTP:ENABLE=") + strlen("GET /cmd=NTP:ENABLE=");
    sysSetupStruc.ntpEN = header.substring(paramStart, header.indexOf(" ", paramStart)).toInt() == 1;
    configureNtp();
    syncNtpNow();
    EEPROM.put(0, sysSetupStruc);
    EEPROM.commit();
    sendOKResponse(client, sysSetupStruc.ntpEN ? "NTP enabled" : "NTP disabled");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=TIMEZONE=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=TIMEZONE=") + strlen("GET /cmd=TIMEZONE=");
    String value = header.substring(paramStart, header.indexOf(" ", paramStart));
    
    // Store timezone as hour offset (-12..+12)
    sysSetupStruc.ntpTimeZone = constrain(value.toInt(), -12, 14);
    configureNtp();
    syncNtpNow();
    // Keep the I2C RTC (local time) in step with the new zone
    if (rtcAvailable && !offlineMode && sysSetupStruc.ntpEN) rtc.setFromSystemTime();
    
    EEPROM.put(0, sysSetupStruc);
    EEPROM.commit();
    
    Serial.print("Timezone set to: ");
    Serial.println(sysSetupStruc.ntpTimeZone);
    
    sendOKResponse(client, "Timezone updated");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=DISPLAY:SCREEN") >= 0) {
    int screenNum = -1;
    if (header.indexOf("GET /cmd=DISPLAY:SCREEN1=") >= 0) {
      screenNum = 0;
    } else if (header.indexOf("GET /cmd=DISPLAY:SCREEN2=") >= 0) {
      screenNum = 1;
    } else if (header.indexOf("GET /cmd=DISPLAY:SCREEN3=") >= 0) {
      screenNum = 2;
    }
    
    if (screenNum != -1) {
      String searchStr = "GET /cmd=DISPLAY:SCREEN" + String(screenNum + 1) + "=";
      int paramStart = header.indexOf(searchStr) + searchStr.length();
      String params = header.substring(paramStart, header.indexOf(" ", paramStart));
      params = urlDecode(params);
      
      int comma3 = params.lastIndexOf(',');
      int comma2 = comma3 > 0 ? params.lastIndexOf(',', comma3 - 1) : -1;
      int comma1 = comma2 > 0 ? params.lastIndexOf(',', comma2 - 1) : -1;
      
      if (comma1 != -1) {
        String format = params.substring(0, comma1);
        format.toCharArray(sysSetupStruc.displayFormat[screenNum], sizeof(sysSetupStruc.displayFormat[screenNum]));
        sysSetupStruc.displayFormatTime[screenNum] = constrain(params.substring(comma1 + 1, comma2).toInt(), 1, 255);
        sysSetupStruc.displayFormatEnable[screenNum] = params.substring(comma2 + 1, comma3).toInt();
        sysSetupStruc.displayFormatBlink[screenNum] = params.substring(comma3 + 1).toInt();
        
        EEPROM.put(0, sysSetupStruc);
        EEPROM.commit();
        
        Serial.print("Display Screen ");
        Serial.print(screenNum + 1);
        Serial.println(" settings saved");
        
        String response = "Screen " + String(screenNum + 1) + " updated";
        sendOKResponse(client, response.c_str());
      } else {
        sendErrorResponse(client, 400, "Invalid parameters");
      }
      return true;
    }
  }
  
  else if (header.indexOf("GET /cmd=BLINK:POINT=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=BLINK:POINT=") + strlen("GET /cmd=BLINK:POINT=");
    String params = header.substring(paramStart, header.indexOf(" ", paramStart));
    
    int comma = params.indexOf(",");
    if (comma != -1) {
      String maskStr = params.substring(0, comma);
      String posStr = params.substring(comma + 1);
      
      int position = posStr.toInt();
      if (position < 0 || position >= vfd.getDigitCount()) {
        sendErrorResponse(client, 400, "Position is outside of the display");
        return true;
      }
      sysSetupStruc.blinkMask = strtoul(maskStr.c_str(), NULL, 16);
      sysSetupStruc.blinkPosition = position;
      vfd.setBlinkCharData(sysSetupStruc.blinkMask, sysSetupStruc.blinkPosition);
      EEPROM.put(0, sysSetupStruc);
      EEPROM.commit();
      
      Serial.print("Blink mask: 0x");
      Serial.print(sysSetupStruc.blinkMask, HEX);
      Serial.print(", position: ");
      Serial.println(sysSetupStruc.blinkPosition);
      
      sendOKResponse(client, "Blink settings updated");
    } else {
      sendErrorResponse(client, 400, "Invalid parameters");
    }
    return true;
  }
  
  else if (header.indexOf("GET /cmd=SCREEN:DRIVER=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=SCREEN:DRIVER=") + strlen("GET /cmd=SCREEN:DRIVER=");
    String value = header.substring(paramStart, header.indexOf(" ", paramStart));
    
    int driverValue = value.toInt();
    if (driverValue >= 0 && driverValue < PT63XX_DRIVER_COUNT) {
      sysSetupStruc.screenDriver = driverValue;
      vfd.setScreenDriver(driverValue);
      EEPROM.put(0, sysSetupStruc);
      EEPROM.commit();
      
      Serial.print("Screen driver set to: ");
      Serial.println(driverValue);
      
      sendOKResponse(client, "Screen driver updated");
    } else {
      sendErrorResponse(client, 400, "Invalid driver value");
    }
    return true;
  }
  
  else if (header.indexOf("GET /cmd=SCREEN:DIRECTION=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=SCREEN:DIRECTION=") + strlen("GET /cmd=SCREEN:DIRECTION=");
    String value = header.substring(paramStart, header.indexOf(" ", paramStart));
    
    bool directionValue = (value.toInt() != 0);
    sysSetupStruc.screenDirection = directionValue;
    vfd.setScreenDirection(directionValue);
    EEPROM.put(0, sysSetupStruc);
    EEPROM.commit();
    
    Serial.print("Screen direction set to: ");
    Serial.println(directionValue ? "reversed" : "normal");
    
    sendOKResponse(client, "Screen direction updated");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=SENSOR:") >= 0) {
    String sensorType = "";
    bool* sensorPtr = nullptr;
    bool hasSpecialLogic = false;
    
    if (header.indexOf("SENSOR:PRESSURE=") >= 0) {
      sensorType = "PRESSURE";
      sensorPtr = &sysSetupStruc.sensorPressure;
    } else if (header.indexOf("SENSOR:TEMPERATURE=") >= 0) {
      sensorType = "TEMPERATURE";
      sensorPtr = &sysSetupStruc.sensorTemperature;
    } else if (header.indexOf("SENSOR:AUTOBRIGHTNESS=") >= 0) {
      sensorType = "AUTOBRIGHTNESS";
      sensorPtr = &sysSetupStruc.sensorAutoBrightness;
      hasSpecialLogic = true;
    } else if (header.indexOf("SENSOR:WEATHERAPI=") >= 0) {
      sensorType = "WEATHERAPI";
      sensorPtr = &sysSetupStruc.sensorWeatherApi;
    } else if (header.indexOf("SENSOR:CURRENCY=") >= 0) {
      sensorType = "CURRENCY";
      sensorPtr = &sysSetupStruc.sensorCurrency;
    }
    
    if (sensorPtr != nullptr) {
      String searchStr = "GET /cmd=SENSOR:" + sensorType + "=";
      int paramStart = header.indexOf(searchStr) + searchStr.length();
      String value = header.substring(paramStart, header.indexOf(" ", paramStart));
      
      *sensorPtr = (value.toInt() == 1);
      
      if (hasSpecialLogic && sensorType == "AUTOBRIGHTNESS") {
        if (sysSetupStruc.sensorAutoBrightness) {
          time_t now;
          time(&now);
          struct tm timeinfo;
          localtime_r(&now, &timeinfo);
          int hour = timeinfo.tm_hour;
          vfd.setBrightness((hour >= 21 || hour < 7) ? 1 : 7);
        } else {
          vfd.setBrightness(sysSetupStruc.displayBrightness);
        }
      }
      
      EEPROM.put(0, sysSetupStruc);
      EEPROM.commit();
      
      Serial.print(sensorType);
      Serial.print(" sensor: ");
      Serial.println(*sensorPtr ? "ON" : "OFF");
      
      String response = sensorType + " sensor updated";
      sendOKResponse(client, response.c_str());
      return true;
    }
  }
  
  else if (header.indexOf("GET /cmd=CURRENCY=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=CURRENCY=") + strlen("GET /cmd=CURRENCY=");
    String value = header.substring(paramStart, header.indexOf(" ", paramStart));
    
    // Copy currency code (max 3 chars + null terminator)
    value.toUpperCase();
    if (value.length() != 3) {
      sendErrorResponse(client, 400, "Currency code must be 3 letters");
      return true;
    }
    strcpy(sysSetupStruc.myCurrency, value.c_str());
    currencyRefreshRequested = true;
    
    EEPROM.put(0, sysSetupStruc);
    EEPROM.commit();
    
    Serial.print("Currency set to: ");
    Serial.println(sysSetupStruc.myCurrency);
    
    sendOKResponse(client, "Currency updated");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=LED:") >= 0) {
    if (header.indexOf("LED:COLOR=") >= 0) {
      int paramStart = header.indexOf("GET /cmd=LED:COLOR=") + strlen("GET /cmd=LED:COLOR=");
      String params = header.substring(paramStart, header.indexOf(" ", paramStart));
      
      int r, g, b;
      if (sscanf(params.c_str(), "%d,%d,%d", &r, &g, &b) == 3) {
        sysSetupStruc.ambLightColr[0] = r;
        sysSetupStruc.ambLightColr[1] = g;
        sysSetupStruc.ambLightColr[2] = b;
        
        EEPROM.put(0, sysSetupStruc);
        EEPROM.commit();
        
        Serial.printf("LED color: R=%d, G=%d, B=%d\n", r, g, b);
        
        sendOKResponse(client, "LED color updated");
      } else {
        sendErrorResponse(client, 400, "Invalid color format");
      }
      return true;
    }
    else if (header.indexOf("LED:BRIGHTNESS=") >= 0) {
      int paramStart = header.indexOf("GET /cmd=LED:BRIGHTNESS=") + strlen("GET /cmd=LED:BRIGHTNESS=");
      String value = header.substring(paramStart, header.indexOf(" ", paramStart));
      
      sysSetupStruc.ambLightBrightness = constrain(value.toInt(), 0, 255);
      
      EEPROM.put(0, sysSetupStruc);
      EEPROM.commit();
      
      Serial.print("LED brightness: ");
      Serial.println(sysSetupStruc.ambLightBrightness);
      
      sendOKResponse(client, "LED brightness updated");
      return true;
    }
    else if (header.indexOf("LED:COUNT=") >= 0) {
      int paramStart = header.indexOf("GET /cmd=LED:COUNT=") + strlen("GET /cmd=LED:COUNT=");
      String value = header.substring(paramStart, header.indexOf(" ", paramStart));
      
      sysSetupStruc.ledCount = constrain(value.toInt(), 1, LED_STRIP_MAX_NUM_LEDS);
      
      EEPROM.put(0, sysSetupStruc);
      EEPROM.commit();
      
      Serial.print("LED count: ");
      Serial.println(sysSetupStruc.ledCount);
      
      sendOKResponse(client, "LED count updated");
      return true;
    }
    else if (header.indexOf("LED:EFFECT=") >= 0) {
      int paramStart = header.indexOf("GET /cmd=LED:EFFECT=") + strlen("GET /cmd=LED:EFFECT=");
      String value = header.substring(paramStart, header.indexOf(" ", paramStart));
      
      sysSetupStruc.ledEffect = constrain(value.toInt(), 0, 7);
      
      EEPROM.put(0, sysSetupStruc);
      EEPROM.commit();
      
      Serial.print("LED effect: ");
      Serial.println(sysSetupStruc.ledEffect);
      
      sendOKResponse(client, "LED effect updated");
      return true;
    }
    else if (header.indexOf("LED:TEST") >= 0) {
      Serial.println("LED test sequence started");
      setLEDTestActive(true);
      delay(120); // let a running animation frame finish
      
      for (int i = 0; i < sysSetupStruc.ledCount; i++) {
        leds[i] = CRGB::Red;
        FastLED.show();
        delay(200);
        leds[i] = CRGB::Green;
        FastLED.show();
        delay(200);
        leds[i] = CRGB::Blue;
        FastLED.show();
        delay(200);
        leds[i] = CRGB::Black;
        FastLED.show();
      }
      
      for (int i = 0; i < sysSetupStruc.ledCount; i++) {
        leds[i] = CRGB(sysSetupStruc.ambLightColr[0], 
                       sysSetupStruc.ambLightColr[1], 
                       sysSetupStruc.ambLightColr[2]);
      }
      FastLED.show();
      setLEDTestActive(false);
      
      Serial.println("LED test completed");
      sendOKResponse(client, "LED test completed");
      return true;
    }
  }
  
  else if (header.indexOf("GET /cmd=DISPLAY:BRIGHTNESS=") >= 0) {
    int paramStart = header.indexOf("GET /cmd=DISPLAY:BRIGHTNESS=") + strlen("GET /cmd=DISPLAY:BRIGHTNESS=");
    String value = header.substring(paramStart, header.indexOf(" ", paramStart));

    int brightness = constrain(value.toInt(), 0, 7);
    sysSetupStruc.displayBrightness = brightness;

    if (!sysSetupStruc.sensorAutoBrightness) {
      vfd.setBrightness(brightness);
    }
    
    EEPROM.put(0, sysSetupStruc);
    EEPROM.commit();
    
    Serial.print("Display brightness: ");
    Serial.println(sysSetupStruc.displayBrightness);
    
    sendOKResponse(client, "Display brightness updated");
    return true;
  }
  
  else if (header.indexOf("GET /cmd=I2C:SCAN") >= 0) {
    sendJSONHeader(client);
    
    byte count = 0;
    client.print("[");
    
    for (byte address = 1; address < 127; address++) {
      Wire.beginTransmission(address);
      byte error = Wire.endTransmission();
      
      if (error == 0) {
        if (count > 0) client.print(",");
        client.print("{\"address\":\"0x");
        if (address < 16) client.print("0");
        client.print(address, HEX);
        client.print("\",\"decimal\":");
        client.print(address);
        client.print("}");
        count++;
      }
    }
    
    client.print("]");
    
    Serial.print("I2C scan found ");
    Serial.print(count);
    Serial.println(" device(s)");
    
    return true;
  }
  
  else if (header.indexOf(":TEST") >= 0) {
    if (header.indexOf("HDC2010:TEST") >= 0) {
    sendHTTPHeader(client, 200, "text/plain");
    
    if (tempHumiditySensor.isAvailable()) {
      float temp = tempHumiditySensor.readTemperature();
      float hum = tempHumiditySensor.readHumidity();
      
      client.print("HDC2010 sensor OK\n");
      client.print("Temperature: ");
      client.print(temp, 1);
      client.print(" C\n");
      client.print("Humidity: ");
      client.print(hum, 1);
      client.print(" %");
      
      Serial.println("HDC2010 test: OK");
    } else {
      client.print("HDC2010 sensor not found\n");
      if (!isnan(weatherTemp)) {
        client.print("*TEMP* / *HUM* come from the Weather API: ");
        client.print(weatherTemp, 1);
        client.print(" C, ");
        client.print(weatherHum);
        client.print(" %");
      } else {
        client.print("*TEMP* / *HUM* show -- (enable Weather API to use internet data)");
      }
      Serial.println("HDC2010 test: FAIL");
    }
    
      return true;
    }
    else if (header.indexOf("RTC:TEST") >= 0) {
      sendHTTPHeader(client, 200, "text/plain");
    
      uint8_t sec, min, hour, date, month;
      uint16_t year;
      
      // Get system time first
      time_t now;
      struct tm timeinfo;
      time(&now);
      localtime_r(&now, &timeinfo);
      
      client.print("System Time:\n");
      client.print("Time: ");
      if (timeinfo.tm_hour < 10) client.print("0");
      client.print(timeinfo.tm_hour);
      client.print(":");
      if (timeinfo.tm_min < 10) client.print("0");
      client.print(timeinfo.tm_min);
      client.print(":");
      if (timeinfo.tm_sec < 10) client.print("0");
      client.print(timeinfo.tm_sec);
      client.print("\n");
      client.print("Date: ");
      if (timeinfo.tm_mday < 10) client.print("0");
      client.print(timeinfo.tm_mday);
      client.print(".");
      if ((timeinfo.tm_mon + 1) < 10) client.print("0");
      client.print(timeinfo.tm_mon + 1);
      client.print(".");
      client.print(timeinfo.tm_year + 1900);
      client.print("\n\n");
      
      if (!rtc.isAvailable()) {
        client.print("External RTC not installed, using the built-in clock");
        Serial.println("RTC test: built-in clock only");
      } else if (rtc.getTime(sec, min, hour, date, month, year)) {
        client.print("RV8803 RTC OK\n");
        client.print("Time: ");
        if (hour < 10) client.print("0");
        client.print(hour);
        client.print(":");
        if (min < 10) client.print("0");
        client.print(min);
        client.print(":");
        if (sec < 10) client.print("0");
        client.print(sec);
        client.print("\n");
        client.print("Date: ");
        if (date < 10) client.print("0");
        client.print(date);
        client.print(".");
        if (month < 10) client.print("0");
        client.print(month);
        client.print(".");
        client.print(year);
        
        Serial.println("RTC test: OK");
      } else {
        client.print("RTC read error");
        Serial.println("RTC test: READ FAIL");
      }
      
      return true;
    }
  }
  
  else if (header.indexOf("GET /cmd=RTC:SYNC") >= 0) {
    sendHTTPHeader(client, 200, "text/plain");
    
    if (rtc.isAvailable()) {
      // Get current system time
      time_t now;
      struct tm timeinfo;
      time(&now);
      localtime_r(&now, &timeinfo);
      
      // Sync RTC from system time
      if (rtc.setFromSystemTime()) {
        client.print("RTC synchronized with system time\n");
        client.print("System time: ");
        if (timeinfo.tm_hour < 10) client.print("0");
        client.print(timeinfo.tm_hour);
        client.print(":");
        if (timeinfo.tm_min < 10) client.print("0");
        client.print(timeinfo.tm_min);
        client.print(":");
        if (timeinfo.tm_sec < 10) client.print("0");
        client.print(timeinfo.tm_sec);
        client.print(" ");
        if (timeinfo.tm_mday < 10) client.print("0");
        client.print(timeinfo.tm_mday);
        client.print(".");
        if ((timeinfo.tm_mon + 1) < 10) client.print("0");
        client.print(timeinfo.tm_mon + 1);
        client.print(".");
        client.print(timeinfo.tm_year + 1900);
        
        Serial.println("RTC synchronized with system time");
      } else {
        client.print("RTC sync failed");
        Serial.println("RTC sync failed");
      }
    } else {
      client.print("RV8803 RTC not found");
      Serial.println("RTC not available for sync");
    }
    
    return true;
  }
  
  
  sendErrorResponse(client, 404, "404 Not Found");
  return true;
}
