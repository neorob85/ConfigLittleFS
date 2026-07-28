#include "ConfigLittleFS.h"
#include "ConfigLFSBackend.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

namespace {
constexpr size_t kMaxFileSize = 8192;     // whole file is cached in RAM
constexpr size_t kMaxNameComponent = 31;  // ESP8266 littlefs LFS_NAME_MAX - 1
constexpr size_t kMaxColumnWidth = 32;    // printPretty() column cap
}

ConfigLittleFS::ConfigLittleFS() {}

ConfigLittleFS::ConfigLittleFS(const ConfigLittleFSOptions& options) : _opts(options) {}

// ---------------------------------------------------------------- helpers

String ConfigLittleFS::trimmed(const char* s) {
    if (!s) return String();
    const char* start = s;
    while (*start == ' ' || *start == '\t') start++;
    const char* end = start + strlen(start);
    while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
    String out;
    out.reserve(end - start);
    while (start < end) out += *start++;
    return out;
}

bool ConfigLittleFS::validKey(const String& k) {
    if (!k.length()) return false;
    if (k[0] == '#' || k[0] == ';') return false;  // would parse back as a comment line
    for (size_t i = 0; i < k.length(); i++) {
        char c = k[i];
        if (c == '=' || c == ';' || c == '\r' || c == '\n') return false;
    }
    return true;
}

bool ConfigLittleFS::validValue(const String& v) {
    for (size_t i = 0; i < v.length(); i++) {
        char c = v[i];
        if (c == ';' || c == '\r' || c == '\n') return false;
    }
    return true;
}

bool ConfigLittleFS::validComment(const String& c) {
    for (size_t i = 0; i < c.length(); i++) {
        if (c[i] == '\r' || c[i] == '\n') return false;
    }
    return true;
}

ConfigLittleFS::Entry* ConfigLittleFS::find(const char* name) {
    return const_cast<Entry*>(static_cast<const ConfigLittleFS*>(this)->find(name));
}

const ConfigLittleFS::Entry* ConfigLittleFS::find(const char* name) const {
    String k = trimmed(name);
    if (!k.length()) return nullptr;
    for (auto& e : _entries) {
        if (e.kind == EntryKind::Param && e.name == k) return &e;
    }
    return nullptr;
}

const ConfigLittleFS::Entry* ConfigLittleFS::paramAt(size_t index) const {
    size_t i = 0;
    for (auto& e : _entries) {
        if (e.kind != EntryKind::Param) continue;
        if (i == index) return &e;
        i++;
    }
    return nullptr;
}

bool ConfigLittleFS::computePaths() {
    const char* fn = _opts.filename;
    if (!fn || fn[0] != '/' || !fn[1]) return false;
    String f(fn);
    if (f[f.length() - 1] == '/' || f.indexOf("//") >= 0) return false;
    // temp name: ".tmp" appended to the full filename ("/config.ini" ->
    // "/config.ini.tmp") so distinct config files never share a temp path
    _tmpPath = f;
    _tmpPath += ".tmp";
    // every path component must fit ESP8266's 31-char littlefs name limit
    size_t compLen = 0;
    for (size_t i = 1; i < _tmpPath.length(); i++) {
        if (_tmpPath[i] == '/') compLen = 0;
        else if (++compLen > kMaxNameComponent) return false;
    }
    return true;
}

// ---------------------------------------------------------------- lifecycle

bool ConfigLittleFS::begin() {
    if (_mounted) return true;
    _err = ConfigError::None;
    if (!computePaths()) {
        _err = ConfigError::OpenFailed;
        return false;
    }
    if (!cfglfs::mount(_opts)) {
        _err = ConfigError::MountFailed;
        return false;
    }
    // Crash recovery: a temp file present at boot is complete by construction
    // (littlefs commits data at close). Adopt it if the target is missing,
    // discard it otherwise.
    if (cfglfs::exists(_opts.filename)) {
        if (cfglfs::exists(_tmpPath.c_str())) cfglfs::removeFile(_tmpPath.c_str());
    } else if (cfglfs::exists(_tmpPath.c_str())) {
        // the temp holds the only surviving copy: refuse to continue (and
        // possibly overwrite it) if adoption fails
        if (!cfglfs::renameFile(_tmpPath.c_str(), _opts.filename)) {
            _err = ConfigError::RenameFailed;
            cfglfs::unmount();
            return false;
        }
    }
    if (!load()) {
        _entries.clear();
        cfglfs::unmount();
        return false;
    }
    _dirty = false;
    _mounted = true;
    return true;
}

void ConfigLittleFS::end() {
    if (!_mounted) return;
    if (_dirty) writeAll();
    _entries.clear();
    _entries.shrink_to_fit();
    cfglfs::unmount();
    _mounted = false;
}

// ---------------------------------------------------------------- load / parse

bool ConfigLittleFS::load() {
    _entries.clear();
    long size = cfglfs::fileSize(_opts.filename);
    if (size < 0) return true;  // no file yet: start empty
    if ((size_t)size > kMaxFileSize) {
        _err = ConfigError::FileTooBig;
        return false;
    }
    cfglfs::ReadHandle* h = cfglfs::openRead(_opts.filename);
    if (!h) {
        _err = ConfigError::OpenFailed;
        return false;
    }
    String line;
    line.reserve(80);
    uint8_t buf[128];
    int n;
    size_t consumed = 0;
    while ((n = cfglfs::readChunk(h, buf, sizeof(buf))) > 0) {
        consumed += (size_t)n;
        for (int i = 0; i < n; i++) {
            char c = (char)buf[i];
            if (c == '\n') {
                parseLine(line);
                line = "";
            } else if (c != '\r') {
                line += c;
            }
        }
    }
    cfglfs::closeRead(h);
    // the ESP File API reports read errors as EOF: a short read here would
    // silently truncate the cache (and the file on the next autosave)
    if (n < 0 || consumed != (size_t)size) {
        _err = ConfigError::OpenFailed;
        return false;
    }
    if (line.length()) parseLine(line);  // last line without trailing newline
    return true;
}

void ConfigLittleFS::parseLine(const String& raw) {
    Entry e;
    e.kind = EntryKind::Raw;
    e.value = raw;

    size_t i = 0;
    while (i < raw.length() && (raw[i] == ' ' || raw[i] == '\t')) i++;
    bool blankOrComment = (i == raw.length()) || raw[i] == ';' || raw[i] == '#';

    if (!blankOrComment) {
        int eq = raw.indexOf('=');
        if (eq >= 0) {
            String key = trimmed(raw.substring(0, eq).c_str());
            if (validKey(key)) {
                String rest = raw.substring(eq + 1);
                int semi = rest.indexOf(';');
                String value = trimmed((semi >= 0 ? rest.substring(0, semi) : rest).c_str());
                String comment = semi >= 0 ? trimmed(rest.substring(semi + 1).c_str()) : String();
                if (find(key.c_str())) {
                    e.kind = EntryKind::ShadowDup;  // first occurrence wins; dropped on save
                } else {
                    e.kind = EntryKind::Param;
                    e.name = key;
                    e.value = value;
                    e.comment = comment;
                }
            }
        }
    }
    _entries.push_back(e);
}

// ---------------------------------------------------------------- save

void ConfigLittleFS::buildLine(const Entry& e, String& out) {
    if (e.kind == EntryKind::Raw) {
        out = e.value;
        return;
    }
    out = e.name;
    out += '=';
    out += e.value;
    if (e.comment.length()) {
        out += " ; ";
        out += e.comment;
    }
}

bool ConfigLittleFS::writeAll() {
    // never install a file that load() would refuse on the next boot
    size_t projected = 0;
    for (auto& e : _entries) {
        if (e.kind == EntryKind::ShadowDup) continue;
        if (e.kind == EntryKind::Raw) {
            projected += e.value.length() + 1;
        } else {
            projected += e.name.length() + 1 + e.value.length() +
                         (e.comment.length() ? 3 + e.comment.length() : 0) + 1;
        }
    }
    if (projected > kMaxFileSize) {
        _err = ConfigError::FileTooBig;
        return false;
    }
    cfglfs::WriteHandle* h = cfglfs::openWrite(_tmpPath.c_str());
    if (!h) {
        _err = ConfigError::OpenFailed;
        return false;
    }
    String line;
    line.reserve(96);
    size_t total = 0;
    bool ok = true;
    for (auto& e : _entries) {
        if (e.kind == EntryKind::ShadowDup) continue;
        buildLine(e, line);
        line += '\n';
        if (!cfglfs::writeChunk(h, (const uint8_t*)line.c_str(), line.length())) {
            ok = false;
            break;
        }
        total += line.length();
    }
    ok = cfglfs::closeWrite(h) && ok;
    // close() is void on the Arduino cores, so a failed littlefs commit is only
    // visible as a size mismatch: verify before installing the new file.
    if (ok) {
        long sz = cfglfs::fileSize(_tmpPath.c_str());
        ok = (sz >= 0) && ((size_t)sz == total);
    }
    if (!ok) {
        _err = ConfigError::WriteFailed;
        cfglfs::removeFile(_tmpPath.c_str());
        return false;
    }
    if (!cfglfs::renameFile(_tmpPath.c_str(), _opts.filename)) {
        // rename-over-file is atomic on littlefs; this fallback only runs on an
        // already-abnormal path (e.g. a core rejecting the overwrite)
        cfglfs::removeFile(_opts.filename);
        if (!cfglfs::renameFile(_tmpPath.c_str(), _opts.filename)) {
            _err = ConfigError::RenameFailed;
            return false;
        }
    }
    _dirty = false;
    return true;
}

bool ConfigLittleFS::persistIfAuto() {
    if (_opts.autoSave) return writeAll();
    return true;
}

bool ConfigLittleFS::save() {
    if (!_mounted) {
        _err = ConfigError::NotBegun;
        return false;
    }
    if (!_dirty) return true;
    return writeAll();
}

// ---------------------------------------------------------------- setters

bool ConfigLittleFS::setTrimmed(const char* name, const char* value, const char* comment) {
    if (!_mounted) {
        _err = ConfigError::NotBegun;
        return false;
    }
    String k = trimmed(name);
    if (!validKey(k)) {
        _err = ConfigError::KeyInvalid;
        return false;
    }
    String v = trimmed(value);
    if (!validValue(v)) {
        _err = ConfigError::ValueInvalid;
        return false;
    }
    String c;
    const bool haveComment = comment != nullptr;
    if (haveComment) {
        c = trimmed(comment);
        if (!validComment(c)) {
            _err = ConfigError::ValueInvalid;
            return false;
        }
    }
    const bool wasDirty = _dirty;
    Entry* e = find(k.c_str());
    if (e) {
        const String& newComment = haveComment ? c : e->comment;
        if (e->value == v && e->comment == newComment) return true;  // no flash wear
        String oldValue = e->value;
        String oldComment = e->comment;
        e->value = v;
        if (haveComment) e->comment = c;
        _dirty = true;
        if (persistIfAuto()) return true;
        // an autosave that failed must not leave the cache holding a value the
        // filesystem rejected: it would fail every later save too
        e->value = oldValue;
        e->comment = oldComment;
        _dirty = wasDirty;
        return false;
    }
    Entry ne;
    ne.kind = EntryKind::Param;
    ne.name = k;
    ne.value = v;
    ne.comment = c;
    _entries.push_back(ne);
    _dirty = true;
    if (persistIfAuto()) return true;
    _entries.pop_back();
    _dirty = wasDirty;
    return false;
}

bool ConfigLittleFS::set(const char* name, const char* value, const char* comment) {
    return setTrimmed(name, value ? value : "", comment);
}

bool ConfigLittleFS::set(const char* name, const String& value, const char* comment) {
    return setTrimmed(name, value.c_str(), comment);
}

bool ConfigLittleFS::set(const char* name, const __FlashStringHelper* value, const char* comment) {
    return setTrimmed(name, String(value).c_str(), comment);
}

bool ConfigLittleFS::set(const char* name, char value, const char* comment) {
    // without this overload a char literal would promote to int and store
    // its ASCII code
    char buf[2] = { value, '\0' };
    return setTrimmed(name, buf, comment);
}

bool ConfigLittleFS::set(const char* name, int value, const char* comment) {
    char buf[12];
    snprintf(buf, sizeof(buf), "%d", value);
    return setTrimmed(name, buf, comment);
}

bool ConfigLittleFS::set(const char* name, unsigned int value, const char* comment) {
    char buf[12];
    snprintf(buf, sizeof(buf), "%u", value);
    return setTrimmed(name, buf, comment);
}

bool ConfigLittleFS::set(const char* name, long value, const char* comment) {
    char buf[24];
    snprintf(buf, sizeof(buf), "%ld", value);
    return setTrimmed(name, buf, comment);
}

bool ConfigLittleFS::set(const char* name, unsigned long value, const char* comment) {
    char buf[24];
    snprintf(buf, sizeof(buf), "%lu", value);
    return setTrimmed(name, buf, comment);
}

bool ConfigLittleFS::set(const char* name, bool value, const char* comment) {
    return setTrimmed(name, value ? "true" : "false", comment);
}

bool ConfigLittleFS::set(const char* name, float value, uint8_t decimals, const char* comment) {
    return set(name, (double)value, decimals, comment);
}

bool ConfigLittleFS::set(const char* name, double value, uint8_t decimals, const char* comment) {
    // String(double, decimals) is portable across all three cores, unlike %f.
    // unsigned int keeps overload resolution unambiguous on every core
    // (ESP32 3.x declares String(double, unsigned int), the others unsigned char).
    return setTrimmed(name, String(value, (unsigned int)decimals).c_str(), comment);
}

// ---------------------------------------------------------------- getters

String ConfigLittleFS::get(const char* name, const String& defaultValue) const {
    return getString(name, defaultValue);
}

String ConfigLittleFS::getString(const char* name, const String& defaultValue) const {
    const Entry* e = find(name);
    return e ? e->value : defaultValue;
}

int ConfigLittleFS::getInt(const char* name, int defaultValue) const {
    const Entry* e = find(name);
    return e ? (int)strtol(e->value.c_str(), nullptr, 10) : defaultValue;
}

long ConfigLittleFS::getLong(const char* name, long defaultValue) const {
    const Entry* e = find(name);
    return e ? strtol(e->value.c_str(), nullptr, 10) : defaultValue;
}

unsigned long ConfigLittleFS::getULong(const char* name, unsigned long defaultValue) const {
    const Entry* e = find(name);
    return e ? strtoul(e->value.c_str(), nullptr, 10) : defaultValue;
}

float ConfigLittleFS::getFloat(const char* name, float defaultValue) const {
    const Entry* e = find(name);
    return e ? (float)strtod(e->value.c_str(), nullptr) : defaultValue;
}

bool ConfigLittleFS::getBool(const char* name, bool defaultValue) const {
    const Entry* e = find(name);
    if (!e) return defaultValue;
    String v = e->value;
    v.toLowerCase();
    if (v == "true" || v == "1" || v == "yes" || v == "on") return true;
    if (v == "false" || v == "0" || v == "no" || v == "off") return false;
    return defaultValue;
}

// ---------------------------------------------------------------- CRUD helpers

bool ConfigLittleFS::exists(const char* name) const {
    return find(name) != nullptr;
}

bool ConfigLittleFS::remove(const char* name) {
    if (!_mounted) {
        _err = ConfigError::NotBegun;
        return false;
    }
    String k = trimmed(name);
    const bool wasDirty = _dirty;
    for (auto it = _entries.begin(); it != _entries.end(); ++it) {
        if (it->kind == EntryKind::Param && it->name == k) {
            Entry removed = *it;
            it = _entries.erase(it);
            _dirty = true;
            if (persistIfAuto()) return true;
            _entries.insert(it, removed);  // failed autosave: put it back
            _dirty = wasDirty;
            return false;
        }
    }
    return false;  // absent: not an error
}

String ConfigLittleFS::getComment(const char* name) const {
    const Entry* e = find(name);
    return e ? e->comment : String();
}

bool ConfigLittleFS::setComment(const char* name, const char* comment) {
    if (!_mounted) {
        _err = ConfigError::NotBegun;
        return false;
    }
    Entry* e = find(name);
    if (!e) return false;
    String c = trimmed(comment ? comment : "");
    if (!validComment(c)) {
        _err = ConfigError::ValueInvalid;
        return false;
    }
    if (e->comment == c) return true;
    String oldComment = e->comment;
    const bool wasDirty = _dirty;
    e->comment = c;
    _dirty = true;
    if (persistIfAuto()) return true;
    e->comment = oldComment;
    _dirty = wasDirty;
    return false;
}

// ---------------------------------------------------------------- iteration

size_t ConfigLittleFS::count() const {
    size_t n = 0;
    for (auto& e : _entries) {
        if (e.kind == EntryKind::Param) n++;
    }
    return n;
}

String ConfigLittleFS::keyAt(size_t index) const {
    const Entry* e = paramAt(index);
    return e ? e->name : String();
}

String ConfigLittleFS::valueAt(size_t index) const {
    const Entry* e = paramAt(index);
    return e ? e->value : String();
}

String ConfigLittleFS::commentAt(size_t index) const {
    const Entry* e = paramAt(index);
    return e ? e->comment : String();
}

// ---------------------------------------------------------------- dump

void ConfigLittleFS::print() const {
    print(Serial);
}

void ConfigLittleFS::print(Print& out) const {
    String line;
    line.reserve(96);
    for (auto& e : _entries) {
        if (e.kind == EntryKind::ShadowDup) continue;
        buildLine(e, line);
        out.println(line);
    }
}

void ConfigLittleFS::printCell(Print& out, const char* text, size_t width) {
    size_t len = strlen(text);
    out.print("| ");
    if (len > width) {
        out.write((const uint8_t*)text, width - 3);
        out.print("...");
    } else {
        out.print(text);
        for (size_t i = len; i < width; i++) out.print(' ');
    }
    out.print(' ');
}

void ConfigLittleFS::printRule(Print& out, const size_t* widths, size_t cols) {
    for (size_t i = 0; i < cols; i++) {
        out.print('+');
        for (size_t j = 0; j < widths[i] + 2; j++) out.print('-');
    }
    out.println('+');
}

void ConfigLittleFS::printPretty() const {
    printPretty(Serial);
}

void ConfigLittleFS::printPretty(Print& out) const {
    // column 0 is the index accepted by keyAt()/valueAt()/commentAt()
    static const char* const kHead[4] = { "#", "Name", "Value", "Comment" };
    size_t w[4] = { strlen(kHead[0]), strlen(kHead[1]), strlen(kHead[2]), strlen(kHead[3]) };
    size_t rows = 0;
    bool anyComment = false;
    for (auto& e : _entries) {
        if (e.kind != EntryKind::Param) continue;
        rows++;
        if (e.name.length() > w[1]) w[1] = e.name.length();
        if (e.value.length() > w[2]) w[2] = e.value.length();
        if (e.comment.length()) {
            anyComment = true;
            if (e.comment.length() > w[3]) w[3] = e.comment.length();
        }
    }
    if (!rows) {
        out.println("(empty configuration)");
        return;
    }
    char buf[12];
    snprintf(buf, sizeof(buf), "%u", (unsigned)(rows - 1));
    if (strlen(buf) > w[0]) w[0] = strlen(buf);
    for (size_t i = 0; i < 4; i++) {
        if (w[i] > kMaxColumnWidth) w[i] = kMaxColumnWidth;
    }
    const size_t cols = anyComment ? 4 : 3;

    printRule(out, w, cols);
    for (size_t i = 0; i < cols; i++) printCell(out, kHead[i], w[i]);
    out.println('|');
    printRule(out, w, cols);
    size_t index = 0;
    for (auto& e : _entries) {
        if (e.kind != EntryKind::Param) continue;
        snprintf(buf, sizeof(buf), "%u", (unsigned)index++);
        printCell(out, buf, w[0]);
        printCell(out, e.name.c_str(), w[1]);
        printCell(out, e.value.c_str(), w[2]);
        if (cols == 4) printCell(out, e.comment.c_str(), w[3]);
        out.println('|');
    }
    printRule(out, w, cols);
    out.print(rows);
    out.println(rows == 1 ? " entry" : " entries");
}

// ---------------------------------------------------------------- JSON

void ConfigLittleFS::appendJsonString(String& out, const String& s) {
    out += '"';
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (c == '"') {
            out += "\\\"";
        } else if (c == '\\') {
            out += "\\\\";
        } else if (c == '\t') {
            out += "\\t";
        } else if ((uint8_t)c < 0x20) {
            char buf[7];
            snprintf(buf, sizeof(buf), "\\u%04X", (unsigned)(uint8_t)c);
            out += buf;
        } else {
            out += c;
        }
    }
    out += '"';
}

String ConfigLittleFS::getJson(bool includeComments) const {
    size_t estimate = 3;
    for (auto& e : _entries) {
        if (e.kind != EntryKind::Param) continue;
        estimate += e.name.length() + e.value.length() + 8;
        if (includeComments) estimate += e.comment.length() + 24;
    }
    String json;
    json.reserve(estimate);
    json += '{';
    bool first = true;
    for (auto& e : _entries) {
        if (e.kind != EntryKind::Param) continue;
        if (!first) json += ',';
        first = false;
        appendJsonString(json, e.name);
        json += ':';
        if (includeComments) {
            json += "{\"value\":";
            appendJsonString(json, e.value);
            json += ",\"comment\":";
            appendJsonString(json, e.comment);
            json += '}';
        } else {
            appendJsonString(json, e.value);
        }
    }
    json += '}';
    return json;
}

// ---------------------------------------------------------------- maintenance

bool ConfigLittleFS::clear(bool alsoSave) {
    if (!_mounted) {
        _err = ConfigError::NotBegun;
        return false;
    }
    _entries.clear();
    _dirty = true;
    if (alsoSave) return writeAll();
    return true;
}

bool ConfigLittleFS::format() {
    if (!_mounted) {
        _err = ConfigError::NotBegun;
        return false;
    }
    _entries.clear();
    _dirty = false;
    if (!cfglfs::format()) {
        _err = ConfigError::FormatFailed;
        _mounted = false;
        return false;
    }
    return true;
}

const char* ConfigLittleFS::lastErrorString() const {
    switch (_err) {
        case ConfigError::None:         return "None";
        case ConfigError::NotBegun:     return "NotBegun";
        case ConfigError::MountFailed:  return "MountFailed";
        case ConfigError::FormatFailed: return "FormatFailed";
        case ConfigError::OpenFailed:   return "OpenFailed";
        case ConfigError::WriteFailed:  return "WriteFailed";
        case ConfigError::RenameFailed: return "RenameFailed";
        case ConfigError::KeyInvalid:   return "KeyInvalid";
        case ConfigError::ValueInvalid: return "ValueInvalid";
        case ConfigError::FileTooBig:   return "FileTooBig";
    }
    return "Unknown";
}
