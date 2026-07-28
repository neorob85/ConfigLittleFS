// ConfigLittleFS - BatchSave example
//
// With autoSave = false, mutations only touch the RAM cache; the file is
// written once, atomically, when save() is called. Best for many changes in
// a row (setup wizards, captive portals) and for minimizing flash wear.

#include <ConfigLittleFS.h>

ConfigLittleFS* config;

void setup() {
    Serial.begin(115200);
    delay(2000);
    Serial.println();

    ConfigLittleFSOptions opts;
    opts.autoSave = false;   // batch mode
    // opts.fsSizeBytes = 64 * 1024;  // LibreTiny only: littlefs size in "userdata"
    config = new ConfigLittleFS(opts);

    if (!config->begin()) {
        Serial.print("begin() failed: ");
        Serial.println(config->lastErrorString());
        return;
    }

    config->set("wifi_ssid", "MyNetwork", "set via setup wizard");
    config->set("wifi_channel", 6);
    config->set("dhcp", true);
    config->remove("old_static_ip");

    Serial.print("dirty: ");
    Serial.println(config->isDirty() ? "yes" : "no");

    if (config->save()) {           // one atomic write for all changes
        Serial.println("saved");
    } else {
        Serial.print("save failed: ");
        Serial.println(config->lastErrorString());
    }
}

void loop() {}
