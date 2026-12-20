#!/usr/bin/env python3
"""Simula um PS5 da segunda tela com vídeo H.264 Annex B e descoberta UDP.

  python3 ferramentas/ps5-falso.py [--arquivo video.h264] [--fps 60]
                                 [--largura 960] [--altura 540]
                                 [--jogo "PS5 falso"] [--uma-vez] [--audio]

Anuncia a porta TCP escolhida pelo sistema na UDP 9300. Ctrl-C encerra o
aparelho conectado; --uma-vez termina depois da primeira sessão. --audio liga o
som no BEMVINDO e manda AUDIO (tipo 9): seno de 440 Hz, PCM s16le estéreo
48 kHz, em blocos de 10 ms (480 amostras).
"""
import argparse
import math
import os
import re
import socket
import struct
import threading
import time
from pathlib import Path

OLA, BEMVINDO, VIDEO, TOQUE, ESTADO, PING, PONG, TCHAU, AUDIO = range(1, 10)
AUDIO_TAXA = 48000
AUDIO_BLOCO = 480  # amostras por canal: 10 ms


def seno(frequencia=440, amplitude=0.25):
    """Um período inteiro de blocos (1 s a 440 Hz fecha em ciclo exato), em s16le estéreo intercalado."""
    blocos = []
    for inicio in range(0, AUDIO_TAXA, AUDIO_BLOCO):
        amostras = []
        for i in range(inicio, inicio + AUDIO_BLOCO):
            v = int(32767 * amplitude * math.sin(2 * math.pi * frequencia * i / AUDIO_TAXA))
            amostras += (v, v)
        blocos.append(struct.pack(f'<{len(amostras)}h', *amostras))
    return blocos
# um vídeo Annex B gravado pelo venc-teste (teste/saida/), relativo à raiz do repositório
ARQUIVO_PADRAO = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'teste', 'saida', 'codec1-960x540.h264')


def texto_fixo(texto, tamanho):
    """Codifica UTF-8 sem cortar um caractere nem perder o terminador zero."""
    return texto.encode('utf-8')[:tamanho - 1].decode('utf-8', errors='ignore').encode('utf-8')


def separar_quadros(dados):
    """Agrupa NALs em unidades de acesso, mantendo os prefixos com a fatia."""
    quadros, unidade = [], []
    tem_fatia = chave = False
    for nal in re.split(rb'\x00\x00(?:\x00)?\x01', dados)[1:]:
        if not nal:
            continue
        tipo = nal[0] & 0x1f
        fatia = tipo in (1, 5)
        primeira_fatia = fatia and len(nal) > 1 and bool(nal[1] & 0x80)
        if tem_fatia and (tipo in (9, 7, 8, 6) or primeira_fatia):
            quadros.append((b''.join(unidade), chave))
            unidade, tem_fatia, chave = [], False, False
        unidade.append(b'\x00\x00\x00\x01' + nal)
        tem_fatia |= fatia
        chave |= tipo == 5
    if tem_fatia:
        quadros.append((b''.join(unidade), chave))
    return quadros


def ler(s, tamanho, prazo=None):
    dados = bytearray()
    while len(dados) < tamanho:
        if prazo is not None:
            restante = prazo - time.monotonic()
            if restante <= 0:
                raise TimeoutError('prazo de 3 s para OLA esgotado')
            s.settimeout(restante)
        try:
            parte = s.recv(tamanho - len(dados))
        except socket.timeout:
            if prazo is not None:
                raise TimeoutError('prazo de 3 s para OLA esgotado')
            continue
        if not parte:
            raise ConnectionError('o aparelho fechou a conexão')
        dados.extend(parte)
    return bytes(dados)


def enviar(s, trava, tipo, flags=0, dados=b''):
    with trava:
        s.sendall(struct.pack('<BBHI', tipo, flags, 0, len(dados)) + dados)


class Sessao:
    def __init__(self, s, endereco):
        self.socket = s
        self.endereco = endereco
        self.trava = threading.Lock()
        self.fim = threading.Event()
        self.inicio = time.monotonic()

    def enviar(self, tipo, flags=0, dados=b''):
        enviar(self.socket, self.trava, tipo, flags, dados)

    def encerrar(self):
        self.fim.set()
        try:
            self.socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def receber(self):
        try:
            while not self.fim.is_set():
                tipo, flags, _, tamanho = struct.unpack('<BBHI', ler(self.socket, 8))
                if tipo not in (TOQUE, PING, TCHAU):
                    while tamanho:
                        parte = min(tamanho, 65536)
                        ler(self.socket, parte)
                        tamanho -= parte
                    continue
                corpo = ler(self.socket, tamanho)
                if tipo == TOQUE and len(corpo) == 4:
                    x, y = struct.unpack('<HH', corpo)
                    acao = 'apertado' if flags & 1 else 'soltou'
                    print(f'toque x={x / 65535:.3f} y={y / 65535:.3f} {acao}', flush=True)
                elif tipo == PING:
                    self.enviar(PONG, dados=corpo)
                elif tipo == TCHAU:
                    if len(corpo) == 8:
                        motivo, erro = struct.unpack('<BxxxI', corpo)
                        print(f'aparelho encerrou: motivo {motivo}, erro 0x{erro:08x}', flush=True)
                    else:
                        print('aparelho encerrou com TCHAU inválido', flush=True)
                    break
        except OSError as erro:
            if not self.fim.is_set():
                print(f'conexão encerrada: {erro}', flush=True)
        finally:
            self.encerrar()


class Servidor:
    def __init__(self, opcoes, quadros):
        self.opcoes = opcoes
        self.quadros = quadros
        self.primeiro_idr = next(i for i, (_, chave) in enumerate(quadros) if chave)
        self.fim = threading.Event()
        self.trava = threading.Lock()
        self.atual = None
        self.trabalhador = None
        self.jogo = texto_fixo(opcoes.jogo, 64)
        self.blocos_audio = seno() if opcoes.audio else None
        self.tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            self.tcp.bind(('0.0.0.0', 0))
            self.tcp.listen()
            self.tcp.settimeout(0.2)
        except OSError:
            self.tcp.close()
            raise
        self.porta = self.tcp.getsockname()[1]

    def anunciar(self):
        destinos = {'255.255.255.255', '127.0.0.1'}
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as consulta:
                # UDP connect só consulta a rota local; nenhum pacote é enviado.
                consulta.connect(('8.8.8.8', 80))
                ip = consulta.getsockname()[0]
                destinos.add(ip.rsplit('.', 1)[0] + '.255')
        except OSError:
            pass
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
                udp.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
                while not self.fim.is_set():
                    with self.trava:
                        ocupado = int(self.atual is not None)
                    anuncio = struct.pack('<4sHHHHHH64s', b'STLA', 1, self.porta,
                                          self.opcoes.largura, self.opcoes.altura,
                                          ocupado, 0, self.jogo)
                    # O loopback primeiro também favorece os testes no próprio Mac.
                    for ip in sorted(destinos):
                        try:
                            udp.sendto(anuncio, (ip, 9300))
                        except OSError:
                            pass
                    self.fim.wait(1)
        except OSError as erro:
            print(f'não foi possível anunciar por UDP: {erro}', flush=True)

    def aceitar(self):
        while not self.fim.is_set():
            try:
                s, endereco = self.tcp.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            s.settimeout(1)
            s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            with self.trava:
                ocupado = self.atual is not None
                if not ocupado and not self.fim.is_set():
                    self.atual = Sessao(s, endereco)
                    self.trabalhador = threading.Thread(target=self.atender, args=(self.atual,))
                    self.trabalhador.start()
                    continue
            try:
                enviar(s, threading.Lock(), TCHAU, dados=struct.pack('<BxxxI', 4 if ocupado else 1, 0))
            except OSError:
                pass
            finally:
                s.close()

    def mandar_audio(self, sessao):
        """AUDIO a cada 10 ms no relógio absoluto, para o ritmo não derivar."""
        numero = 0
        inicio = time.monotonic()
        try:
            while not sessao.fim.is_set():
                prazo = inicio + numero * AUDIO_BLOCO / AUDIO_TAXA
                if sessao.fim.wait(max(0, prazo - time.monotonic())):
                    break
                pcm = self.blocos_audio[numero % len(self.blocos_audio)]
                instante = time.monotonic_ns() // 1000
                sessao.enviar(AUDIO, 0, struct.pack('<IIQ', numero & 0xffffffff, AUDIO_BLOCO, instante) + pcm)
                numero += 1
        except OSError as erro:
            if not sessao.fim.is_set():
                print(f'áudio parou: {erro}', flush=True)
        finally:
            print(f'áudio: {numero} blocos enviados', flush=True)

    def atender(self, sessao):
        total = 0
        leitor = None
        som = None
        try:
            prazo = sessao.inicio + 3
            tipo, _, _, tamanho = struct.unpack('<BBHI', ler(sessao.socket, 8, prazo))
            if tipo != OLA or tamanho != 44:
                print('conexão recusada: esperado OLA de 44 bytes', flush=True)
                return
            versao, largura, altura, _, _, nome = struct.unpack('<HHHHI32s', ler(sessao.socket, tamanho, prazo))
            if versao != 1:
                sessao.enviar(TCHAU, dados=struct.pack('<BxxxI', 5, 0))
                print(f'conexão recusada: versão {versao}', flush=True)
                return
            nome = nome.split(b'\0', 1)[0].decode('utf-8', errors='replace')
            print(f'aparelho "{nome}", tela {largura}x{altura}, IP {sessao.endereco[0]}', flush=True)
            sessao.socket.settimeout(1)
            sessao.enviar(BEMVINDO, dados=struct.pack('<HHHHHH64s', 1, 1, self.opcoes.largura,
                                                    self.opcoes.altura, self.opcoes.fps,
                                                    int(self.opcoes.audio), self.jogo))
            leitor = threading.Thread(target=sessao.receber)
            leitor.start()
            if self.blocos_audio is not None:
                som = threading.Thread(target=self.mandar_audio, args=(sessao,))
                som.start()
            inicio_video = time.monotonic()
            while not sessao.fim.is_set():
                prazo_quadro = inicio_video + total / self.opcoes.fps
                if sessao.fim.wait(max(0, prazo_quadro - time.monotonic())):
                    break
                quadro, chave = self.quadros[(self.primeiro_idr + total) % len(self.quadros)]
                pts = int((time.monotonic() - sessao.inicio) * 1_000_000)
                sessao.enviar(VIDEO, int(chave), struct.pack('<IIQ', total, 0, pts) + quadro)
                total += 1
        except OSError as erro:
            if not sessao.fim.is_set():
                print(f'conexão encerrada: {erro}', flush=True)
        finally:
            sessao.encerrar()
            if leitor is not None:
                leitor.join()
            if som is not None:
                som.join()
            sessao.socket.close()
            duracao = time.monotonic() - sessao.inicio
            print(f'sessão encerrada: {total} quadros enviados em {duracao:.2f} s', flush=True)
            with self.trava:
                self.atual = None
                if self.opcoes.uma_vez:
                    self.fim.set()

    def executar(self):
        print(f'TCP escutando em 0.0.0.0:{self.porta}', flush=True)
        anuncio = threading.Thread(target=self.anunciar)
        aceitador = threading.Thread(target=self.aceitar)
        anuncio.start()
        aceitador.start()
        interrompido = False
        try:
            while not self.fim.wait(0.2):
                pass
        except KeyboardInterrupt:
            interrompido = True
            print('encerrando o PS5 falso', flush=True)
        finally:
            self.fim.set()
            self.tcp.close()
            aceitador.join()
            with self.trava:
                sessao = self.atual
            if sessao is not None:
                if interrompido:
                    try:
                        sessao.enviar(TCHAU, dados=struct.pack('<BxxxI', 1, 0))
                    except OSError:
                        pass
                sessao.encerrar()
            if self.trabalhador is not None:
                self.trabalhador.join()
            anuncio.join()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--arquivo', default=ARQUIVO_PADRAO)
    parser.add_argument('--fps', type=int, default=60)
    parser.add_argument('--jogo', default='PS5 falso')
    parser.add_argument('--uma-vez', action='store_true')
    parser.add_argument('--largura', type=int, default=960)
    parser.add_argument('--altura', type=int, default=540)
    parser.add_argument('--audio', action='store_true', help='manda um seno de 440 Hz como AUDIO (tipo 9)')
    opcoes = parser.parse_args()
    for campo in ('fps', 'largura', 'altura'):
        if not 1 <= getattr(opcoes, campo) <= 65535:
            parser.error(f'--{campo} deve estar entre 1 e 65535')
    try:
        quadros = separar_quadros(Path(opcoes.arquivo).read_bytes())
        chaves = sum(chave for _, chave in quadros)
        print(f'{len(quadros)} unidades de acesso, {chaves} quadros-chave', flush=True)
        if not chaves:
            parser.error('o arquivo precisa conter pelo menos um quadro IDR')
        Servidor(opcoes, quadros).executar()
    except OSError as erro:
        print(f'erro: {erro}', flush=True)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
