"""NID de símbolo do PS4/PS5: base64 (alfabeto com '+' e '-') dos 8 primeiros bytes do SHA-1 de nome+sufixo."""
import base64, hashlib, sys

SUFIXO = bytes.fromhex("518D64A635DED8C1E6B039B1C3E55230")


def nid(nome: str) -> str:
    h = hashlib.sha1(nome.encode() + SUFIXO).digest()[:8]
    v = int.from_bytes(h, "little").to_bytes(8, "big")
    return base64.b64encode(v, altchars=b"+-").decode()[:11]


if __name__ == "__main__":
    for n in sys.argv[1:]:
        print(nid(n), n)
