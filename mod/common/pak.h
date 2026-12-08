/* pak.h - the archive inside DeathRally.exe (one-file build), read by the launcher (mod/launcher/launcher.c).
 * Same layout as GTA2 Online's G2PAK, with its own magic.
 *
 * DeathRally.exe = launcher PE + pak appended at the end:
 *   [file data ...][name strings][entries][footer]
 * footer (24 bytes): "DRPAK001", u64 entries offset, u32 entry count, u32 reserved (0)
 * All offsets are from the start of DeathRally.exe. Built by mod/tools/pack.ps1.
 * Flag PAK_EXTRACT: the launcher writes the file to the run folder (in this version: every file).
 */
#ifndef DR_PAK_H
#define DR_PAK_H
#include <stdint.h>

#define PAK_MAGIC   "DRPAK001"
#define PAK_EXTRACT 1

#pragma pack(push, 1)
typedef struct {
    uint32_t name_off;      /* offset of the name (relative path, '\\') */
    uint16_t name_len;
    uint8_t kind, flags;    /* kind: always 0 (the file itself) */
    uint64_t data_off;
    uint32_t data_size;
    uint32_t size;
    uint32_t reserved[2];
} pak_entry;

typedef struct { char magic[8]; uint64_t entries; uint32_t count, reserved; } pak_footer;
#pragma pack(pop)

#endif
