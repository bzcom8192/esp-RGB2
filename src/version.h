#ifndef __VERSION_H
#define __VERSION_H

#include "Arduino.h"

const String model          = "ESP32C3-LED-AudioBLE";
const String version        = "0.2.1";
const String built          = String(__DATE__) + " " + String(__TIME__);

#endif // __VERSION_H
