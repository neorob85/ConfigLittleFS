// ConfigLittleFS - Basic example
//
// Stores parameters in /config.ini on LittleFS and reads them back.
// FS sizing:
//   ESP8266   -> platformio.ini: board_build.ldscript = eagle.flash.4m2m.ld
//   ESP32     -> platformio.ini: board_build.partitions = <custom.csv> (label "spiffs")
//   LibreTiny -> ConfigLittleFSOptions::fsSizeBytes (runtime, inside "userdata")
//
// set() is a no-op when the value is unchanged, so calling it on every boot
// causes no flash wear.

#include <ConfigLittleFS.h>

ConfigLittleFS config;  // defaults: /config.ini, autoFormat + autoSave on

void setup() {
    Serial.begin(115200);
    delay(2000);
    Serial.println();

    if (!config.begin()) {
        Serial.print("begin() failed: ");
        Serial.println(config.lastErrorString());
        return;
    }

    int boots = config.getInt("boot_count", 0) + 1;  // survives reset & power cycle
    config.set("boot_count", boots, "increments every boot");
    config.set("device_name", "livingroom-node", "friendly name");
    config.set("mqtt_port", 1883);
    config.set("temp_offset", -1.25, 2, "sensor calibration");
    config.set("led_enabled", true);

    Serial.print("boot #");
    Serial.println(boots);

    Serial.println("--- config.ini ---");
    config.print();          // whole file on Serial; print(client) works too

    Serial.println("--- table ---");
    config.printPretty();    // aligned Name / Value / Comment table

    Serial.println("--- json ---");
    Serial.println(config.getJson(false));   // {"key":"value", ...}, ready for a web UI

    // per-entry access, when you need the parts separately:
    for (size_t i = 0; i < config.count(); i++) {
        Serial.print(config.keyAt(i));
        Serial.print(" -> ");
        Serial.println(config.valueAt(i));
    }
}

void loop() {}
