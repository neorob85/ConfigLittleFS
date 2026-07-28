# ConfigLittleFS

Simple `name=value ; comment` configuration stored as `/config.ini` on LittleFS.

Supported targets (Arduino framework):

| Platform | Filesystem | FS size configuration |
|---|---|---|
| ESP8266 | core LittleFS | build time: `board_build.ldscript` (e.g. `eagle.flash.4m2m.ld`) |
| ESP32 | core LittleFS | build time: `board_build.partitions` CSV (label `spiffs`) |
| LibreTiny (BK7231…) | **bundled littlefs** on the `userdata` flash partition | **runtime**: `fsSizeBytes` in the constructor options |

On ESP8266/ESP32 remember `board_build.filesystem = littlefs` in `platformio.ini`.
LibreTiny has no filesystem of its own: this library brings upstream littlefs
(BSD-3, `src/vendor/littlefs`) and mounts it inside the `userdata` partition —
never touching the adjacent `kvs`/`calibration` (RF) partitions.

## Quick start

```cpp
#include <ConfigLittleFS.h>

ConfigLittleFS config;              // /config.ini, autoFormat + autoSave on

void setup() {
    config.begin();

    config.set("device_name", "livingroom-node", "friendly name");
    config.set("mqtt_port", 1883);
    config.set("temp_offset", -1.25, 2, "sensor calibration");  // 2 decimals
    config.set("led_enabled", true);

    String name = config.get("device_name");
    int    port = config.getInt("mqtt_port", 1883);
    float  offs = config.getFloat("temp_offset");
    bool   led  = config.getBool("led_enabled");

    config.remove("obsolete_key");

    config.print();                 // dump the whole config.ini on Serial
}
```

Resulting `/config.ini` (human-editable, order and comments preserved):

```ini
device_name=livingroom-node ; friendly name
mqtt_port=1883
temp_offset=-1.25 ; sensor calibration
led_enabled=true
```

## Options (constructor)

```cpp
ConfigLittleFSOptions opts;
opts.filename    = "/config.ini"; // must start with '/', name <= 31 chars
opts.autoFormat  = true;          // format the FS when mounting fails (first boot)
opts.autoSave    = true;          // false = batch changes, then call save()
opts.fsSizeBytes = 64 * 1024;     // LibreTiny ONLY: littlefs size inside userdata
                                  // (0 = whole partition; 4 KiB aligned, min 16 KiB)
opts.partitionLabel = "spiffs";   // ESP32 ONLY: partition label in the CSV
opts.basePath       = "/littlefs";// ESP32 ONLY: VFS mount point
ConfigLittleFS config(opts);
```

## API

All parameter names are `const char*`. Reads are served from the RAM cache, so
they never touch the flash; only the mutating methods can write.

### Lifecycle

| Method | Returns | What it does |
|---|---|---|
| `ConfigLittleFS()` | — | Builds the object with default options (`/config.ini`, `autoFormat` and `autoSave` on). Nothing is mounted yet. |
| `ConfigLittleFS(const ConfigLittleFSOptions& options)` | — | Same, with your own options. The object is **not copyable** (copying would desync the shared mount). |
| `~ConfigLittleFS()` | — | Calls `end()`, so pending changes are saved even if you forget. |
| `begin()` | `bool` | Mounts the filesystem, recovers an interrupted save, parses the file into RAM. `true` on success — a missing config file is **not** an error (you start empty). `false` on an invalid `filename`, a failed mount or an unreadable/oversized file; check `lastError()`. |
| `end()` | `void` | Saves if there are unsaved changes, frees the RAM cache and releases the filesystem. |
| `isMounted()` | `bool` | `true` between a successful `begin()` and `end()`. Every mutating method fails with `NotBegun` when this is `false`. |

### Writing values

Every `set()` overload returns `bool`: `true` when the value is stored (or was
already identical), `false` when the key or value is rejected or the automatic
save fails. **`false` means nothing changed** — neither in RAM nor on flash.

| Overload | Value type | Stored as |
|---|---|---|
| `set(name, value, comment = nullptr)` | `const char*` | the text itself |
| `set(name, value, comment = nullptr)` | `String` | the text itself |
| `set(name, value, comment = nullptr)` | `const __FlashStringHelper*` (`F("…")`) | the text itself |
| `set(name, value, comment = nullptr)` | `char` | one-character string (`','`, not `44`) |
| `set(name, value, comment = nullptr)` | `int`, `unsigned int`, `long`, `unsigned long` | decimal digits |
| `set(name, value, comment = nullptr)` | `bool` | `true` / `false` |
| `set(name, value, decimals = 2, comment = nullptr)` | `float`, `double` | fixed-point text, e.g. `-1.25` |

The `comment` argument: `nullptr` (the default) keeps the comment already on
that line, `""` clears it, any other text replaces it. Key, value and comment
are trimmed of surrounding spaces and tabs before being stored.

`set()` is a **no-op when both value and comment are unchanged** — no dirty
flag, no flash write — so calling it on every boot costs nothing.

Adding a comment to a float requires the explicit decimals argument
(`set("k", 1.5, 2, "note")`); the two-argument form with a floating-point
value is deliberately rejected at compile time, because it would otherwise
resolve to an integer overload and silently store `1`.

### Reading values

None of these touch `lastError()`; a missing key simply yields the default.

| Method | Returns | What it does |
|---|---|---|
| `get(name, defaultValue = "")` | `String` | The value as text. Alias of `getString()`. |
| `getString(name, defaultValue = "")` | `String` | The value as text. |
| `getInt(name, defaultValue = 0)` | `int` | Value parsed as a base-10 integer. |
| `getLong(name, defaultValue = 0)` | `long` | Value parsed as a base-10 long. |
| `getULong(name, defaultValue = 0)` | `unsigned long` | Value parsed as a base-10 unsigned long. |
| `getFloat(name, defaultValue = 0.0f)` | `float` | Value parsed as a floating-point number. |
| `getBool(name, defaultValue = false)` | `bool` | `true` for `true`/`1`/`yes`/`on`, `false` for `false`/`0`/`no`/`off` (case-insensitive); anything else returns the default. |

### Keys and comments

| Method | Returns | What it does |
|---|---|---|
| `exists(name)` | `bool` | `true` if the key is present. |
| `remove(name)` | `bool` | Deletes the key (and its comment). `false` if the key was absent — which is not an error — or if the automatic save failed, in which case the entry is put back. |
| `getComment(name)` | `String` | The comment on that key, `""` if it has none or the key is absent. |
| `setComment(name, comment)` | `bool` | Replaces the comment of an existing key. `false` if the key does not exist. |

### Iteration

Only `name=value` entries are visible here; comment-only and blank lines are
skipped. Indexes follow the order of the file.

| Method | Returns | What it does |
|---|---|---|
| `count()` | `size_t` | How many parameters are stored. |
| `keyAt(index)` | `String` | Name of the parameter at `index`, `""` if out of range. |
| `valueAt(index)` | `String` | Its value, `""` if out of range. |
| `commentAt(index)` | `String` | Its comment, `""` if it has none or out of range. |

### Output

| Method | Returns | What it does |
|---|---|---|
| `print()` | `void` | Prints the whole file on `Serial` — parameters, their comments, full-line comments and blank lines, in file order. |
| `print(Print& out)` | `void` | Same, to any `Print` target (a telnet client, a web response, …). |
| `printPretty()` | `void` | Prints the parameters on `Serial` as an aligned `# / Name / Value / Comment` table, where `#` is the index you pass to `keyAt()`, `valueAt()` and `commentAt()`. The Comment column appears only if at least one entry has one; cells over 32 characters are truncated with `...` for display only. |
| `printPretty(Print& out)` | `void` | Same, to any `Print` target. |
| `getJson(includeComments = true)` | `String` | **Returns** (never prints) the configuration as JSON. With `true`: `{"key":{"value":"v","comment":"c"}, …}` — everything the file holds. With `false`: the flat `{"key":"v", …}` map most web UIs want. Values are always JSON strings and are properly escaped; comment-only and blank lines have no JSON representation and are skipped. |

All three read the RAM cache, so with `autoSave = false` they show your
unsaved changes — what the file *will* contain once you call `save()`.

### Persistence and maintenance

| Method | Returns | What it does |
|---|---|---|
| `save()` | `bool` | Writes the file atomically (temp file, verify, rename). `true` also when there was nothing to save. Needed only with `autoSave = false`. |
| `isDirty()` | `bool` | `true` when the RAM cache holds changes not yet on flash. |
| `clear(alsoSave = true)` | `bool` | Empties the configuration, comment lines included. With `alsoSave` it writes the now-empty file immediately. |
| `format()` | `bool` | **Wipes the entire filesystem**, not just the config file, and leaves the cache empty. |

### Errors

| Method | Returns | What it does |
|---|---|---|
| `lastError()` | `ConfigError` | The last error recorded. It is sticky: only `begin()` resets it, so read it right after a call returned `false`. |
| `lastErrorString()` | `const char*` | The same value as a static, never-null string (e.g. `"MountFailed"`), handy for logging. |

`ConfigError` values: `None`, `NotBegun` (used before `begin()` succeeded),
`MountFailed`, `FormatFailed`, `OpenFailed` (invalid filename or file could
not be opened), `WriteFailed`, `RenameFailed`, `KeyInvalid`, `ValueInvalid`,
`FileTooBig` (the file, or the save you asked for, exceeds 8 KiB).

## File format rules

- One entry per line: `name=value` or `name=value ; comment`.
- The first `=` ends the key; the first `;` after it starts the comment.
- **No escaping**: values cannot contain `;`, CR or LF (rejected with
  `ValueInvalid`). Keys cannot contain `=`, `;`, CR, LF or start with `#`.
- Key, value and comment are trimmed of leading/trailing spaces/tabs.
- Full-line comments (`; ...` or `# ...`), blank lines and malformed lines are
  preserved verbatim in place across save cycles.
- Duplicate keys on load: the first wins; the rest are dropped on the next save.
- Whole file cached in RAM; files over 8 KiB are refused (`FileTooBig`).
  Intended scale: tens of keys, not a database.

## Reliability

Saves are atomic: the file is rewritten to `<filename>.tmp` first (e.g.
`/config.ini.tmp`), verified, then renamed over the target (littlefs rename is
power-loss safe). After a crash mid-save, `begin()` either discards the
leftover temp or adopts it when the config file is missing — you always get a
complete old or new file. A `save()` that would exceed the 8 KiB cap fails
with `FileTooBig` instead of writing a file that `begin()` would later refuse.

**LibreTiny warning:** shrinking `fsSizeBytes` between firmwares makes the old
filesystem unmountable → with `autoFormat` the data is wiped. Growing is safe.
On LibreTiny use a single `ConfigLittleFS` instance.

## Licensing

Library: MIT. Bundled littlefs (`src/vendor/littlefs`): BSD-3-Clause.
