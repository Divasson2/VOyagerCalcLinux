/* test_latest_fw.c - 0.7.9: every released multi-mode firmware (C9C9, ECEC, F2F2, F3F3, F4F4) and EAEA, from the
 * user's own files given on the command line (never in the repository; skips without arguments):
 *   - recognised (catalogue row or built from the image), no "unknown firmware", 206-slot layout, mode set;
 *   - boots, runs a calculation, saves memory, reloads it into a fresh calculator, saves again: identical;
 *   - the memory image passes the layout pre-check against its own firmware (no warning);
 *   - every mode switch by the calculator's service menu lands on the right model and keeps each mode's memory;
 *   - F4F4: the CLx+ON backspace toggle (12C mode) works and survives OFF/ON and mode switches.
 * Also runs each image with one padding byte changed (a build the catalogue has never seen): the image itself must
 * still be recognised with the same results.
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 José González Divassón */
#include "voyager_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static vc_calc *c;
static const char *text(void) { static char t[64]; vc_display d; vc_get_display_cells(c, &d); vc_display_text(&d, t, sizeof t); return t; }
static void tap(int k) { vc_press_key(c, k); vc_run_ms(c, 120); vc_release_key(c, k); vc_run_ms(c, 600); }
static int K(const char *n) { int k = vc_key_code(vc_model(c), n); if (k < 0) k = vc_key_code(12, n); return k; }
static void typ(const char *s) { char b[256]; snprintf(b, sizeof b, "%s", s); for (char *t = strtok(b, " "); t; t = strtok(NULL, " ")) tap(K(t)); }
static int blank(void) { return strspn(text(), " ") == strlen(text()); }
static void off(void) { if (!blank()) { tap(30); vc_run_ms(c, 800); } }
static void on(void) { if (blank()) { tap(30); vc_run_ms(c, 800); } }
static void service(void) {
    off(); tap(30); vc_run_ms(c, 500); if (!blank()) { tap(30); vc_run_ms(c, 500); }
    vc_press_key(c, 32); vc_press_key(c, 25); vc_run_ms(c, 100); vc_press_key(c, 30); vc_run_ms(c, 300);
    vc_release_key(c, 30); vc_run_ms(c, 200); vc_release_key(c, 25); vc_release_key(c, 32); vc_run_ms(c, 800);
}
static int pick(int key) { service(); tap(16); tap(key); vc_run_ms(c, 2000); tap(24); return vc_model_variant(c); }
static void chord_clx(void) {
    off(); vc_press_key(c, K("CLx")); vc_run_ms(c, 100); vc_press_key(c, 30); vc_run_ms(c, 300);
    vc_release_key(c, 30); vc_run_ms(c, 300); vc_release_key(c, K("CLx")); vc_run_ms(c, 1800);
}
static const char *clx_test(void) { static char r[64]; tap(K("ENTER")); typ("1 2 3 CLx"); snprintf(r, sizeof r, "%s", text()); typ("ENTER"); return r; }
static int starts(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

static void bring_up(const uint8_t *d, size_t n) {
    if (c) vc_destroy(c);
    c = vc_create();
    if (vc_load_firmware(c, d, n) != VC_OK) { printf("  load failed: %s\n", vc_last_error(c)); exit(2); }
    vc_set_clock_ipc(c, VC_IPC_REAL);
    vc_start(c, VC_ENGINE_WHOLE, 1); tap(30); vc_run_ms(c, 1500); tap(24);
}

static void run_one(const char *path, int patched) {
    static uint8_t d[0x40000]; size_t n;
    FILE *f = fopen(path, "rb"); if (!f) { printf("  cannot open %s\n", path); fails++; return; }
    n = fread(d, 1, sizeof d, f); fclose(f);
    const char *base = strrchr(path, '/'); base = base ? base + 1 : path;
    if (patched) d[0x1BFEE] ^= 0x55;                       /* an unseen build: a different checksum byte */
    bring_up(d, n);
    int ce = vc_firmware_checksum(c);
    const vc_firmware_profile *p = vc_firmware_known_profile(c);
    int v[4], k = vc_firmware_images(c, v, 4); unsigned modes = 0;
    for (int i = 0; i < k; i++) modes |= v[i] == 120 ? VC_FW_12C : v[i] == 150 ? VC_FW_150 : v[i] == 152 ? VC_FW_152 : v[i] == 160 ? VC_FW_16C : 0;
    printf("== %s%s: CE %02X%02X, %s\n", base, patched ? " (checksum patched)" : "", ce, ce, p ? p->display_name : "NOT RECOGNISED");
    CHECK(p != NULL, "no profile");
    if (!p) return;
    CHECK(p->checksum == ce && p->modes == modes, "profile modes/checksum");
    CHECK(p->mem16_layout == VC_MEM16_LAYOUT206 && vc_firmware_mem16(c) == VC_MEM16_LAYOUT206, "layout %d", vc_firmware_mem16(c));
    CHECK(strstr(vc_firmware_info(c), "unknown") == NULL, "info %s", vc_firmware_info(c));
    CHECK(p->per_mode_slots, "per-mode slots");
    CHECK(vc_capabilities(c) & VC_CAP_MEMORY, "memory capability");

    /* 1. run, save, reload, save */
    const int multi = k > 1 && modes != (VC_FW_152 | VC_FW_16C);
    typ("1 2 3 ENTER 4 5 +");
    CHECK(strstr(text(), "168") != NULL, "123+45 shows |%s|", text());
    typ("STO 1");
    uint8_t m1[VC_MEMORY_SIZE], m2[VC_MEMORY_SIZE];
    CHECK(vc_save_memory(c, m1) == VC_OK, "save: %s", vc_last_error(c));
    vc_memcheck chk; memset(&chk, 0, sizeof chk);
    CHECK(vc_memory_precheck(c, m1, &chk) == VC_OK && chk.verdict == 0, "precheck verdict %d: %s", chk.verdict, chk.message);
    const int boot_variant = vc_model_variant(c);
    bring_up(d, n);
    CHECK(vc_load_memory(c, m1) == VC_OK, "reload: %s", vc_last_error(c));
    CHECK(vc_save_memory(c, m2) == VC_OK && memcmp(m1, m2, sizeof m1) == 0, "memory not identical after reload");
    tap(30); on();
    typ("RCL 1");
    CHECK(strstr(text(), "168") != NULL, "RCL 1 after reload shows |%s|", text());

    /* 2. every mode, with its own memory */
    if (k > 1) {
        const int keyfor[4] = { p->key120, p->key150, p->key152, p->key160 }, vars[4] = { 120, 150, 152, 160 };
        const char *digits[4] = { "11", "22", "33", "44" }, *keys[4] = { "1 1", "2 2", "3 3", "4 4" };
        int order[4], cnt = 0;
        for (int j = 0; j < 4; j++) if (keyfor[j] >= 0) order[cnt++] = j;
        CHECK(cnt == k, "selector keys %d vs images %d", cnt, k);
        for (int i = 0; i < cnt; i++) {
            int j = order[i];
            if (vc_model_variant(c) != vars[j]) CHECK(pick(keyfor[j]) == vars[j], "switch to %d landed on %d", vars[j], vc_model_variant(c));
            on(); typ("CLx"); typ(keys[j]); typ("STO 1");
        }
        for (int i = cnt - 1; i >= 0; i--) {
            int j = order[i];
            if (vc_model_variant(c) != vars[j]) CHECK(pick(keyfor[j]) == vars[j], "switch back to %d landed on %d", vars[j], vc_model_variant(c));
            on(); typ("CLx"); typ("RCL 1");
            CHECK(strstr(text(), digits[j]) != NULL, "mode %d lost its memory: |%s| (want %s)", vars[j], text(), digits[j]);
        }
        /* 16C layout and pre-check in the 16C mode */
        for (int i = 0; i < cnt; i++) if (vars[order[i]] == 160) {
            if (vc_model_variant(c) != 160) pick(keyfor[3]);
            CHECK(vc_mem16_layout(c) == VC_MEM16_LAYOUT206, "16C layout %d", vc_mem16_layout(c));
            vc_save_memory(c, m1); memset(&chk, 0, sizeof chk);
            CHECK(vc_memory_precheck(c, m1, &chk) == VC_OK && chk.verdict == 0, "16C precheck %d: %s", chk.verdict, chk.message);
        }
    }
    (void)multi; (void)boot_variant;

    /* 3. F4F4: the CLx+ON toggle in 12C mode */
    if ((ce & 255) == 0xF4 && (modes & VC_FW_12C)) {
        if (vc_model_variant(c) != 120) pick(p->key120);
        on(); typ("CLx");
        CHECK(starts(clx_test(), "12"), "F4F4 default is backspace: |%s|", text());
        chord_clx();
        CHECK(vc_debug_read32(c, 0x20002C00) >> 16 == 0xA55A, "setting word %08x", vc_debug_read32(c, 0x20002C00));
        on(); typ("CLx");
        CHECK(starts(clx_test(), "0.00"), "CLx after toggle should clear X: |%s|", text());
        tap(30); vc_run_ms(c, 1000); tap(30); vc_run_ms(c, 800);
        CHECK(starts(clx_test(), "0.00"), "toggle lost over OFF/ON");
        pick(p->key152); pick(p->key120); on(); typ("CLx");
        CHECK(starts(clx_test(), "0.00"), "toggle lost over mode switches");
        chord_clx();
        on(); typ("CLx");
        CHECK(starts(clx_test(), "12"), "second toggle returns to backspace: |%s|", text());
    }
    printf("   %d checks so far, %d failures\n", checks, fails);
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("test_latest_fw: no firmware files given; skipped\n"); return 0; }
    for (int i = 1; i < argc; i++) { run_one(argv[i], 0); run_one(argv[i], 1); }
    printf("test_latest_fw: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
