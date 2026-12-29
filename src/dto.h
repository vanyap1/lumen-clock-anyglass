#ifndef DTO_H
#define DTO_H

#include <stdint.h>
#include <stdbool.h>

extern const char* ntpServers[];
#define NTP_SERVER_COUNT 5

typedef struct{
  uint8_t FirstStart;
  char ssid[32];
  char pass[64];


  
  uint8_t ambLightBrightness;
  uint8_t ambLightEnable;
  uint8_t ambLightColr[3];
  uint8_t ntpEN;
  uint8_t ntpServerIndex;
  int8_t ntpTimeZone;     // hours, -12..+14
  uint8_t screenType;
  uint8_t screenDemoMode;
  uint32_t customCharData[96];
  uint8_t segmentsBitMask[96];  // First element: t0=8seg, t1=16seg, t2-t9=reserved; Rest: segment mapping
  
  // Display formats (3 screens as arrays)
  char displayFormat[3][32];
  uint8_t displayFormatTime[3];
  bool displayFormatEnable[3];
  bool displayFormatBlink[3];
  
  // Blink settings
  uint32_t blinkMask;
  uint8_t blinkPosition;
  
  
  // Sensors
  bool sensorPressure;
  bool sensorTemperature;
  bool sensorAutoBrightness;
  bool sensorWeatherApi;
  bool sensorCurrency;
  char myCurrency[4];  // Currency code (e.g., "UAH", "USD", "EUR")
  
  // Display
  uint8_t displayBrightness;
  
  // LED
  uint8_t ledCount;
  uint8_t ledEffect;
  uint8_t screenDriver;  // Screen driver mode (see PT63XX_DRIVER_COUNT in pt63xx.h)
  bool screenDirection;  // false = normal (left to right), true = reversed (right to left)
  uint8_t screenLayout;   // 0: 16x16 (G1C1,G2C2,...), 1: 8x8x2 (G1C1C9,...), 2: 8x8x2 interleaved (G1C1C2,...)
}SystemSetup;



extern SystemSetup sysSetupStruc;

#endif