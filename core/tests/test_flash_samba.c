/* test_flash_samba.c - simulated ATSAM4LC2C SAM-BA test suite for vc_flash.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 José González Divassón
 */
#include "vc_flash.h"
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); abort(); } } while (0)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ================================================================ Simulated ATSAM4LC2C */
typedef struct sim_samba {
    uint8_t  flash[VC_FLASH_TOTAL_SIZE];
    uint8_t  page_buf[VC_FLASH_PAGE_SIZE];
    uint8_t  boot_snapshot[VC_FLASH_APP_BASE]; /* golden copy of pages 0-31 */
    uint32_t cidr;
    uint32_t exid;
    uint16_t lock_bits;

    /* Command input & response output buffers */
    char     cmd_buf[128];
    size_t   cmd_len;
    uint8_t  tx_buf[8192];
    size_t   tx_head;
    size_t   tx_tail;

    /* Fault injection */
    int      fail_on_write_page;   /* -1 = off; otherwise drop link on WP of this page */
    int      link_dead;
    int      flip_bit_on_read_n;   /* >0: flip a bit on the Nth R command */
    int      inject_cidr_on_read_n; /* >0: prepend 4-byte CIDR (foreign app contention) on Nth R command */
    int      short_read_once;      /* 1: drop last 100 bytes on next R command */
    int      r_cmd_count;
    int      write_cmds_seen;
    int      unlock_cmds_seen;
    uint64_t fake_now_ms;
} sim_samba;

static void sim_init(sim_samba *s) {
    memset(s, 0, sizeof *s);
    s->cidr = VC_FLASH_SAM4LC2_CIDR | 1u; /* ATSAM4LC2C rev 1 */
    s->exid = 0x00000000u;
    s->lock_bits = 0x0003u; /* bootloader regions 0-1 locked, firmware regions 2-15 unlocked */
    s->fail_on_write_page = -1;
    memset(s->flash, 0xFF, sizeof s->flash);
    memset(s->page_buf, 0xFF, sizeof s->page_buf);
    /* Fill bootloader 0x0000-0x3FFF with deterministic sentinel pattern */
    for (size_t i = 0; i < VC_FLASH_APP_BASE; i++) {
        s->flash[i] = (uint8_t)((i * 37u + 0x5Au) & 0xFFu);
    }
    memcpy(s->boot_snapshot, s->flash, VC_FLASH_APP_BASE);
}

static void assert_bootloader_intact(const sim_samba *s, const char *where) {
    if (memcmp(s->flash, s->boot_snapshot, VC_FLASH_APP_BASE) != 0) {
        fprintf(stderr, "FATAL: Bootloader pages 0-31 modified during %s!\n", where);
        abort();
    }
    if (s->unlock_cmds_seen != 0) {
        fprintf(stderr, "FATAL: Unlock command issued during %s!\n", where);
        abort();
    }
}

static void sim_push_tx(sim_samba *s, const uint8_t *data, size_t len) {
    if (s->tx_head == s->tx_tail) { s->tx_head = s->tx_tail = 0; }
    CHECK(s->tx_tail + len <= sizeof s->tx_buf);
    memcpy(s->tx_buf + s->tx_tail, data, len);
    s->tx_tail += len;
}

static void sim_push_u32(sim_samba *s, uint32_t v) {
    uint8_t b[4] = { (uint8_t)(v & 0xFFu), (uint8_t)((v >> 8) & 0xFFu),
                     (uint8_t)((v >> 16) & 0xFFu), (uint8_t)((v >> 24) & 0xFFu) };
    sim_push_tx(s, b, 4);
}

static void sim_exec_cmd(sim_samba *s, const char *cmd) {
    if (s->link_dead) return;
    if (strcmp(cmd, "N") == 0) {
        const uint8_t ok[2] = { '\n', '\r' };
        sim_push_tx(s, ok, 2);
        return;
    }
    if (strcmp(cmd, "V") == 0) {
        const char *v = "v1.1 Oct 16 2012 10:15:28\n\r";
        sim_push_tx(s, (const uint8_t *)v, strlen(v));
        return;
    }
    if (cmd[0] == 'w') {
        unsigned addr = 0, len = 0;
        if (sscanf(cmd + 1, "%X,%X", &addr, &len) == 2 && len == 4) {
            uint32_t val = 0;
            if (addr == VC_FLASH_CHIPID_CIDR) val = s->cidr;
            else if (addr == VC_FLASH_CHIPID_EXID) val = s->exid;
            else if (addr == VC_FLASH_FSR) val = VC_FLASH_FSR_FRDY | ((uint32_t)s->lock_bits << 16);
            else if (addr + 4 <= VC_FLASH_TOTAL_SIZE) {
                val = (uint32_t)s->flash[addr]
                    | ((uint32_t)s->flash[addr + 1] << 8)
                    | ((uint32_t)s->flash[addr + 2] << 16)
                    | ((uint32_t)s->flash[addr + 3] << 24);
            }
            sim_push_u32(s, val);
        }
        return;
    }
    if (cmd[0] == 'R') {
        unsigned addr = 0, len = 0;
        if (sscanf(cmd + 1, "%X,%X", &addr, &len) == 2 && addr + len <= VC_FLASH_TOTAL_SIZE && len <= 4096) {
            s->r_cmd_count++;
            uint8_t tmp[4096];
            memcpy(tmp, s->flash + addr, len);
            if (s->flip_bit_on_read_n > 0 && s->r_cmd_count == s->flip_bit_on_read_n) {
                tmp[0] ^= 0x80u;
            }
            if (s->inject_cidr_on_read_n > 0 && s->r_cmd_count == s->inject_cidr_on_read_n && len >= 4) {
                /* Simulate another flasher app (e.g. 15CE Flasher) polling CHIPID_CIDR on the same port */
                memmove(tmp + 4, tmp, len - 4);
                tmp[0] = (uint8_t)(s->cidr & 0xFFu);
                tmp[1] = (uint8_t)((s->cidr >> 8) & 0xFFu);
                tmp[2] = (uint8_t)((s->cidr >> 16) & 0xFFu);
                tmp[3] = (uint8_t)((s->cidr >> 24) & 0xFFu);
            }
            size_t send_len = len;
            if (s->short_read_once && len > 100) {
                s->short_read_once = 0;
                send_len = len - 100;
            }
            sim_push_tx(s, tmp, send_len);
        }
        return;
    }
    if (cmd[0] == 'W') {
        unsigned addr = 0, val = 0;
        if (sscanf(cmd + 1, "%X,%X", &addr, &val) == 2) {
            s->write_cmds_seen++;
            if (addr == VC_FLASH_FCMD) {
                uint32_t key  = (val >> 24) & 0xFFu;
                uint32_t c    = val & 0x3Fu;
                uint32_t page = (val >> 8) & 0xFFFFu;
                if (c == 4 || c == 5) s->unlock_cmds_seen++;
                if (key == 0xA5u && page < 256) {
                    if (c == VC_FLASH_CMD_CPB) {
                        memset(s->page_buf, 0xFF, VC_FLASH_PAGE_SIZE);
                    } else if (c == VC_FLASH_CMD_EP) {
                        memset(s->flash + page * VC_FLASH_PAGE_SIZE, 0xFF, VC_FLASH_PAGE_SIZE);
                    } else if (c == VC_FLASH_CMD_WP) {
                        if (s->fail_on_write_page >= 0 && (int)page == s->fail_on_write_page) {
                            s->link_dead = 1;
                            return;
                        }
                        memcpy(s->flash + page * VC_FLASH_PAGE_SIZE, s->page_buf, VC_FLASH_PAGE_SIZE);
                    }
                }
            } else if (addr + 4 <= VC_FLASH_TOTAL_SIZE && (addr & 3u) == 0) {
                uint32_t off = addr % VC_FLASH_PAGE_SIZE;
                s->page_buf[off + 0] = (uint8_t)(val & 0xFFu);
                s->page_buf[off + 1] = (uint8_t)((val >> 8) & 0xFFu);
                s->page_buf[off + 2] = (uint8_t)((val >> 16) & 0xFFu);
                s->page_buf[off + 3] = (uint8_t)((val >> 24) & 0xFFu);
            }
        }
        return;
    }
}

static int sim_port_read(void *ctx, uint8_t *buf, size_t len, uint32_t timeout_ms) {
    sim_samba *s = (sim_samba *)ctx;
    if (s->link_dead) { s->fake_now_ms += timeout_ms; return 0; }
    size_t avail = s->tx_tail - s->tx_head;
    if (avail == 0) { s->fake_now_ms += timeout_ms; return 0; }
    size_t n = avail < len ? avail : len;
    memcpy(buf, s->tx_buf + s->tx_head, n);
    s->tx_head += n;
    if (s->tx_head == s->tx_tail) s->tx_head = s->tx_tail = 0;
    return (int)n;
}

static int sim_port_write(void *ctx, const uint8_t *buf, size_t len, uint32_t timeout_ms) {
    sim_samba *s = (sim_samba *)ctx;
    (void)timeout_ms;
    for (size_t i = 0; i < len; i++) {
        char c = (char)buf[i];
        if (c == '#') {
            s->cmd_buf[s->cmd_len] = '\0';
            sim_exec_cmd(s, s->cmd_buf);
            s->cmd_len = 0;
        } else if (s->cmd_len + 1 < sizeof s->cmd_buf) {
            s->cmd_buf[s->cmd_len++] = c;
        }
    }
    return (int)len;
}

static void sim_port_flush(void *ctx) {
    sim_samba *s = (sim_samba *)ctx;
    s->tx_head = s->tx_tail = 0;
}

static void sim_port_sleep(void *ctx, uint32_t ms) {
    sim_samba *s = (sim_samba *)ctx;
    s->fake_now_ms += ms;
}

static uint64_t sim_port_now(void *ctx) {
    sim_samba *s = (sim_samba *)ctx;
    return s->fake_now_ms;
}

static vc_flash_port sim_make_port(sim_samba *s) {
    vc_flash_port p;
    p.ctx         = s;
    p.read        = sim_port_read;
    p.write       = sim_port_write;
    p.flush_input = sim_port_flush;
    p.sleep_ms    = sim_port_sleep;
    p.now_ms      = sim_port_now;
    return p;
}

/* ================================================================ Synthetic firmware builder */
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_nut_header(uint8_t *img, size_t off, uint16_t model_word) {
    img[off + 0] = 0x00; img[off + 1] = 0x00;
    img[off + 2] = 0x4E; img[off + 3] = 0x00;
    img[off + 4] = 0x70; img[off + 5] = 0x02;
    img[off + 6] = 0x38; img[off + 7] = 0x02;
    img[off + 8] = 0xEE; img[off + 9] = 0x02;
    img[off + 10] = (uint8_t)(model_word & 0xFFu);
    img[off + 11] = (uint8_t)((model_word >> 8) & 0xFFu);
}

static void fix_ce_checksum(uint8_t img[VC_FLASH_IMAGE_SIZE]) {
    uint32_t sum = 0;
    for (size_t i = 0; i < VC_FLASH_IMAGE_SIZE; i++) {
        if (i == VC_FLASH_CE_OFF) continue;
        sum += img[i];
    }
    uint8_t cs = (uint8_t)(sum & 0xFFu);
    if (cs == 0xFFu) { img[0x100] ^= 1u; sum = (sum + 1u); cs = (uint8_t)(sum & 0xFFu); }
    img[VC_FLASH_CE_OFF] = cs;
}

static void make_valid_image(uint8_t img[VC_FLASH_IMAGE_SIZE], unsigned modes_mask, uint8_t seed) {
    for (size_t i = 0; i < VC_FLASH_IMAGE_SIZE; i++) {
        img[i] = (uint8_t)((i * 13u + seed) & 0xFFu);
    }
    wr32(img + 0,  0x20007FFCu); /* Initial SP in SRAM */
    wr32(img + 4,  0x00004101u); /* Reset Thumb vector */
    wr32(img + 8,  0x00004111u); /* NMI Thumb vector */
    wr32(img + 12, 0x00004121u); /* HardFault Thumb vector */
    size_t off = 0x200;
    if (modes_mask & VC_FLASH_MODES_12C) { put_nut_header(img, off, 0x14Fu); off += 0x40; }
    if (modes_mask & VC_FLASH_MODES_15C) { put_nut_header(img, off, 0x10Fu); off += 0x40; }
    if (modes_mask & VC_FLASH_MODES_16C) { put_nut_header(img, off, 0x0FFu); off += 0x40; }
    fix_ce_checksum(img);
}

/* ================================================================ Backup capture helper */
typedef struct backup_cap {
    int     called;
    int     write_cmds_at_backup;
    sim_samba *sim;
    uint8_t data[VC_FLASH_IMAGE_SIZE];
} backup_cap;

static int test_backup_cb(void *user, const uint8_t *buf, size_t len,
                          const char *checksum_hex, char *err, size_t err_cap) {
    backup_cap *bc = (backup_cap *)user;
    (void)checksum_hex; (void)err; (void)err_cap;
    CHECK(len == VC_FLASH_IMAGE_SIZE);
    bc->called++;
    bc->write_cmds_at_backup = bc->sim->write_cmds_seen;
    memcpy(bc->data, buf, len);
    return 0;
}

/* ================================================================ Tests */
static void test_safety_guards(void) {
    printf("  [1/7] Bootloader protection & safety guards...\n");
    for (uint32_t p = 0; p < 32; p++) CHECK(vc_flash_page_guard(p) == 0);
    for (uint32_t p = 32; p <= 255; p++) CHECK(vc_flash_page_guard(p) == 1);
    CHECK(vc_flash_page_guard(256) == 0);
    CHECK(vc_flash_page_guard(0xFFFFu) == 0);

    CHECK(vc_flash_addr_guard(0x0000u, 4) == 0);
    CHECK(vc_flash_addr_guard(0x3FFCu, 4) == 0);
    CHECK(vc_flash_addr_guard(0x3FFEu, 4) == 0);
    CHECK(vc_flash_addr_guard(0x4000u, VC_FLASH_IMAGE_SIZE) == 1);
    CHECK(vc_flash_addr_guard(0x4000u, VC_FLASH_IMAGE_SIZE + 1) == 0);
    CHECK(vc_flash_addr_guard(0x20000u, 4) == 0);
    CHECK(vc_flash_addr_guard(0xFFFFFFFCu, 8) == 0); /* overflow guard */

    /* Write word whitelist */
    sim_samba sim; sim_init(&sim);
    vc_flash_port port = sim_make_port(&sim);
    vc_flash_dev dev;
    char err[256];
    CHECK(vc_flash_connect(&port, &dev, err, sizeof err) == VC_FLASH_OK);

    /* Adversarial bootloader & unlock attempts must ALL fail with VC_FLASH_ERR_SAFETY */
    CHECK(vc_flash_write_word(&dev, 0x0000u, 0xDEADBEEFu, err, sizeof err) == VC_FLASH_ERR_SAFETY);
    CHECK(vc_flash_write_word(&dev, 0x3FFCu, 0xDEADBEEFu, err, sizeof err) == VC_FLASH_ERR_SAFETY);
    CHECK(vc_flash_write_word(&dev, 0x4001u, 0xDEADBEEFu, err, sizeof err) == VC_FLASH_ERR_SAFETY); /* unaligned */
    CHECK(vc_flash_write_word(&dev, VC_FLASH_FCR, 0x00000000u, err, sizeof err) == VC_FLASH_ERR_SAFETY);
    CHECK(vc_flash_write_word(&dev, VC_FLASH_FCMD, VC_FLASH_FCMD_KEY | (0u << 8) | VC_FLASH_CMD_EP, err, sizeof err) == VC_FLASH_ERR_SAFETY);
    CHECK(vc_flash_write_word(&dev, VC_FLASH_FCMD, VC_FLASH_FCMD_KEY | (31u << 8) | VC_FLASH_CMD_WP, err, sizeof err) == VC_FLASH_ERR_SAFETY);
    CHECK(vc_flash_write_word(&dev, VC_FLASH_FCMD, VC_FLASH_FCMD_KEY | (32u << 8) | 4u /* LP */, err, sizeof err) == VC_FLASH_ERR_SAFETY);
    CHECK(vc_flash_write_word(&dev, VC_FLASH_FCMD, VC_FLASH_FCMD_KEY | (32u << 8) | 5u /* UP */, err, sizeof err) == VC_FLASH_ERR_SAFETY);
    CHECK(vc_flash_write_word(&dev, VC_FLASH_FCMD, (0x5Au << 24) | (32u << 8) | VC_FLASH_CMD_WP, err, sizeof err) == VC_FLASH_ERR_SAFETY);
    CHECK(sim.write_cmds_seen == 0);

    /* Adversarial read of bootloader must fail */
    uint8_t tmp[512];
    CHECK(vc_flash_read_range(&dev, 0x0000u, tmp, 512, 1, NULL, NULL, NULL, err, sizeof err) == VC_FLASH_ERR_SAFETY);
    assert_bootloader_intact(&sim, "test_safety_guards");
}

static void test_chip_id_refusal(void) {
    printf("  [2/7] Chip ID verification & non-ATSAM4LC2C refusal...\n");
    sim_samba sim; sim_init(&sim);
    sim.cidr = 0xAB0A09E0u; /* ATSAM4LC4C (256 KB) - must be refused! */
    vc_flash_port port = sim_make_port(&sim);
    vc_flash_dev dev;
    char err[256];
    int rc = vc_flash_connect(&port, &dev, err, sizeof err);
    CHECK(rc == VC_FLASH_ERR_CHIP);
    CHECK(dev.chip_ok == 0);
    assert_bootloader_intact(&sim, "test_chip_id_refusal");
}

static void test_image_validation_policy(void) {
    printf("  [3/7] Image validation, model mismatch block, checksum override policy...\n");
    uint8_t img15[VC_FLASH_IMAGE_SIZE];
    uint8_t imgMulti[VC_FLASH_IMAGE_SIZE];
    uint8_t img10b[VC_FLASH_IMAGE_SIZE];
    make_valid_image(img15, VC_FLASH_MODES_15C, 0x11);
    make_valid_image(imgMulti, VC_FLASH_MODES_12C | VC_FLASH_MODES_15C | VC_FLASH_MODES_16C, 0x22);
    make_valid_image(img10b, 0u, 0x33); /* No Voyager Nut ROM headers -> non-Voyager (e.g. 10bII+) */

    vc_flash_image_info info;
    CHECK(vc_flash_validate_image(img15, sizeof img15, VC_FLASH_MODEL_15C, &info) == VC_FLASH_OK);
    CHECK(info.checksum_ok == 1);
    CHECK(info.primary_model == VC_FLASH_MODEL_15C);

    /* Model mismatch MUST block */
    CHECK(vc_flash_validate_image(img15, sizeof img15, VC_FLASH_MODEL_12C, &info) == VC_FLASH_ERR_MODEL_MISMATCH);
    CHECK(vc_flash_validate_image(img15, sizeof img15, VC_FLASH_MODEL_16C, &info) == VC_FLASH_ERR_MODEL_MISMATCH);

    /* Multi-mode Voyager CE image matches 12C, 15C, and 16C */
    CHECK(vc_flash_validate_image(imgMulti, sizeof imgMulti, VC_FLASH_MODEL_12C, &info) == VC_FLASH_OK);
    CHECK(vc_flash_validate_image(imgMulti, sizeof imgMulti, VC_FLASH_MODEL_15C, &info) == VC_FLASH_OK);
    CHECK(vc_flash_validate_image(imgMulti, sizeof imgMulti, VC_FLASH_MODEL_16C, &info) == VC_FLASH_OK);

    /* With VC_FLASH_MODEL_ANY (Write wizard default), any valid 112 KB ATSAM4LC2C image is accepted */
    CHECK(vc_flash_validate_image(img10b, sizeof img10b, VC_FLASH_MODEL_12C, &info) == VC_FLASH_ERR_MODEL_MISMATCH);
    CHECK(vc_flash_validate_image(img10b, sizeof img10b, VC_FLASH_MODEL_ANY, &info) == VC_FLASH_OK);
    CHECK(vc_flash_validate_image(img15, sizeof img15, VC_FLASH_MODEL_ANY, &info) == VC_FLASH_OK);

    /* 128 KB full-flash file refused */
    uint8_t full128[VC_FLASH_TOTAL_SIZE];
    memset(full128, 0, sizeof full128);
    CHECK(vc_flash_validate_image(full128, sizeof full128, VC_FLASH_MODEL_15C, &info) == VC_FLASH_ERR_IMAGE);

    /* ELF & Intel HEX refused */
    uint8_t elf[VC_FLASH_IMAGE_SIZE]; memcpy(elf, img15, sizeof elf);
    elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    CHECK(vc_flash_validate_image(elf, sizeof elf, VC_FLASH_MODEL_15C, &info) == VC_FLASH_ERR_IMAGE);

    /* Bad CE checksum -> warning */
    uint8_t badcs[VC_FLASH_IMAGE_SIZE]; memcpy(badcs, img15, sizeof badcs);
    badcs[VC_FLASH_CE_OFF] ^= 0x01u;
    CHECK(vc_flash_validate_image(badcs, sizeof badcs, VC_FLASH_MODEL_15C, &info) == VC_FLASH_ERR_CHECKSUM_WARN);
    CHECK(info.has_checksum_warning == 1);

    /* Missing CE checksum (0xFF) -> warning */
    badcs[VC_FLASH_CE_OFF] = 0xFFu;
    CHECK(vc_flash_validate_image(badcs, sizeof badcs, VC_FLASH_MODEL_15C, &info) == VC_FLASH_ERR_CHECKSUM_WARN);
    CHECK(info.checksum_missing == 1);
}

static void test_double_read_and_retry(void) {
    printf("  [4/7] Double-read verify + short-read recovery + bit-flip detection...\n");
    sim_samba sim; sim_init(&sim);
    uint8_t orig[VC_FLASH_IMAGE_SIZE];
    make_valid_image(orig, VC_FLASH_MODES_16C, 0x44);
    memcpy(sim.flash + VC_FLASH_APP_BASE, orig, VC_FLASH_IMAGE_SIZE);

    vc_flash_port port = sim_make_port(&sim);
    vc_flash_dev dev;
    char err[256];
    CHECK(vc_flash_connect(&port, &dev, err, sizeof err) == VC_FLASH_OK);

    /* Healthy read with one simulated short-read stall -> must recover and match */
    sim.short_read_once = 1;
    uint8_t got[VC_FLASH_IMAGE_SIZE];
    CHECK(vc_flash_read_verified(&dev, got, NULL, NULL, NULL, err, sizeof err) == VC_FLASH_OK);
    CHECK(dev.retries > 0);
    CHECK(memcmp(got, orig, VC_FLASH_IMAGE_SIZE) == 0);

    /* Simulated bit-flip on pass 2 -> must catch mismatch */
    sim.r_cmd_count = 0;
    sim.flip_bit_on_read_n = 35; /* somewhere in pass 2 */
    int rc = vc_flash_read_verified(&dev, got, NULL, NULL, NULL, err, sizeof err);
    CHECK(rc == VC_FLASH_ERR_VERIFY);
    assert_bootloader_intact(&sim, "test_double_read_and_retry");
}

static void test_locked_region_refusal(void) {
    printf("  [5/7] Locked firmware region refusal (never unlocks)...\n");
    sim_samba sim; sim_init(&sim);
    sim.lock_bits = 0x0007u; /* regions 0,1 (bootloader) + region 2 (firmware) locked! */
    uint8_t orig[VC_FLASH_IMAGE_SIZE], next[VC_FLASH_IMAGE_SIZE], bkp[VC_FLASH_IMAGE_SIZE];
    make_valid_image(orig, VC_FLASH_MODES_12C, 0x55);
    make_valid_image(next, VC_FLASH_MODES_12C, 0x66);
    memcpy(sim.flash + VC_FLASH_APP_BASE, orig, VC_FLASH_IMAGE_SIZE);

    vc_flash_port port = sim_make_port(&sim);
    vc_flash_dev dev;
    char err[256];
    CHECK(vc_flash_connect(&port, &dev, err, sizeof err) == VC_FLASH_OK);

    backup_cap bc = { 0, 0, &sim, {0} };
    vc_flash_write_report rep;
    int rc = vc_flash_write_firmware(&dev, next, sizeof next, VC_FLASH_MODEL_12C, 0,
                                     bkp, test_backup_cb, NULL, NULL, &bc, &rep, err, sizeof err);
    CHECK(rc == VC_FLASH_ERR_LOCKED);
    CHECK(bc.called == 1);
    CHECK(sim.write_cmds_seen == 0);
    CHECK(memcmp(sim.flash + VC_FLASH_APP_BASE, orig, VC_FLASH_IMAGE_SIZE) == 0);
    assert_bootloader_intact(&sim, "test_locked_region_refusal");
}

static void test_full_write_and_checksum_override(void) {
    printf("  [6/7] Full write (mandatory backup + 224 pages + verify) & checksum override...\n");
    sim_samba sim; sim_init(&sim);
    uint8_t orig[VC_FLASH_IMAGE_SIZE], next[VC_FLASH_IMAGE_SIZE], bkp[VC_FLASH_IMAGE_SIZE];
    make_valid_image(orig, VC_FLASH_MODES_15C, 0x77);
    make_valid_image(next, VC_FLASH_MODES_15C, 0x88);
    memcpy(sim.flash + VC_FLASH_APP_BASE, orig, VC_FLASH_IMAGE_SIZE);

    vc_flash_port port = sim_make_port(&sim);
    vc_flash_dev dev;
    char err[256];
    CHECK(vc_flash_connect(&port, &dev, err, sizeof err) == VC_FLASH_OK);

    /* Model mismatch blocked even with allow_checksum_warning = 1 */
    vc_flash_write_report rep;
    int rc = vc_flash_write_firmware(&dev, next, sizeof next, VC_FLASH_MODEL_12C, 1,
                                     bkp, NULL, NULL, NULL, NULL, &rep, err, sizeof err);
    CHECK(rc == VC_FLASH_ERR_MODEL_MISMATCH);
    CHECK(sim.write_cmds_seen == 0);

    /* Bad checksum blocked by default */
    uint8_t badcs[VC_FLASH_IMAGE_SIZE]; memcpy(badcs, next, sizeof badcs);
    badcs[VC_FLASH_CE_OFF] ^= 0x01u;
    rc = vc_flash_write_firmware(&dev, badcs, sizeof badcs, VC_FLASH_MODEL_15C, 0,
                                 bkp, NULL, NULL, NULL, NULL, &rep, err, sizeof err);
    CHECK(rc == VC_FLASH_ERR_CHECKSUM_WARN);
    CHECK(sim.write_cmds_seen == 0);

    /* Good write: mandatory backup runs before any write command */
    backup_cap bc = { 0, 0, &sim, {0} };
    rc = vc_flash_write_firmware(&dev, next, sizeof next, VC_FLASH_MODEL_15C, 0,
                                 bkp, test_backup_cb, NULL, NULL, &bc, &rep, err, sizeof err);
    CHECK(rc == VC_FLASH_OK);
    CHECK(bc.called == 1);
    CHECK(bc.write_cmds_at_backup == 0);
    CHECK(memcmp(bc.data, orig, VC_FLASH_IMAGE_SIZE) == 0);
    CHECK(rep.backup_taken == 1);
    CHECK(rep.pages_written == VC_FLASH_APP_PAGE_COUNT);
    CHECK(memcmp(sim.flash + VC_FLASH_APP_BASE, next, VC_FLASH_IMAGE_SIZE) == 0);
    assert_bootloader_intact(&sim, "test_full_write_and_checksum_override(1)");

    /* Bad checksum succeeds ONLY with explicit Advanced override */
    rc = vc_flash_write_firmware(&dev, badcs, sizeof badcs, VC_FLASH_MODEL_15C, 1,
                                 bkp, NULL, NULL, NULL, NULL, &rep, err, sizeof err);
    CHECK(rc == VC_FLASH_OK);
    CHECK(memcmp(sim.flash + VC_FLASH_APP_BASE, badcs, VC_FLASH_IMAGE_SIZE) == 0);
    assert_bootloader_intact(&sim, "test_full_write_and_checksum_override(2)");
}

static void test_mid_write_failure_and_backup_recovery(void) {
    printf("  [7/7] Mid-write link drop + backup recovery...\n");
    sim_samba sim; sim_init(&sim);
    uint8_t orig[VC_FLASH_IMAGE_SIZE], next[VC_FLASH_IMAGE_SIZE], bkp[VC_FLASH_IMAGE_SIZE];
    make_valid_image(orig, VC_FLASH_MODES_16C, 0x99);
    make_valid_image(next, VC_FLASH_MODES_16C, 0xAA);
    memcpy(sim.flash + VC_FLASH_APP_BASE, orig, VC_FLASH_IMAGE_SIZE);

    sim.fail_on_write_page = 100; /* drop link mid-write at flash page 100 */
    vc_flash_port port = sim_make_port(&sim);
    vc_flash_dev dev;
    char err[256];
    CHECK(vc_flash_connect(&port, &dev, err, sizeof err) == VC_FLASH_OK);

    backup_cap bc = { 0, 0, &sim, {0} };
    vc_flash_write_report rep;
    int rc = vc_flash_write_firmware(&dev, next, sizeof next, VC_FLASH_MODEL_16C, 0,
                                     bkp, test_backup_cb, NULL, NULL, &bc, &rep, err, sizeof err);
    CHECK(rc == VC_FLASH_ERR_WRITE);
    CHECK(rep.backup_taken == 1);
    CHECK(rep.pages_written == (100u - VC_FLASH_FIRST_APP_PAGE));
    CHECK(rep.failed_page == 100u);
    CHECK(rep.device_alive == 0);
    CHECK(memcmp(bkp, orig, VC_FLASH_IMAGE_SIZE) == 0);
    assert_bootloader_intact(&sim, "test_mid_write_failure");

    /* User presses RESET, re-enters programming mode, and clicks "Write the backup again" */
    sim.link_dead = 0;
    sim.fail_on_write_page = -1;
    CHECK(vc_flash_connect(&port, &dev, err, sizeof err) == VC_FLASH_OK);
    uint8_t bkp2[VC_FLASH_IMAGE_SIZE];
    rc = vc_flash_write_firmware(&dev, bkp, sizeof bkp, VC_FLASH_MODEL_16C, 0,
                                 bkp2, NULL, NULL, NULL, NULL, &rep, err, sizeof err);
    CHECK(rc == VC_FLASH_OK);
    CHECK(memcmp(sim.flash + VC_FLASH_APP_BASE, orig, VC_FLASH_IMAGE_SIZE) == 0);
    assert_bootloader_intact(&sim, "test_backup_recovery");
}

static void test_port_contention_caught_before_write(void) {
    printf("  [8/8] Foreign app port contention (injected CIDR bytes) caught on Read & pre-Write...\n");
    sim_samba sim; sim_init(&sim);
    uint8_t orig[VC_FLASH_IMAGE_SIZE], next[VC_FLASH_IMAGE_SIZE], got[VC_FLASH_IMAGE_SIZE], bkp[VC_FLASH_IMAGE_SIZE];
    make_valid_image(orig, VC_FLASH_MODES_15C, 0xBB);
    make_valid_image(next, VC_FLASH_MODES_15C, 0xCC);
    memcpy(sim.flash + VC_FLASH_APP_BASE, orig, VC_FLASH_IMAGE_SIZE);

    vc_flash_port port = sim_make_port(&sim);
    vc_flash_dev dev;
    char err[384];
    CHECK(vc_flash_connect(&port, &dev, err, sizeof err) == VC_FLASH_OK);

    /* Inject foreign CIDR bytes on chunk 11 of pass 1 (offset 0xB000, matching real-hardware contention) */
    sim.r_cmd_count = 0;
    sim.inject_cidr_on_read_n = 12;
    int rc = vc_flash_read_verified(&dev, got, NULL, NULL, NULL, err, sizeof err);
    CHECK(rc == VC_FLASH_ERR_VERIFY);
    CHECK(strstr(err, "0x0B000") != NULL);

    /* Same contention during Write must abort during mandatory backup with ZERO flash writes */
    sim.r_cmd_count = 0;
    sim.inject_cidr_on_read_n = 12;
    vc_flash_write_report rep;
    rc = vc_flash_write_firmware(&dev, next, sizeof next, VC_FLASH_MODEL_15C, 0,
                                 bkp, NULL, NULL, NULL, NULL, &rep, err, sizeof err);
    CHECK(rc == VC_FLASH_ERR_VERIFY);
    CHECK(sim.write_cmds_seen == 0);
    CHECK(memcmp(sim.flash + VC_FLASH_APP_BASE, orig, VC_FLASH_IMAGE_SIZE) == 0);
    assert_bootloader_intact(&sim, "test_port_contention_caught_before_write");
}

int main(void) {
    printf("=== VoyagerCalc SAM-BA Flasher Core Tests (Simulated ATSAM4LC2C) ===\n");
    test_safety_guards();
    test_chip_id_refusal();
    test_image_validation_policy();
    test_double_read_and_retry();
    test_locked_region_refusal();
    test_full_write_and_checksum_override();
    test_mid_write_failure_and_backup_recovery();
    test_port_contention_caught_before_write();
    printf("ALL 8 SIMULATED ATSAM4LC2C SAM-BA TESTS PASSED (bootloader 0x0000-0x3FFF untouched).\n");
    return 0;
}
