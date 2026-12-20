#!/usr/bin/env bash
# Desmonta um trecho de um módulo PS5 descriptografado (texto em offset de arquivo 0x4000 = VA 0).
# Uso (na VM): desmontar.sh modulo.elf va_hex bytes
set -euo pipefail
arq="$1"; va=$((16#${2#0x})); n="$3"
off=$((va + 0x4000))
python3 - "$arq" "$off" "$n" "$va" <<'EOF' > /tmp/desmontar.hex
import sys
arq, off, n, va = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])
b = open(arq, 'rb').read()[off:off + n]
print(' '.join('0x%02x' % x for x in b))
EOF
llvm-mc-18 --disassemble -triple=x86_64 --output-asm-variant=1 < /tmp/desmontar.hex 2>/dev/null | awk -v base="$va" 'NR>0{print}'
