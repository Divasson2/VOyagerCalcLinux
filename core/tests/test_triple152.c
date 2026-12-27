/* test_triple152.c - HP-15C CE triple 15.2 firmware (CCCC, and CBCB when present).
 * Catalogue rows are always checked. Runtime checks need the user's firmware file:
 *   test_triple152 [CCCC.bin] [CBCB.bin]
 * or VC_FIRMWARE_DIR containing a *CCCC*.bin / *CBCB*.bin. Skips runtime checks otherwise.
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 José González Divassón */
#include "voyager_core.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static vc_calc *c;
static const char *text(void) {
    static char t[64]; vc_display d; vc_get_display_cells(c, &d); vc_display_text(&d, t, sizeof t); return t;
}
static void tap(int k) { vc_press_key(c, k); vc_run_ms(c, 120); vc_release_key(c, k); vc_run_ms(c, 600); }
static int K(const char *n) { int k = vc_key_code(15, n); return k; }
static void typ(const char *s) {
    char b[128]; snprintf(b, sizeof b, "%s", s);
    for (char *t = strtok(b, " "); t; t = strtok(NULL, " ")) tap(K(t));
}
static int blank(void) { return strspn(text(), " ") == strlen(text()); }
static void off(void) { for (int i = 0; i < 4 && !blank(); i++) { tap(30); vc_run_ms(c, 500); } }
static void on(void) { for (int i = 0; i < 3 && blank(); i++) { tap(30); vc_run_ms(c, 1200); } }
static void pick(int key) {
    off();
    vc_press_key(c, 32); vc_press_key(c, 25); vc_run_ms(c, 100); vc_press_key(c, 30); vc_run_ms(c, 300);
    vc_release_key(c, 30); vc_run_ms(c, 200); vc_release_key(c, 25); vc_release_key(c, 32); vc_run_ms(c, 800);
    tap(16); tap(key); vc_run_ms(c, 2000);
    if (strstr(text(), "Pr")) tap(24);
    on();
}
static uint8_t *read_all(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    static uint8_t buf[0x40000]; *n = fread(buf, 1, sizeof buf, f); fclose(f);
    uint8_t *b = malloc(*n ? *n : 1); if (b) memcpy(b, buf, *n); return b;
}
static uint8_t *find_fw(const char *dir, const char *needle, size_t *n) {
    DIR *dp = opendir(dir); struct dirent *e; uint8_t *r = NULL;
    while (dp && (e = readdir(dp)) && !r) {
        if (!strstr(e->d_name, needle) || !strstr(e->d_name, ".bin")) continue;
        char p[2048]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        r = read_all(p, n);
    }
    if (dp) closedir(dp);
    return r;
}

static void catalogue(void) {
    const vc_firmware_profile *cc = NULL, *cb = NULL, *c9 = NULL;
    int i;
    printf("== triple 15.2 catalogue\n");
    for (i = 0; i < vc_firmware_profile_count(); i++) {
        const vc_firmware_profile *r = vc_firmware_profile_at(i);
        if (r->checksum == 0xCC) cc = r;
        if (r->checksum == 0xCB) cb = r;
        if (r->checksum == 0xC9) c9 = r;
    }
    CHECK(cc && cb && c9, "rows present");
    if (!cc || !cb || !c9) return;
    CHECK(cc->modes == (VC_FW_151 | VC_FW_152 | VC_FW_153), "CCCC modes %u", cc->modes);
    CHECK(cb->modes == (VC_FW_151 | VC_FW_152 | VC_FW_153), "CBCB modes %u", cb->modes);
    CHECK(c9->modes == (VC_FW_150 | VC_FW_152 | VC_FW_16C), "C9C9 modes unchanged %u", c9->modes);
    CHECK(cc->key150 == 1 && cc->key152 == 3 && cc->key160 == 5, "CCCC keys");
    CHECK(cc->per_mode_slots && cc->switch_menu == 4, "CCCC slots/menu");
    CHECK(strstr(cc->display_name, "15.2") && strstr(cc->notes, "15.1") && strstr(cc->notes, "15.3"), "CCCC labels");
    CHECK(c9->key150 == 1 && c9->key152 == 3 && c9->key160 == 5, "C9C9 keys unchanged");
}

static void run_image(const char *label, uint8_t *d, size_t n, int expect_ce) {
    int v[4], k, i;
    vc_pool15 pool;
    printf("== %s\n", label);
    if (c) vc_destroy(c);
    c = vc_create();
    CHECK(vc_load_firmware(c, d, n) == VC_OK, "load: %s", vc_last_error(c));
    CHECK(vc_firmware_checksum(c) == expect_ce, "CE %02X", vc_firmware_checksum(c));
    const vc_firmware_profile *p = vc_firmware_known_profile(c);
    CHECK(p && p->checksum == expect_ce, "profile %s", p ? p->display_name : "(none)");
    CHECK(p && strstr(p->display_name, "triple 15.2"), "name %s", p ? p->display_name : "");
    CHECK(strstr(vc_firmware_info(c), "unknown") == NULL, "info %s", vc_firmware_info(c));
    k = vc_firmware_images(c, v, 4);
    CHECK(k == 3 && v[0] == 151 && v[1] == 152 && v[2] == 153, "images %d: %d %d %d", k, v[0], v[1], v[2]);
    CHECK(vc_firmware_mem16(c) == VC_MEM16_NONE, "no 16C layout %d", vc_firmware_mem16(c));

    vc_set_clock_ipc(c, VC_IPC_REAL);
    vc_start(c, VC_ENGINE_WHOLE, 1);
    vc_press_key(c, 30); vc_run_ms(c, 150); vc_release_key(c, 30); vc_run_ms(c, 80);
    CHECK(strstr(text(), "15.1") != NULL, "wakeup name |%s|", text());
    vc_run_ms(c, 1500);
    if (strstr(text(), "Pr")) tap(24);
    CHECK(vc_model(c) == 15 && vc_model_variant(c) == 151, "boot variant %d", vc_model_variant(c));
    CHECK(vc_inspect_pool15(c, &pool) == VC_OK && pool.variant == 152, "15.1 pool is 15.2 (%d)", pool.variant);

    /* picker labels */
    off();
    vc_press_key(c, 32); vc_press_key(c, 25); vc_run_ms(c, 100); vc_press_key(c, 30); vc_run_ms(c, 300);
    vc_release_key(c, 30); vc_run_ms(c, 200); vc_release_key(c, 25); vc_release_key(c, 32); vc_run_ms(c, 800);
    tap(16);
    CHECK(strstr(text(), "15.1") && strstr(text(), "15.2") && strstr(text(), "15.3"), "picker |%s|", text());
    CHECK(strstr(text(), "16") == NULL, "picker still shows 16: |%s|", text());
    tap(30); on();

    const int keys[3] = {1, 3, 5}, vars[3] = {151, 152, 153};
    const char *store[3] = {"1 1", "2 2", "3 3"}, *want[3] = {"11", "22", "33"};
    for (i = 0; i < 3; i++) {
        pick(keys[i]);
        CHECK(vc_model_variant(c) == vars[i], "switch key %d landed on %d", keys[i], vc_model_variant(c));
        typ("CLx"); typ(store[i]); typ("STO 1");
    }
    for (i = 2; i >= 0; i--) {
        pick(keys[i]);
        CHECK(vc_model_variant(c) == vars[i], "switch back key %d landed on %d", keys[i], vc_model_variant(c));
        typ("CLx"); typ("RCL 1");
        CHECK(strstr(text(), want[i]) != NULL, "image %d lost memory |%s| want %s", vars[i], text(), want[i]);
        CHECK(vc_inspect_pool15(c, &pool) == VC_OK && pool.variant == 152, "pool variant %d", pool.variant);
    }

    /* Chip reset in the emulator starts the firmware again; the active image is 15.1. */
    vc_start(c, VC_ENGINE_WHOLE, 1);
    tap(30); vc_run_ms(c, 1500); if (strstr(text(), "Pr")) tap(24);
    CHECK(vc_model_variant(c) == 151, "reset variant %d", vc_model_variant(c));
}

int main(int argc, char **argv) {
    catalogue();
    int ran = 0;
    if (argc > 1) {
        for (int i = 1; i < argc; i++) {
            size_t n = 0; uint8_t *d = read_all(argv[i], &n);
            CHECK(d != NULL, "open %s", argv[i]);
            if (!d) continue;
            int ce = strstr(argv[i], "CBCB") ? 0xCB : 0xCC;
            run_image(argv[i], d, n, ce); ran++; free(d);
        }
    } else if (getenv("VC_FIRMWARE_DIR")) {
        size_t n = 0; uint8_t *d = find_fw(getenv("VC_FIRMWARE_DIR"), "CCCC", &n);
        if (d) { run_image("CCCC", d, n, 0xCC); ran++; free(d); }
        d = find_fw(getenv("VC_FIRMWARE_DIR"), "CBCB", &n);
        if (d) { run_image("CBCB", d, n, 0xCB); ran++; free(d); }
    }
    if (!ran) printf("test_triple152: no CCCC/CBCB firmware given; catalogue checks only\n");
    if (c) vc_destroy(c);
    printf("test_triple152: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
