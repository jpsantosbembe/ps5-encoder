PS5_PAYLOAD_SDK ?= $(HOME)/wwhd-ps5/PS5_WindWakerHD/.deps/native/ps5-payload-sdk
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

# elfldr.c, pt.c e onion/*.h vêm do ps5-payload-dev/elfldr (GPL-3.0), copiados de ~/zhithemes na VM
ELF := injetor.elf
CFLAGS := -Wall -O2 -g -I.

all: $(ELF)

$(ELF): main.c elfldr.c pt.c
	$(CC) $(CFLAGS) -o $@ $^

clean:
	rm -f $(ELF)
