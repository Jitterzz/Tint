# Tint: a PS5 payload that changes the color of the controller light.
#
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make
#   make send PS5_HOST=192.168.1.20

ifndef PS5_PAYLOAD_SDK
$(error PS5_PAYLOAD_SDK is not set, see README.md)
endif
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

PS5_HOST ?= ps5
PS5_PORT ?= 9021

B    := build
ELF  := tint.elf
SRCS := main.c http.c config.c inject.c trace.c target.c note.c util.c
OBJS := $(SRCS:%.c=$(B)/%.o)

CFLAGS += -std=gnu11 -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
          -DWORKER_BIN='"$(B)/worker.bin"' \
          -DPAGE_HTML='"web/index.html"' \
          -DICON_PNG='"assets/icon0.png"' \
          -DFONT_WOFF2='"web/rubik.woff2"'
# No system libraries are linked. Linking libSceUserService stopped Tint from
# starting on some setups, so the signed-in user list comes from the home
# screen's own copy instead.
LDLIBS +=

# The worker is copied into other processes, so it is built on its own: no
# libraries, no relocations, no floating point registers.
WORKER_CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fpie \
                 -fvisibility=hidden -mgeneral-regs-only -fno-jump-tables \
                 -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables

all: $(ELF)

$(ELF): $(OBJS)
	$(CC) -Wl,--gc-sections -o $@ $^ $(LDLIBS)
	$(STRIP) $@

$(B)/%.o: src/%.c $(wildcard src/*.h) | $(B)
	$(CC) $(CFLAGS) -c -o $@ $<

$(B)/inject.o: $(B)/worker.bin
$(B)/http.o: web/index.html web/rubik.woff2 assets/icon0.png

$(B)/worker.bin: $(B)/worker.elf
	$(OBJCOPY) -O binary $< $@

$(B)/worker.elf: $(B)/entry.o $(B)/worker.o worker/worker.ld
	$(PS5_PAYLOAD_SDK)/bin/ld.lld -nostdlib -static --no-undefined \
	  -T worker/worker.ld -o $@ $(B)/entry.o $(B)/worker.o

$(B)/entry.o: worker/entry.S | $(B)
	$(CC) -c -o $@ $<

$(B)/worker.o: worker/worker.c src/shared.h | $(B)
	$(CC) $(WORKER_CFLAGS) -c -o $@ $<

$(B):
	mkdir -p $@

send: $(ELF)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

clean:
	rm -rf $(B) $(ELF)

.PHONY: all send clean
