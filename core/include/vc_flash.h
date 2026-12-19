/* vc_flash.h - clean-room SAM-BA firmware read/write engine for Voyager CE (ATSAM4LC2C).
 *
 * Scope: HP-12C CE, HP-15C CE, HP-16C CE only (ATSAM4LC2C, 128 KB flash).
 * Bootloader region 0x0000-0x3FFF (pages 0-31, lock regions 0-1) is strictly untouchable.
 * Only firmware region 0x4000-0x1FFFF (114,688 bytes, pages 32-255) is ever read or written.
 * Flash unlock commands (LP/UP) are never issued.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 José González Divassón
 */
#ifndef VC_FLASH_H
#define VC_FLASH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- ATSAM4LC2C flash geometry ------------------------------------------------ */
#define VC_FLASH_TOTAL_SIZE      0x20000u  /* 128 KB total flash */
#define VC_FLASH_PAGE_SIZE       512u      /* 512 bytes per page */
#define VC_FLASH_APP_BASE        0x04000u  /* bootloader 0x0000-0x3FFF: NEVER touched */
#define VC_FLASH_APP_END         0x20000u
#define VC_FLASH_IMAGE_SIZE      0x1C000u  /* 114,688 bytes (112 KB) */
#define VC_FLASH_FIRST_APP_PAGE  32u
#define VC_FLASH_LAST_APP_PAGE   255u
#define VC_FLASH_APP_PAGE_COUNT  224u
#define VC_FLASH_REGION_PAGES    16u       /* 8 KB lock region; regions 0-1 = bootloader */
#define VC_FLASH_CE_OFF          0x1BFEFu  /* CE golden checksum byte offset in image */

/* --- ATSAM4LC2C chip & FLASHCALW registers ------------------------------------ */
#define VC_FLASH_FLASHCALW       0x400A0000u
#define VC_FLASH_FCR             (VC_FLASH_FLASHCALW + 0x00u)
#define VC_FLASH_FCMD            (VC_FLASH_FLASHCALW + 0x04u)
#define VC_FLASH_FSR             (VC_FLASH_FLASHCALW + 0x08u)
#define VC_FLASH_FPR             (VC_FLASH_FLASHCALW + 0x14u)

#define VC_FLASH_FSR_FRDY        (1u << 0)
#define VC_FLASH_FSR_LOCKE       (1u << 2)
#define VC_FLASH_FSR_PROGE       (1u << 3)

#define VC_FLASH_CMD_WP          1u        /* Write Page */
#define VC_FLASH_CMD_EP          2u        /* Erase Page */
#define VC_FLASH_CMD_CPB         3u        /* Clear Page Buffer */
#define VC_FLASH_FCMD_KEY        (0xA5u << 24)

#define VC_FLASH_CHIPID_CIDR     0x400E0740u
#define VC_FLASH_CHIPID_EXID     0x400E0744u
#define VC_FLASH_SAM4LC2_CIDR    0xAB0A07E0u
#define VC_FLASH_CIDR_MASK       0xFFFFFFE0u

/* --- USB IDs ------------------------------------------------------------------ */
#define VC_FLASH_SAMBA_VID       0x03EBu   /* Atmel SAM-BA CDC bootloader mode */
#define VC_FLASH_SAMBA_PID       0x6124u
#define VC_FLASH_HID_VID         0x03F0u   /* HP Voyager CE normal HID mode */
#define VC_FLASH_HID_PID         0x1341u

/* --- Voyager CE models (12C / 15C / 16C ONLY) --------------------------------- */
enum {
    VC_FLASH_MODEL_ANY = 0,
    VC_FLASH_MODEL_12C = 12,
    VC_FLASH_MODEL_15C = 15,
    VC_FLASH_MODEL_16C = 16
};

/* Bitmask of Voyager CE ROMs found inside a firmware image */
enum {
    VC_FLASH_MODES_12C = 1u << 0,
    VC_FLASH_MODES_15C = 1u << 1,
    VC_FLASH_MODES_16C = 1u << 2
};

/* --- Return / error codes ----------------------------------------------------- */
enum {
    VC_FLASH_OK                 =  0,
    VC_FLASH_ERR_ARG            = -1,
    VC_FLASH_ERR_IO             = -2,
    VC_FLASH_ERR_TIMEOUT        = -3,
    VC_FLASH_ERR_PROTOCOL       = -4,
    VC_FLASH_ERR_CHIP           = -5,
    VC_FLASH_ERR_SAFETY         = -6,
    VC_FLASH_ERR_IMAGE          = -7,
    VC_FLASH_ERR_MODEL_MISMATCH = -8,
    VC_FLASH_ERR_CHECKSUM_WARN  = -9,
    VC_FLASH_ERR_LOCKED         = -10,
    VC_FLASH_ERR_BACKUP         = -11,
    VC_FLASH_ERR_WRITE          = -12,
    VC_FLASH_ERR_VERIFY         = -13,
    VC_FLASH_ERR_CANCELLED      = -14
};

/* --- Progress phases ---------------------------------------------------------- */
enum {
    VC_FLASH_PHASE_READ_PASS1   = 1,
    VC_FLASH_PHASE_READ_PASS2   = 2,
    VC_FLASH_PHASE_BACKUP       = 3,
    VC_FLASH_PHASE_WRITE        = 4,
    VC_FLASH_PHASE_VERIFY       = 5
};

/* --- Serial port vtable (provided by OS shim or simulated test device) -------- */
typedef struct vc_flash_port {
    void *ctx;
    /* Read up to len bytes within timeout_ms. Returns bytes read (>= 0), or < 0 on fatal I/O error. */
    int (*read)(void *ctx, uint8_t *buf, size_t len, uint32_t timeout_ms);
    /* Write all len bytes within timeout_ms. Returns bytes written (== len), 0 on timeout, or < 0 on fatal I/O error. */
    int (*write)(void *ctx, const uint8_t *buf, size_t len, uint32_t timeout_ms);
    /* Discard unread host-side receive buffer bytes. */
    void (*flush_input)(void *ctx);
    /* Sleep for ms milliseconds. */
    void (*sleep_ms)(void *ctx, uint32_t ms);
    /* Monotonic clock in milliseconds. */
    uint64_t (*now_ms)(void *ctx);
} vc_flash_port;

/* Progress callback. Return non-zero to request cancellation (honored during read/backup). */
typedef int (*vc_flash_progress_fn)(void *user, int phase, uint32_t done, uint32_t total);
/* Log line callback (optional). */
typedef void (*vc_flash_log_fn)(void *user, const char *line);
/* Mandatory backup persistence callback invoked after reading current flash and before any flash command.
 * Must save and flush the 114,688-byte backup image; return 0 on success or non-zero to abort write. */
typedef int (*vc_flash_backup_fn)(void *user, const uint8_t *backup_112k, size_t len,
                                  const char *checksum_hex, char *err, size_t err_cap);

/* --- Image validation info ---------------------------------------------------- */
typedef struct vc_flash_image_info {
    size_t   size;
    uint32_t initial_sp;
    uint32_t reset_vec;
    uint32_t nmi_vec;
    uint32_t hardfault_vec;
    uint8_t  checksum_computed;
    uint8_t  checksum_expected;
    int      checksum_ok;        /* 1 if expected != 0xFF && computed == expected */
    int      checksum_missing;   /* 1 if expected == 0xFF */
    char     checksum_hex[8];    /* "XYXY" */
    uint8_t  sha256[32];
    char     sha256_hex[65];
    unsigned modes_mask;         /* bitmask of VC_FLASH_MODES_* found via Nut ROM headers */
    int      primary_model;      /* 12, 15, 16, or 0 if unknown/non-Voyager */
    char     model_desc[64];     /* e.g. "HP-15C CE", "HP-12C/15C/16C CE (Multi)" */
    int      has_error;
    int      has_model_mismatch;
    int      has_checksum_warning;
    char     error_msg[256];
    char     warning_msg[256];
} vc_flash_image_info;

/* --- Connected SAM-BA device handle ------------------------------------------- */
typedef struct vc_flash_dev {
    vc_flash_port port;
    char     samba_version[96];
    uint32_t cidr;
    uint32_t exid;
    int      chip_ok;
    uint32_t retries;
    uint32_t stall_wait_ms;      /* default 3000 ms */
    uint32_t quiet_ms;           /* default 300 ms */
    uint32_t io_timeout_ms;      /* default 2000 ms */
    uint32_t max_retries;        /* default 5 */
} vc_flash_dev;

/* --- Write outcome report (for recovery UI on mid-write failure) -------------- */
typedef struct vc_flash_write_report {
    uint32_t pages_written;      /* 0..224 pages written completely */
    uint32_t failed_page;        /* flash page 32..255 where error occurred, or 0 */
    int      backup_taken;       /* 1 once mandatory backup succeeded */
    int      device_alive;       /* 1 if device still answered after error, 0 if link died */
    uint16_t lock_bits;          /* FSR >> 16 */
    uint32_t verify_diff_count;  /* number of pages differing on read-back */
    uint32_t verify_first_page;  /* first differing flash page (32..255) */
    uint8_t  backup_sha256[32];
    char     backup_checksum[8];
} vc_flash_write_report;

/* --- Safety guards (exposed for unit testing & callers) ----------------------- */
int vc_flash_page_guard(uint32_t page);
int vc_flash_addr_guard(uint32_t addr, uint32_t len);
int vc_flash_write_word_allowed(uint32_t addr, uint32_t value);

/* --- Image helpers ------------------------------------------------------------ */
void vc_flash_ce_checksum(const uint8_t *data, size_t len,
                          uint8_t *computed, uint8_t *expected,
                          char out_hex[8], int *ok);
const char *vc_flash_model_name(int model);

/* Validate a firmware image for Voyager CE (12C / 15C / 16C).
 * expected_model: VC_FLASH_MODEL_12C, _15C, _16C, or _ANY (0).
 * Returns:
 *   VC_FLASH_OK                 - valid, matches expected_model, valid CE checksum
 *   VC_FLASH_ERR_CHECKSUM_WARN  - valid structure & model, but CE checksum missing or wrong
 *   VC_FLASH_ERR_MODEL_MISMATCH - valid structure, but not a Voyager CE image or wrong model (ALWAYS blocks)
 *   VC_FLASH_ERR_IMAGE          - invalid file (size, ELF/HEX, vectors, erased) (ALWAYS blocks)
 */
int vc_flash_validate_image(const uint8_t *data, size_t len, int expected_model,
                            vc_flash_image_info *info);

/* --- Protocol & high-level operations ----------------------------------------- */
int vc_flash_connect(const vc_flash_port *port, vc_flash_dev *dev,
                     char *err, size_t err_cap);

int vc_flash_read_word(vc_flash_dev *dev, uint32_t addr, uint32_t *out_val,
                       char *err, size_t err_cap);

int vc_flash_write_word(vc_flash_dev *dev, uint32_t addr, uint32_t val,
                        char *err, size_t err_cap);

int vc_flash_read_range(vc_flash_dev *dev, uint32_t addr, uint8_t *out, uint32_t len,
                        int phase, vc_flash_progress_fn progress, vc_flash_log_fn log,
                        void *user, char *err, size_t err_cap);

/* Read firmware region 0x4000-0x1FFFF TWICE and verify both reads are byte-for-byte identical. */
int vc_flash_read_verified(vc_flash_dev *dev, uint8_t out_112k[VC_FLASH_IMAGE_SIZE],
                           vc_flash_progress_fn progress, vc_flash_log_fn log,
                           void *user, char *err, size_t err_cap);

/* Full safe write sequence:
 *   1. Verify chip is ATSAM4LC2C
 *   2. Validate image (model mismatch always blocks; checksum warning blocks unless allow_checksum_warning != 0)
 *   3. Mandatory backup read of 0x4000-0x1FFFF + backup_cb() persistence
 *   4. Read-only lock check (FSR + post-FSR liveness check; never unlocks; aborts if any region 2-15 locked)
 *   5. Write pages 32-255 (CPB, 128 words, EP, WP)
 *   6. Full byte-for-byte read-back verify of pages 32-255
 */
int vc_flash_write_firmware(vc_flash_dev *dev,
                            const uint8_t image_112k[VC_FLASH_IMAGE_SIZE],
                            size_t image_len,
                            int expected_model,
                            int allow_checksum_warning,
                            uint8_t out_backup_112k[VC_FLASH_IMAGE_SIZE],
                            vc_flash_backup_fn backup_cb,
                            vc_flash_progress_fn progress,
                            vc_flash_log_fn log,
                            void *user,
                            vc_flash_write_report *report,
                            char *err, size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif /* VC_FLASH_H */
