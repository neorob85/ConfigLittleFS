/* Compiles the vendored littlefs ONLY on LibreTiny. The ESP8266/ESP32 cores
 * ship their own littlefs, so building ours there would duplicate every lfs_*
 * symbol at link time. Belt and braces with library.json's srcFilter, which
 * already excludes src/vendor/ from direct compilation on every platform. */
#ifdef LIBRETINY

#define LFS_NO_DEBUG

#include "vendor/littlefs/lfs_util.c"
#include "vendor/littlefs/lfs.c"

#endif /* LIBRETINY */
