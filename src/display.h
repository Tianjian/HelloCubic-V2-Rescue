#pragma once

#include <Arduino.h>

// Minimal ST7789 status display for HelloCubic V2.
// Default rotation 4 is the mirrored portrait used behind the cube prism.
void displayInit(bool apOk, bool flashOk, uint32_t flashSize,
                 const char *runningLabel, const char *otherLabel);
void displayUpdate();                 // heap / uptime footer, safe to call often
void displaySetRotation(uint8_t r);   // 0..5, 4 = mirrored portrait
void displaySetMadctl(uint8_t m);     // direct ST7789 MADCTL value (debug)
void displaySetBrightness(uint8_t b); // 0..255, LEDC PWM
uint8_t displayGetRotation();
uint8_t displayGetMadctl();
uint8_t displayGetBrightness();
bool displayIsReady();
