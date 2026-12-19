/* flash_samba.c - clean-room SAM-BA firmware read/write engine for Voyager CE (ATSAM4LC2C).
 *
 * Pure C11, zero OS I/O dependencies: talks through vc_flash_port vtable.
 * Bootloader 0x0000-0x3FFF (pages 0-31, lock regions 0-1) is protected by multiple
 * independent guards and is never erased, written, unlocked, or read.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 José González Divassón
 */
#include "vc_flash.h"
#include "sha256.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define READ_CHUNK_SIZE  4096u
#define SMALL_BLOCK_SIZE 512u

static void set_err(char *err, size_t cap, const char *fmt, ...) {
    if (!err || cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

static void emit_log(vc_flash_log_fn log, void *user, const char *fmt, ...) {
    if (!log) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log(user, buf);
}

static uint32_t rd32_le(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static void hex_encode(const uint8_t *src, size_t n, char *dst) {
    static const char H[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        dst[i * 2]     = H[(src[i] >> 4) & 0xF];
        dst[i * 2 + 1] = H[src[i] & 0xF];
    }
    dst[n * 2] = '\0';
}

/* ================================================================ safety guards */
int vc_flash_page_guard(uint32_t page) {
    return (page >= VC_FLASH_FIRST_APP_PAGE && page <= VC_FLASH_LAST_APP_PAGE) ? 1 : 0;
}

int vc_flash_addr_guard(uint32_t addr, uint32_t len) {
    if (len > VC_FLASH_IMAGE_SIZE) return 0;
    if (addr < VC_FLASH_APP_BASE) return 0;
    if (addr > VC_FLASH_APP_END) return 0;
    if (len > VC_FLASH_APP_END - addr) return 0;
    return 1;
}

int vc_flash_write_word_allowed(uint32_t addr, uint32_t value) {
    if (addr == VC_FLASH_FCMD) {
        uint32_t key  = (value >> 24) & 0xFFu;
        uint32_t cmd  = value & 0x3Fu;
        uint32_t page = (value >> 8) & 0xFFFFu;
        if (key != 0xA5u) return 0;
        if (cmd != VC_FLASH_CMD_WP && cmd != VC_FLASH_CMD_EP && cmd != VC_FLASH_CMD_CPB)
            return 0; /* LP(4), UP(5), EA, etc. strictly refused */
        if (!vc_flash_page_guard(page)) return 0;
        return 1;
    }
    /* Otherwise only 4-byte aligned writes inside the firmware page buffer region 0x4000-0x1FFFF */
    if ((addr & 3u) != 0) return 0;
    return vc_flash_addr_guard(addr, 4u);
}

/* ================================================================ image checks */
const char *vc_flash_model_name(int model) {
    switch (model) {
        case VC_FLASH_MODEL_12C: return "HP-12C CE";
        case VC_FLASH_MODEL_15C: return "HP-15C CE";
        case VC_FLASH_MODEL_16C: return "HP-16C CE";
        default: return "Unknown";
    }
}

void vc_flash_ce_checksum(const uint8_t *data, size_t len,
                          uint8_t *computed, uint8_t *expected,
                          char out_hex[8], int *ok) {
    uint8_t exp = (data && len > VC_FLASH_CE_OFF) ? data[VC_FLASH_CE_OFF] : 0xFFu;
    uint32_t sum = 0;
    size_t n = len < VC_FLASH_IMAGE_SIZE ? len : VC_FLASH_IMAGE_SIZE;
    for (size_t i = 0; i < n; i++) {
        if (i == VC_FLASH_CE_OFF) continue;
        sum += data[i];
    }
    uint8_t comp = (exp == 0xFFu) ? 0xFFu : (uint8_t)(sum & 0xFFu);
    if (computed) *computed = comp;
    if (expected) *expected = exp;
    if (out_hex) snprintf(out_hex, 8, "%02X%02X", comp, exp);
    if (ok) *ok = (exp != 0xFFu && comp == exp) ? 1 : 0;
}

/* Scan image for Voyager Nut ROM headers:
 * Words 1..4 are always 0x04E, 0x270, 0x238, 0x2EE; word 5 identifies the model:
 *   0x14F = HP-12C, 0x10F = HP-15C (15.0 or 15.2), 0x0FF = HP-16C. */
static unsigned scan_voyager_modes(const uint8_t *data, size_t len) {
    unsigned modes = 0;
    if (!data || len < 12) return 0;
    for (size_t o = 0; o + 12 <= len; o += 2) {
        const uint8_t *p = data + o;
        if (p[2] == 0x4Eu && p[3] == 0x00u &&
            p[4] == 0x70u && p[5] == 0x02u &&
            p[6] == 0x38u && p[7] == 0x02u &&
            p[8] == 0xEEu && p[9] == 0x02u) {
            uint16_t w5 = (uint16_t)p[10] | ((uint16_t)p[11] << 8);
            if (w5 == 0x14Fu) modes |= VC_FLASH_MODES_12C;
            else if (w5 == 0x10Fu) modes |= VC_FLASH_MODES_15C;
            else if (w5 == 0x0FFu) modes |= VC_FLASH_MODES_16C;
        }
    }
    return modes;
}

static void describe_modes(unsigned modes, int *primary, char out[64]) {
    int count = ((modes & VC_FLASH_MODES_12C) ? 1 : 0)
              + ((modes & VC_FLASH_MODES_15C) ? 1 : 0)
              + ((modes & VC_FLASH_MODES_16C) ? 1 : 0);
    if (count == 0) {
        *primary = 0;
        snprintf(out, 64, "Not a Voyager CE (12C/15C/16C) firmware");
        return;
    }
    if (count == 1) {
        if (modes & VC_FLASH_MODES_12C) { *primary = VC_FLASH_MODEL_12C; snprintf(out, 64, "HP-12C CE"); }
        else if (modes & VC_FLASH_MODES_15C) { *primary = VC_FLASH_MODEL_15C; snprintf(out, 64, "HP-15C CE"); }
        else { *primary = VC_FLASH_MODEL_16C; snprintf(out, 64, "HP-16C CE"); }
        return;
    }
    /* Multi-mode Voyager CE firmware */
    if (modes == (VC_FLASH_MODES_15C | VC_FLASH_MODES_16C)) {
        *primary = VC_FLASH_MODEL_16C;
        snprintf(out, 64, "HP-16C / 15C CE (Multi)");
    } else if (modes == (VC_FLASH_MODES_12C | VC_FLASH_MODES_15C | VC_FLASH_MODES_16C)) {
        *primary = VC_FLASH_MODEL_12C;
        snprintf(out, 64, "HP-12C / 15C / 16C CE (Multi)");
    } else {
        *primary = (modes & VC_FLASH_MODES_12C) ? VC_FLASH_MODEL_12C : VC_FLASH_MODEL_15C;
        snprintf(out, 64, "Voyager CE (Multi)");
    }
}

static int is_intel_hex(const uint8_t *data, size_t len) {
    if (len < 16 || data[0] != ':') return 0;
    size_t n = len < 64 ? len : 64;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = data[i];
        int ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') ||
                 (c >= 'a' && c <= 'f') || c == ':' || c == '\r' || c == '\n';
        if (!ok) return 0;
    }
    return 1;
}

int vc_flash_validate_image(const uint8_t *data, size_t len, int expected_model,
                            vc_flash_image_info *info) {
    vc_flash_image_info local;
    vc_flash_image_info *out = info ? info : &local;
    memset(out, 0, sizeof *out);
    out->size = len;

    if (!data || len == 0) {
        out->has_error = 1;
        snprintf(out->error_msg, sizeof out->error_msg, "Empty firmware file.");
        return VC_FLASH_ERR_IMAGE;
    }

    vc_sha256(data, len, out->sha256);
    hex_encode(out->sha256, 32, out->sha256_hex);

    if (len >= 4 && data[0] == 0x7Fu && data[1] == 'E' && data[2] == 'L' && data[3] == 'F') {
        out->has_error = 1;
        snprintf(out->error_msg, sizeof out->error_msg, "This is an ELF executable, not a raw .bin firmware.");
        return VC_FLASH_ERR_IMAGE;
    }
    if (is_intel_hex(data, len)) {
        out->has_error = 1;
        snprintf(out->error_msg, sizeof out->error_msg, "This is an Intel HEX file, not a raw .bin firmware.");
        return VC_FLASH_ERR_IMAGE;
    }
    if (len == VC_FLASH_TOTAL_SIZE) {
        out->has_error = 1;
        snprintf(out->error_msg, sizeof out->error_msg,
                 "This is a 128 KB full-flash file (includes the bootloader). Only 112 KB (114,688 bytes) firmware files can be written.");
        return VC_FLASH_ERR_IMAGE;
    }
    if (len != VC_FLASH_IMAGE_SIZE) {
        out->has_error = 1;
        snprintf(out->error_msg, sizeof out->error_msg,
                 "Wrong size: %zu bytes (expected exactly %u bytes / 112 KB).",
                 len, (unsigned)VC_FLASH_IMAGE_SIZE);
        return VC_FLASH_ERR_IMAGE;
    }

    /* Check erased flash */
    int all_ff = 1;
    for (int i = 0; i < 16; i++) if (data[i] != 0xFFu) { all_ff = 0; break; }
    if (all_ff) {
        out->has_error = 1;
        snprintf(out->error_msg, sizeof out->error_msg,
                 "Image starts with erased flash (0xFF) — not a valid firmware.");
        return VC_FLASH_ERR_IMAGE;
    }

    /* Cortex-M4 vector table */
    out->initial_sp    = rd32_le(data + 0);
    out->reset_vec     = rd32_le(data + 4);
    out->nmi_vec       = rd32_le(data + 8);
    out->hardfault_vec = rd32_le(data + 12);

    if (out->initial_sp <= 0x20000000u || out->initial_sp > 0x20008000u || (out->initial_sp & 3u) != 0) {
        out->has_error = 1;
        snprintf(out->error_msg, sizeof out->error_msg,
                 "Initial stack pointer 0x%08X is not valid ATSAM4LC2C SRAM (0x20000000-0x20008000).",
                 out->initial_sp);
        return VC_FLASH_ERR_IMAGE;
    }
    struct { const char *name; uint32_t v; } vecs[3] = {
        { "Reset", out->reset_vec },
        { "NMI", out->nmi_vec },
        { "HardFault", out->hardfault_vec }
    };
    for (int i = 0; i < 3; i++) {
        if ((vecs[i].v & 1u) == 0 || vecs[i].v < VC_FLASH_APP_BASE || vecs[i].v >= VC_FLASH_APP_END) {
            out->has_error = 1;
            snprintf(out->error_msg, sizeof out->error_msg,
                     "%s vector 0x%08X is not a Thumb address in 0x4000-0x1FFFF.",
                     vecs[i].name, vecs[i].v);
            return VC_FLASH_ERR_IMAGE;
        }
    }

    /* CE checksum */
    vc_flash_ce_checksum(data, len, &out->checksum_computed, &out->checksum_expected,
                         out->checksum_hex, &out->checksum_ok);
    out->checksum_missing = (out->checksum_expected == 0xFFu) ? 1 : 0;
    if (out->checksum_missing) {
        out->has_checksum_warning = 1;
        snprintf(out->warning_msg, sizeof out->warning_msg,
                 "No CE checksum byte set (0xFF at 0x1BFEF).");
    } else if (!out->checksum_ok) {
        out->has_checksum_warning = 1;
        snprintf(out->warning_msg, sizeof out->warning_msg,
                 "CE checksum mismatch (%s, expected XYXY).", out->checksum_hex);
    }

    /* Voyager CE model detection (12C / 15C / 16C ONLY) */
    out->modes_mask = scan_voyager_modes(data, len);
    describe_modes(out->modes_mask, &out->primary_model, out->model_desc);

    if (out->modes_mask == 0) {
        out->has_model_mismatch = 1;
        snprintf(out->error_msg, sizeof out->error_msg,
                 "This firmware does not contain an HP-12C, HP-15C, or HP-16C CE image. VoyagerCalc only flashes Voyager CE calculators.");
        return VC_FLASH_ERR_MODEL_MISMATCH;
    }

    if (expected_model == VC_FLASH_MODEL_12C && !(out->modes_mask & VC_FLASH_MODES_12C)) {
        out->has_model_mismatch = 1;
        snprintf(out->error_msg, sizeof out->error_msg,
                 "Model mismatch: selected HP-12C CE, but this file is for %s.", out->model_desc);
        return VC_FLASH_ERR_MODEL_MISMATCH;
    }
    if (expected_model == VC_FLASH_MODEL_15C && !(out->modes_mask & VC_FLASH_MODES_15C)) {
        out->has_model_mismatch = 1;
        snprintf(out->error_msg, sizeof out->error_msg,
                 "Model mismatch: selected HP-15C CE, but this file is for %s.", out->model_desc);
        return VC_FLASH_ERR_MODEL_MISMATCH;
    }
    if (expected_model == VC_FLASH_MODEL_16C && !(out->modes_mask & VC_FLASH_MODES_16C)) {
        out->has_model_mismatch = 1;
        snprintf(out->error_msg, sizeof out->error_msg,
                 "Model mismatch: selected HP-16C CE, but this file is for %s.", out->model_desc);
        return VC_FLASH_ERR_MODEL_MISMATCH;
    }

    if (out->has_checksum_warning)
        return VC_FLASH_ERR_CHECKSUM_WARN;

    return VC_FLASH_OK;
}

/* ================================================================ SAM-BA wire layer */
static uint64_t get_now(const vc_flash_dev *dev) {
    return dev->port.now_ms ? dev->port.now_ms(dev->port.ctx) : 0;
}

static void do_sleep(const vc_flash_dev *dev, uint32_t ms) {
    if (dev->port.sleep_ms) dev->port.sleep_ms(dev->port.ctx, ms);
}

static int samba_send_cmd(vc_flash_dev *dev, const char *cmd, char *err, size_t err_cap) {
    if (dev->port.flush_input) dev->port.flush_input(dev->port.ctx);
    size_t len = strlen(cmd);
    int rc = dev->port.write(dev->port.ctx, (const uint8_t *)cmd, len, dev->io_timeout_ms);
    if (rc == 0) {
        set_err(err, err_cap,
                "SAM-BA stopped accepting commands (USB write timeout). Press RESET and re-enter programming mode.");
        return VC_FLASH_ERR_TIMEOUT;
    }
    if (rc < 0 || (size_t)rc != len) {
        set_err(err, err_cap,
                "USB link lost while sending command. Reconnect, press RESET, and re-enter programming mode.");
        return VC_FLASH_ERR_IO;
    }
    return VC_FLASH_OK;
}

static int samba_read_exact(vc_flash_dev *dev, uint8_t *buf, size_t n, char *err, size_t err_cap) {
    size_t got = 0;
    uint64_t last = get_now(dev);
    uint32_t first_to = dev->io_timeout_ms;
    while (got < n) {
        uint32_t to = (got == 0) ? first_to : (dev->stall_wait_ms < 200u ? dev->stall_wait_ms : 200u);
        int rc = dev->port.read(dev->port.ctx, buf + got, n - got, to);
        if (rc < 0) {
            set_err(err, err_cap, "USB link error while reading from calculator.");
            return VC_FLASH_ERR_IO;
        }
        if (rc > 0) {
            got += (size_t)rc;
            last = get_now(dev);
            continue;
        }
        /* rc == 0: check stall_wait */
        uint64_t now = get_now(dev);
        if (now - last >= dev->stall_wait_ms || (got == 0 && first_to >= dev->stall_wait_ms)) {
            set_err(err, err_cap,
                    "No/short answer from calculator (%zu of %zu bytes). Check cable and programming mode.",
                    got, n);
            return VC_FLASH_ERR_TIMEOUT;
        }
    }
    return VC_FLASH_OK;
}

static void samba_drain(vc_flash_dev *dev, uint32_t quiet_ms, uint32_t limit_ms) {
    uint64_t t0 = get_now(dev);
    uint64_t last = t0;
    uint8_t tmp[64];
    while (get_now(dev) - t0 < limit_ms) {
        int rc = dev->port.read(dev->port.ctx, tmp, sizeof tmp, 50u);
        if (rc > 0) {
            last = get_now(dev);
        } else if (rc < 0) {
            break;
        } else {
            if (get_now(dev) - last >= quiet_ms) break;
        }
    }
}

static void samba_resync(vc_flash_dev *dev) {
    char dummy[8];
    samba_drain(dev, dev->quiet_ms, 5000u);
    if (samba_send_cmd(dev, "N#", dummy, sizeof dummy) != VC_FLASH_OK) return;
    uint64_t t0 = get_now(dev);
    uint8_t out[64];
    size_t got = 0;
    while (get_now(dev) - t0 < 1000u && got < sizeof out) {
        int rc = dev->port.read(dev->port.ctx, out + got, sizeof out - got, 100u);
        if (rc > 0) {
            got += (size_t)rc;
            if (got >= 2 && out[got - 2] == '\n' && out[got - 1] == '\r') break;
        } else if (rc < 0) {
            break;
        }
    }
    samba_drain(dev, 100u, 1000u);
}

/* ================================================================ protocol ops */
int vc_flash_read_word(vc_flash_dev *dev, uint32_t addr, uint32_t *out_val,
                       char *err, size_t err_cap) {
    if (!dev || !out_val) { set_err(err, err_cap, "Invalid argument."); return VC_FLASH_ERR_ARG; }
    char cmd[32];
    snprintf(cmd, sizeof cmd, "w%08X,4#", addr);
    uint32_t tries = dev->max_retries ? dev->max_retries : 1;
    for (uint32_t a = 0; a < tries; a++) {
        uint8_t buf[4];
        int rc = samba_send_cmd(dev, cmd, err, err_cap);
        if (rc == VC_FLASH_OK) rc = samba_read_exact(dev, buf, 4, err, err_cap);
        if (rc == VC_FLASH_OK) {
            *out_val = rd32_le(buf);
            return VC_FLASH_OK;
        }
        if (a + 1 == tries) return rc;
        dev->retries++;
        samba_resync(dev);
    }
    return VC_FLASH_ERR_TIMEOUT;
}

int vc_flash_write_word(vc_flash_dev *dev, uint32_t addr, uint32_t val,
                        char *err, size_t err_cap) {
    if (!dev) { set_err(err, err_cap, "Invalid argument."); return VC_FLASH_ERR_ARG; }
    if (!vc_flash_write_word_allowed(addr, val)) {
        set_err(err, err_cap,
                "SAFETY: refused write_word(0x%08X, 0x%08X) — bootloader and non-firmware registers are protected.",
                addr, val);
        return VC_FLASH_ERR_SAFETY;
    }
    char cmd[32];
    snprintf(cmd, sizeof cmd, "W%08X,%08X#", addr, val);
    return samba_send_cmd(dev, cmd, err, err_cap);
}

static int samba_read_bytes(vc_flash_dev *dev, uint32_t addr, uint8_t *out, uint32_t n,
                            char *err, size_t err_cap) {
    if (!vc_flash_addr_guard(addr, n)) {
        set_err(err, err_cap,
                "SAFETY: refused flash read 0x%08X+%u (allowed 0x4000-0x1FFFF only).", addr, n);
        return VC_FLASH_ERR_SAFETY;
    }
    char cmd[32];
    snprintf(cmd, sizeof cmd, "R%08X,%08X#", addr, n);
    int rc = samba_send_cmd(dev, cmd, err, err_cap);
    if (rc == VC_FLASH_OK) rc = samba_read_exact(dev, out, n, err, err_cap);
    if (rc == VC_FLASH_OK) return VC_FLASH_OK;

    uint32_t tries = dev->max_retries ? dev->max_retries : 1;
    if (tries <= 1) return rc;

    dev->retries++;
    samba_resync(dev);

    uint32_t off = 0;
    while (off < n) {
        uint32_t k = (n - off) < SMALL_BLOCK_SIZE ? (n - off) : SMALL_BLOCK_SIZE;
        snprintf(cmd, sizeof cmd, "R%08X,%08X#", addr + off, k);
        int ok = 0;
        for (uint32_t a = 0; a < tries; a++) {
            rc = samba_send_cmd(dev, cmd, err, err_cap);
            if (rc == VC_FLASH_OK) rc = samba_read_exact(dev, out + off, k, err, err_cap);
            if (rc == VC_FLASH_OK) { ok = 1; break; }
            if (a + 1 < tries) {
                dev->retries++;
                samba_resync(dev);
            }
        }
        if (!ok) return rc;
        off += k;
    }
    return VC_FLASH_OK;
}

int vc_flash_connect(const vc_flash_port *port, vc_flash_dev *dev,
                     char *err, size_t err_cap) {
    if (!port || !dev || !port->read || !port->write) {
        set_err(err, err_cap, "Invalid serial port configuration.");
        return VC_FLASH_ERR_ARG;
    }
    memset(dev, 0, sizeof *dev);
    dev->port = *port;
    dev->stall_wait_ms = 3000u;
    dev->quiet_ms      = 300u;
    dev->io_timeout_ms = 2000u;
    dev->max_retries   = 5u;

    if (dev->port.flush_input) dev->port.flush_input(dev->port.ctx);
    int rc = samba_send_cmd(dev, "N#", err, err_cap);
    if (rc != VC_FLASH_OK) return rc;
    do_sleep(dev, 50u);
    if (dev->port.flush_input) dev->port.flush_input(dev->port.ctx);

    rc = samba_send_cmd(dev, "V#", err, err_cap);
    if (rc != VC_FLASH_OK) return rc;

    uint8_t vbuf[96];
    size_t got = 0;
    uint64_t t0 = get_now(dev);
    while (get_now(dev) - t0 < 1000u && got < sizeof vbuf - 1) {
        int r = dev->port.read(dev->port.ctx, vbuf + got, sizeof vbuf - 1 - got, 100u);
        if (r < 0) {
            set_err(err, err_cap, "USB link error while querying SAM-BA version.");
            return VC_FLASH_ERR_IO;
        }
        if (r > 0) {
            got += (size_t)r;
            if (got > 2 && vbuf[got - 2] == '\n' && vbuf[got - 1] == '\r') break;
        }
    }
    if (got == 0) {
        set_err(err, err_cap,
                "The port opened, but SAM-BA did not answer 'V#'. Re-enter programming mode (hold ERASE, press RESET, release ERASE).");
        return VC_FLASH_ERR_PROTOCOL;
    }
    /* Trim trailing CR/LF/spaces */
    while (got > 0 && (vbuf[got - 1] == '\r' || vbuf[got - 1] == '\n' || vbuf[got - 1] == ' '))
        got--;
    size_t start = 0;
    while (start < got && (vbuf[start] == '\r' || vbuf[start] == '\n' || vbuf[start] == ' '))
        start++;
    size_t vlen = got - start;
    if (vlen == 0) {
        set_err(err, err_cap, "SAM-BA returned an empty version string. Re-enter programming mode.");
        return VC_FLASH_ERR_PROTOCOL;
    }
    memcpy(dev->samba_version, vbuf + start, vlen);
    dev->samba_version[vlen] = '\0';

    if (dev->port.flush_input) dev->port.flush_input(dev->port.ctx);

    rc = vc_flash_read_word(dev, VC_FLASH_CHIPID_CIDR, &dev->cidr, err, err_cap);
    if (rc != VC_FLASH_OK) return rc;
    rc = vc_flash_read_word(dev, VC_FLASH_CHIPID_EXID, &dev->exid, err, err_cap);
    if (rc != VC_FLASH_OK) return rc;

    dev->chip_ok = ((dev->cidr & VC_FLASH_CIDR_MASK) == VC_FLASH_SAM4LC2_CIDR) ? 1 : 0;
    if (!dev->chip_ok) {
        set_err(err, err_cap,
                "Unsupported chip ID 0x%08X (expected ATSAM4LC2C 0x%08X). Refusing for safety.",
                dev->cidr, VC_FLASH_SAM4LC2_CIDR);
        return VC_FLASH_ERR_CHIP;
    }
    return VC_FLASH_OK;
}

/* ================================================================ FLASHCALW */
static int wait_flash_ready(vc_flash_dev *dev, const char *what, uint32_t *out_fsr,
                            char *err, size_t err_cap) {
    uint64_t t0 = get_now(dev);
    uint32_t acc = 0;
    uint32_t fsr = 0;
    for (;;) {
        int rc = vc_flash_read_word(dev, VC_FLASH_FSR, &fsr, err, err_cap);
        if (rc != VC_FLASH_OK) {
            char tmp[256];
            snprintf(tmp, sizeof tmp, "%s [step: FSR poll after %s]", err ? err : "I/O error", what);
            set_err(err, err_cap, "%s", tmp);
            return rc;
        }
        acc |= fsr;
        if (fsr & VC_FLASH_FSR_FRDY) break;
        if (get_now(dev) - t0 > 2000u) {
            set_err(err, err_cap, "Flash controller not ready after %s (FSR=0x%08X).", what, fsr);
            return VC_FLASH_ERR_TIMEOUT;
        }
    }
    if (acc & VC_FLASH_FSR_LOCKE) {
        set_err(err, err_cap, "Lock error during %s: flash region is locked.", what);
        return VC_FLASH_ERR_LOCKED;
    }
    if (acc & VC_FLASH_FSR_PROGE) {
        set_err(err, err_cap, "Programming error during %s (FSR=0x%08X).", what, acc);
        return VC_FLASH_ERR_WRITE;
    }
    if (out_fsr) *out_fsr = fsr;
    return VC_FLASH_OK;
}

static int send_fcmd(vc_flash_dev *dev, uint32_t cmd, uint32_t page, char *err, size_t err_cap) {
    if (!vc_flash_page_guard(page)) {
        set_err(err, err_cap, "SAFETY: refused flash command on page %u (allowed 32-255).", page);
        return VC_FLASH_ERR_SAFETY;
    }
    if (cmd != VC_FLASH_CMD_WP && cmd != VC_FLASH_CMD_EP && cmd != VC_FLASH_CMD_CPB) {
        set_err(err, err_cap, "SAFETY: refused disallowed flash command %u.", cmd);
        return VC_FLASH_ERR_SAFETY;
    }
    return vc_flash_write_word(dev, VC_FLASH_FCMD, VC_FLASH_FCMD_KEY | (page << 8) | cmd, err, err_cap);
}

static int write_one_page(vc_flash_dev *dev, uint32_t page, const uint8_t data[VC_FLASH_PAGE_SIZE],
                          char *err, size_t err_cap) {
    if (!vc_flash_page_guard(page)) {
        set_err(err, err_cap, "SAFETY: refused page %u (bootloader is pages 0-31).", page);
        return VC_FLASH_ERR_SAFETY;
    }
    uint32_t addr = page * VC_FLASH_PAGE_SIZE;
    if (!vc_flash_addr_guard(addr, VC_FLASH_PAGE_SIZE)) {
        set_err(err, err_cap, "SAFETY: refused page address 0x%08X.", addr);
        return VC_FLASH_ERR_SAFETY;
    }
    char step[48];
    snprintf(step, sizeof step, "start of page %u", page);
    int rc = wait_flash_ready(dev, step, NULL, err, err_cap);
    if (rc != VC_FLASH_OK) return rc;

    rc = send_fcmd(dev, VC_FLASH_CMD_CPB, page, err, err_cap);
    if (rc != VC_FLASH_OK) return rc;
    snprintf(step, sizeof step, "clear page buffer %u", page);
    rc = wait_flash_ready(dev, step, NULL, err, err_cap);
    if (rc != VC_FLASH_OK) return rc;

    for (uint32_t i = 0; i < VC_FLASH_PAGE_SIZE; i += 4u) {
        rc = vc_flash_write_word(dev, addr + i, rd32_le(data + i), err, err_cap);
        if (rc != VC_FLASH_OK) return rc;
    }

    rc = send_fcmd(dev, VC_FLASH_CMD_EP, page, err, err_cap);
    if (rc != VC_FLASH_OK) return rc;
    snprintf(step, sizeof step, "erase page %u", page);
    rc = wait_flash_ready(dev, step, NULL, err, err_cap);
    if (rc != VC_FLASH_OK) return rc;

    rc = send_fcmd(dev, VC_FLASH_CMD_WP, page, err, err_cap);
    if (rc != VC_FLASH_OK) return rc;
    snprintf(step, sizeof step, "write page %u", page);
    rc = wait_flash_ready(dev, step, NULL, err, err_cap);
    return rc;
}

/* ================================================================ high-level ops */
int vc_flash_read_range(vc_flash_dev *dev, uint32_t addr, uint8_t *out, uint32_t len,
                        int phase, vc_flash_progress_fn progress, vc_flash_log_fn log,
                        void *user, char *err, size_t err_cap) {
    if (!dev || !out) { set_err(err, err_cap, "Invalid argument."); return VC_FLASH_ERR_ARG; }
    if (!dev->chip_ok) { set_err(err, err_cap, "Chip not verified as ATSAM4LC2C."); return VC_FLASH_ERR_CHIP; }
    if (!vc_flash_addr_guard(addr, len)) {
        set_err(err, err_cap, "SAFETY: refused read 0x%08X+%u (allowed 0x4000-0x1FFFF).", addr, len);
        return VC_FLASH_ERR_SAFETY;
    }
    uint32_t r0 = dev->retries;
    uint32_t off = 0;
    while (off < len) {
        uint32_t k = (len - off) < READ_CHUNK_SIZE ? (len - off) : READ_CHUNK_SIZE;
        int rc = samba_read_bytes(dev, addr + off, out + off, k, err, err_cap);
        if (rc != VC_FLASH_OK) return rc;
        off += k;
        if (progress && progress(user, phase, off, len) != 0) {
            set_err(err, err_cap, "Operation cancelled by user.");
            return VC_FLASH_ERR_CANCELLED;
        }
    }
    if (dev->retries > r0) {
        emit_log(log, user, "Link recovered %u short answer(s) by retry during read.", dev->retries - r0);
    }
    return VC_FLASH_OK;
}

int vc_flash_read_verified(vc_flash_dev *dev, uint8_t out_112k[VC_FLASH_IMAGE_SIZE],
                           vc_flash_progress_fn progress, vc_flash_log_fn log,
                           void *user, char *err, size_t err_cap) {
    if (!dev || !out_112k) { set_err(err, err_cap, "Invalid argument."); return VC_FLASH_ERR_ARG; }
    if (!dev->chip_ok) { set_err(err, err_cap, "Chip not verified as ATSAM4LC2C."); return VC_FLASH_ERR_CHIP; }

    uint8_t *pass2 = (uint8_t *)malloc(VC_FLASH_IMAGE_SIZE);
    if (!pass2) { set_err(err, err_cap, "Out of memory."); return VC_FLASH_ERR_IO; }

    emit_log(log, user, "Reading firmware 0x4000-0x1FFFF (pass 1 of 2)...");
    int rc = vc_flash_read_range(dev, VC_FLASH_APP_BASE, out_112k, VC_FLASH_IMAGE_SIZE,
                                 VC_FLASH_PHASE_READ_PASS1, progress, log, user, err, err_cap);
    if (rc != VC_FLASH_OK) { free(pass2); return rc; }

    emit_log(log, user, "Reading firmware 0x4000-0x1FFFF again to verify (pass 2 of 2)...");
    rc = vc_flash_read_range(dev, VC_FLASH_APP_BASE, pass2, VC_FLASH_IMAGE_SIZE,
                             VC_FLASH_PHASE_READ_PASS2, progress, log, user, err, err_cap);
    if (rc != VC_FLASH_OK) { free(pass2); return rc; }

    uint8_t h1[32], h2[32];
    vc_sha256(out_112k, VC_FLASH_IMAGE_SIZE, h1);
    vc_sha256(pass2, VC_FLASH_IMAGE_SIZE, h2);
    if (memcmp(out_112k, pass2, VC_FLASH_IMAGE_SIZE) != 0 || memcmp(h1, h2, 32) != 0) {
        size_t first = 0, diffs = 0;
        for (size_t i = 0; i < VC_FLASH_IMAGE_SIZE; i++) {
            if (out_112k[i] != pass2[i]) {
                if (diffs == 0) first = i;
                diffs++;
            }
        }
        uint8_t a0 = out_112k[first], a1 = (first + 1 < VC_FLASH_IMAGE_SIZE) ? out_112k[first + 1] : 0;
        uint8_t a2 = (first + 2 < VC_FLASH_IMAGE_SIZE) ? out_112k[first + 2] : 0;
        uint8_t a3 = (first + 3 < VC_FLASH_IMAGE_SIZE) ? out_112k[first + 3] : 0;
        uint8_t b0 = pass2[first], b1 = (first + 1 < VC_FLASH_IMAGE_SIZE) ? pass2[first + 1] : 0;
        uint8_t b2 = (first + 2 < VC_FLASH_IMAGE_SIZE) ? pass2[first + 2] : 0;
        uint8_t b3 = (first + 3 < VC_FLASH_IMAGE_SIZE) ? pass2[first + 3] : 0;
        emit_log(log, user,
                 "Double-read mismatch: %zu byte(s) differ starting at offset 0x%05zX (pass 1: %02X %02X %02X %02X, pass 2: %02X %02X %02X %02X).",
                 diffs, first, a0, a1, a2, a3, b0, b1, b2, b3);
        free(pass2);
        set_err(err, err_cap,
                "Double-read verification failed at offset 0x%05zX (%zu byte(s) differ). Another app (such as 15CE Flasher, VoyagerFlash, or SAM-BA) may be using the same USB port, or the cable is loose. Close any other flasher app and try again.",
                first, diffs);
        return VC_FLASH_ERR_VERIFY;
    }

    char hex[65];
    hex_encode(h1, 32, hex);
    emit_log(log, user, "Double-read verified OK (SHA-256 %s).", hex);
    free(pass2);
    return VC_FLASH_OK;
}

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
                            char *err, size_t err_cap) {
    vc_flash_write_report local_rep;
    vc_flash_write_report *rep = report ? report : &local_rep;
    memset(rep, 0, sizeof *rep);

    if (!dev || !image_112k || !out_backup_112k) {
        set_err(err, err_cap, "Invalid argument.");
        return VC_FLASH_ERR_ARG;
    }
    if (!dev->chip_ok) {
        set_err(err, err_cap, "Chip ID 0x%08X is not ATSAM4LC2C. Refusing.", dev->cidr);
        return VC_FLASH_ERR_CHIP;
    }

    /* 1. Validate image before touching device */
    vc_flash_image_info info;
    int vrc = vc_flash_validate_image(image_112k, image_len, expected_model, &info);
    if (vrc == VC_FLASH_ERR_IMAGE || vrc == VC_FLASH_ERR_MODEL_MISMATCH) {
        set_err(err, err_cap, "%s", info.error_msg);
        return vrc;
    }
    if (vrc == VC_FLASH_ERR_CHECKSUM_WARN && !allow_checksum_warning) {
        set_err(err, err_cap, "%s (Enable Advanced override to write anyway.)", info.warning_msg);
        return VC_FLASH_ERR_CHECKSUM_WARN;
    }

    /* 2. Mandatory verified (double-read) backup BEFORE any FLASHCALW access.
     * Reading twice catches port contention (e.g. another flasher app open) or a flaky
     * cable BEFORE a single flash erase/write command is ever sent. */
    emit_log(log, user, "Step 1/4: Reading & verifying mandatory backup of current firmware (2 passes)...");
    int rc = vc_flash_read_verified(dev, out_backup_112k, progress, log, user, err, err_cap);
    if (rc != VC_FLASH_OK) return rc;

    vc_sha256(out_backup_112k, VC_FLASH_IMAGE_SIZE, rep->backup_sha256);
    vc_flash_ce_checksum(out_backup_112k, VC_FLASH_IMAGE_SIZE, NULL, NULL, rep->backup_checksum, NULL);

    if (backup_cb) {
        char berr[256] = {0};
        if (backup_cb(user, out_backup_112k, VC_FLASH_IMAGE_SIZE, rep->backup_checksum, berr, sizeof berr) != 0) {
            set_err(err, err_cap, "Could not save mandatory backup before writing: %s Nothing was written.",
                    berr[0] ? berr : "I/O error.");
            return VC_FLASH_ERR_BACKUP;
        }
    }
    rep->backup_taken = 1;
    emit_log(log, user, "Mandatory backup saved (checksum %s).", rep->backup_checksum);

    /* 3. Read-only lock check (AFTER backup) + post-FSR liveness check */
    emit_log(log, user, "Step 2/4: Checking flash lock bits (bootloader regions 0-1 are never touched)...");
    uint32_t fsr = 0;
    rc = wait_flash_ready(dev, "status read", &fsr, err, err_cap);
    if (rc != VC_FLASH_OK) {
        char tmp[256];
        snprintf(tmp, sizeof tmp,
                 "%s Nothing was written. Your backup was saved. Press RESET and re-enter programming mode.",
                 err ? err : "FSR error");
        set_err(err, err_cap, "%s", tmp);
        return rc;
    }
    uint16_t locks = (uint16_t)(fsr >> 16);
    rep->lock_bits = locks;
    emit_log(log, user, "Lock bits: 0x%04X (bootloader regions 0-1: %s/%s).",
             locks, (locks & 1u) ? "locked" : "unlocked", (locks & 2u) ? "locked" : "unlocked");

    /* Verify SAM-BA is still alive after reading FSR (real hardware quirk check) */
    uint32_t cidr_again = 0;
    rc = vc_flash_read_word(dev, VC_FLASH_CHIPID_CIDR, &cidr_again, err, err_cap);
    if (rc != VC_FLASH_OK) {
        set_err(err, err_cap,
                "The calculator stopped answering after reading the flash status register. Nothing was written; your backup was saved. Press RESET and re-enter programming mode.");
        return rc;
    }

    /* Check firmware lock regions 2..15 (pages 32..255); never unlock! */
    for (uint32_t region = 2; region < 16; region++) {
        if (locks & (1u << region)) {
            set_err(err, err_cap,
                    "Firmware lock region %u is locked. VoyagerCalc never unlocks flash; nothing was written.",
                    region);
            return VC_FLASH_ERR_LOCKED;
        }
    }

    /* 4. Write pages 32..255 */
    emit_log(log, user, "Step 3/4: Writing %u firmware pages (pages 32-255; bootloader untouched)...",
             (unsigned)VC_FLASH_APP_PAGE_COUNT);
    for (uint32_t i = 0; i < VC_FLASH_APP_PAGE_COUNT; i++) {
        uint32_t page = VC_FLASH_FIRST_APP_PAGE + i;
        const uint8_t *pdata = image_112k + (size_t)i * VC_FLASH_PAGE_SIZE;
        rc = write_one_page(dev, page, pdata, err, err_cap);
        if (rc != VC_FLASH_OK) {
            rep->failed_page = page;
            /* Probe whether device is still answering */
            uint32_t probe = 0;
            char perr[64];
            rep->device_alive = (vc_flash_read_word(dev, VC_FLASH_CHIPID_CIDR, &probe, perr, sizeof perr) == VC_FLASH_OK) ? 1 : 0;
            char msg[384];
            snprintf(msg, sizeof msg,
                     "Write failed at page %u (%u of %u pages written): %s The bootloader was not touched and your backup is saved. %s",
                     page, rep->pages_written, (unsigned)VC_FLASH_APP_PAGE_COUNT,
                     err ? err : "error",
                     rep->device_alive
                         ? "The calculator still answers: do NOT reset; write again (or restore your backup)."
                         : "The link dropped: press RESET, re-enter programming mode, and restore your backup.");
            set_err(err, err_cap, "%s", msg);
            return (rc == VC_FLASH_ERR_SAFETY) ? VC_FLASH_ERR_SAFETY : VC_FLASH_ERR_WRITE;
        }
        rep->pages_written = i + 1;
        if (progress) progress(user, VC_FLASH_PHASE_WRITE, rep->pages_written, VC_FLASH_APP_PAGE_COUNT);
    }

    /* 5. Full byte-for-byte read-back verify */
    emit_log(log, user, "Step 4/4: Reading back firmware to verify every byte...");
    uint8_t *verify_buf = (uint8_t *)malloc(VC_FLASH_IMAGE_SIZE);
    if (!verify_buf) {
        set_err(err, err_cap, "Out of memory during verification.");
        return VC_FLASH_ERR_VERIFY;
    }
    rc = vc_flash_read_range(dev, VC_FLASH_APP_BASE, verify_buf, VC_FLASH_IMAGE_SIZE,
                             VC_FLASH_PHASE_VERIFY, progress, log, user, err, err_cap);
    if (rc != VC_FLASH_OK) {
        free(verify_buf);
        rep->device_alive = 0;
        return VC_FLASH_ERR_VERIFY;
    }

    uint32_t diffs = 0;
    uint32_t first_bad = 0;
    for (uint32_t i = 0; i < VC_FLASH_APP_PAGE_COUNT; i++) {
        size_t off = (size_t)i * VC_FLASH_PAGE_SIZE;
        if (memcmp(verify_buf + off, image_112k + off, VC_FLASH_PAGE_SIZE) != 0) {
            if (diffs == 0) first_bad = VC_FLASH_FIRST_APP_PAGE + i;
            diffs++;
        }
    }
    free(verify_buf);

    if (diffs > 0) {
        rep->verify_diff_count = diffs;
        rep->verify_first_page = first_bad;
        rep->device_alive = 1;
        set_err(err, err_cap,
                "Verification failed: %u page(s) differ (first differing flash page: %u). Check batteries, do NOT reset, and try writing again.",
                diffs, first_bad);
        return VC_FLASH_ERR_VERIFY;
    }

    emit_log(log, user, "Write and byte-for-byte verification succeeded (checksum %s).", info.checksum_hex);
    return VC_FLASH_OK;
}
