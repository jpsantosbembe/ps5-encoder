"""Imports e exports de um módulo do PS5 (ELF decifrado): endereço -> nome, pelas tabelas do DYNAMIC
(JMPREL, SYMTAB, STRTAB, HASH). O PS5 não traz tabela de seções, então o readelf não mostra as relocações.

    imports.py modulo.sprx nids.tsv > mapa.tsv

Saída, uma linha por símbolo: tipo (import|export) <TAB> va_hex <TAB> símbolo NID#lib#mod <TAB> nome (vazio se desconhecido).
Para import, va = a entrada da GOT que a relocação preenche.
"""
import struct
import sys


def main(caminho, nids_tsv):
    b = open(caminho, "rb").read()
    nomes = dict(l.rstrip("\n").split("\t") for l in open(nids_tsv))
    phoff = struct.unpack_from("<Q", b, 0x20)[0]
    phentsize, phnum = struct.unpack_from("<HH", b, 0x36)
    segs, dyn = [], None
    for i in range(phnum):
        t, fl, off, va, pa, fsz, msz, al = struct.unpack_from("<IIQQQQQQ", b, phoff + i * phentsize)
        if fsz:
            segs.append((va, off, fsz))
        if t == 2:
            dyn = (off, fsz)

    def arq(va):
        # o segmento de dados do dynlib tem VA própria; o primeiro que contém vence
        for sva, off, fsz in segs:
            if sva <= va < sva + fsz:
                return off + (va - sva)
        raise ValueError(hex(va))

    tags = {}
    for i in range(dyn[1] // 16):
        t, v = struct.unpack_from("<qQ", b, dyn[0] + i * 16)
        tags.setdefault(t, v)
    strtab, symtab = arq(tags[5]), arq(tags[6])
    nsym = struct.unpack_from("<II", b, arq(tags[4]))[1]  # DT_HASH: nbucket, nchain (= nº de símbolos)

    def sym(i):
        nm, info, oth, shn, val, sz = struct.unpack_from("<IBBHQQ", b, symtab + i * 24)
        s = b[strtab + nm: b.index(b"\0", strtab + nm)].decode()
        return s, val, shn

    def nome(s):
        return nomes.get(s.split("#")[0], "")

    if 0x17 in tags:
        jmprel = arq(tags[0x17])
        for i in range(tags[2] // 24):
            off, info, add = struct.unpack_from("<QQq", b, jmprel + i * 24)
            s = sym(info >> 32)[0]
            print(f"import\t{off:x}\t{s}\t{nome(s)}")
    for i in range(1, nsym):
        s, val, shn = sym(i)
        if shn != 0 and val:
            print(f"export\t{val:x}\t{s}\t{nome(s)}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
