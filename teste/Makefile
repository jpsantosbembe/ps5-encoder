PS5_PAYLOAD_SDK ?= $(HOME)/wwhd-ps5/PS5_WindWakerHD/.deps/native/ps5-payload-sdk
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

ELF := venc-teste.elf sonda-fd.elf sonda-cota.elf sonda-porta.elf sonda-net.elf
CFLAGS := -Wall -Werror -O2 -g

all: $(ELF)

venc-teste.elf: venc-teste.c
	$(CC) $(CFLAGS) -o $@ $^

sonda-fd.elf: sonda-fd.c
	$(CC) $(CFLAGS) -o $@ $^

clean:
	rm -f $(ELF)

sonda-cota.elf: sonda-cota.c
	$(CC) $(CFLAGS) -o $@ $^

sonda-porta.elf: sonda-porta.c
	$(CC) $(CFLAGS) -o $@ $^

sonda-net.elf: sonda-net.c
	$(CC) $(CFLAGS) -o $@ $^ -lSceNet
