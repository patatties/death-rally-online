/* pak.h - the archive inside DeathRally.exe (one-file VFS build), read by the launcher (mod/launcher/launcher.c)
 * and the VFS in SDL.dll (sdlwrap/vfs.c). Built by mod/tools/pack.ps1.
 *
 * DeathRally.exe = [stub PE][raw file data ...][index][trailer 512]
 * - The data is raw (uncompressed, no chunks); each file is wholly inside the data section
 *   (offset relative to trailer.data_off), so the VFS reads and maps it straight from the exe.
 * - Trailer (512 bytes, little endian):
 *     0   magic "DRPAK002" (8)
 *     8   format u32 (2)
 *     12  trailer size u32 (512)
 *     16  data_off u64       (end of the stub / start of raw data)
 *     24  data_size u64
 *     32  index_off u64
 *     40  index_size u64
 *     48  index_sha[65]      SHA-256 of the index bytes (lowercase hex)
 *     113 build_id[16]
 *     129 exe_size u64       (total size of the exe)
 *     137 label[64]          vanilla label, e.g. "rem-358270"
 *     201 mod_version[48]    mod version at build
 *     249 reserved[255]
 *     504 end magic "DRPAKEND" (8)
 * - Index: 16-byte header ("DRIDX002", format u32 2, count u32), then per file:
 *     u16 pathlen | path (ASCII, '\\') | u64 off (relative to data_off) | u64 size |
 *     u64 mtime (FILETIME) | sha256[32]
 */
#ifndef DR_PAK_H
#define DR_PAK_H
#include <stdint.h>
#include <string.h>

#define PAK_MAGIC       "DRPAK002"
#define PAK_END         "DRPAKEND"
#define PAK_IDX_MAGIC   "DRIDX002"
#define PAK_FORMAT      2
#define PAK_TRAILER_SIZE 512
#define PAK_IDX_HDR_SIZE 16
#define PAK_MAX_PATH    240

#pragma pack(push, 1)
typedef struct {
    char magic[8];
    uint32_t format;
    uint32_t trailer_size;
    uint64_t data_off;
    uint64_t data_size;
    uint64_t index_off;
    uint64_t index_size;
    char index_sha[65];
    uint8_t build_id[16];
    uint64_t exe_size;
    char label[64];
    char mod_version[48];
    uint8_t reserved[255];
    char end_magic[8];
} pak_trailer;
#pragma pack(pop)
_Static_assert(sizeof(pak_trailer) == PAK_TRAILER_SIZE, "pak_trailer size");

static inline void pak_put32(uint8_t *p, uint32_t v) { int i; for (i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static inline void pak_put64(uint8_t *p, uint64_t v) { int i; for (i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static inline uint32_t pak_get32(const uint8_t *p) { uint32_t v = 0; int i; for (i = 3; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static inline uint64_t pak_get64(const uint8_t *p) { uint64_t v = 0; int i; for (i = 7; i >= 0; i--) v = (v << 8) | p[i]; return v; }

#endif
