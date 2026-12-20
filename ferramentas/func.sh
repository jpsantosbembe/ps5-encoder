#!/bin/bash
# func.sh arquivo.c nome_ou_endereço... : imprime as funções descompiladas pedidas
f=$1; shift
for n in "$@"; do awk -v n="$n" '/^\/\/ ==== /{p = ($3 == n || $5 == n)} p' "$f"; done
