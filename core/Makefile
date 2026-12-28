# Native Voyager core - builds with clang (or any C11 compiler) on Linux and macOS.
CC      ?= clang
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude -D_POSIX_C_SOURCE=200809L
SRC     = src/cpu.c src/machine.c src/sha256.c src/inspect.c src/flash_samba.c
OBJ     = $(SRC:src/%.c=build/%.o)

all: build/libvoyagercore.a build/vcore build/test_lcd build/test_multi build/test_inspect build/test_pool15 build/test_mem16 build/test_layout206 build/test_pool206_fw build/test_matrix15 build/test_firmware build/test_latest_fw build/test_flash_samba build/test_triple152 build/test_prog15list

build/%.o: src/%.c src/cpu.h src/sha256.h src/internal.h src/optables.h src/firmware_catalog.def include/voyager_core.h include/vc_flash.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
build/libvoyagercore.a: $(OBJ)
	ar rcs $@ $^
build/test_multi: tests/test_multi.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build/test_inspect: tests/test_inspect.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -lm -o $@
build/test_mem16: tests/test_mem16.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build/test_layout206: tests/test_layout206.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build/test_pool206_fw: tests/test_pool206_fw.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build/test_pool15: tests/test_pool15.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -lm -o $@
build/test_matrix15: tests/test_matrix15.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -lm -o $@
build/test_latest_fw: tests/test_latest_fw.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build/test_triple152: tests/test_triple152.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build/test_firmware: tests/test_firmware.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build/test_lcd: tests/test_lcd.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build/vcore: tools/vcore.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build:
	mkdir -p build
clean:
	rm -rf build
.PHONY: all clean

build/test_flash_samba: tests/test_flash_samba.c build/libvoyagercore.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libvoyagercore.a -o $@
build/test_prog15list: tests/test_prog15list.c src/inspect.c src/internal.h src/optables.h include/voyager_core.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_prog15list.c src/inspect.c -lm -o $@
