#!/usr/bin/env python3
"""Cliente de teste da segunda tela (PROTOCOLO.md), para o Mac: conecta no PS5, mostra o vídeo no ffplay
(ou só grava), mede quadros por segundo e taxa, e pode mandar toques de teste.

  ver-segunda-tela.py [IP --porta PORTA | --jogo TEXTO] [--segundos N] [--gravar arquivo.h264] [--sem-janela]
                         [--toque X,Y@S ...]   (toque em X,Y de 0 a 1, aos S segundos; solta 150 ms depois)
                         [--h265]              (diz no OLA que decodifica H.265; o PS5 manda se o menu pedir)

Sem IP, descobre o PS5 por anúncio UDP na porta 9300 (prazo de 10 s). Com --jogo, só aceita anúncio cujo nome do
jogo contenha o texto (use --jogo "PS5 falso" para testar com ps5-falso.py sem cair num PS5 de verdade da rede).
Com IP, --porta é obrigatório e deve indicar a porta TCP anunciada pelo PS5.
"""
import argparse
import socket
import struct
import subprocess
import sys
import time

OLA, BEMVINDO, VIDEO, TOQUE, ESTADO, PING, PONG, TCHAU = range(1, 9)
MOTIVOS = {1: 'o jogo desligou', 2: 'o sistema negou o encoder', 3: 'o sistema pegou o encoder de volta',
           4: 'outro aparelho já está conectado', 5: 'versão', 6: 'aparelho saiu'}


def ler(s, n):
    b = bytearray()
    while len(b) < n:
        k = s.recv(n - len(b))
        if not k:
            raise ConnectionError('o PS5 fechou a conexão')
        b += k
    return bytes(b)


def enviar(s, tipo, flags, dados=b''):
    s.sendall(struct.pack('<BBHI', tipo, flags, 0, len(dados)) + dados)


def descobrir(filtro=None):
    print('procurando anúncio do PS5 na UDP 9300 (até 10 s)...', flush=True)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        udp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        if hasattr(socket, 'SO_REUSEPORT'):
            udp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
        udp.bind(('', 9300))
        prazo = time.monotonic() + 10
        ignorados = set()
        while True:
            restante = prazo - time.monotonic()
            if restante <= 0:
                raise TimeoutError('nenhum anúncio válido do PS5 em 10 s')
            udp.settimeout(restante)
            try:
                pacote, origem = udp.recvfrom(65535)
            except socket.timeout:
                raise TimeoutError('nenhum anúncio válido do PS5 em 10 s') from None
            if len(pacote) != 80:
                continue
            assinatura, versao, porta, largura, altura, flags, _, nome = struct.unpack('<4sHHHHHH64s', pacote)
            if assinatura != b'STLA' or versao != 1:
                continue
            jogo = nome.split(b'\0', 1)[0].decode('utf-8', errors='replace')
            estado = 'ocupado' if flags & 1 else 'livre'
            if filtro and filtro.lower() not in jogo.lower():
                if (origem[0], porta) not in ignorados:
                    ignorados.add((origem[0], porta))
                    print(f'ignorado (não bate com --jogo): "{jogo}", {origem[0]}:{porta}, {estado}')
                continue
            print(f'encontrado: "{jogo}", {origem[0]}:{porta}, {largura}x{altura}, {estado}')
            if flags & 1:
                print('o PS5 está ocupado; tentando conectar mesmo assim')
            return origem[0], porta


def main():
    a = argparse.ArgumentParser()
    a.add_argument('ip', nargs='?')
    a.add_argument('--porta', type=int)
    a.add_argument('--jogo', help='só conecta em anúncio cujo nome do jogo contenha este texto')
    a.add_argument('--segundos', type=float, default=0)
    a.add_argument('--gravar')
    a.add_argument('--sem-janela', action='store_true')
    a.add_argument('--toque', action='append', default=[])
    a.add_argument('--h265', action='store_true', help='diz no OLA que decodifica H.265 (campo codecs = 3)')
    a.add_argument('--pede-chave', action='store_true',
                   help='marca o bit 8 do OLA: com --h265, o PS5 usa o modo de baixa latência, como o app. Pelo '
                        'TCP nada se perde e o primeiro quadro é chave, então esta ferramenta nunca manda PEDIR_CHAVE')
    o = a.parse_args()
    if o.ip is not None and o.porta is None:
        a.error('--porta é obrigatório quando o IP é informado')
    if o.pede_chave and not o.h265:
        print('aviso: --pede-chave sem --h265 não muda nada (a baixa latência é só no H.265)', file=sys.stderr)
    toques = []
    for t in o.toque:
        xy, quando = t.split('@')
        x, y = (float(v) for v in xy.split(','))
        toques.append([float(quando), x, y, 0])  # 0 a mandar, 1 apertado, 2 feito

    try:
        endereco = (o.ip, o.porta) if o.ip is not None else descobrir(o.jogo)
        s = socket.create_connection(endereco, timeout=10)
    except OSError as e:
        print(f'erro ao conectar: {e}', file=sys.stderr)
        return 1
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    enviar(s, OLA, 0, struct.pack('<HHHHI32s', 1, 1920, 1080, (3 if o.h265 else 0) | (0x100 if o.pede_chave else 0), 0,
                                      b'Mac (teste)'))
    tipo, flags, _, n = struct.unpack('<BBHI', ler(s, 8))
    corpo = ler(s, n)
    if tipo == TCHAU:
        print('recusado:', MOTIVOS.get(corpo[0], corpo[0]), 'erro 0x%08x' % struct.unpack_from('<I', corpo, 4)[0])
        s.close()
        return 1
    if tipo != BEMVINDO:
        print('resposta inesperada', tipo)
        s.close()
        return 1
    versao, codec, w, h, fps = struct.unpack_from('<HHHHH', corpo)
    jogo = corpo[12:76].split(b'\0')[0].decode(errors='replace')
    print(f'conectado: "{jogo}", codec {codec}, {w}x{h} a {fps} fps')

    arquivo = open(o.gravar, 'wb') if o.gravar else None
    player = None
    if not o.sem_janela:
        player = subprocess.Popen(['ffplay', '-loglevel', 'error', '-fflags', 'nobuffer', '-flags', 'low_delay',
                                   '-framedrop', '-probesize', '32', '-analyzeduration', '0', '-window_title',
                                   f'Segunda tela - {jogo}', '-f', 'hevc' if codec == 2 else 'h264', '-i', '-'],
                                  stdin=subprocess.PIPE)
    s.settimeout(5)
    inicio = time.time()
    janela_t, janela_q, janela_b = inicio, 0, 0
    total_q, total_b, chaves, maior = 0, 0, 0, 0
    try:
        while True:
            agora = time.time() - inicio
            for t in toques:
                if t[3] == 0 and agora >= t[0]:
                    enviar(s, TOQUE, 1, struct.pack('<HH', int(t[1] * 65535), int(t[2] * 65535)))
                    t[3] = 1
                    print(f'toque em {t[1]:.2f},{t[2]:.2f}')
                elif t[3] == 1 and agora >= t[0] + 0.15:
                    enviar(s, TOQUE, 0, struct.pack('<HH', int(t[1] * 65535), int(t[2] * 65535)))
                    t[3] = 2
            if o.segundos and agora >= o.segundos:
                enviar(s, TCHAU, 0, struct.pack('<BxxxI', 6, 0))
                break
            tipo, flags, _, n = struct.unpack('<BBHI', ler(s, 8))
            corpo = ler(s, n)
            if tipo == VIDEO:
                quadro = corpo[16:]
                total_q += 1
                janela_q += 1
                total_b += len(quadro)
                janela_b += len(quadro)
                chaves += flags & 1
                maior = max(maior, len(quadro))
                if arquivo:
                    arquivo.write(quadro)
                if player:
                    try:
                        player.stdin.write(quadro)
                        player.stdin.flush()
                    except BrokenPipeError:
                        player = None
                        break
                if time.time() - janela_t >= 2:
                    d = time.time() - janela_t
                    print(f'{janela_q / d:5.1f} fps  {janela_b * 8 / d / 1000:7.0f} kbit/s')
                    janela_t, janela_q, janela_b = time.time(), 0, 0
            elif tipo == TCHAU:
                print('o PS5 encerrou:', MOTIVOS.get(corpo[0], corpo[0]))
                break
            elif tipo == ESTADO:
                print('estado', corpo[0])
            elif tipo == PING:
                enviar(s, PONG, 0, corpo)
    except (ConnectionError, socket.timeout) as e:
        print('fim:', e)
    finally:
        d = max(time.time() - inicio, 1e-3)
        print(f'{total_q} quadros ({chaves} chave) em {d:.1f} s: {total_q / d:.1f} fps, '
              f'{total_b * 8 / d / 1000:.0f} kbit/s, maior quadro {maior} bytes')
        if arquivo:
            arquivo.close()
        if player and player.stdin:
            player.stdin.close()
        s.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
