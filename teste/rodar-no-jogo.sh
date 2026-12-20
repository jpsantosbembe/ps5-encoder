#!/usr/bin/env bash
# Roda o venc-teste DENTRO do processo do jogo aberto (padrão PPSA99306), pelo injetor (elfldr_exec).
# Uso: bash rodar-no-jogo.sh [codec largura altura quadros fps100 forcar]
set -euo pipefail
P=${PS5_IP:?defina PS5_IP com o IP do PS5}
AQUI="$(cd "$(dirname "$0")" && pwd)"
SAIDA="$AQUI/saida/jogo-$(date +%H%M%S)"
mkdir -p "$SAIDA"
FTP="ftp://$P:2121"

scp -q build-ps5:ps5-encoder/teste/venc-teste.elf "$SAIDA/venc-teste.elf"
scp -q build-ps5:ps5-encoder/injetor/injetor.elf "$SAIDA/injetor.elf"
curl -s --ftp-create-dirs -T "$SAIDA/venc-teste.elf" "$FTP/data/ps5-encoder/venc-teste.elf"
curl -s --ftp-create-dirs -T "$SAIDA/injetor.elf" "$FTP/data/pldmgr/payloads/local/injetor/injetor.elf"
echo "${*:-1 1280 720 60 5994 0}" > "$SAIDA/config.txt"
curl -s -T "$SAIDA/config.txt" "$FTP/data/ps5-encoder/config.txt"
PID_JOGO=$(python3 -I -c "
import socket,re
s=socket.create_connection((\"$P\",9111),timeout=5); s.sendall(b\"procs\\n\"); r=s.recv(300).decode()
m=re.search(r\"pids=(\\d+)\", r); print(m.group(1) if m else \"\")")
[ -n "$PID_JOGO" ] || { echo "jogo não está aberto"; exit 1; }
echo "pid do jogo: $PID_JOGO"
echo "$PID_JOGO /data/ps5-encoder/venc-teste.elf" > "$SAIDA/injetor.txt"
curl -s -T "$SAIDA/injetor.txt" "$FTP/data/ps5-encoder/injetor.txt"
curl -s -Q "DELE /data/ps5-encoder/log.txt" "$FTP/" -o /dev/null 2>/dev/null || true
curl -s -Q "DELE /data/ps5-encoder/stdout.txt" "$FTP/" -o /dev/null 2>/dev/null || true

nc "$P" 3232 > "$SAIDA/klog.txt" 2>/dev/null &
KLOG=$!
sleep 1
curl -s -m 10 -X POST -H "X-PLDMGR-Request: 1" -H "Origin: http://$P:8084" \
    "http://$P:8084/loadpayload:/data/pldmgr/payloads/local/injetor/injetor.elf"
echo
for _ in $(seq 1 60); do
    sleep 1
    if grep -q -a "==== fim\|\[injetor\].*falhou\|não encontrado" "$SAIDA/klog.txt" 2>/dev/null; then break; fi
done
sleep 2
kill "$KLOG" 2>/dev/null || true

curl -s "$FTP/data/ps5-encoder/log.txt" -o "$SAIDA/log.txt" || true
curl -s "$FTP/data/ps5-encoder/stdout.txt" -o "$SAIDA/stdout.txt" || true
for f in $(curl -s "$FTP/data/ps5-encoder/" | awk '{print $NF}' | grep -E '\.h26[45]$' || true); do
    curl -s "$FTP/data/ps5-encoder/$f" -o "$SAIDA/$f"
done
grep -a -E "injetor|venc-teste|SceVenc|Wind Waker HD\].*(fatal|crash)|signal|mDBG" "$SAIDA/klog.txt" > "$SAIDA/klog-filtrado.txt" || true
python3 -I -c "
import socket
s=socket.create_connection(('$P',9111),timeout=5); s.sendall(b'procs\n'); print('jogo:', s.recv(300).decode().strip())" || true
echo "== $SAIDA"
