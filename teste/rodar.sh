#!/usr/bin/env bash
# Leva o venc-teste ao PS5, roda pelo Payload Manager e traz log, klog e vídeo para teste/saida/.
# Uso: bash rodar.sh [codec largura altura quadros fps100]   (sem argumentos: o config.txt do console fica como está)
set -euo pipefail
P=${PS5_IP:?defina PS5_IP com o IP do PS5}
AQUI="$(cd "$(dirname "$0")" && pwd)"
SAIDA="$AQUI/saida/$(date +%H%M%S)"
mkdir -p "$SAIDA"
FTP="ftp://$P:2121"

scp -q build-ps5:ps5-encoder/teste/venc-teste.elf "$SAIDA/venc-teste.elf"
curl -s --ftp-create-dirs -T "$SAIDA/venc-teste.elf" "$FTP/data/pldmgr/payloads/local/venc-teste/venc-teste.elf"
if [[ $# -ge 3 ]]; then
    echo "$*" > "$SAIDA/config.txt"
    curl -s --ftp-create-dirs -T "$SAIDA/config.txt" "$FTP/data/ps5-encoder/config.txt"
fi
# log do console limpo a cada rodada
curl -s -Q "DELE /data/ps5-encoder/log.txt" "$FTP/" -o /dev/null 2>/dev/null || true

nc "$P" 3232 > "$SAIDA/klog.txt" 2>/dev/null &
KLOG=$!
sleep 1
curl -s -m 10 -X POST -H "X-PLDMGR-Request: 1" -H "Origin: http://$P:8084" \
    "http://$P:8084/loadpayload:/data/pldmgr/payloads/local/venc-teste/venc-teste.elf"
echo
for _ in $(seq 1 40); do
    sleep 1
    if grep -q "==== fim" "$SAIDA/klog.txt" 2>/dev/null; then break; fi
done
sleep 1
kill "$KLOG" 2>/dev/null || true

curl -s "$FTP/data/ps5-encoder/log.txt" -o "$SAIDA/log.txt" || true
curl -s "$FTP/data/ps5-encoder/stdout.txt" -o "$SAIDA/stdout.txt" || true
for f in $(curl -s "$FTP/data/ps5-encoder/" | awk '{print $NF}' | grep -E '\.h26[45]$' || true); do
    curl -s "$FTP/data/ps5-encoder/$f" -o "$SAIDA/$f"
done
grep -a -E "venc-teste|SceVenc|uvd|panic" "$SAIDA/klog.txt" > "$SAIDA/klog-filtrado.txt" || true
echo "== $SAIDA"
ls -la "$SAIDA"
