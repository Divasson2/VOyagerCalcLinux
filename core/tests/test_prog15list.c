/* test_prog15list.c - HP-15C program listing past 896 bytes (15.2 long memory).
 *
 * The listing reader used to reject a program-end pointer whose register was below
 * 0x80. Registers 0x80..0xFF hold 896 bytes, so a 15.2 program longer than that
 * showed as 0 lines even though the pool decoder still reported the byte count.
 * This test inspects crafted 15.2 images through vc_inspect / vc_inspect_program
 * with a stubbed dump, so it does not need firmware.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 José González Divassón */
#include "voyager_core.h"
#include "internal.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t mem[VC_MEMORY_SIZE];
static int variant = 152;

const uint8_t *vci_dump(const vc_calc *c) { (void)c; return mem; }
int vc_model(const vc_calc *c) { (void)c; return VC_MODEL_15C; }
int vc_model_variant(const vc_calc *c) { (void)c; return variant; }
uint32_t vc_get_annunciators(vc_calc *c) { (void)c; return 0; }
int vc_engine(const vc_calc *c) { (void)c; return VC_ENGINE_WHOLE; }
uint32_t vci_busy_ticks(const vc_calc *c) { (void)c; return 0; }
int vci_key_held(const vc_calc *c) { (void)c; return 0; }
int vc_mem16_layout(const vc_calc *c) { (void)c; return 0; }

static uint32_t off15(int addr) { return 0x70u + 8u * (uint32_t)addr; }

static int load_fixture(const char *path) {
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f) { printf("  SKIP (no %s)\n", path); return 0; }
    n = fread(mem, 1, sizeof mem, f);
    fclose(f);
    CHECK(n == sizeof mem, "%s size %zu", path, n);
    return n == sizeof mem;
}

static void put_ptr(int addr, int reg, int pos) {
    uint32_t off = off15(addr);
    memset(mem + off, 0, 8);
    mem[off] = (uint8_t)reg;
    mem[off + 1] = (uint8_t)(pos & 0xF);
}

static void put_byte(int i, uint8_t b) {
    int r = i / 7;
    uint32_t off = 0x7E8u - 8u * (uint32_t)r + (uint32_t)(i % 7);
    mem[off] = b;
}

/* nbytes one-byte digit-1 steps, program-end and current pointers at the last byte. */
static void set_ones(int nbytes) {
    int i, end = nbytes - 1;
    int reg = 0xFF - end / 7, pos = end % 7 + 1;
    for (i = 0; i < nbytes; i++) put_byte(i, 0xF1);
    put_ptr(0x16, reg, pos);
    put_ptr(0x17, reg, pos);
}

static void check_listing(const char *name, int nbytes) {
    vc_calc *c = (vc_calc *)(void *)mem;
    vc_inspect_info in;
    vc_pool15 pool;
    static vc_prog_line lines[1400];
    int n, i, end = nbytes - 1;
    int want_reg = 0xFF - end / 7;
    set_ones(nbytes);
    memset(&in, 0, sizeof in);
    CHECK(vc_inspect(c, &in) == VC_OK, "%s inspect", name);
    CHECK(vc_inspect_pool15(c, &pool) == VC_OK, "%s pool", name);
    n = vc_inspect_program(c, 1, lines, 1400);
    CHECK(pool.prog_bytes == nbytes, "%s pool bytes %d want %d", name, pool.prog_bytes, nbytes);
    CHECK(pool.prog_low == want_reg, "%s prog_low 0x%02X want 0x%02X", name, pool.prog_low, want_reg);
    CHECK(in.lines == nbytes, "%s inspect.lines %d want %d", name, in.lines, nbytes);
    CHECK(n == nbytes, "%s program lines %d want %d", name, n, nbytes);
    CHECK(in.line == nbytes, "%s current line %d want %d", name, in.line, nbytes);
    if (n > 0) {
        CHECK(!strcmp(lines[0].keys, "1") && !strcmp(lines[n - 1].keys, "1"), "%s first/last keys '%s' '%s'", name, lines[0].keys, lines[n - 1].keys);
        CHECK(lines[0].line == 1 && lines[n - 1].line == nbytes, "%s line numbers %d..%d", name, lines[0].line, lines[n - 1].line);
    }
    for (i = 0; i < n; i++) CHECK(lines[i].len == 1 && lines[i].code[0] == 0xF1, "%s step %d", name, i + 1);
    printf("  %s: %d bytes, ptr reg 0x%02X, lines %d\n", name, nbytes, want_reg, in.lines);
}

int main(void) {
    const char *fix152 = getenv("VC_FIXTURE_152");
    const char *fix150 = getenv("VC_FIXTURE_150");
    vc_calc *c = (vc_calc *)(void *)mem;
    vc_inspect_info in;
    vc_pool15 pool;

    if (!fix152 || !*fix152) {
        FILE *f = fopen("../tests/fixtures/pool15/v152_40_dims_ABCDE.bin", "rb");
        fix152 = f ? "../tests/fixtures/pool15/v152_40_dims_ABCDE.bin" : "tests/fixtures/pool15/v152_40_dims_ABCDE.bin";
        if (f) fclose(f);
    }
    if (!fix150 || !*fix150) {
        FILE *f = fopen("../tests/fixtures/pool15/v150_50_prog_ops.bin", "rb");
        fix150 = f ? "../tests/fixtures/pool15/v150_50_prog_ops.bin" : "tests/fixtures/pool15/v150_50_prog_ops.bin";
        if (f) fclose(f);
    }

    printf("== 15.2 listings around and above 896 bytes\n");
    variant = 152;
    if (!load_fixture(fix152)) { printf("%d checks, %d failures\n", checks, fails); return fails ? 1 : 0; }
    check_listing("ones-896", 896);     /* last byte in Nut 0x80: already worked */
    check_listing("ones-897", 897);     /* first byte in Nut 0x7F: used to show 0 lines */
    check_listing("ones-976", 976);
    check_listing("mix-1031", 1031);    /* 976-line mix49 listing is 1031 bytes */
    check_listing("max-1344", 1344);    /* whole 15.2 pool, 192 registers */

    printf("== 15.0 fixture listing is unchanged\n");
    variant = 150;
    if (load_fixture(fix150)) {
        static vc_prog_line lines15[64];
        int n15;
        CHECK(vc_inspect(c, &in) == VC_OK, "15.0 inspect");
        CHECK(vc_inspect_pool15(c, &pool) == VC_OK, "15.0 pool");
        n15 = vc_inspect_program(c, 1, lines15, 64);
        CHECK(in.lines > 0 && n15 == in.lines, "15.0 lines inspect %d program %d", in.lines, n15);
        CHECK(pool.prog_low >= 0xA0, "15.0 program stays in the 15.0 pool (low 0x%02X)", pool.prog_low);
        CHECK(pool.prog_bytes <= 672, "15.0 program bytes %d", pool.prog_bytes);
        printf("  15.0 fixture: %d lines, %d bytes, prog_low 0x%02X\n", in.lines, pool.prog_bytes, pool.prog_low);
    }

    printf("%d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
