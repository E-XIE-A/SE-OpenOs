# make            the emulator for this computer (build/emu)
# make site       WebAssembly and the web page (build/site), and the single file (build/se-openos.html)
CC = clang
EMU = $(wildcard emu/*.c)
HEADERS = $(wildcard emu/*.h)
WARN = -std=gnu11 -Wall -Wextra -Werror
B = build

native: $(B)/emu
$(B)/emu: $(EMU) $(HEADERS) native/main.c
	@mkdir -p $(B)
	$(CC) $(WARN) -O2 -fno-pie -no-pie $(EMU) native/main.c -o $@
# The same with checks for memory errors and undefined behaviour, for the tests with hostile guests.
$(B)/emu-checked: $(EMU) $(HEADERS) native/main.c
	@mkdir -p $(B)
	$(CC) $(WARN) -O1 -g -fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=all $(EMU) native/main.c -o $@
WASM = --target=wasm32-unknown-unknown -DEMU_WASM -O3 -nostdlib -ffreestanding -mbulk-memory -msign-ext -fvisibility=hidden \
  -Wl,--no-entry -Wl,--stack-first -Wl,-z,stack-size=65536 -Wl,--strip-all
$(B)/emu.wasm: $(EMU) $(HEADERS) wasm/host.c wasm/inflate.c
	@mkdir -p $(B)
	$(CC) $(WARN) $(WASM) $(EMU) wasm/host.c wasm/inflate.c -o $@
site: $(B)/emu.wasm
	python3 build_site.py
clean:
	rm -rf $(B)
.PHONY: native site clean
