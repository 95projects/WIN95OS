#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Win95OS-Konferenz: privater Relay-Server (nur Python-Standardbibliothek).

Was er tut: nimmt verschluesselte WebSocket-Verbindungen (WSS) an, sortiert sie nach Raumname
und reicht Video-/Ton-/Textnachrichten an die anderen Teilnehmer desselben Raums weiter.
Er speichert nichts auf der Platte, mischt nichts und verbindet sich mit keinem anderen Dienst.
Gleiche Adresse liefert auf normalem GET die Browser-Seite (konferenz_seite.html) aus.

Start:  python3 konferenz_server.py [--port 8443] [--cert zertifikat.pem] [--key schluessel.pem]
"""
import argparse, asyncio, base64, hashlib, os, ssl, struct, sys, urllib.parse

GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
MAX_NACHRICHT = 1 << 20          # 1 MiB je Nachricht
MAX_PUFFER = 1 << 19             # ab 512 KiB wartender Daten werden Video/Ton fuer diesen Empfaenger verworfen
MAX_TEILNEHMER = 64

T_HALLO, T_BEI, T_WEG = 0x12, 0x10, 0x11
T_VIDEO, T_TON, T_TEXT = 0x20, 0x21, 0x30

raeume = {}   # name -> {id: Teilnehmer}


class Teilnehmer:
    def __init__(self, writer, raum, name):
        self.writer, self.raum, self.name, self.id = writer, raum, name, 0

    def senden(self, daten, medien=False):
        if self.writer.is_closing():
            return
        if medien and self.writer.transport.get_write_buffer_size() > MAX_PUFFER:
            return
        n = len(daten)
        if n < 126:
            kopf = bytes([0x82, n])
        elif n < 65536:
            kopf = bytes([0x82, 126]) + struct.pack(">H", n)
        else:
            kopf = bytes([0x82, 127]) + struct.pack(">Q", n)
        self.writer.write(kopf + daten)


async def frame_lesen(reader):
    """Liest eine vollstaendige WebSocket-Nachricht. Gibt (opcode, daten) zurueck."""
    gesamt, op0 = b"", None
    while True:
        h = await reader.readexactly(2)
        fin, op = h[0] & 0x80, h[0] & 0x0F
        masked, n = h[1] & 0x80, h[1] & 0x7F
        if n == 126:
            n = struct.unpack(">H", await reader.readexactly(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", await reader.readexactly(8))[0]
        if n > MAX_NACHRICHT or not masked:
            raise ValueError("Nachricht zu gross oder nicht maskiert")
        maske = await reader.readexactly(4)
        d = await reader.readexactly(n)
        if n:
            rep = (maske * (n // 4 + 1))[:n]
            d = (int.from_bytes(d, "big") ^ int.from_bytes(rep, "big")).to_bytes(n, "big")
        if op >= 8:
            return op, d            # Steuerframes sind nie fragmentiert
        if op0 is None:
            op0 = op
        gesamt += d
        if fin:
            return op0, gesamt


def freie_id(raum):
    for i in range(1, 256):
        if i not in raum:
            return i
    return 0


async def behandeln(reader, writer):
    try:
        kopf = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), 10)
    except Exception:
        writer.close(); return
    zeilen = kopf.decode("latin-1").split("\r\n")
    try:
        _, pfad, _ = zeilen[0].split(" ", 2)
    except ValueError:
        writer.close(); return
    h = {}
    for z in zeilen[1:]:
        if ":" in z:
            k, v = z.split(":", 1); h[k.strip().lower()] = v.strip()
    url = urllib.parse.urlparse(pfad)
    if h.get("upgrade", "").lower() != "websocket":
        await seite_senden(writer, url.path); return
    if url.path != "/ws" or "sec-websocket-key" not in h:
        writer.write(b"HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n"); writer.close(); return
    q = urllib.parse.parse_qs(url.query)
    raumname = (q.get("raum", [""])[0])[:64]
    name = (q.get("name", [""])[0])[:32] or "Teilnehmer"
    if not raumname:
        writer.write(b"HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n"); writer.close(); return
    antwort = base64.b64encode(hashlib.sha1(h["sec-websocket-key"].encode() + GUID).digest())
    writer.write(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 b"Sec-WebSocket-Accept: " + antwort + b"\r\n\r\n")
    raum = raeume.setdefault(raumname, {})
    t = Teilnehmer(writer, raumname, name)
    t.id = freie_id(raum) if len(raum) < MAX_TEILNEHMER else 0
    if not t.id:
        writer.write(bytes([0x88, 2]) + struct.pack(">H", 1013)); writer.close(); return
    raum[t.id] = t
    log(f"+ {name!r} (id {t.id}) in Raum {raumname!r}, jetzt {len(raum)}")
    t.senden(bytes([T_HALLO, t.id]))
    for o in list(raum.values()):
        if o is not t:
            t.senden(bytes([T_BEI, o.id]) + o.name.encode())
            o.senden(bytes([T_BEI, t.id]) + t.name.encode())
    try:
        while True:
            op, d = await frame_lesen(reader)
            if op == 8:
                break
            if op == 9:
                writer.write(bytes([0x8A, len(d)]) + d if len(d) < 126 else b""); continue
            if op not in (1, 2) or not d:
                continue
            typ = d[0]
            if typ in (T_VIDEO, T_TON, T_TEXT):
                msg = bytes([typ, t.id]) + d[1:]
                for o in list(raum.values()):
                    if o is not t:
                        o.senden(msg, medien=(typ != T_TEXT))
    except (asyncio.IncompleteReadError, ConnectionError, ValueError, OSError):
        pass
    finally:
        raum.pop(t.id, None)
        for o in list(raum.values()):
            o.senden(bytes([T_WEG, t.id]))
        if not raum:
            raeume.pop(raumname, None)
        log(f"- {name!r} (id {t.id}) aus Raum {raumname!r}, jetzt {len(raum)}")
        try:
            writer.close()
        except Exception:
            pass


async def seite_senden(writer, pfad):
    if pfad not in ("/", "/index.html"):
        writer.write(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
    else:
        try:
            with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "konferenz_seite.html"), "rb") as f:
                body = f.read()
            writer.write(b"HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
                         b"Content-Length: " + str(len(body)).encode() + b"\r\nConnection: close\r\n\r\n" + body)
        except OSError:
            writer.write(b"HTTP/1.1 500 Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
    try:
        await writer.drain()
    except Exception:
        pass
    writer.close()


def log(s):
    print(s, flush=True)


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8443)
    ap.add_argument("--cert", default="zertifikat.pem")
    ap.add_argument("--key", default="schluessel.pem")
    ap.add_argument("--host", default="0.0.0.0")
    a = ap.parse_args()
    if not (os.path.exists(a.cert) and os.path.exists(a.key)):
        sys.exit("Zertifikat fehlt. Erst konferenz_zertifikat.sh ausfuehren.")
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.load_cert_chain(a.cert, a.key)
    der = ssl.PEM_cert_to_DER_cert(open(a.cert).read())
    fp = hashlib.sha256(der).hexdigest().upper()
    log("Fingerabdruck: " + ":".join(fp[i:i + 2] for i in range(0, 64, 2)))
    srv = await asyncio.start_server(behandeln, a.host, a.port, ssl=ctx, limit=1 << 21)
    log(f"Konferenz-Server laeuft auf {a.host}:{a.port} (Raeume nur im Arbeitsspeicher, keine Verbindung nach aussen)")
    async with srv:
        await srv.serve_forever()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
