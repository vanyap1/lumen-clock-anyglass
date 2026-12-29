#include "RV8803.h"
#include <sys/time.h>
#include <time.h>

RV8803::RV8803() {
    _available = false;
}

bool RV8803::begin(TwoWire &wirePort) {
    _i2cPort = &wirePort;
    
    // Check if device is present
    _i2cPort->beginTransmission(RV8803_ADDR);
    if (_i2cPort->endTransmission() == 0) {
        _available = true;
        
        // Reset control register to defaults
        writeRegister(RV8803_CTRL, 0x00);
        
        return true;
    }
    
    _available = false;
    return false;
}

bool RV8803::isAvailable() {
    return _available;
}

uint8_t RV8803::readRegister(uint8_t reg) {
    _i2cPort->beginTransmission(RV8803_ADDR);
    _i2cPort->write(reg);
    _i2cPort->endTransmission();
    
    _i2cPort->requestFrom(RV8803_ADDR, 1);
    if (_i2cPort->available()) {
        return _i2cPort->read();
    }
    return 0;
}

bool RV8803::writeRegister(uint8_t reg, uint8_t value) {
    _i2cPort->beginTransmission(RV8803_ADDR);
    _i2cPort->write(reg);
    _i2cPort->write(value);
    return (_i2cPort->endTransmission() == 0);
}

uint8_t RV8803::bcdToDec(uint8_t val) {
    return ((val / 16 * 10) + (val % 16));
}

uint8_t RV8803::decToBcd(uint8_t val) {
    return ((val / 10 * 16) + (val % 10));
}

bool RV8803::lostPower() {
    return _available && (readRegister(RV8803_FLAG) & RV8803_FLAG_V2F);
}

bool RV8803::setTime(uint8_t sec, uint8_t min, uint8_t hour, 
                     uint8_t date, uint8_t month, uint16_t year) {
    if (!_available) return false;
    
    // One burst write, so the clock cannot roll over between registers
    struct tm day = {};
    day.tm_year = year - 1900;
    day.tm_mon = month - 1;
    day.tm_mday = date;
    day.tm_hour = 12;
    mktime(&day); // fills tm_wday
    
    _i2cPort->beginTransmission(RV8803_ADDR);
    _i2cPort->write(RV8803_SEC);
    _i2cPort->write(decToBcd(sec));
    _i2cPort->write(decToBcd(min));
    _i2cPort->write(decToBcd(hour));
    _i2cPort->write((uint8_t)(1 << day.tm_wday)); // weekday is one-hot
    _i2cPort->write(decToBcd(date));
    _i2cPort->write(decToBcd(month));
    _i2cPort->write(decToBcd(year - 2000));
    if (_i2cPort->endTransmission() != 0) return false;
    
    return writeRegister(RV8803_FLAG, 0x00); // time is valid again
}

bool RV8803::readTimeRegisters(uint8_t *raw) {
    _i2cPort->beginTransmission(RV8803_ADDR);
    _i2cPort->write(RV8803_SEC);
    if (_i2cPort->endTransmission() != 0) return false;
    if (_i2cPort->requestFrom(RV8803_ADDR, 7) != 7) return false;
    for (int i = 0; i < 7; i++) raw[i] = _i2cPort->read();
    return true;
}

bool RV8803::getTime(uint8_t &sec, uint8_t &min, uint8_t &hour, 
                     uint8_t &date, uint8_t &month, uint16_t &year) {
    if (!_available) return false;
    
    // Read twice: equal seconds mean no rollover happened in between
    uint8_t first[7], raw[7];
    int attempts = 0;
    do {
        if (++attempts > 3 || !readTimeRegisters(first) || !readTimeRegisters(raw)) return false;
    } while (first[0] != raw[0]);
    
    sec = bcdToDec(raw[0] & 0x7F);
    min = bcdToDec(raw[1] & 0x7F);
    hour = bcdToDec(raw[2] & 0x3F);
    date = bcdToDec(raw[4] & 0x3F);
    month = bcdToDec(raw[5] & 0x1F);
    year = bcdToDec(raw[6]) + 2000;
    
    return month >= 1 && month <= 12 && date >= 1 && date <= 31 && hour < 24 && min < 60 && sec < 60;
}

bool RV8803::updateSystemTime() {
    if (!_available || lostPower()) return false;
    
    uint8_t sec, min, hour, date, month;
    uint16_t year;
    
    if (!getTime(sec, min, hour, date, month, year)) {
        return false;
    }
    
    if (year < 2024) return false; // RTC was never set

    // Set ESP32 system time
    struct tm timeinfo = {};
    timeinfo.tm_sec = sec;
    timeinfo.tm_min = min;
    timeinfo.tm_hour = hour;
    timeinfo.tm_mday = date;
    timeinfo.tm_mon = month - 1;  // tm_mon is 0-11
    timeinfo.tm_year = year - 1900;  // tm_year is years since 1900
    
    time_t t = mktime(&timeinfo);
    struct timeval now = { .tv_sec = t, .tv_usec = 0 };
    settimeofday(&now, NULL);
    
    return true;
}

bool RV8803::setFromSystemTime() {
    if (!_available) return false;
    
    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);
    
    if (timeinfo.tm_year + 1900 < 2024) return false; // system clock was never set
    
    return setTime(timeinfo.tm_sec, timeinfo.tm_min, timeinfo.tm_hour,
                   timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900);
}
