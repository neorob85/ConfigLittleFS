// LibreTiny (BK7231 & co.) backend: mainline LibreTiny has no filesystem at all,
// so the library bundles upstream littlefs (src/vendor/littlefs, compiled via
// ConfigLFS_lfs_shim.c) and runs it on the "userdata" flash partition through
// the LibreTiny Flash API. The adjacent partitions (kvs, calibration - RF data!)
// are never touched: the filesystem is anchored at the partition start and
// clamped to its length.
#ifdef LIBRETINY

#include "ConfigLFSBackend.h"
#include <Flash.h>

#include "vendor/littlefs/lfs.h"

#if !defined(FLASH_USERDATA_OFFSET) || !defined(FLASH_USERDATA_LENGTH)
#error "ConfigLittleFS: FLASH_USERDATA_* flash layout macros are missing"
#endif

namespace cfglfs {

struct ReadHandle  { lfs_file_t f; };
struct WriteHandle { lfs_file_t f; };

static lfs_t s_lfs;
static struct lfs_config s_cfg;
static uint32_t s_base = 0;
static int s_refcount = 0;
// Set when format()/remount fails while other instances still hold the mount:
// the shared lfs state is gone, so every operation must fail until the last
// holder releases it (touching the freed lfs_t would be a use-after-free).
static bool s_dead = false;

static int lt_read(const struct lfs_config* c, lfs_block_t block, lfs_off_t off,
                   void* buffer, lfs_size_t size) {
    uint32_t addr = s_base + block * c->block_size + off;
    return Flash.readBlock(addr, (uint8_t*)buffer, size) ? 0 : LFS_ERR_IO;
}

static int lt_prog(const struct lfs_config* c, lfs_block_t block, lfs_off_t off,
                   const void* buffer, lfs_size_t size) {
    uint32_t addr = s_base + block * c->block_size + off;
    uint8_t* data = const_cast<uint8_t*>(static_cast<const uint8_t*>(buffer));
    return Flash.writeBlock(addr, data, size) ? 0 : LFS_ERR_IO;
}

static int lt_erase(const struct lfs_config* c, lfs_block_t block) {
    return Flash.eraseSector(s_base + block * c->block_size) ? 0 : LFS_ERR_IO;
}

static int lt_sync(const struct lfs_config*) {
    return 0;
}

bool mount(const ConfigLittleFSOptions& opts) {
    if (s_refcount > 0) {
        if (s_dead) return false;
        s_refcount++;
        return true;
    }
    s_dead = false;
    uint32_t want = opts.fsSizeBytes ? opts.fsSizeBytes : (uint32_t)FLASH_USERDATA_LENGTH;
    uint32_t size = want & ~(uint32_t)0xFFF;      // align down to the 4 KiB erase block
    if (size < 16 * 1024) size = 16 * 1024;       // littlefs floor: superblock pair + data
    if (size > (uint32_t)FLASH_USERDATA_LENGTH) size = (uint32_t)FLASH_USERDATA_LENGTH;
    s_base = (uint32_t)FLASH_USERDATA_OFFSET;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.read  = lt_read;
    s_cfg.prog  = lt_prog;
    s_cfg.erase = lt_erase;
    s_cfg.sync  = lt_sync;
    s_cfg.read_size      = 1;
    // BK7231 flash writes accept arbitrary offsets/lengths; if a chip variant
    // disagrees, switch to prog_size = 256, cache_size = 256 and reformat.
    s_cfg.prog_size      = 1;
    s_cfg.block_size     = 4096;
    s_cfg.block_count    = size / 4096;
    s_cfg.block_cycles   = 500;
    s_cfg.cache_size     = 64;
    s_cfg.lookahead_size = 64;

    int err = lfs_mount(&s_lfs, &s_cfg);
    if (err != 0) {
        // first boot (blank flash) or geometry change: format when allowed
        if (!opts.autoFormat) return false;
        if (lfs_format(&s_lfs, &s_cfg) != 0) return false;
        if (lfs_mount(&s_lfs, &s_cfg) != 0) return false;
    }
    s_refcount = 1;
    return true;
}

void unmount() {
    if (s_refcount == 0) return;
    if (--s_refcount == 0) {
        if (!s_dead) lfs_unmount(&s_lfs);
        s_dead = false;  // a fresh begin() can try mounting again
    }
}

bool format() {
    if (s_refcount == 0 || s_dead) return false;
    lfs_unmount(&s_lfs);
    if (lfs_format(&s_lfs, &s_cfg) != 0 || lfs_mount(&s_lfs, &s_cfg) != 0) {
        s_dead = true;
        return false;
    }
    return true;
}

bool exists(const char* path) {
    struct lfs_info info;
    return !s_dead && lfs_stat(&s_lfs, path, &info) == 0;
}

bool removeFile(const char* path) {
    return !s_dead && lfs_remove(&s_lfs, path) == 0;
}

bool renameFile(const char* from, const char* to) {
    return !s_dead && lfs_rename(&s_lfs, from, to) == 0;
}

long fileSize(const char* path) {
    struct lfs_info info;
    if (s_dead || lfs_stat(&s_lfs, path, &info) != 0 || info.type != LFS_TYPE_REG) return -1;
    return (long)info.size;
}

ReadHandle* openRead(const char* path) {
    if (s_dead) return nullptr;
    ReadHandle* h = new ReadHandle();
    if (lfs_file_open(&s_lfs, &h->f, path, LFS_O_RDONLY) != 0) {
        delete h;
        return nullptr;
    }
    return h;
}

int readChunk(ReadHandle* h, uint8_t* buf, size_t len) {
    return (int)lfs_file_read(&s_lfs, &h->f, buf, len);  // <0 error, 0 EOF
}

void closeRead(ReadHandle* h) {
    lfs_file_close(&s_lfs, &h->f);
    delete h;
}

WriteHandle* openWrite(const char* path) {
    if (s_dead) return nullptr;
    WriteHandle* h = new WriteHandle();
    if (lfs_file_open(&s_lfs, &h->f, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC) != 0) {
        delete h;
        return nullptr;
    }
    return h;
}

bool writeChunk(WriteHandle* h, const uint8_t* data, size_t len) {
    return lfs_file_write(&s_lfs, &h->f, data, len) == (lfs_ssize_t)len;
}

bool closeWrite(WriteHandle* h) {
    bool ok = lfs_file_close(&s_lfs, &h->f) == 0;  // data commits here
    delete h;
    return ok;
}

} // namespace cfglfs

#endif // LIBRETINY
