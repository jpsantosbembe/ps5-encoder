"""ler.py modulo.sprx va_hex n [u32|u64]: lê n valores no endereço virtual (VA do ELF, sem o deslocamento do Ghidra)."""
import struct, sys
b = open(sys.argv[1], "rb").read()
phoff = struct.unpack_from("<Q", b, 0x20)[0]; phentsize, phnum = struct.unpack_from("<HH", b, 0x36)
segs = []
for i in range(phnum):
    t, fl, off, va, pa, fsz, msz, al = struct.unpack_from("<IIQQQQQQ", b, phoff + i * phentsize)
    if fsz and t == 1: segs.append((va, off, fsz))
va, n = int(sys.argv[2], 16), int(sys.argv[3]); fmt = sys.argv[4] if len(sys.argv) > 4 else "u32"
for sva, off, fsz in segs:
    if sva <= va < sva + fsz:
        o = off + va - sva; w = 4 if fmt == "u32" else 8
        print([hex(x) for x in struct.unpack_from("<" + ("I" if w == 4 else "Q") * n, b, o)]); break
