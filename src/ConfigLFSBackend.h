// Internal per-platform filesystem contract for ConfigLittleFS.
// Implemented by ConfigLFSBackend_ESP.cpp (ESP8266/ESP32, core LittleFS) and
// ConfigLFSBackend_LibreTiny.cpp (bundled littlefs over the userdata partition).
#pragma once

#include "ConfigLittleFS.h"

namespace cfglfs {

struct ReadHandle;
struct WriteHandle;

// Mounting is refcounted: several ConfigLittleFS instances share one mount.
bool mount(const ConfigLittleFSOptions& opts);
void unmount();
bool format();   // wipe and remount; only valid while mounted

bool exists(const char* path);
bool removeFile(const char* path);
bool renameFile(const char* from, const char* to);
long fileSize(const char* path);  // -1 if missing / not a regular file

ReadHandle* openRead(const char* path);
int  readChunk(ReadHandle* h, uint8_t* buf, size_t len);  // >0 bytes read, 0 EOF, <0 error
void closeRead(ReadHandle* h);

WriteHandle* openWrite(const char* path);                 // create/truncate
bool writeChunk(WriteHandle* h, const uint8_t* data, size_t len);
bool closeWrite(WriteHandle* h);  // closes and frees the handle in every case

} // namespace cfglfs
