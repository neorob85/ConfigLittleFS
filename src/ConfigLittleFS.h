// ConfigLittleFS - simple "name=value ; comment" configuration stored on LittleFS.
// Supported platforms: ESP8266, ESP32 (Arduino core LittleFS) and LibreTiny/BK7231N
// (bundled littlefs on the "userdata" flash partition).
#pragma once

#include <Arduino.h>
#include <vector>

#if !defined(ESP8266) && !defined(ESP32) && !defined(LIBRETINY)
#error "ConfigLittleFS: unsupported platform (supported: ESP8266, ESP32, LibreTiny)"
#endif

struct ConfigLittleFSOptions {
    const char* filename    = "/config.ini";  // must start with '/', name component <= 31 chars
    bool        autoFormat  = true;   // format the filesystem when mounting fails (e.g. first boot)
    bool        autoSave    = true;   // persist on every set()/remove()/setComment(); false = batch, call save()
    uint32_t    fsSizeBytes = 0;      // LibreTiny ONLY: littlefs size carved out of the "userdata"
                                      // partition (0 = whole partition; rounded down to 4 KiB, min 16 KiB).
                                      // Ignored on ESP8266/ESP32 where size is fixed at build time
                                      // (board_build.ldscript / board_build.partitions).
    const char* partitionLabel = "spiffs";    // ESP32 ONLY: partition label in the CSV table
    const char* basePath       = "/littlefs"; // ESP32 ONLY: VFS mount point
};

enum class ConfigError : uint8_t {
    None = 0,
    NotBegun,       // API called before a successful begin()
    MountFailed,    // mount (and autoFormat retry) failed
    FormatFailed,
    OpenFailed,     // invalid filename, or config/temp file could not be opened
    WriteFailed,    // short write, or temp file size mismatch after close
    RenameFailed,   // atomic replace failed
    KeyInvalid,     // empty key, or key containing '=' ';' CR LF, or starting with '#'
    ValueInvalid,   // value/comment containing ';' (value only), CR or LF - no escaping supported
    FileTooBig      // existing config file exceeds the load limit (8 KiB)
};

class ConfigLittleFS {
public:
    ConfigLittleFS();
    explicit ConfigLittleFS(const ConfigLittleFSOptions& options);
    ~ConfigLittleFS() { end(); }
    // Copying would desync the refcounted backend mount
    ConfigLittleFS(const ConfigLittleFS&) = delete;
    ConfigLittleFS& operator=(const ConfigLittleFS&) = delete;

    // Mounts the filesystem, recovers an interrupted save, loads the file into RAM.
    // A missing file is not an error (starts empty). False only on filesystem failure.
    bool begin();
    void end();            // save if dirty, drop the cache, release the filesystem
    bool isMounted() const { return _mounted; }

    // Setters - create the key or update it in place (file order and comments preserved).
    // comment: nullptr = keep the existing comment, "" = clear it.
    // Key, value and comment are trimmed of leading/trailing spaces/tabs before storing.
    // No-op (no flash write) when both value and comment are unchanged.
    // Returning false means nothing changed - neither in RAM nor on flash.
    bool set(const char* name, const char* value, const char* comment = nullptr);
    bool set(const char* name, const String& value, const char* comment = nullptr);
    bool set(const char* name, const __FlashStringHelper* value, const char* comment = nullptr);
    bool set(const char* name, char value, const char* comment = nullptr);  // one-char string, not ASCII code
    bool set(const char* name, int value, const char* comment = nullptr);
    bool set(const char* name, unsigned int value, const char* comment = nullptr);
    bool set(const char* name, long value, const char* comment = nullptr);
    bool set(const char* name, unsigned long value, const char* comment = nullptr);
    bool set(const char* name, bool value, const char* comment = nullptr);  // "true"/"false"
    bool set(const char* name, float value, uint8_t decimals = 2, const char* comment = nullptr);
    bool set(const char* name, double value, uint8_t decimals = 2, const char* comment = nullptr);
    // A comment on a floating-point value requires explicit decimals:
    // set("k", 1.5, 2, "note"). Without this guard the call would silently pick
    // an integer overload and store "1".
    bool set(const char* name, double value, const char* comment) = delete;

    // Getters - pure RAM-cache reads, no side effects. defaultValue when the key is missing.
    String        get      (const char* name, const String& defaultValue = "") const;
    String        getString(const char* name, const String& defaultValue = "") const;
    int           getInt   (const char* name, int defaultValue = 0) const;
    long          getLong  (const char* name, long defaultValue = 0) const;
    unsigned long getULong (const char* name, unsigned long defaultValue = 0) const;
    float         getFloat (const char* name, float defaultValue = 0.0f) const;
    // true: "true","1","yes","on"; false: "false","0","no","off" (case-insensitive); else default
    bool          getBool  (const char* name, bool defaultValue = false) const;

    bool exists(const char* name) const;
    bool remove(const char* name);            // false if the key is absent (lastError stays None)

    // Per-key trailing comment
    String getComment(const char* name) const;              // "" if none or key absent
    bool   setComment(const char* name, const char* comment); // false if key absent

    // Iteration over name=value entries (comment/blank lines are skipped)
    size_t count() const;
    String keyAt(size_t index) const;         // "" if out of range
    String valueAt(size_t index) const;
    String commentAt(size_t index) const;

    // Dump the whole configuration - entries, comments and blank lines - exactly
    // as it is stored in the file. Any Print target works (Serial by default),
    // so the same call can feed a telnet session or a web response.
    void print() const;                       // to Serial
    void print(Print& out) const;

    // Same content as an aligned table with a # / Name / Value / Comment header,
    // where # is the index accepted by keyAt()/valueAt()/commentAt() (the
    // Comment column appears only when at least one entry has one).
    // Cells longer than 32 chars are truncated with "..." - display only.
    void printPretty() const;                 // to Serial
    void printPretty(Print& out) const;

    // The whole configuration as a JSON string (returned, never printed).
    // includeComments = true:  {"key":{"value":"v","comment":"c"}, ...}
    // includeComments = false: {"key":"v", ...}
    // Values are always JSON strings; comment-only and blank lines are not
    // representable in JSON and are skipped.
    String getJson(bool includeComments = true) const;

    // Persistence / maintenance
    bool save();                              // atomic temp+rename write; no-op if not dirty
    bool isDirty() const { return _dirty; }
    bool clear(bool alsoSave = true);         // drop all entries (including comment lines)
    bool format();                            // wipe the whole filesystem; cache becomes empty

    ConfigError lastError() const { return _err; }
    const char* lastErrorString() const;

private:
    enum class EntryKind : uint8_t {
        Param,      // name=value [; comment]
        Raw,        // full-line comment / blank / malformed line, kept verbatim in 'value'
        ShadowDup   // duplicate key found on load: kept in RAM, dropped on save
    };
    struct Entry {
        EntryKind kind;
        String name;
        String value;
        String comment;
    };

    ConfigLittleFSOptions _opts;
    std::vector<Entry> _entries;
    String _tmpPath;
    bool _mounted = false;
    bool _dirty   = false;
    ConfigError _err = ConfigError::None;

    static void buildLine(const Entry& e, String& out);  // one file line, no newline
    static void printCell(Print& out, const char* text, size_t width);
    static void printRule(Print& out, const size_t* widths, size_t cols);
    static void appendJsonString(String& out, const String& s);
    Entry* find(const char* name);
    const Entry* find(const char* name) const;
    const Entry* paramAt(size_t index) const;
    bool computePaths();                      // validate filename, derive _tmpPath
    bool load();
    void parseLine(const String& raw);
    bool writeAll();
    bool persistIfAuto();
    bool setTrimmed(const char* name, const char* value, const char* comment);
    static String trimmed(const char* s);
    static bool validKey(const String& k);
    static bool validValue(const String& v);
    static bool validComment(const String& c);
};
