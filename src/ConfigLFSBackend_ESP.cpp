// ESP8266 / ESP32 backend: thin wrapper over the core's global LittleFS object.
#if defined(ESP8266) || defined(ESP32)

#include "ConfigLFSBackend.h"
#include <LittleFS.h>

namespace cfglfs {

struct ReadHandle  { File f; };
struct WriteHandle { File f; };

static int s_refcount = 0;

bool mount(const ConfigLittleFSOptions& opts) {
    if (s_refcount > 0) {
        s_refcount++;
        return true;
    }
#if defined(ESP8266)
    LittleFSConfig cfg(opts.autoFormat);  // must be set before begin(); begin() takes no args
    LittleFS.setConfig(cfg);
    if (!LittleFS.begin()) return false;
#else
    if (!LittleFS.begin(opts.autoFormat, opts.basePath, 10, opts.partitionLabel)) return false;
#endif
    s_refcount++;
    return true;
}

void unmount() {
    // The core's LittleFS object may be shared with other code: leave it mounted.
    if (s_refcount > 0) s_refcount--;
}

bool format() {
    return LittleFS.format();
}

bool exists(const char* path) {
    return LittleFS.exists(path);
}

bool removeFile(const char* path) {
    return LittleFS.remove(path);
}

bool renameFile(const char* from, const char* to) {
    return LittleFS.rename(from, to);
}

long fileSize(const char* path) {
    if (!LittleFS.exists(path)) return -1;
    File f = LittleFS.open(path, "r");
    if (!f || f.isDirectory()) return -1;
    long size = (long)f.size();
    f.close();
    return size;
}

ReadHandle* openRead(const char* path) {
    if (!LittleFS.exists(path)) return nullptr;
    ReadHandle* h = new ReadHandle();
    h->f = LittleFS.open(path, "r");
    if (!h->f) {
        delete h;
        return nullptr;
    }
    return h;
}

int readChunk(ReadHandle* h, uint8_t* buf, size_t len) {
    return (int)h->f.read(buf, len);  // 0 at EOF
}

void closeRead(ReadHandle* h) {
    h->f.close();
    delete h;
}

WriteHandle* openWrite(const char* path) {
    WriteHandle* h = new WriteHandle();
    h->f = LittleFS.open(path, "w");  // create/truncate
    if (!h->f) {
        delete h;
        return nullptr;
    }
    return h;
}

bool writeChunk(WriteHandle* h, const uint8_t* data, size_t len) {
    return h->f.write(data, len) == len;
}

bool closeWrite(WriteHandle* h) {
    h->f.close();  // void on both cores; caller verifies via fileSize()
    delete h;
    return true;
}

} // namespace cfglfs

#endif // ESP8266 || ESP32
