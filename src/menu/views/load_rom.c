#include "../bookkeeping.h"
// SC64SS diagnostics: Perfect Dark boot probe (set by build_ce.sh from SC64SS_PDPROBE)
#ifndef SC64SS_PDPROBE
#define SC64SS_PDPROBE 0
// SC64SS diagnostics (build_ce.sh): Indiana Jones' vector chain copy patched to read
// the relocated words at 0x120 (a bisect against the engine's read watch)
#endif
#include "../cart_load.h"
#include "../datel_codes.h"
#include "../path.h"
#include "../rom_info.h"
#include "../sound.h"
#include "../shadow_cpak.h"
#include "boot/boot.h"
#include "utils/fs.h"
#include "../ui_components/constants.h"
#include "views.h"
#include "../../boot/hook_blob.h"
#include "../../flashcart/flashcart_utils.h"
#include <stdio.h>
#include <string.h>


// SC64SS: one file per save-state slot on the SD card (sd:/savestates/<checkcode>.stN,
// 8 MiB, allocated once with a fresh-file marker in its first sector; the state's
// header lives there too, format v2). At every launch the file's run table (its
// contiguous sector extents) is written into the slot's last 4 KiB (SC64SS_SD_TABLE_OFF)
// so the hook can mirror saves to it and read them back after a power cycle.
// cfg[16 + i] receives the sectors the table covers (0 = no file).
#define SC64SS_STATE_FILE_SIZE  (8 * 1024 * 1024)
#define SC64SS_STATE_FILE_SIZE_B (SC64SS_STATE_IMAGE_OFF + SC64SS_STATE_IMAGE_LEN_B + 0x2000)   /* borrowed mode: head + all 8 MiB + the RSP's memories (hook v10) */
#define SC64SS_STATE_SECTORS    (SC64SS_SD_FILE_SECTORS)
#define SC64SS_STATE_MARKER     (0x53544652UL)   /* "STFR" */
#define SC64SS_STATE_MAGIC      (0x53543634UL)   /* "ST64" */

// SC64SS: the marker sector (STFR, ROM check code, slot) at the start of a state file.
static void sc64ss_state_file_mark (char *fp, uint32_t crc1, uint32_t crc2, uint32_t slot) {
    FILE *f = fopen(fp, "r+b");
    if (f) {
        static uint32_t marker[128];
        memset(marker, 0, sizeof(marker));
        marker[0] = SC64SS_STATE_MARKER;
        marker[1] = crc1;
        marker[2] = crc2;
        marker[3] = slot;
        if (fseek(f, 0, SEEK_SET) == 0) {
            fwrite(marker, 1, sizeof(marker), f);
        }
        fclose(f);
    }
}

// SC64SS: the file's sectors as a run table for the hook: SDR1, n, total, n x {sector,
// file sector, count}. false when the file is missing or too fragmented (64 runs).
static bool sc64ss_state_file_runs (char *fp, uint32_t *table, uint32_t *total, uint32_t max_sectors) {
    uint32_t *secs = malloc(max_sectors * sizeof(uint32_t));
    uint32_t n = 0;
    bool ok = false;
    *total = 0;
    if (secs == NULL) {
        return false;
    }
    memset(secs, 0, max_sectors * sizeof(uint32_t));
    if (!fatfs_get_file_sectors(fp, secs, ADDRESS_TYPE_MEM, max_sectors)) {
        ok = true;
        for (uint32_t s = 0; s < max_sectors; s++) {
            if (secs[s] == 0) {
                break;
            }
            if ((n > 0) && (secs[s] == table[3 + 3 * (n - 1)] + table[5 + 3 * (n - 1)])) {
                table[5 + 3 * (n - 1)]++;
            } else {
                if (n >= SC64SS_SD_RUNS_MAX) {
                    ok = false;
                    break;
                }
                table[3 + 3 * n] = secs[s];
                table[4 + 3 * n] = s;
                table[5 + 3 * n] = 1;
                n++;
            }
            (*total)++;
        }
    }
    free(secs);
    if (!ok || (n == 0)) {
        return false;
    }
    table[0] = SC64SS_SD_RUNS_MAGIC;
    table[1] = n;
    table[2] = *total;
    return true;
}

// SC64SS: the state slots live in cart SDRAM above the ROM, SC64SS_STATE_SLOT_LEN apart
// (1 MiB aligned after the ROM), below the hook's staging copy; hook_blob.h carries the
// layout the hook was built with. Returns the slot count (0: the ROM leaves no room).
static uint32_t sc64ss_slot_table (int64_t rom_size, uint32_t *slots, uint32_t stride) {
    uint32_t n = 0;
    if (rom_size <= 0) {
        return 0;
    }
    uint64_t base = 0x10000000ULL + (((uint64_t) rom_size + 0xFFFFFULL) & ~0xFFFFFULL);
    for (uint64_t a = base; ((a + stride) <= SC64SS_FRAME_STASH_PI) && (n < SC64SS_SLOTS_MAX); a += stride) {   // below the frame stash (hook.c), which sits below the staging
        slots[n++] = (uint32_t) a;
    }
    return n;
}

static void sc64ss_prepare_state_files (menu_t *menu, uint32_t *cfg, uint32_t n, bool borrowed) {
    // one slot layout and one file size for both placements: the Slow motion
    // option (the resident hook) can be switched on and off without losing a state
    (void) borrowed;
    uint32_t file_size = SC64SS_STATE_FILE_SIZE_B;
    uint32_t file_sectors = SC64SS_SD_FILE_SECTORS_B;
    uint32_t table_off = SC64SS_SD_TABLE_OFF_B;
    uint64_t check_code = (uint64_t) menu->load.rom_info.check_code;
    uint32_t crc1 = (uint32_t) (check_code >> 32);
    uint32_t crc2 = (uint32_t) (check_code & 0xFFFFFFFFULL);
    static uint32_t table[4 + 3 * SC64SS_SD_RUNS_MAX] __attribute__((aligned(16)));
    path_t *dir = path_init(menu->storage_prefix, "/savestates");   // the state files at the top of it, the paks in paks/
    if (!directory_exists(path_get(dir))) {
        directory_create(path_get(dir));
    }
    cfg[27] &= ~0xF00UL;               // hook_cfg.spare bits 8..11: the slot (+1) to resume at boot
    for (uint32_t i = 0; i < n; i++) {
        char name[48];
        uint32_t total = 0;
        cfg[16 + i] = 0;
        snprintf(name, sizeof(name), "%08lX%08lX.st%lu", (unsigned long) crc1, (unsigned long) crc2, (unsigned long) i);
        path_t *file = path_clone(dir);
        path_push(file, name);
        char *fp = path_get(file);
        if (file_exists(fp) && (file_get_size(fp) < (int64_t) file_size)) {
            // a file from the first release (16 KiB shorter)
            remove(fp);
            debugf("SC64SS: state file %s was too small, remade\n", fp);
        }
        if (!file_exists(fp)) {
            if (file_allocate(fp, file_size)) {
                debugf("SC64SS: could not allocate %s\n", fp);
                path_free(file);
                continue;
            }
            sc64ss_state_file_mark(fp, crc1, crc2, i);
            debugf("SC64SS: state file %s created\n", fp);
        } else {
            // a file from before format v2 (header at 7.75 MiB) or anything else that
            // does not start with our marker or a state: mark it fresh
            uint32_t head[3] = {0, 0, 0};   // magic, version, flags
            uint32_t w0 = 0;
            FILE *f = fopen(fp, "rb");
            if (f) {
                if (fread(head, 1, sizeof(head), f) == sizeof(head)) {
                    w0 = head[0];
                }
                fclose(f);
            }
            if ((w0 != SC64SS_STATE_MARKER) && (w0 != SC64SS_STATE_MAGIC)) {
                sc64ss_state_file_mark(fp, crc1, crc2, i);
                debugf("SC64SS: state file %s re-marked\n", fp);
            } else if ((w0 == SC64SS_STATE_MAGIC) && (head[2] & 4) && !(cfg[27] & 0xF00UL)) {
                cfg[27] |= (i + 1) << 8;   // a suspended state: the hook loads it once the game is up
                debugf("SC64SS: state file %s resumes at boot\n", fp);
            }
        }
        memset(table, 0, sizeof(table));
        if (sc64ss_state_file_runs(fp, table, &total, file_sectors)) {
            data_cache_hit_writeback(table, sizeof(table));
            dma_write(table, cfg[2 + i] + table_off, sizeof(table));
            cfg[16 + i] = total;
        } else {
            debugf("SC64SS: no run table for %s\n", fp);
        }
        path_free(file);
    }
    path_free(dir);
}

// SC64SS: a freshly formatted Controller Pak image (one bank), laid out the way
// libdragon's cpakfs_format writes a real one: the ID block at 0x20/0x60/0x80/0xC0
// (serial, device id 1, one bank, two checksums), the FAT at 0x100 with a backup at
// 0x200 (five reserved pages, the rest free, a checksum byte in entry 0), an empty
// note table at 0x300.
static void sc64ss_pak_format (uint8_t *img, uint32_t crc1, uint32_t crc2) {
    uint8_t id[32];
    uint32_t seed = crc1 ^ (crc2 * 2654435761u) ^ (uint32_t) get_ticks();
    uint32_t sum = 0;
    memset(img, 0, SC64SS_VPAK_LEN);
    memset(id, 0, sizeof(id));
    for (int i = 0; i < 16; i++) {
        seed = seed * 1103515245u + 12345u;
        id[i] = (uint8_t) (seed >> 24);
    }
    memcpy(id + 16, "SC64SS", 6);
    id[24] = 0x00; id[25] = 0x01;      // device id
    id[26] = 0x01; id[27] = 0x00;      // one bank
    for (int i = 0; i < 28; i += 2) {
        sum += (uint32_t) ((id[i] << 8) | id[i + 1]);
    }
    sum &= 0xFFFF;
    id[28] = (uint8_t) (sum >> 8); id[29] = (uint8_t) sum;
    sum = (0xFFF2 - sum) & 0xFFFF;
    id[30] = (uint8_t) (sum >> 8); id[31] = (uint8_t) sum;
    memcpy(img + 0x20, id, 32);
    memcpy(img + 0x60, id, 32);
    memcpy(img + 0x80, id, 32);
    memcpy(img + 0xC0, id, 32);
    uint8_t *fat = img + 0x100;
    uint32_t chk = 0;
    for (int i = 5; i < 128; i++) {
        fat[2 * i] = 0;
        fat[2 * i + 1] = 3;
    }
    for (int i = 1; i < 128; i++) {
        chk += fat[2 * i] + fat[2 * i + 1];
    }
    fat[0] = 0;
    fat[1] = (uint8_t) chk;
    memcpy(img + 0x200, fat, 256);
}

// SC64SS: the game's virtual Controller Pak: sd:/savestates/paks/<checkcode>.pak (32 KiB, a
// plain pak image the menu's Controller Pak tools can read), created formatted, loaded
// into cart memory at SC64SS_VPAK_PI with its run table after it. true = the hook may
// enable the pak (cfg spare bit 2).
static bool sc64ss_prepare_pak (menu_t *menu) {
    static uint8_t img[SC64SS_VPAK_LEN] __attribute__((aligned(16)));
    static uint32_t table[4 + 3 * SC64SS_SD_RUNS_MAX] __attribute__((aligned(16)));
    uint64_t check_code = (uint64_t) menu->load.rom_info.check_code;
    uint32_t crc1 = (uint32_t) (check_code >> 32);
    uint32_t crc2 = (uint32_t) (check_code & 0xFFFFFFFFULL);
    uint32_t total = 0;
    bool ok = false;
    char name[48];
    path_t *dir = path_init(menu->storage_prefix, "/savestates");
    if (!directory_exists(path_get(dir))) {
        directory_create(path_get(dir));
    }
    path_push(dir, "paks");
    if (!directory_exists(path_get(dir))) {
        directory_create(path_get(dir));
    }
    snprintf(name, sizeof(name), "%08lX%08lX.pak", (unsigned long) crc1, (unsigned long) crc2);
    path_t *file = path_clone(dir);
    path_push(file, name);
    char *fp = path_get(file);
    FILE *f = fopen(fp, "rb");
    if (f) {
        size_t got = fread(img, 1, SC64SS_VPAK_LEN, f);
        fclose(f);
        ok = (got == SC64SS_VPAK_LEN);
    }
    if (!ok) {
        sc64ss_pak_format(img, crc1, crc2);
        f = fopen(fp, "wb");
        if (f) {
            ok = (fwrite(img, 1, SC64SS_VPAK_LEN, f) == SC64SS_VPAK_LEN);
            fclose(f);
        }
        debugf("SC64SS: pak file %s %s\n", fp, ok ? "created" : "NOT created");
    }
    if (ok) {
        memset(table, 0, sizeof(table));
        ok = sc64ss_state_file_runs(fp, table, &total, SC64SS_VPAK_LEN / 512);
        if (ok && (total >= SC64SS_VPAK_LEN / 512)) {
            data_cache_hit_writeback(img, sizeof(img));
            dma_write(img, SC64SS_VPAK_PI, sizeof(img));
            data_cache_hit_writeback(table, sizeof(table));
            dma_write(table, SC64SS_VPAK_PI + SC64SS_VPAK_LEN, sizeof(table));
            // borrowed mode: the pak's control block starts clean ('VPK1', state 0: the
            // hook installs the game's handler patch in a service borrow, the monitor's
            // server keeps its dirty stamp and bank byte here)
            static uint32_t ctl[16] __attribute__((aligned(16)));
            memset(ctl, 0, sizeof(ctl));
            ctl[0] = 0x56504B31UL;
            data_cache_hit_writeback(ctl, sizeof(ctl));
            dma_write(ctl, SC64SS_VPAK_CTL_PI, sizeof(ctl));
            debugf("SC64SS: virtual pak loaded from %s\n", fp);
        } else {
            debugf("SC64SS: no run table for %s\n", fp);
            ok = false;
        }
    }
    path_free(file);
    path_free(dir);
    return ok;
}

static bool show_extra_info_message = false;
static bool show_advanced_info_message = false;
static bool show_expansion_pak_warning = false;
static bool show_shadow_cpak_warning;
static bool launch_without_shadow_cpak;
static bool boot_without_cheats = false;
static component_boxart_t *boxart;
static component_boxart_t *pending_boxart;
static bool boxart_sd_fallback_attempted = false;
static char *rom_filename = NULL;

static int16_t current_metadata_image_index = 0;
static const file_image_type_t metadata_image_types[] = {
    IMAGE_BOXART_FRONT,
    IMAGE_BOXART_BACK,
    IMAGE_BOXART_LEFT,
    IMAGE_BOXART_RIGHT,
    IMAGE_BOXART_TOP,
    IMAGE_BOXART_BOTTOM,
    IMAGE_GAMEPAK_FRONT,
    IMAGE_GAMEPAK_BACK
};
#define METADATA_IMAGE_CACHE_MAX (6 /* boxart */ + 2 /* cartart */ + ROM_METADATA_MAX_SCREENSHOTS /* screenshots */)
static const uint16_t metadata_image_type_count = sizeof(metadata_image_types) / sizeof(metadata_image_types[0]);
static const char *metadata_image_names[METADATA_IMAGE_CACHE_MAX];
static bool metadata_image_embedded[METADATA_IMAGE_CACHE_MAX];
static bool metadata_image_available[METADATA_IMAGE_CACHE_MAX];
static uint16_t metadata_image_count;
static bool metadata_images_scanned = false;

static char *full_description_cache = NULL;
static bool full_description_cache_loaded = false;

static bool advanced_homebrew_info_computed = false;
static rom_libdragon_version_t advanced_homebrew_libdragon_version;

static void scan_metadata_images(menu_t *menu) {
    if (metadata_images_scanned) {
        return;
    }

    metadata_image_count = 0;
    if (menu->load.rom_info.meta.metadata_zip_path) {
        const char *filenames[METADATA_IMAGE_CACHE_MAX];
        bool supported[METADATA_IMAGE_CACHE_MAX];
        size_t filename_count = 0;

        for (uint16_t i = 0; i < 6 && filename_count < METADATA_IMAGE_CACHE_MAX; i++) {
            if (menu->load.rom_info.meta.boxart[i] && menu->load.rom_info.meta.boxart[i][0]) {
                filenames[filename_count++] = menu->load.rom_info.meta.boxart[i];
            }
        }
        for (uint16_t i = 0; i < 2 && filename_count < METADATA_IMAGE_CACHE_MAX; i++) {
            if (menu->load.rom_info.meta.cartart[i] && menu->load.rom_info.meta.cartart[i][0]) {
                filenames[filename_count++] = menu->load.rom_info.meta.cartart[i];
            }
        }
        for (uint16_t i = 0; i < menu->load.rom_info.meta.screenshot_count
                && filename_count < METADATA_IMAGE_CACHE_MAX; i++) {
            if (menu->load.rom_info.meta.screenshots[i]
                    && menu->load.rom_info.meta.screenshots[i][0]) {
                filenames[filename_count++] = menu->load.rom_info.meta.screenshots[i];
            }
        }

        if (filename_count > 0
                && rom_info_metadata_images_supported(&menu->load.rom_info, filenames,
                                                     filename_count, supported)) {
            for (size_t i = 0; i < filename_count; i++) {
                if (supported[i]) {
                    metadata_image_names[metadata_image_count] = filenames[i];
                    metadata_image_embedded[metadata_image_count] = true;
                    metadata_image_available[metadata_image_count++] = true;
                }
            }
        }

        if (metadata_image_count > 0) {
            metadata_images_scanned = true;
            return;
        }
    }

    path_t *path = rom_info_resolve_metadata_directory(
        menu->storage_prefix, METADATA_BASE_DIRECTORY, menu->load.rom_info.game_code, menu->load.rom_info.title, NULL);

    bool dir_exists = directory_exists(path_get(path));

    if (dir_exists) {
        // Filenames array matches metadata_image_types order for indexed access
        // Note: This mapping is also present in boxart.c but duplicated here
        // for efficient scanning without calling into the component layer
        char *filenames[] = {
            "boxart_front.png",
            "boxart_back.png",
            "boxart_left.png",
            "boxart_right.png",
            "boxart_top.png",
            "boxart_bottom.png",
            "gamepak_front.png",
            "gamepak_back.png"
        };

        for (uint16_t i = 0; i < metadata_image_type_count; i++) {
            path_push(path, filenames[i]);
            metadata_image_names[i] = filenames[i];
            metadata_image_embedded[i] = false;
            metadata_image_available[i] = file_exists(path_get(path));
            path_pop(path);
        }
        metadata_image_count = metadata_image_type_count;
    } else {
        // No directory exists, mark all images as unavailable
        metadata_image_count = metadata_image_type_count;
        for (uint16_t i = 0; i < metadata_image_count; i++) {
            metadata_image_available[i] = false;
        }
    }

    debugf("Metadata: Scanned metadata for ROM at %s. \n", path_get(path));

    path_free(path);
    metadata_images_scanned = true;
}

static const char *load_full_description(menu_t *menu) {
    if (full_description_cache_loaded) {
        return full_description_cache;
    }

    full_description_cache_loaded = true;

    if (!menu->load.rom_info.meta.long_description_fn ||
        menu->load.rom_info.meta.long_description_fn[0] == '\0') {
        return NULL;
    }

    debugf("[DESC] loading '%s' (zip='%s')\n",
        menu->load.rom_info.meta.long_description_fn,
        menu->load.rom_info.meta.metadata_zip_path ? menu->load.rom_info.meta.metadata_zip_path : "(none)");

    // Metadata sourced from a ZIP (a .meta file, or a ZIP embedded in the ROM itself)
    // stores the long description as a file entry within that same ZIP archive,
    // just like boxart/screenshot images.
    if (menu->load.rom_info.meta.metadata_zip_path) {
        uint8_t *data = NULL;
        size_t size = 0;

        if (rom_info_extract_metadata_image(&menu->load.rom_info, menu->load.rom_info.meta.long_description_fn,
                                            &data, &size) && data && size > 0) {
            full_description_cache = malloc(size + 1);
            if (full_description_cache) {
                memcpy(full_description_cache, data, size);
                full_description_cache[size] = '\0';
            }
        }
        free(data);
        return full_description_cache;
    }

    // Otherwise, metadata was sourced from a flat metadata.ini, which rom_info.c itself
    // tries to load first from right next to the ROM, only falling back to the shared
    // metadata database if that file doesn't exist. Mirror the same order here, since
    // the long description is a sibling text file wherever that metadata.ini was found.
    path_t *desc_path = path_clone(menu->load.rom_path);
    path_pop(desc_path); // directory containing the ROM
    path_push(desc_path, menu->load.rom_info.meta.long_description_fn);

    if (!file_exists(path_get(desc_path))) {
        path_free(desc_path);

        bool used_region_code = false;
        path_t *desc_dir = rom_info_resolve_metadata_directory(
            menu->storage_prefix, METADATA_BASE_DIRECTORY, menu->load.rom_info.game_code, menu->load.rom_info.title,
            &used_region_code);

        desc_path = path_clone_push(desc_dir, menu->load.rom_info.meta.long_description_fn);

        // The description file is frequently shared across regions and may live in the
        // parent (region-less) directory even when metadata.ini itself is region-specific.
        // Pop the region component from the directory alone (not desc_path, which may
        // have a long_description_fn containing its own subdirectory components, e.g.
        // "text/description.txt") before re-appending the filename.
        if (used_region_code && !file_exists(path_get(desc_path))) {
            path_free(desc_path);
            path_pop(desc_dir); // remove region letter
            desc_path = path_clone_push(desc_dir, menu->load.rom_info.meta.long_description_fn);
        }

        path_free(desc_dir);
    }

    char *desc_file_path = (char *)path_get(desc_path);

    if (file_exists(desc_file_path)) {
        FILE *f = fopen(desc_file_path, "r");
        if (f) {
            fseek(f, 0, SEEK_END);
            long size = ftell(f);
            fseek(f, 0, SEEK_SET);

            if (size > 0 && size <= 64 * 1024) {
                full_description_cache = malloc(size + 1);
                if (full_description_cache) {
                    if (fread(full_description_cache, 1, size, f) == (size_t)size) {
                        full_description_cache[size] = '\0';
                        fclose(f);
                        debugf("[DESC] loaded %ld bytes from '%s'\n", size, desc_file_path);
                        path_free(desc_path);
                        return full_description_cache;
                    }
                    free(full_description_cache);
                    full_description_cache = NULL;
                }
            }
            fclose(f);
        }
    }

    debugf("[DESC] '%s' not found\n", desc_file_path);
    path_free(desc_path);
    return NULL;
}

static bool has_full_description(menu_t *menu) {
    return menu->load.rom_info.meta.long_description_fn &&
        menu->load.rom_info.meta.long_description_fn[0] != '\0';
}

#define ROM_DESCRIPTION_INLINE_BODY_MAX 110

static const char *format_rom_description(menu_t *menu) {
    static char description_display_buffer[ROM_DESCRIPTION_INLINE_BODY_MAX + 16];

    const char *short_description =
        (menu->load.rom_info.meta.short_description != NULL && strlen(menu->load.rom_info.meta.short_description) > 0)
        ? menu->load.rom_info.meta.short_description
        : "No description available.";

    bool description_available = false;
    if (menu->settings.show_full_rom_descriptions) {
        description_available = has_full_description(menu);
    }

    size_t len = strlen(short_description);
    bool truncated = len > ROM_DESCRIPTION_INLINE_BODY_MAX;
    size_t copy_len = truncated ? ROM_DESCRIPTION_INLINE_BODY_MAX : len;

    if (truncated) {
        // Avoid splitting a multi-byte UTF-8 sequence: back up over any continuation
        // bytes (10xxxxxx) so the cut lands on a complete code-point boundary.
        while (copy_len > 0 && (short_description[copy_len] & 0xC0) == 0x80) {
            copy_len--;
        }
    }

    if (!truncated && !description_available) {
        return short_description;
    }

    char body[ROM_DESCRIPTION_INLINE_BODY_MAX + 1];
    memcpy(body, short_description, copy_len);
    body[copy_len] = '\0';

    if (description_available) {
        // A full/long description is available; the ellipsis and down arrow hint that
        // pressing Down opens the complete, scrollable text.
        snprintf(description_display_buffer, sizeof(description_display_buffer), "%s... ▼", body);
    } else {
        snprintf(description_display_buffer, sizeof(description_display_buffer), "%s...", body);
    }
    return description_display_buffer;
}

static char *convert_error_message (rom_err_t err) {
    switch (err) {
        case ROM_ERR_LOAD_IO: return "I/O error during loading ROM information and/or options";
        case ROM_ERR_SAVE_IO: return "I/O error during storing ROM options";
        case ROM_ERR_NO_FILE: return "Couldn't open ROM file";
        default: return "Unknown ROM info load error";
    }
}

static const char *format_rom_endianness (rom_endianness_t endianness) {
    switch (endianness) {
        case ENDIANNESS_BIG: return "Big (default)";
        case ENDIANNESS_LITTLE: return "Little (unsupported)";
        case ENDIANNESS_BYTE_SWAP: return "Byte swapped";
        default: return "Unknown";
    }
}

static const char *format_rom_media_type (rom_category_type_t media_type) {
    switch (media_type) {
        case N64_CART: return "Cartridge";
        case N64_DISK: return "Disk";
        case N64_CART_EXPANDABLE: return "Cartridge (Expandable)";
        case N64_DISK_EXPANDABLE: return "Disk (Expandable)";
        case N64_ALECK64: return "Aleck64";
        default: return "Unknown";
    }
}

static const char *format_rom_destination_market (rom_destination_type_t market_type) {
    // TODO: These are all assumptions and should be corrected if required.
    // From http://n64devkit.square7.ch/info/submission/pal/01-01.html
    switch (market_type) {
        case MARKET_JAPANESE_MULTI: return "Japanese & English"; // 1080 Snowboarding JPN
        case MARKET_BRAZILIAN: return "Brazilian (Portuguese)";
        case MARKET_CHINESE: return "Chinese";
        case MARKET_GERMAN: return "German";
        case MARKET_NORTH_AMERICA: return "American English";
        case MARKET_FRENCH: return "French";
        case MARKET_DUTCH: return "Dutch";
        case MARKET_ITALIAN: return "Italian";
        case MARKET_JAPANESE: return "Japanese";
        case MARKET_KOREAN: return "Korean";
        case MARKET_CANADIAN: return "Canadaian (English & French)";
        case MARKET_SPANISH: return "Spanish";
        case MARKET_AUSTRALIAN: return "Australian (English)";
        case MARKET_SCANDINAVIAN: return "Scandinavian";
        case MARKET_GATEWAY64_NTSC: return "LodgeNet/Gateway (NTSC)";
        case MARKET_GATEWAY64_PAL: return "LodgeNet/Gateway (PAL)";
        case MARKET_EUROPEAN_BASIC: return "PAL (includes English)"; // Mostly EU but is used on some Australian ROMs
        case MARKET_OTHER_X: return "Regional (non specific)"; // FIXME: AUS HSV Racing ROM's and Asia Top Gear Rally use this so not only EUR
        case MARKET_OTHER_Y: return "European (non specific)";
        case MARKET_OTHER_Z: return "Regional (unknown)";
        default: return "Unknown";
    }
}

static const char *format_rom_save_type (rom_save_type_t save_type, bool supports_cpak) {
    switch (save_type) {
        case SAVE_TYPE_NONE: return supports_cpak ? "Controller PAK" : "None";
        case SAVE_TYPE_EEPROM_4KBIT: return supports_cpak ?   "EEPROM 4kbit | Controller PAK" : "EEPROM 4kbit";
        case SAVE_TYPE_EEPROM_16KBIT: return supports_cpak ?  "EEPROM 16kbit | Controller PAK" : "EEPROM 16kbit";
        case SAVE_TYPE_SRAM_256KBIT: return supports_cpak ?   "SRAM 256kbit | Controller PAK" : "SRAM 256kbit";
        case SAVE_TYPE_SRAM_BANKED: return supports_cpak ?    "SRAM 768kbit / 3 banks | Controller PAK" : "SRAM 768kbit / 3 banks";
        case SAVE_TYPE_SRAM_1MBIT: return supports_cpak ?     "SRAM 1Mbit | Controller PAK" : "SRAM 1Mbit";
        case SAVE_TYPE_FLASHRAM_1MBIT: return supports_cpak ? "FlashRAM 1Mbit | Controller PAK" : "FlashRAM 1Mbit";
        case SAVE_TYPE_FLASHRAM_PKST2: return supports_cpak ? "FlashRAM (Pokemon Stadium 2) | Controller PAK" : "FlashRAM (Pokemon Stadium 2)";
        default: return "Unknown";
    }
}

static const char *format_rom_tv_type (rom_tv_type_t tv_type, bool region_free) {
    switch (tv_type) {
        case ROM_TV_TYPE_PAL: return region_free ? "PAL (Region-free)" : "PAL";
        case ROM_TV_TYPE_NTSC: return region_free ? "NTSC (Region-free)" : "NTSC";
        case ROM_TV_TYPE_MPAL: return region_free ? "MPAL (Region-free)" : "MPAL";
        default: return region_free ? "Global (Region-free)" : "Unknown";
    }
}

static const char *format_rom_expansion_pak_info (rom_expansion_pak_t expansion_pak_info) {
    switch (expansion_pak_info) {
        case EXPANSION_PAK_REQUIRED: return "Required"; // This ROM requires the Expansion Pak to run.
        case EXPANSION_PAK_RECOMMENDED: return "Recommended"; // This ROM will run without the Expansion Pak, but will have limited functionality or performance.
        case EXPANSION_PAK_UNUSED: return "Not used"; // This ROM does not use the Expansion Pak.
        case EXPANSION_PAK_FAULTY: return "May require ROM patch";
        default: return "Unspecified"; // This ROM will probably run without the Expansion Pak, and will have full functionality.
    }
}

static const char *format_rom_pak_feature_info (bool pak_feature_info) {
    if (pak_feature_info) {
        return "Supported";
    } else {
        return "Not used";
    }
}

static const char *format_cic_type (rom_cic_type_t cic_type) {
    switch (cic_type) {
        case ROM_CIC_TYPE_5101: return "5101";
        case ROM_CIC_TYPE_5167: return "5167";
        case ROM_CIC_TYPE_6101: return "6101";
        case ROM_CIC_TYPE_7102: return "7102";
        case ROM_CIC_TYPE_x102: return "6102 / 7101";
        case ROM_CIC_TYPE_x103: return "6103 / 7103";
        case ROM_CIC_TYPE_x105: return "6105 / 7105";
        case ROM_CIC_TYPE_x106: return "6106 / 7106";
        case ROM_CIC_TYPE_8301: return "8301";
        case ROM_CIC_TYPE_8302: return "8302";
        case ROM_CIC_TYPE_8303: return "8303";
        case ROM_CIC_TYPE_8401: return "8401";
        case ROM_CIC_TYPE_8501: return "8501";
        default: return "Unknown";
    }
}

static const char *format_age_rating (uint32_t age_rating) {
    if (age_rating >= 18) {
        return "Adults Only";
    }
    else if (age_rating >= 17) {
        return "Mature";
    }
    else if (age_rating >= 13) {
        return "Teen";
    }
    else if (age_rating >= 10) {
        return "Everyone 10+";
    }
    else if (age_rating > 0) {
        return "Everyone";
    }
    else if (age_rating == 0) {
        return "None";
    }
    else {
        return "Unknown";
    }
}

static inline const char *format_boolean_type (bool bool_value) {
    return bool_value ? "On" : "Off";
}

// Forward declarations for default selection helpers (defined after context menu structs)
static int get_rom_cic_override_current_selection (menu_t *menu);
static int get_rom_save_override_current_selection (menu_t *menu);
static int get_rom_tv_override_current_selection (menu_t *menu);
static int get_rom_cheat_override_current_selection (menu_t *menu);
static int get_rom_savestate_current_selection (menu_t *menu);
static int get_rom_vpak_current_selection (menu_t *menu);
static int get_rom_slowmotion_current_selection (menu_t *menu);
#ifdef FEATURE_PATCHER_GUI_ENABLED
static int get_rom_patch_override_current_selection (menu_t *menu);
#endif

static void set_cic_type (menu_t *menu, void *arg) {
    rom_cic_type_t cic_type = (rom_cic_type_t) (arg);
    rom_err_t err = rom_config_override_cic_type(menu->load.rom_path, &menu->load.rom_info, cic_type);
    if (err != ROM_OK) {
        menu_show_error(menu, convert_error_message(err));
    }
    menu->browser.reload = true;
}

static void set_save_type (menu_t *menu, void *arg) {
    rom_save_type_t save_type = (rom_save_type_t) (arg);
    rom_err_t err = rom_config_override_save_type(menu->load.rom_path, &menu->load.rom_info, save_type);
    if (err != ROM_OK) {
        menu_show_error(menu, convert_error_message(err));
    }
    menu->browser.reload = true;
}

static void set_tv_type (menu_t *menu, void *arg) {
    rom_tv_type_t tv_type = (rom_tv_type_t) (arg);
    rom_err_t err = rom_config_override_tv_type(menu->load.rom_path, &menu->load.rom_info, tv_type);
    if (err != ROM_OK) {
        menu_show_error(menu, convert_error_message(err));
    }
    menu->browser.reload = true;
}
#ifdef FEATURE_AUTOLOAD_ROM_ENABLED
static void set_autoload_type (menu_t *menu, void *arg) {
    // Save the ROM this screen shows. From the History or Favorites tab, the browser's
    // directory and entry can be another file. The path is rebuilt from the storage
    // prefix first: bookkeeping loads its paths with path_create(), and path_pop() on
    // one of those would cut a ROM in the root folder back to "sd:".
    path_t *rom = path_init(menu->storage_prefix, strip_fs_prefix(path_get(menu->load.rom_path)));
    free(menu->settings.rom_autoload_filename);
    menu->settings.rom_autoload_filename = strdup(path_last_get(rom));
    path_pop(rom);
    free(menu->settings.rom_autoload_path);
    menu->settings.rom_autoload_path = strdup(strip_fs_prefix(path_get(rom)));
    path_free(rom);
    // FIXME: add a confirmation box here! (press start on reboot)
    menu->settings.rom_autoload_enabled = true;
    settings_save(&menu->settings);
    menu->browser.reload = true;
}
#endif

static void set_cheat_option(menu_t *menu, void *arg) {
    debugf("Load Rom: setting cheat option to %d\n", (int)arg);
    if (!is_memory_expanded()) {
        // If the Expansion pak is not installed, we cannot use cheats, and force it to off (just incase).
        rom_config_setting_set_cheats(menu->load.rom_path, &menu->load.rom_info, false);
        menu_show_error(menu, "Datel Cheats require an Expansion Pak");
        menu->browser.reload = true;
    }
    else {
        bool enabled = (bool)arg;
        rom_config_setting_set_cheats(menu->load.rom_path, &menu->load.rom_info, enabled);
        if (enabled && !cheats_loaded_for_rom_path(menu->load.rom_path)) {
            // Load the cheat list right away so it's ready to apply without requiring a
            // separate Datel Code Editor visit first. Skipped if the user already applied
            // (possibly unsaved) changes via the editor for this exact ROM, so enabling
            // the setting afterwards doesn't discard them.
            load_cheats_for_rom_path(menu->load.rom_path);
        }
        menu->browser.reload = true;
    }
}

// SC64SS: save states need the Expansion Pak (the hook lives in its top 64 KiB) and
// room for at least one slot in cart SDRAM above the ROM.
static void set_savestate_option (menu_t *menu, void *arg) {
    bool enabled = (bool)arg;
    if (enabled && !is_memory_expanded()) {
        rom_config_setting_set_savestates(menu->load.rom_path, &menu->load.rom_info, false);
        menu_show_error(menu, "Save States require an Expansion Pak");
        menu->browser.reload = true;
        return;
    }
    if (enabled) {
        uint32_t slots[SC64SS_SLOTS_MAX];
        if (sc64ss_slot_table(file_get_size(path_get(menu->load.rom_path)), slots, SC64SS_STATE_SLOT_LEN_B) == 0) {
            rom_config_setting_set_savestates(menu->load.rom_path, &menu->load.rom_info, false);
            menu_show_error(menu, "No room for save states:\nthe ROM fills the cartridge memory");
            menu->browser.reload = true;
            return;
        }
    }
    rom_config_setting_set_savestates(menu->load.rom_path, &menu->load.rom_info, enabled);
    menu->browser.reload = true;
}

// SC64SS: the virtual Controller Pak rides on the same engine as save states (in
// borrowed mode the monitor serves it from the cart).
static void set_vpak_option (menu_t *menu, void *arg) {
    bool enabled = (bool)arg;
    if (enabled && !is_memory_expanded()) {
        rom_config_setting_set_vpak(menu->load.rom_path, &menu->load.rom_info, false);
        menu_show_error(menu, "The virtual Controller Pak requires an Expansion Pak");
        menu->browser.reload = true;
        return;
    }
    rom_config_setting_set_vpak(menu->load.rom_path, &menu->load.rom_info, enabled);
    menu->browser.reload = true;
}

// SC64SS: Slow motion (the panel's Game page: 1/2, 1/4, 1/8, frame step, the sound
// slowed to match) needs the routine resident at the top of RAM, where it can hold the
// game between frames; the cartridge-side engine cannot. The option is the placement:
// on = the resident hook (hook_borrowed=0), off = the borrowed engine, the default.
// Slots and files have one layout for both, so switching loses no state; a state saved
// with it on holds the RAM below the routine (7.75 MiB) and loads either way. Games
// that use all of the Expansion Pak (Donkey Kong 64, Perfect Dark, Indiana Jones, Rush
// 2049) do not boot with it on: the docs say so, and switching it back off is the cure.
static void set_slowmotion_option (menu_t *menu, void *arg) {
    bool enabled = (bool)arg;
    if (enabled && !is_memory_expanded()) {
        rom_config_setting_set_hook_borrowed(menu->load.rom_path, &menu->load.rom_info, true);
        menu_show_error(menu, "Slow motion requires an Expansion Pak");
        menu->browser.reload = true;
        return;
    }
    rom_config_setting_set_hook_borrowed(menu->load.rom_path, &menu->load.rom_info, !enabled);
    menu->browser.reload = true;
}

static void open_datel_code_editor (menu_t *menu, void *arg) {
    (void)arg;

    if (!is_memory_expanded()) {
        rom_config_setting_set_cheats(menu->load.rom_path, &menu->load.rom_info, false);
        menu_show_error(menu, "Datel Cheats require an Expansion Pak");
        menu->browser.reload = true;
        return;
    }

    menu->next_mode = MENU_MODE_DATEL_CODE_EDITOR;
}

static void set_clear_rdram_option(menu_t *menu, void *arg) {
    bool enabled = (bool)arg;
    rom_config_setting_set_clear_rdram(menu->load.rom_path, &menu->load.rom_info, enabled);
    menu->browser.reload = true;
}

static void add_favorite (menu_t *menu, void *arg) {
    bookkeeping_favorite_add(&menu->bookkeeping, menu->load.rom_path, NULL, BOOKKEEPING_TYPE_ROM);
}

static void iterate_metadata_image(menu_t *menu, int direction) {
    scan_metadata_images(menu);
    if (metadata_image_count == 0) return;
    bool has_available_image = false;
    for (uint16_t i = 0; i < metadata_image_count; i++) {
        if (metadata_image_available[i]) {
            has_available_image = true;
            break;
        }
    }
    if (!has_available_image) return;

    bool low_memory_mode = !is_memory_expanded();

    // In expanded-memory mode the current boxart isn't freed up front before swapping
    // (unlike low-memory mode, where freeing it also aborts its decode via
    // ui_components_boxart_free()). If it's still loading, the single-instance PNG decoder
    // is busy, so any new extraction attempt here would just waste a ZIP extraction and
    // fail with PNG_ERR_BUSY. Skip it and let the current decode finish first. Also skip
    // while a pending_boxart swap is outstanding (even once its decode has finished but
    // before view_load_rom_display() promotes it), otherwise a new swap here would
    // overwrite pending_boxart and leak its component and decoded surface.
    if (!low_memory_mode && (pending_boxart != NULL ||
                             (boxart != NULL && boxart->loading))) {
        return;
    }

    int16_t previous_metadata_image_index = current_metadata_image_index;

    // Transverse to next/previous available image based on direction (1 = next, -1 = previous)
    int16_t start_metadata_image_index = current_metadata_image_index;
    int16_t new_metadata_image_index = (current_metadata_image_index + direction + metadata_image_count) % metadata_image_count;
    bool swapped = false;

    // Find next available image from our cached list
    while (new_metadata_image_index != start_metadata_image_index) {
        if (metadata_image_available[new_metadata_image_index]) {
            if (low_memory_mode && boxart != NULL) {
                // On Jumper Pak, avoid holding old and new boxart textures at once.
                ui_components_boxart_free(boxart);
                boxart = NULL;
            }

            component_boxart_t *new_boxart = NULL;
            if (metadata_image_embedded[new_metadata_image_index]) {
                uint8_t *data = NULL;
                size_t size = 0;
                if (!is_memory_expanded()) {
                    ui_components_background_image_free_only();
                }
                if (rom_info_extract_metadata_image(
                        &menu->load.rom_info,
                        metadata_image_names[new_metadata_image_index],
                        &data, &size)) {
                    new_boxart = !is_memory_expanded()
                        ? ui_components_boxart_init_mem_into(
                            metadata_image_names[new_metadata_image_index], data, size,
                            BOXART_WIDTH_MAX, BOXART_HEIGHT_MAX,
                            ui_components_background_get_decode_buffer())
                        : ui_components_boxart_init_mem(
                            metadata_image_names[new_metadata_image_index], data, size,
                            BOXART_WIDTH_MAX, BOXART_HEIGHT_MAX);
                }
                if (new_boxart == NULL) {
                    ui_components_background_reload();
                }
            } else {
                new_boxart = ui_components_boxart_init(
                    menu->storage_prefix,
                    menu->load.rom_info.game_code,
                    menu->load.rom_info.title,
                    metadata_image_types[new_metadata_image_index]
                );
            }

            if (new_boxart != NULL) {
                if (!low_memory_mode) {
                    // Keep the current art visible until the new PNG has decoded.
                    pending_boxart = new_boxart;
                } else {
                    boxart = new_boxart;
                }
                current_metadata_image_index = new_metadata_image_index;
                // The user picked a different image; allow the SD-card fallback in
                // view_load_rom_display() to run again if this new one fails to decode.
                boxart_sd_fallback_attempted = false;
                sound_play_effect(SFX_SETTING);
                swapped = true;
                break;
            }
            // Extraction/decode failed. Rather than getting stuck on this entry, keep
            // searching the remaining candidates for one that actually loads (on Jumper
            // Pak, boxart is already NULL here, since it was freed above).
        }
        new_metadata_image_index = (new_metadata_image_index + direction + metadata_image_count) % metadata_image_count;
    }

    if (!swapped && low_memory_mode && boxart == NULL) {
        // Every other candidate failed to load; best-effort restore of the previous image
        // so the screen doesn't stay blank.
        if (metadata_image_available[previous_metadata_image_index]) {
            if (metadata_image_embedded[previous_metadata_image_index]) {
                uint8_t *data = NULL;
                size_t size = 0;
                if (!is_memory_expanded()) {
                    ui_components_background_image_free_only();
                }
                if (rom_info_extract_metadata_image(
                        &menu->load.rom_info,
                        metadata_image_names[previous_metadata_image_index],
                        &data, &size)) {
                    boxart = !is_memory_expanded()
                        ? ui_components_boxart_init_mem_into(
                            metadata_image_names[previous_metadata_image_index], data, size,
                            BOXART_WIDTH_MAX, BOXART_HEIGHT_MAX,
                            ui_components_background_get_decode_buffer())
                        : ui_components_boxart_init_mem(
                            metadata_image_names[previous_metadata_image_index], data, size,
                            BOXART_WIDTH_MAX, BOXART_HEIGHT_MAX);
                }
                if (boxart == NULL) {
                    ui_components_background_reload();
                }
            } else {
                boxart = ui_components_boxart_init(
                    menu->storage_prefix,
                    menu->load.rom_info.game_code,
                    menu->load.rom_info.title,
                    metadata_image_types[previous_metadata_image_index]
                );
            }
        }
        if (boxart == NULL) {
            menu_show_error(menu, "Could not swap boxart image");
        }
    }
}

static component_context_menu_t set_cic_type_context_menu = {
    .get_default_selection = get_rom_cic_override_current_selection,
    .list = {
    {.text = "Automatic", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_AUTOMATIC) },
    {.text = "CIC-6101", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_6101) },
    {.text = "CIC-7102", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_7102) },
    {.text = "CIC-6102 / CIC-7101", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_x102) },
    {.text = "CIC-6103 / CIC-7103", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_x103) },
    {.text = "CIC-6105 / CIC-7105", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_x105) },
    {.text = "CIC-6106 / CIC-7106", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_x106) },
    {.text = "Aleck64 CIC-5101", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_5101) },
    {.text = "64DD ROM conversion CIC-5167", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_5167) },
    {.text = "NDDJ0 64DD IPL", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_8301) },
    {.text = "NDDJ1 64DD IPL", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_8302) },
    {.text = "NDDJ2 64DD IPL", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_8303) },
    {.text = "NDXJ0 64DD IPL", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_8401) },
    {.text = "NDDE0 64DD IPL", .action = set_cic_type, .arg = (void *) (ROM_CIC_TYPE_8501) },
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

static component_context_menu_t set_save_type_context_menu = {
    .get_default_selection = get_rom_save_override_current_selection,
    .list = {
    { .text = "Automatic", .action = set_save_type, .arg = (void *) (SAVE_TYPE_AUTOMATIC) },
    { .text = "None", .action = set_save_type, .arg = (void *) (SAVE_TYPE_NONE) },
    { .text = "EEPROM 4kbit", .action = set_save_type, .arg = (void *) (SAVE_TYPE_EEPROM_4KBIT) },
    { .text = "EEPROM 16kbit", .action = set_save_type, .arg = (void *) (SAVE_TYPE_EEPROM_16KBIT) },
    { .text = "SRAM 256kbit", .action = set_save_type, .arg = (void *) (SAVE_TYPE_SRAM_256KBIT) },
    { .text = "SRAM 768kbit / 3 banks", .action = set_save_type, .arg = (void *) (SAVE_TYPE_SRAM_BANKED) },
    { .text = "SRAM 1Mbit", .action = set_save_type, .arg = (void *) (SAVE_TYPE_SRAM_1MBIT) },
    { .text = "FlashRAM 1Mbit", .action = set_save_type, .arg = (void *) (SAVE_TYPE_FLASHRAM_1MBIT) },
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

static component_context_menu_t set_tv_type_context_menu = {
    .get_default_selection = get_rom_tv_override_current_selection,
    .list = {
    { .text = "Automatic", .action = set_tv_type, .arg = (void *) (ROM_TV_TYPE_AUTOMATIC) },
    { .text = "PAL", .action = set_tv_type, .arg = (void *) (ROM_TV_TYPE_PAL) },
    { .text = "NTSC", .action = set_tv_type, .arg = (void *) (ROM_TV_TYPE_NTSC) },
    { .text = "MPAL", .action = set_tv_type, .arg = (void *) (ROM_TV_TYPE_MPAL) },
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

static component_context_menu_t set_savestate_options_menu = {
    .get_default_selection = get_rom_savestate_current_selection,
    .list = {
    { .text = "Enabled", .action = set_savestate_option, .arg = (void *) (true)},
    { .text = "Disabled", .action = set_savestate_option, .arg = (void *) (false)},
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

static component_context_menu_t set_vpak_options_menu = {
    .get_default_selection = get_rom_vpak_current_selection,
    .list = {
    { .text = "Enabled", .action = set_vpak_option, .arg = (void *) (true)},
    { .text = "Disabled", .action = set_vpak_option, .arg = (void *) (false)},
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

static component_context_menu_t set_slowmotion_options_menu = {
    .get_default_selection = get_rom_slowmotion_current_selection,
    .list = {
    { .text = "Enabled", .action = set_slowmotion_option, .arg = (void *) (true)},
    { .text = "Disabled", .action = set_slowmotion_option, .arg = (void *) (false)},
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

// SC64SS: the engine's default placement is borrowed: no resident hook; the vector-page
// gate and the cart monitor borrow the top of the Expansion Pak for the length of each
// action, so games that use all 8 MiB work too. The Slow motion option puts the hook
// resident at the top of RAM instead (hook_borrowed=0 in the ROM's ini). Codes (Use
// Cheats with a .datel) keep the classic placement: the engine at the top of RAM.

static component_context_menu_t set_cheat_options_menu = {
    .get_default_selection = get_rom_cheat_override_current_selection,
    .list = {
    { .text = "Enabled", .action = set_cheat_option, .arg = (void *) (true)},
    { .text = "Disabled", .action = set_cheat_option, .arg = (void *) (false)},
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

static int get_rom_clear_rdram_current_selection (menu_t *menu);

static component_context_menu_t set_clear_rdram_options_menu = {
    .get_default_selection = get_rom_clear_rdram_current_selection,
    .list = {
    { .text = "Enabled", .action = set_clear_rdram_option, .arg = (void *) (true)},
    { .text = "Disabled", .action = set_clear_rdram_option, .arg = (void *) (false)},
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

static component_context_menu_t options_context_menu = { .list = {
    { .text = "Set CIC Type", .submenu = &set_cic_type_context_menu },
    { .text = "Set Save Type", .submenu = &set_save_type_context_menu },
    { .text = "Set TV Type", .submenu = &set_tv_type_context_menu },
#ifdef FEATURE_AUTOLOAD_ROM_ENABLED
    { .text = "Set ROM to autoload", .action = set_autoload_type },
#endif
    { .text = "Save States", .submenu = &set_savestate_options_menu },
    { .text = "Virtual Controller Pak", .submenu = &set_vpak_options_menu },
    { .text = "Slow motion", .submenu = &set_slowmotion_options_menu },
    { .text = "Use Cheats", .submenu = &set_cheat_options_menu },
    { .text = "Datel Code Editor", .action = open_datel_code_editor },
    { .text = "Clear RDRAM on boot", .submenu = &set_clear_rdram_options_menu },
    { .text = "Add to favorites", .action = add_favorite },
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

// Generic helper: search context menu for item matching a target argument value.
// Returns the index of the first matching item, or 0 if not found (default to first).
static int find_menu_item_index_by_arg (const component_context_menu_t *menu, void *target_arg) {
    for (int i = 0; menu->list[i].text != NULL; i++) {
        if (menu->list[i].arg == target_arg) {
            return i;
        }
    }
    return 0; // Not found; default to first item
}

// Default selection helpers: find the menu item matching the current override value
static int get_rom_cic_override_current_selection (menu_t *menu) {
    if (!menu->load.rom_info.boot_override.cic) {
        return 0;
    }
    return find_menu_item_index_by_arg(
        &set_cic_type_context_menu,
        (void *) (menu->load.rom_info.boot_override.cic_type));
}

static int get_rom_save_override_current_selection (menu_t *menu) {
    if (!menu->load.rom_info.boot_override.save) {
        return 0;
    }
    return find_menu_item_index_by_arg(
        &set_save_type_context_menu,
        (void *) (menu->load.rom_info.boot_override.save_type));
}

static int get_rom_tv_override_current_selection (menu_t *menu) {
    if (!menu->load.rom_info.boot_override.tv) {
        return 0;
    }
    return find_menu_item_index_by_arg(
        &set_tv_type_context_menu,
        (void *) (menu->load.rom_info.boot_override.tv_type));
}

static int get_rom_cheat_override_current_selection (menu_t *menu) {
    return find_menu_item_index_by_arg(
        &set_cheat_options_menu,
        (void *) (menu->load.rom_info.settings.cheats_enabled ? true : false));
}

static int get_rom_savestate_current_selection (menu_t *menu) {
    return find_menu_item_index_by_arg(
        &set_savestate_options_menu,
        (void *) (menu->load.rom_info.settings.savestates_enabled ? true : false));
}

static int get_rom_vpak_current_selection (menu_t *menu) {
    return find_menu_item_index_by_arg(
        &set_vpak_options_menu,
        (void *) (menu->load.rom_info.settings.vpak_enabled ? true : false));
}

static int get_rom_slowmotion_current_selection (menu_t *menu) {
    return find_menu_item_index_by_arg(
        &set_slowmotion_options_menu,
        (void *) (menu->load.rom_info.settings.hook_borrowed ? false : true));
}

#ifdef FEATURE_PATCHER_GUI_ENABLED
static int get_rom_patch_override_current_selection (menu_t *menu) {
    return find_menu_item_index_by_arg(
        &set_patcher_options_menu,
        (void *) (menu->load.rom_info.settings.patches_enabled ? true : false));
}
#endif

static int get_rom_clear_rdram_current_selection (menu_t *menu) {
    return find_menu_item_index_by_arg(
        &set_clear_rdram_options_menu,
        (void *) (menu->load.rom_info.settings.clear_rdram_enabled ? true : false));
}

static bool rom_requires_missing_expansion_pak (menu_t *menu) {
    return (menu->load.rom_info.features.expansion_pak == EXPANSION_PAK_REQUIRED) && !is_memory_expanded();
}

/** @brief Check whether this ROM has cheats enabled and at least one enabled cheat code loaded. */
static bool rom_has_enabled_cheats_available (menu_t *menu) {
    if (!is_memory_expanded() || !menu->load.rom_info.settings.cheats_enabled ||
        !cheats_loaded_for_rom_path(menu->load.rom_path)) {
        return false;
    }
    uint32_t tmp_cheats[MAX_CHEAT_CODE_ARRAYLIST_SIZE];
    size_t cheat_item_count = generate_enabled_cheats_array(get_cheat_codes(), tmp_cheats);
    return cheat_item_count > 2; // account for at least one valid cheat code, excluding the trailing zeros
}

/**
 * @brief Check whether this ROM uses the Advanced Homebrew ROM Header ID convention
 *        (game code xEDx).
 *
 * This is only a candidate signal, not proof the ROM was built with libdragon: ROM hacks
 * of commercial titles also commonly adopt this game code while still being built on the
 * original, unmodified libUltra ROM, where the standard SDK version/clock rate/check code
 * fields remain valid. Callers must additionally confirm an embedded libdragon version
 * entry (see rom_info_read_libdragon_version()) before treating those fields as invalid.
 */
static bool rom_is_homebrew_id (menu_t *menu) {
    return (menu->load.rom_info.game_code[1] == 'E' && menu->load.rom_info.game_code[2] == 'D');
}

/** @brief Lazily compute the libdragon SDK version info shown for homebrew ROMs. */
static void compute_advanced_homebrew_info (menu_t *menu) {
    if (advanced_homebrew_info_computed) {
        return;
    }
    advanced_homebrew_info_computed = true;

    rom_info_read_libdragon_version(menu->load.rom_path, &advanced_homebrew_libdragon_version);
}

static void confirm_launch_with_cheats (menu_t *menu, void *arg) {
    (void)arg;
    boot_without_cheats = false;
    menu->load_pending.rom_file = true;
}

static void confirm_launch_without_cheats (menu_t *menu, void *arg) {
    (void)arg;
    boot_without_cheats = true;
    menu->load_pending.rom_file = true;
}

static component_context_menu_t cheats_load_confirm_menu = { .list = {
    { .text = "Launch with Cheats", .action = confirm_launch_with_cheats },
    { .text = "Launch without Cheats", .action = confirm_launch_without_cheats },
    COMPONENT_CONTEXT_MENU_LIST_END,
}};

static void process (menu_t *menu) {
    if (ui_components_context_menu_process(menu, &options_context_menu)) {
        return;
    }

    if (ui_components_context_menu_process(menu, &cheats_load_confirm_menu)) {
        return;
    }

    if (show_expansion_pak_warning) {
        if (menu->actions.enter) {
            show_expansion_pak_warning = false;
            menu->load_pending.rom_file = true;
        } else if (menu->actions.back) {
            show_expansion_pak_warning = false;
            sound_play_effect(SFX_EXIT);
        }
        return;
    }
    if (show_shadow_cpak_warning) {
        if (menu->actions.enter) {
            show_shadow_cpak_warning = false;
            launch_without_shadow_cpak = true;
            menu->load_pending.rom_file = true;
        } else if (menu->actions.back) {
            show_shadow_cpak_warning = false;
            sound_play_effect(SFX_EXIT);
        }
        return;
    }

    if (menu->actions.enter) {
        if (rom_requires_missing_expansion_pak(menu)) {
            show_expansion_pak_warning = true;
            sound_play_effect(SFX_ERROR);
        } else if (rom_has_enabled_cheats_available(menu)) {
            ui_components_context_menu_show(&cheats_load_confirm_menu);
            sound_play_effect(SFX_SETTING);
        } else {
            menu->load_pending.rom_file = true;
        }
    } else if (menu->actions.back) {
        sound_play_effect(SFX_EXIT);
        menu->next_mode = MENU_MODE_BROWSER;
    } else if (menu->actions.options) {
        ui_components_context_menu_show(&options_context_menu);
        sound_play_effect(SFX_SETTING);
    } else if (menu->actions.lz_context) {
        if (show_extra_info_message) {
            show_extra_info_message = false;
        } else {
            show_extra_info_message = true;
        }
        sound_play_effect(SFX_SETTING);
    } else if (menu->actions.settings) { // TODO: change to go_right/go_left when those are implemented
        if (show_advanced_info_message) {
            show_advanced_info_message = false;
        } else {
            show_advanced_info_message = true;
        }
        sound_play_effect(SFX_SETTING);
    } else if (menu->actions.go_down) {
        const char *full_description = NULL;
        if (menu->settings.show_full_rom_descriptions && has_full_description(menu)) {
            full_description = load_full_description(menu);
        }
        if (full_description && full_description[0] != '\0') {
            // Hand ownership of the cached description off to the text viewer; it will
            // free it when closed. Clear our own references so deinit()/a later reload
            // don't touch the now-transferred buffer.
            menu->text_viewer.content = full_description_cache;
            menu->text_viewer.return_mode = MENU_MODE_LOAD_ROM;
            full_description_cache = NULL;
            menu->next_mode = MENU_MODE_TEXT_VIEWER;
            sound_play_effect(SFX_SETTING);
        }
    } else if (menu->actions.go_right) {
        iterate_metadata_image(menu, 1);
        sound_play_effect(SFX_CURSOR);
    } else if (menu->actions.go_left) {
        iterate_metadata_image(menu, -1);
        sound_play_effect(SFX_CURSOR);
    }
}

static void draw (menu_t *menu, surface_t *d) {
    rdpq_attach(d, NULL);

    ui_components_background_draw();
#ifdef FEATURE_AUTOLOAD_ROM_ENABLED
    if (menu->load_pending.rom_file && menu->settings.loading_progress_bar_enabled) {
        ui_components_loader_draw(0.0f, NULL);
    } else {
#endif
        ui_components_layout_draw();

        ui_components_main_text_draw(
            STL_DEFAULT,
            ALIGN_CENTER, VALIGN_TOP,
            "%s\n"
            "%.20s\n",
            rom_filename,
            menu->load.rom_info.title
        );

        ui_components_main_text_draw(
            STL_DEFAULT,
            ALIGN_LEFT, VALIGN_TOP,
            "\n\n\n\t%s\n",
            format_rom_description(menu)
            
        );

        ui_components_main_text_draw(
            STL_DEFAULT,
            ALIGN_LEFT, VALIGN_TOP,
            "\n\n\n\n\n\n\n\n\n\n\n"
            "Save type:\t\t%s\n"
            "TV region:\t\t%s\n"
            "\n"
            "Expansion PAK:\t%s\n"
            "Rumble PAK:\t\t%s\n"
            "Transfer PAK:\t\t%s\n"
            "Save States:\t\t%s, pak %s\n"
            "Datel Cheats:\t\t%s\n"
            "Clear RDRAM:\t\t%s\n"
            ,
            
            format_rom_save_type(rom_info_get_save_type(&menu->load.rom_info), menu->load.rom_info.features.controller_pak),
            format_rom_tv_type(rom_info_get_tv_type(&menu->load.rom_info), menu->load.rom_info.features.region_free),
            format_rom_expansion_pak_info(menu->load.rom_info.features.expansion_pak),
            format_rom_pak_feature_info(menu->load.rom_info.features.rumble_pak),
            format_rom_pak_feature_info(menu->load.rom_info.features.transfer_pak),
            format_boolean_type(menu->load.rom_info.settings.savestates_enabled),
            format_boolean_type(menu->load.rom_info.settings.vpak_enabled),
            format_boolean_type(menu->load.rom_info.settings.cheats_enabled),
            format_boolean_type(menu->load.rom_info.settings.clear_rdram_enabled)
        );

        ui_components_actions_bar_text_draw(
            STL_DEFAULT,
            ALIGN_LEFT, VALIGN_TOP,
            "A: Launch ROM\n"
            "B: Back\n"
        );

        ui_components_actions_bar_text_draw(
            STL_DEFAULT,
            ALIGN_CENTER, VALIGN_TOP,
            "Start: Adv. Info\n"
            "◀ Change game image ▶\n"
        );

        ui_components_actions_bar_text_draw(
            STL_DEFAULT,
            ALIGN_RIGHT, VALIGN_TOP,
            "L|Z: Extra Info\n"
            "R: Adv. Options\n"
        );

        if (boxart != NULL) {
            ui_components_boxart_draw(boxart);
        }

        if (show_extra_info_message) {
            ui_components_messagebox_draw(
                "EXTRA ROM INFO\n"
                "\n"
                "Title: %.20s\n"
                "Age Rating: %s\n"
                "Players: %u\n"
                "Release Date: %s\n"
                "Author: %s\n"
                "Website: %s\n"
                "License: %s\n"
                "Game code: %c%c%c%c\n"
                "Media type: %s\n"
                "Variant: %s\n"
                "Version: %hhu\n"
                "CIC: %s\n\n\n"
                "Press L|Z to return.\n",
                menu->load.rom_info.title,
                format_age_rating(menu->load.rom_info.meta.age_rating),
                menu->load.rom_info.meta.num_players,
                menu->load.rom_info.meta.release_date,
                menu->load.rom_info.meta.author,
                menu->load.rom_info.meta.website,
                menu->load.rom_info.meta.osi_license,
                menu->load.rom_info.game_code[0], menu->load.rom_info.game_code[1], menu->load.rom_info.game_code[2], menu->load.rom_info.game_code[3],
                format_rom_media_type(menu->load.rom_info.category_code),
                format_rom_destination_market(menu->load.rom_info.destination_code),
                menu->load.rom_info.version,
                format_cic_type(rom_info_get_cic_type(&menu->load.rom_info))
            );
        }

        if (show_advanced_info_message) {
            bool show_libdragon_info = false;
            if (rom_is_homebrew_id(menu)) {
                // Only trust the libdragon-specific display once we've actually found its
                // embedded version info. ROM hacks also commonly adopt the "xEDx" game code
                // convention while still being built on the original, unmodified libUltra
                // ROM, in which case the standard fields below remain valid.
                compute_advanced_homebrew_info(menu);
                show_libdragon_info = advanced_homebrew_libdragon_version.found;
            }

            if (show_libdragon_info) {
                // Fields that are only meaningfully populated by official SDK/devkit
                // tooling (SDK version, clock rate, check code) aren't valid for homebrew
                // ROMs built with libdragon; show its own embedded version info instead,
                // and omit the rest rather than display misleading values.
                char advanced_info_buffer[512];
                int offset = snprintf(advanced_info_buffer, sizeof(advanced_info_buffer),
                    "ADVANCED ROM INFO\n"
                    "\n"
                    "Boot address: 0x%08lX\n"
                    "SDK version: Reality Development Kit %s%s (%s, %.7s)\n",
                    menu->load.rom_info.boot_address,
                    advanced_homebrew_libdragon_version.branch,
                    advanced_homebrew_libdragon_version.dirty ? "*" : "",
                    advanced_homebrew_libdragon_version.commit_date,
                    advanced_homebrew_libdragon_version.hash
                );

                snprintf(advanced_info_buffer + offset, sizeof(advanced_info_buffer) - offset,
                    "Endianness: %s\n\n\n"
                    "Press START to return.\n",
                    format_rom_endianness(menu->load.rom_info.endianness)
                );

                ui_components_messagebox_draw("%s", advanced_info_buffer);
            } else {
                ui_components_messagebox_draw(
                    "ADVANCED ROM INFO\n"
                    "\n"
                    "Boot address: 0x%08lX\n"
                    "SDK version: %.1f%c\n"
                    "Clock Rate: %.2fMHz\n"
                    "Check code: 0x%016llX\n"
                    "Endianness: %s\n\n\n"
                    "Press START to return.\n",
                    menu->load.rom_info.boot_address,
                    (menu->load.rom_info.libultra.version / 10.0f), menu->load.rom_info.libultra.revision,
                    menu->load.rom_info.clock_rate,
                    menu->load.rom_info.check_code,
                    format_rom_endianness(menu->load.rom_info.endianness)
                );
            }
        }

        if (show_expansion_pak_warning) {
            ui_components_messagebox_draw(
                "This ROM requires an Expansion Pak\n"
                "which was not detected.\n\n"
                "It may not run correctly without one.\n\n"
                "A: Continue anyway, B: Cancel\n"
            );
        }
        if (show_shadow_cpak_warning) {
            ui_components_messagebox_draw(
                "No Controller Pak was found in Controller 1.\n\n"
                "Shadow Controller Pak will be disabled for this launch.\n\n"
                "A: Launch without it, B: Cancel"
            );
        }

        ui_components_context_menu_draw(&options_context_menu);
        ui_components_context_menu_draw(&cheats_load_confirm_menu);
#ifdef FEATURE_AUTOLOAD_ROM_ENABLED
    }
#endif

    rdpq_detach_show();
}

static void draw_progress (float progress) {
    surface_t *d = (progress >= 1.0f) ? display_get() : display_try_get();

    if (d) {
        rdpq_attach(d, NULL);

        ui_components_background_draw();

        ui_components_loader_draw(progress, "Loading ROM...");

        rdpq_detach_show();
    }
}

static void draw_creating_save (float progress) {
    surface_t *d = display_get();

    if (d) {
        rdpq_attach(d, NULL);

        ui_components_background_draw();

        ui_components_loader_draw(progress, "Creating initial save file...");

        rdpq_detach_show();
    }
}

static void draw_shadow_cpak_progress(float progress, const char *operation) {
    surface_t *display = progress >= 1.0f ? display_get() : display_try_get();
    if (display) {
        rdpq_attach(display, NULL);
        ui_components_background_draw();
        ui_components_loader_draw(progress, operation);
        rdpq_detach_show();
    }
}

static char shadow_cpak_launch_error[320];

static void load (menu_t *menu) {
    debugf("Load ROM: load function called\n");
    cart_load_err_t err;
    bool shadow_cpak_prepared = false;

    if (!launch_without_shadow_cpak &&
        menu->settings.shadow_cpak_enabled &&
        menu->load.rom_info.features.controller_pak) {
        shadow_cpak_err_t shadow_err = shadow_cpak_prepare(
            menu->storage_prefix,
            menu->load.rom_info.game_code,
            JOYPAD_PORT_1,
            draw_shadow_cpak_progress
        );
        if (shadow_err != SHADOW_CPAK_OK) {
            if (shadow_err == SHADOW_CPAK_ERR_NO_PAK) {
                show_shadow_cpak_warning = true;
                sound_play_effect(SFX_ERROR);
                return;
            }
            if (shadow_cpak_recovery_pending(menu->storage_prefix)) {
                snprintf(
                    shadow_cpak_launch_error,
                    sizeof(shadow_cpak_launch_error),
                    "%s\n\nController Pak recovery is pending.\n"
                    "Insert the original Controller Pak and restart the menu.",
                    shadow_cpak_error_message(shadow_err)
                );
                menu_show_error(menu, shadow_cpak_launch_error);
            } else {
                menu_show_error(menu, shadow_cpak_error_message(shadow_err));
            }
            return;
        }
        shadow_cpak_prepared = true;
        menu->load.shadow_cpak_prepared = true;
    }

#ifdef FEATURE_AUTOLOAD_ROM_ENABLED
    if (!menu->settings.loading_progress_bar_enabled) {
        err = cart_load_n64_rom_and_save(menu, NULL, NULL, NULL);
    } else  {
        err = cart_load_n64_rom_and_save(menu, draw_progress, draw_creating_save, NULL);
    }
#else
    err = cart_load_n64_rom_and_save(menu, draw_progress, draw_creating_save, NULL);
#endif

    if (err != CART_LOAD_OK) {
        if (shadow_cpak_prepared) {
            shadow_cpak_err_t cancel_err = shadow_cpak_cancel(
                menu->storage_prefix,
                draw_shadow_cpak_progress
            );
            if (cancel_err != SHADOW_CPAK_OK) {
                menu->load.shadow_cpak_prepared = false;
                snprintf(
                    shadow_cpak_launch_error,
                    sizeof(shadow_cpak_launch_error),
                    "%s\n\nController Pak recovery error:\n%s",
                    cart_load_convert_error_message(err),
                    shadow_cpak_error_message(cancel_err)
                );
                menu_show_error(menu, shadow_cpak_launch_error);
                return;
            }
            menu->load.shadow_cpak_prepared = false;
        }
        menu_show_error(menu, cart_load_convert_error_message(err));
        return;
    }

    bookkeeping_history_add(&menu->bookkeeping, menu->load.rom_path, NULL, BOOKKEEPING_TYPE_ROM);

    menu->next_mode = MENU_MODE_BOOT;

    menu->boot_params->device_type = BOOT_DEVICE_TYPE_ROM;
    menu->boot_params->detect_cic_seed = rom_info_get_cic_seed(&menu->load.rom_info, &menu->boot_params->cic_seed);
    switch (rom_info_get_tv_type(&menu->load.rom_info)) {
        case ROM_TV_TYPE_PAL: menu->boot_params->tv_type = BOOT_TV_TYPE_PAL; break;
        case ROM_TV_TYPE_NTSC: menu->boot_params->tv_type = BOOT_TV_TYPE_NTSC; break;
        case ROM_TV_TYPE_MPAL: menu->boot_params->tv_type = BOOT_TV_TYPE_MPAL; break;
        default: menu->boot_params->tv_type = BOOT_TV_TYPE_PASSTHROUGH; break;
    }

    // SC64SS: the Datel engine boots when cheats are enabled (codes) or save states
    // are enabled (the engine's exception path carries the resident hook); both need
    // the Expansion Pak. With codes the engine sits at its classic 0x807C5C00; with
    // save states alone it fits the exception-vector page (cheats.c).
    bool ce_cheats = is_memory_expanded() && menu->load.rom_info.settings.cheats_enabled;
    bool ce_states = is_memory_expanded() && menu->load.rom_info.settings.savestates_enabled;
    bool ce_vpak = is_memory_expanded() && menu->load.rom_info.settings.vpak_enabled;
    // SC64SS: the codes first. With codes the engine sits at its classic place at the top
    // of RAM and the hook with it (resident, as before borrowed mode); without codes the
    // release's one placement is borrowed.
    uint32_t tmp_cheats[MAX_CHEAT_CODE_ARRAYLIST_SIZE];
    size_t cheat_item_count = 0;
    if (ce_cheats) {
        // SC64SS: load the ROM's .datel file here if nothing is loaded yet, so
        // booting with cheats does not depend on visiting the Datel Code Editor.
        cheat_file_code_t *loaded_codes = get_cheat_codes();
        if ((loaded_codes[0].address == 0) && (loaded_codes[0].value == 0)) {
            path_t *datel_path = path_clone(menu->load.rom_path);
            path_ext_replace(datel_path, "datel");
            if (file_exists(path_get(datel_path))) {
                debugf("Load ROM: auto-loading cheats from %s\n", path_get(datel_path));
                load_cheats_from_file(path_get(datel_path));
            }
            path_free(datel_path);
        }
        cheat_item_count = generate_enabled_cheats_array(get_cheat_codes(), tmp_cheats);
    }
    if (cheat_item_count < 2) {
        // no codes: the list is just its terminator (the engine still boots for the hook)
        tmp_cheats[0] = 0;
        tmp_cheats[1] = 0;
        cheat_item_count = 2;
    }
    bool ce_codes = (cheat_item_count > 2);
    // SC64SS: a built-in list of titles the menu treats specially, by game code (the player
    // sees one placement and no switch). Two things a title can need:
    //  - the watchpoint on writes only. The engine's watchpoint covers reads of the
    //    exception vector at 0x180 as well as writes (Indiana Jones copies the vector's
    //    words and chains to the copy; the watch handler hands it the words it wrote
    //    itself). Rare's Banjo-Kazooie and GoldenEye 007 die at boot with the read watch
    //    on, in either placement: the last Watch exception is libultra's first store to
    //    the vector (the engine's own trigger) and the store is then retried against an
    //    unmapped address, so the relocation goes wrong in a way not understood
    //    yet. With the watch on writes only, as in the first release, both boot.
    //    watch_reads=0 in a ROM's ini does the same for a title not on the list.
    //  - the monitor's register scratch at 0x2A8 instead of 0x010 (the cart monitor parks
    //    ten registers in the vector page on every entry). GoldenEye 007 keeps its own TLB
    //    refill handler at 0x000..0x07F and died at boot with the scratch over it; the
    //    words after the IPL3 epilogue are free in its page. The virtual pak's stub would
    //    sit at 0x060, in the same handler, so such a title gets no virtual pak.
    //  - the resident hook instead of the borrowed engine (no title needs it any more;
    //    the Slow motion option is the player's way to it).
    static const struct { char code[4]; bool watch_reads; bool resident; bool scratch_hi; } sc64ss_titles[] = {
        { {'N', 'B', 'K', 'E'}, false, false, false },     // Banjo-Kazooie
        { {'N', 'G', 'E', 'E'}, false, false, true },      // GoldenEye 007
    };
    bool ce_watch_reads = menu->load.rom_info.settings.watch_reads;
    bool ce_resident_title = false;
    bool ce_scratch_hi = false;
    for (uint32_t k = 0; k < sizeof(sc64ss_titles) / sizeof(sc64ss_titles[0]); k++) {
        if (memcmp(menu->load.rom_info.game_code, sc64ss_titles[k].code, 4) == 0) {
            if (!sc64ss_titles[k].watch_reads) {
                ce_watch_reads = false;
                debugf("SC64SS: %.4s boots with the watchpoint on writes only (a title on the built-in list)\n", sc64ss_titles[k].code);
            }
            if (sc64ss_titles[k].resident) {
                ce_resident_title = true;
                debugf("SC64SS: %.4s takes the resident hook (a title on the built-in list)\n", sc64ss_titles[k].code);
            }
            if (sc64ss_titles[k].scratch_hi) {
                ce_scratch_hi = true;
                debugf("SC64SS: %.4s gets the monitor with its scratch at 0x2A8, and no virtual pak (a title on the built-in list)\n", sc64ss_titles[k].code);
            }
        }
    }
    if (ce_scratch_hi && ce_vpak) {
        ce_vpak = false;                      // the pak stub's home (0x060) is inside the game's own handler
    }
    if (!menu->load.rom_info.settings.watch_reads) {
        debugf("SC64SS: watch_reads=0 in the ini, the watchpoint covers writes only\n");
    }
    menu->boot_params->watch_reads = ce_watch_reads;
    // SC64SS borrowed-RAM mode: no resident hook; the vector-page gate and the cart
    // monitor borrow the hook's home per action, for states and for the virtual pak alike
    // (the monitor serves the pak from the cart). Codes need the classic placement.
    // The Slow motion option (hook_borrowed=0 in the ROM's ini) keeps the resident hook.
    bool ce_borrowed = (ce_states || ce_vpak) && menu->load.rom_info.settings.hook_borrowed && !ce_codes && !ce_resident_title;
    menu->boot_params->hook_borrowed = ce_borrowed;
    uint32_t ce_slots[SC64SS_SLOTS_MAX];
    uint32_t ce_slots_n = 0;
    int64_t rom_size = 0;
    menu->boot_params->cheat_list = NULL;
    menu->boot_params->hook_blob = NULL;
    menu->boot_params->hook_size = 0;
    menu->boot_params->boot_patches = NULL;
    menu->boot_params->boot_patch_count = 0;
    if (ce_states || ce_vpak) {
        // SC64SS: the engine's furniture on the cart (the frame stash, the hook staging,
        // the virtual pak, the monitor, the stash) sits from SC64SS_FRAME_STASH_PI up; a
        // ROM that reaches it (64 MiB: Conker, Resident Evil 2) boots without the engine.
        rom_size = file_get_size(path_get(menu->load.rom_path));
        if ((rom_size <= 0) || (rom_size > (int64_t) (SC64SS_FRAME_STASH_PI - 0x10000000UL))) {
            debugf("SC64SS: a %lld byte ROM leaves no room on the cart, save states and the virtual pak off\n", rom_size);
            ce_states = false;
            ce_vpak = false;
        }
    }
    if (ce_states) {
        ce_slots_n = sc64ss_slot_table(rom_size, ce_slots, SC64SS_STATE_SLOT_LEN_B);   // one layout for both placements
        if (ce_slots_n == 0) {
            debugf("SC64SS: no room for a state slot above a %lld byte ROM, save states off\n", rom_size);
            ce_states = false;
        } else if (sc64ss_hook_blob_size > SC64SS_HOOK_STAGING_LEN) {
            debugf("SC64SS: hook blob too large (%lu bytes), save states off\n", sc64ss_hook_blob_size);
            ce_states = false;
        }
    }
    if (ce_vpak && (sc64ss_hook_blob_size > SC64SS_HOOK_STAGING_LEN)) {
        ce_vpak = false;
    }
    if (ce_cheats || ce_states || ce_vpak) {
        if ((cheat_item_count == 2) && !ce_states && !ce_vpak) {
            debugf("Cheats enabled, but no cheats found\n");
        } else {
            uint32_t *cheats = malloc(cheat_item_count * sizeof(uint32_t));
            if (cheats) {
                memcpy(cheats, tmp_cheats, cheat_item_count * sizeof(uint32_t));
                for (size_t i = 0; i + 1 < cheat_item_count; i += 2) {
                    debugf("Cheat %u: Address: 0x%08lX, Value: 0x%08lX\n", i / 2, cheats[i], cheats[i + 1]);
                }
                debugf("Cheats enabled, %u cheats found\n", cheat_item_count / 2);
                menu->boot_params->cheat_list = cheats;
                if (ce_states || ce_vpak) {
                    menu->boot_params->hook_blob = sc64ss_hook_blob;
                    menu->boot_params->hook_size = sc64ss_hook_blob_size;
                    // SC64SS: stage the hook in cart SDRAM (SC64SS_HOOK_STAGING_PI); the boot
                    // patcher copies it into RDRAM after IPL3 has run, and the reinstall stub
                    // copies it again if the game's boot-time RAM sweep wipes it.
                    data_cache_hit_writeback(sc64ss_hook_blob, sc64ss_hook_blob_size);
                    dma_write(sc64ss_hook_blob, SC64SS_HOOK_STAGING_PI, ((sc64ss_hook_blob_size + 1) & ~1));
                    debugf("SC64SS hook armed, %lu bytes, %lu slots for a %lld byte ROM\n", sc64ss_hook_blob_size, ce_slots_n, rom_size);
                    // SC64SS: patch the hook's config block in the staged copy with the slot
                    // table (the boot patcher copies that copy into RDRAM).
                    if (SC64SS_HOOK_CFG_OFFSET + SC64SS_HOOK_CFG_WORDS * 4 <= sc64ss_hook_blob_size) {
                        static uint32_t sc64ss_cfg[SC64SS_HOOK_CFG_WORDS] __attribute__((aligned(16)));
                        memcpy(sc64ss_cfg, &sc64ss_hook_blob[SC64SS_HOOK_CFG_OFFSET / 4], sizeof(sc64ss_cfg));
                        if (sc64ss_cfg[0] == SC64SS_HOOK_CFG_MAGIC) {
                            for (uint32_t i = 0; i < SC64SS_SLOTS_MAX; i++) {
                                sc64ss_cfg[2 + i] = (i < ce_slots_n) ? ce_slots[i] : 0;
                            }
                            sc64ss_cfg[1] = ce_slots_n;
                            sc64ss_cfg[15] = (uint32_t) rom_size;
                            // Always capture the full 8 MiB. The 4 MiB "half the
                            // freeze" shortcut trusted rom_info's Expansion Pak
                            // flag, but that database is incomplete: Banjo-Tooie
                            // (and any Pak game the DB does not list) fell through
                            // to EXPANSION_PAK_NONE, so its states caught only the
                            // lower half of RAM and the game drifted into a crash a
                            // few seconds after a load. Correctness over 0.7 s.
                            sc64ss_cfg[25] = 0;
                            if (ce_borrowed) {
                                sc64ss_cfg[25] = SC64SS_STATE_IMAGE_LEN_B;   // hook_cfg.image_len: all 8 MiB
                                sc64ss_cfg[27] |= 0x20;                      // hook_cfg.spare bit 5: borrowed
                            }
                            if (ce_states) {
                                sc64ss_prepare_state_files(menu, sc64ss_cfg, ce_slots_n, ce_borrowed);
                            }
                            if (ce_vpak && sc64ss_prepare_pak(menu)) {
                                sc64ss_cfg[27] |= 4;       // hook_cfg.spare bit 2: the virtual pak is in
                            }
                            data_cache_hit_writeback(sc64ss_cfg, sizeof(sc64ss_cfg));
                            dma_write(sc64ss_cfg, SC64SS_HOOK_STAGING_PI + SC64SS_HOOK_CFG_OFFSET, sizeof(sc64ss_cfg));
                            if (ce_borrowed) {
                                // the monitor, run in place from the cart by the vector-page gate
                                const uint32_t *mon = sc64ss_monitor_blob;
                                static uint32_t sc64ss_monitor_copy[SC64SS_MONITOR_LEN / 4] __attribute__((aligned(16)));
                                if (ce_scratch_hi) {
                                    // the same code with its register scratch at 0x2A8: the words that
                                    // differ, applied to a copy (hook_blob.c, from build.sh)
                                    memcpy(sc64ss_monitor_copy, sc64ss_monitor_blob, sc64ss_monitor_blob_size);
                                    for (uint32_t i = 0; i < sc64ss_monitor_hi_patch_pairs; i++) {
                                        sc64ss_monitor_copy[sc64ss_monitor_hi_patch[2 * i]] = sc64ss_monitor_hi_patch[2 * i + 1];
                                    }
                                    mon = sc64ss_monitor_copy;
                                }
                                data_cache_hit_writeback((void *) mon, sc64ss_monitor_blob_size);
                                dma_write(mon, SC64SS_MONITOR_PI, ((sc64ss_monitor_blob_size + 1) & ~1));
                                debugf("SC64SS: borrowed-RAM mode, monitor %lu bytes at 0x%08lX%s\n", (unsigned long) sc64ss_monitor_blob_size, (unsigned long) SC64SS_MONITOR_PI, ce_scratch_hi ? " (scratch at 0x2A8)" : "");
                            }
                        }
                    }
                }
                // SC64SS: libultra 2.0K+ (Smash Bros, Paper Mario, Pokemon Stadium,
                // Turok 2, Resident Evil 2, Diddy Kong Racing...) writes CP0 WatchLo
                // in __osInitialize_common, which disarms the engine's watchpoint
                // before the game installs its exception handler: neither codes nor
                // the hook then ever run. Find every `mtc0 rt, $18` in the boot segment
                // (the 1 MiB IPL3 copies from ROM 0x1000 to the entry point) and have
                // the boot patcher NOP it after that copy. Nothing else in a game writes
                // WatchLo.
                {
                    static uint32_t sc64ss_boot_patches[2 * 192];
                    uint32_t n_patches = 0;
                    uint8_t *raw = malloc(65536 + 16);
                    if (raw) {
                        uint32_t *abuf = (uint32_t *) (((uintptr_t) raw + 15) & ~(uintptr_t) 15);
                        for (uint32_t off = 0; (off < 0x100000) && (n_patches < 8); off += 65536) {
                            data_cache_hit_writeback_invalidate(abuf, 65536);
                            dma_read(abuf, 0x10001000 + off, 65536);
                            for (uint32_t i = 0; (i < 65536 / 4) && (n_patches < 8); i++) {
                                if ((abuf[i] & 0xFFE0FFFF) == 0x40809000) {
                                    uint32_t ram = (uint32_t) menu->load.rom_info.boot_address + off + 4 * i;
                                    sc64ss_boot_patches[2 * n_patches] = ram;
                                    sc64ss_boot_patches[2 * n_patches + 1] = 0;
                                    n_patches++;
                                    debugf("SC64SS: WatchLo write at 0x%08lX -> nop\n", ram);
                                }
                            }
                        }
                        free(raw);
                    }
                    // SC64SS: games that inflate their libultra at boot (Mario Tennis, Excitebike
                    // 64) write WatchLo from code the scan above cannot see, and the engine's
                    // watchpoint is gone before their vectors go in (README, "The compressed-code
                    // scrub"). For those a 20-word stub at 0x2A8 (the 6105 IPL3's window: these
                    // are 6102/6103 titles) scans the inflated program for `mtc0 rt, $18`, NOPs
                    // every hit (written back, dropped from the I-cache) and goes on where the boot
                    // code was going, hooked where that code leaves its decompressor: Mario Tennis
                    // at its `j 0x80031000`, Excitebike after its four-segment inflate loop (a `jal`;
                    // the stub ends with a `j` to the same routine, ra is the jal's). The site's
                    // word is checked in the ROM first. Not at 0x200: the IPL3 leaves its epilogue
                    // at 0x200..0x2A7 (the routine it runs from RAM once it is done with the RSP's
                    // memories; the menu's patcher hooks its last jump), and Excitebike 64 checks
                    // that its first word is still 0xAC290000: with the stub over it the game set
                    // its cheat-device flag (0x800C3960) and spun a busy loop that grew by 100
                    // iterations every pass, the intro down from 30 to 3 frames a second in two
                    // minutes. 0x2A8..0x2FF is free, and the stub fits when it uses t0..t4.
                    {
                        static const struct { char code[4]; uint32_t site, word, hook, start, end, next; } scrubs[] = {
                            { "NM8E", 0x80300070, 0x0800C400, 0x080000AA, 0x80031000, 0x80200000, 0x0800C400 },
                            { "NMXE", 0x800014E8, 0x0C0006A9, 0x0C0000AA, 0x80300000, 0x80600000, 0x080006A9 },
                        };
                        static uint32_t sbuf[8] __attribute__((aligned(16)));
                        for (uint32_t k = 0; k < sizeof(scrubs) / sizeof(scrubs[0]); k++) {
                            const typeof(scrubs[0]) *s = &scrubs[k];
                            if (memcmp(menu->load.rom_info.game_code, s->code, 4) != 0) continue;
                            debugf("SC64SS: scrub table match %.4s, CIC %d, boot 0x%08lX\n", s->code, (int) rom_info_get_cic_type(&menu->load.rom_info), (unsigned long) (uint32_t) menu->load.rom_info.boot_address);
                            if (rom_info_get_cic_type(&menu->load.rom_info) == ROM_CIC_TYPE_x105) continue;
                            uint32_t rom_off = 0x1000 + (s->site - (uint32_t) menu->load.rom_info.boot_address);
                            data_cache_hit_writeback_invalidate(sbuf, sizeof(sbuf));
                            dma_read(sbuf, (0x10000000 + rom_off) & ~0xFUL, sizeof(sbuf));
                            uint32_t found = sbuf[(rom_off & 0xF) / 4];
                            if (found != s->word) {
                                debugf("SC64SS: scrub site 0x%08lX holds %08lX, not %08lX: no scrub\n", (unsigned long) s->site, (unsigned long) found, (unsigned long) s->word);
                                continue;
                            }
                            // t0..t4: caller-saved, so both sites allow them (Excitebike's site is
                            // a jal to a C function that sets its own arguments; Mario Tennis' is a
                            // jump into the inflated entry with its arguments in a0..a2), and an
                            // interrupt handler saves them, unlike k0/k1 (the exception scratch: a
                            // first stage that runs with interrupts on, Excitebike's, wrecked the
                            // walk's pointers until the stub ran with Status cleared; no need now).
                            const uint32_t stub[20] = {
                                0x3C080000 | (s->start >> 16),          // 0x2A8 lui  t0, hi(start)
                                0x35080000 | (s->start & 0xFFFF),       // 0x2AC ori  t0, t0, lo(start)
                                0x3C090000 | (s->end >> 16),            // 0x2B0 lui  t1, hi(end)
                                0x35290000 | (s->end & 0xFFFF),         // 0x2B4 ori  t1, t1, lo(end)
                                0x3C0BFFE0,                             // 0x2B8 lui  t3, 0xFFE0
                                0x356BFFFF,                             // 0x2BC ori  t3, t3, 0xFFFF     (the mask: rt out)
                                0x3C0C4080,                             // 0x2C0 lui  t4, 0x4080
                                0x358C9000,                             // 0x2C4 ori  t4, t4, 0x9000     (mtc0 rt, $18)
                                0x8D0A0000,                             // 0x2C8 lw   t2, 0(t0)          (L)
                                0x014B5024,                             // 0x2CC and  t2, t2, t3
                                0x154C0004,                             // 0x2D0 bne  t2, t4, next
                                0x00000000,                             // 0x2D4 nop
                                0xAD000000,                             // 0x2D8 sw   zero, 0(t0)        (mtc0 rt, $18 -> nop)
                                0xBD190000,                             // 0x2DC cache Hit_Writeback_D, 0(t0)
                                0xBD100000,                             // 0x2E0 cache Hit_Invalidate_I, 0(t0)
                                0x25080004,                             // 0x2E4 addiu t0, t0, 4        (next)
                                0x1509FFF7,                             // 0x2E8 bne  t0, t1, L
                                0x00000000,                             // 0x2EC nop
                                s->next,                                // 0x2F0 j    where the boot code was going
                                0x00000000,                             // 0x2F4 nop
                            };
                            for (uint32_t i = 0; i < 20; i++) {
                                sc64ss_boot_patches[2 * n_patches] = 0x800002A8 + 4 * i;
                                sc64ss_boot_patches[2 * n_patches + 1] = stub[i];
                                n_patches++;
                            }
                            sc64ss_boot_patches[2 * n_patches] = s->site;
                            sc64ss_boot_patches[2 * n_patches + 1] = s->hook;
                            n_patches++;
                            debugf("SC64SS: compressed-code scrub for %.4s: site 0x%08lX, scan 0x%08lX..0x%08lX, stub at 0x2A8\n", s->code, (unsigned long) s->site, (unsigned long) s->start, (unsigned long) s->end);
                            break;
                        }
                    }
                    // A boot patch can also plant a probe in a game's own code (a generator script
                    // emits such a list: Indiana Jones' page-in handler dumping its registers to the
                    // cart buffer). Nothing of that stays in the build.
#if SC64SS_PDPROBE
                    // SC64SS diagnostics (SC64SS_PDPROBE, build_ce.sh): Perfect Dark boot probe.
                    // A stub at RAM 0x200 (the 6105 IPL3 window; PD reads only its word 0x2E8)
                    // calls osInitialize in PD's place and then writes 'INI2', Cause and Status
                    // to the cart buffer +0x1FD0 through the vector-page PIO writer at 0x130
                    // (borrowed mode), both reached through PD's TLB alias 0x70000000; the
                    // call at 0x8000182C in PD's boot segment is redirected to the stub.
                    if (memcmp(menu->load.rom_info.game_code, "NPDE", 4) == 0) {
                        static const uint32_t pdprobe_stub[] = {
                            0x27BDFFE0, 0xAFBF001C, 0x0C0016D8, 0x00000000, 0x3C04BFFF, 0x24840010,
                            0x3C055F55, 0x0C00004C, 0x24A54E4C, 0x3C054F43, 0x0C00004C, 0x24A54B5F,
                            0x3C04BFFE, 0x24841FD0, 0x3C05494E, 0x0C00004C, 0x24A54932, 0x24840004,
                            0x0C00004C, 0x40056800, 0x24840004, 0x0C00004C, 0x40056000, 0x40084800,
                            0x3C090400, 0x01094021, 0x40885800, 0x8FBF001C, 0x27BD0020, 0x03E00008,
                            0x00000000
                        };
                        static const uint32_t pdprobe_stub2[] = {
                            0x00808025, 0x3C04BFFF, 0x24840010, 0x3C055F55, 0x0C00004C, 0x24A54E4C,
                            0x3C054F43, 0x0C00004C, 0x24A54B5F, 0x3C04BFFE, 0x24841FE0, 0x3C055448,
                            0x0C00004C, 0x24A55231, 0x02002025, 0x080006A9, 0x00000000
                        };
                        for (uint32_t i = 0; i < sizeof(pdprobe_stub) / sizeof(pdprobe_stub[0]); i++) {
                            sc64ss_boot_patches[2 * n_patches] = 0x80000200 + 4 * i;
                            sc64ss_boot_patches[2 * n_patches + 1] = pdprobe_stub[i];
                            n_patches++;
                        }
                        for (uint32_t i = 0; i < sizeof(pdprobe_stub2) / sizeof(pdprobe_stub2[0]); i++) {
                            sc64ss_boot_patches[2 * n_patches] = 0x80000280 + 4 * i;
                            sc64ss_boot_patches[2 * n_patches + 1] = pdprobe_stub2[i];
                            n_patches++;
                        }
                        sc64ss_boot_patches[2 * n_patches] = 0x80001878;    // the main thread's entry -> stub 2 (addiu a2, a2, 0x0280)
                        sc64ss_boot_patches[2 * n_patches + 1] = 0x24C60280;
                        n_patches++;
                        sc64ss_boot_patches[2 * n_patches] = 0x8000182C;
                        sc64ss_boot_patches[2 * n_patches + 1] = 0x0C000080;    // jal 0x70000200
                        n_patches++;
                        debugf("SC64SS: PD boot probe planted (%lu patches)\n", (unsigned long) n_patches);
                    }
#endif
                    menu->boot_params->boot_patches = n_patches ? sc64ss_boot_patches : NULL;
                    menu->boot_params->boot_patch_count = n_patches;
                }
            } else {
                debugf("Failed to allocate memory for cheat list\n");
            }
        }
    } else {
        debugf("Cheats and save states disabled, or Expansion Pak not present\n");
    }

    menu->boot_params->clear_rdram = menu->load.rom_info.settings.clear_rdram_enabled;
}

/**
 * @brief Reset cached metadata image scan state.
 *
 * `metadata_image_names` entries for embedded images are borrowed pointers into
 * `menu->load.rom_info.meta` (boxart/cartart/screenshots); this must be called before
 * that metadata is freed (rom_info_free_meta) or replaced, otherwise a later
 * scan_metadata_images() no-op or image cycling could use stale/dangling names.
 */
static void reset_metadata_image_cache (void) {
    current_metadata_image_index = 0;
    metadata_images_scanned = false;
    metadata_image_count = 0;
    boxart_sd_fallback_attempted = false;
    advanced_homebrew_info_computed = false;
    memset(&advanced_homebrew_libdragon_version, 0, sizeof(advanced_homebrew_libdragon_version));

    if (full_description_cache) {
        free(full_description_cache);
        full_description_cache = NULL;
    }
    full_description_cache_loaded = false;

    for (uint16_t i = 0; i < METADATA_IMAGE_CACHE_MAX; i++) {
        metadata_image_available[i] = false;
        metadata_image_embedded[i] = false;
        metadata_image_names[i] = NULL;
    }
}

static void deinit (void) {
    ui_components_boxart_free(pending_boxart);
    pending_boxart = NULL;
    ui_components_boxart_free(boxart);
    boxart = NULL;
    ui_components_background_reload();
    reset_metadata_image_cache();
}


// SC64SS: a ROM chosen over USB (usb_comm.c "load-rom"): the view takes the path as its
// own and boots it without the A press, the way the autoload feature does at startup.
// Leaving the current mode first makes the main loop run this view's init again even
// when the menu already sits on a ROM's page.
static bool usb_preset = false;

void view_load_rom_preset (menu_t *menu, path_t *path) {
    if (menu->load.rom_path) {
        rom_info_free_meta(&menu->load.rom_info);
        path_free(menu->load.rom_path);
    }
    menu->load.rom_path = path;
    menu->load.load_history_id = -1;
    menu->load.load_favorite_id = -1;
    usb_preset = true;
    menu->load_pending.rom_file = true;
    if (menu->mode == MENU_MODE_LOAD_ROM) {
        menu->mode = MENU_MODE_NONE;
    }
    menu->next_mode = MENU_MODE_LOAD_ROM;
}

void view_load_rom_init (menu_t *menu) {
    // Metadata image names borrow from ROM metadata and must be invalidated before
    // any config reload frees or replaces that metadata.
    reset_metadata_image_cache();

    if (usb_preset) {
        usb_preset = false;                 // SC64SS: the path is the view's already
        rom_filename = path_last_get(menu->load.rom_path);
    } else
#ifdef FEATURE_AUTOLOAD_ROM_ENABLED
    if (!menu->settings.rom_autoload_enabled)
#endif
    {
        if (menu->load.rom_path) {
            rom_info_free_meta(&menu->load.rom_info);
            path_free(menu->load.rom_path);
        }

        if(menu->load.load_history_id != -1) {
            menu->load.rom_path = path_clone(menu->bookkeeping.history_items[menu->load.load_history_id].primary_path);
        } else if(menu->load.load_favorite_id != -1) {
            menu->load.rom_path = path_clone(menu->bookkeeping.favorite_items[menu->load.load_favorite_id].primary_path);
        } else {
            menu->load.rom_path = path_clone_push(menu->browser.directory, menu->browser.entry->name);
        }

        rom_filename = path_last_get(menu->load.rom_path);
    }

    if (show_extra_info_message) {
        show_extra_info_message = false;
    }
    if (show_advanced_info_message) {
        show_advanced_info_message = false;
    }
    show_expansion_pak_warning = false;
    show_shadow_cpak_warning = false;
    launch_without_shadow_cpak = false;
    boot_without_cheats = false;

    debugf("Load ROM: loading ROM info from %s\n", path_get(menu->load.rom_path));
    rom_err_t err = rom_config_load(menu->load.rom_path, &menu->load.rom_info);
    if (err != ROM_OK) {
        rom_info_free_meta(&menu->load.rom_info);
        path_free(menu->load.rom_path);
        menu->load.rom_path = NULL;
        //disable the attempt at loading the favorite / history
        menu->load.load_history_id = -1;
        menu->load.load_favorite_id = -1;
        // FIXME: use bookkeeping_favorite_remove() here instead of just showing an error and leaving the broken favorite / history item in place
        menu_show_error(menu, convert_error_message(err));
        return;
    }

    if (!is_memory_expanded()) {
        menu->load.rom_info.settings.cheats_enabled = false;
        menu->load.rom_info.settings.savestates_enabled = false;
        menu->load.rom_info.settings.vpak_enabled = false;
    }

    // Keep the in-memory cheat list in sync with the currently displayed ROM: cheats are
    // applied straight from here (see load()) without requiring a Datel Code Editor visit.
    // Skipped if already in sync for this exact ROM (e.g. returning from the Datel Code
    // Editor, or from the full description view, or after re-enabling the setting), since
    // the editor's "Apply to ROM" is intentionally volatile and must not be clobbered by
    // reloading from the saved file.
    if (menu->load.rom_info.settings.cheats_enabled && !cheats_loaded_for_rom_path(menu->load.rom_path)) {
        load_cheats_for_rom_path(menu->load.rom_path);
    }

    if (menu->load.rom_info.meta.size_limit_exceeded) {
        menu_show_error(menu, "ROM metadata was skipped\nmetadata.ini exceeds size limit");
    }

#ifdef FEATURE_AUTOLOAD_ROM_ENABLED
    if (!menu->settings.rom_autoload_enabled) {
#endif
        current_metadata_image_index = 0;
        scan_metadata_images(menu);
        if (metadata_image_count > 0 && metadata_image_available[0] && metadata_image_embedded[0]) {
            uint8_t *data = NULL;
            size_t size = 0;
            if (!is_memory_expanded()) {
                ui_components_background_image_free_only();
            }
            if (rom_info_extract_metadata_image(&menu->load.rom_info, metadata_image_names[0], &data, &size)) {
                boxart = !is_memory_expanded()
                    ? ui_components_boxart_init_mem_into(
                        metadata_image_names[0], data, size,
                        BOXART_WIDTH_MAX, BOXART_HEIGHT_MAX,
                        ui_components_background_get_decode_buffer())
                    : ui_components_boxart_init_mem(
                        metadata_image_names[0], data, size,
                        BOXART_WIDTH_MAX, BOXART_HEIGHT_MAX);
            }
            if (boxart == NULL) {
                // The embedded entry passed the scan-time ZIP existence/size check but could
                // not actually be extracted or decoded; fall back to SD-card artwork instead
                // of leaving the ROM info screen without any boxart.
                ui_components_background_reload();
                boxart_sd_fallback_attempted = true;
                boxart = ui_components_boxart_init(
                    menu->storage_prefix, menu->load.rom_info.game_code,
                    menu->load.rom_info.title, IMAGE_BOXART_FRONT
                );
            }
        } else {
            boxart_sd_fallback_attempted = true;
            boxart = ui_components_boxart_init(
                menu->storage_prefix, menu->load.rom_info.game_code,
                menu->load.rom_info.title, IMAGE_BOXART_FRONT
            );
        }
        ui_components_context_menu_init(&options_context_menu);
        ui_components_context_menu_init(&cheats_load_confirm_menu);
#ifdef FEATURE_AUTOLOAD_ROM_ENABLED
    }
#endif

}

void view_load_rom_display (menu_t *menu, surface_t *display) {
    process(menu);

    if (pending_boxart && !pending_boxart->loading) {
        if (pending_boxart->image) {
            ui_components_boxart_free(boxart);
            boxart = pending_boxart;
            pending_boxart = NULL;
        } else {
            ui_components_boxart_free(pending_boxart);
            pending_boxart = NULL;
        }
    }

    if (boxart != NULL && !boxart->loading && boxart->image == NULL) {
        // Decode failed (or produced no image), on either memory configuration; drop the
        // unusable component. ui_components_background_reload() is a no-op if the
        // background was never freed (i.e. on an expanded-memory system).
        ui_components_background_reload();
        ui_components_boxart_free(boxart);
        boxart = NULL;

        // Fall back to SD-card artwork instead of leaving the ROM info screen without any
        // boxart, but only once per selected image: if the fallback itself fails to decode,
        // retrying it here every frame would retry the same unusable file forever.
        if (!boxart_sd_fallback_attempted) {
            boxart_sd_fallback_attempted = true;
            boxart = ui_components_boxart_init(
                menu->storage_prefix, menu->load.rom_info.game_code,
                menu->load.rom_info.title, IMAGE_BOXART_FRONT
            );
        }
    }

    draw(menu, display);

    if (menu->load_pending.rom_file) {
        menu->load_pending.rom_file = false;
        load(menu);
    }

    if (menu->next_mode != MENU_MODE_LOAD_ROM && menu->next_mode != MENU_MODE_DATEL_CODE_EDITOR) {
        // Preserve history/favorite context across a round-trip to the full description
        // view, so view_load_rom_init() reloads the same ROM entry when we return,
        // rather than falling back to whatever is currently selected in the browser.
        if (menu->next_mode != MENU_MODE_TEXT_VIEWER) {
            menu->load.load_history_id = -1;
            menu->load.load_favorite_id = -1;
        }
        deinit();
    }
}
