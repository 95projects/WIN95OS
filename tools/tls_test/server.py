#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Lokale "Internet"-Gegenstellen fuer den HTTPS-Test: Google-/Amazon-/Bank-artige Server mit SNI."""
import ssl, socket, threading, sys, os, time
D = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'pki')
def ctx(chain, key, tls12only=False):
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.load_cert_chain(os.path.join(D, chain), os.path.join(D, key))
    if tls12only: c.maximum_version = ssl.TLSVersion.TLSv1_2
    return c
CTX = {'g': ctx('g_chain.pem', 'g_leaf.key'), 'a': ctx('a_chain.pem', 'a_leaf.key'), 'd': ctx('d_chain.pem', 'd_leaf.key')}
CTX12 = {'g': ctx('g_chain.pem', 'g_leaf.key', True), 'a': ctx('a_chain.pem', 'a_leaf.key', True), 'd': ctx('d_chain.pem', 'd_leaf.key', True)}
def pick(name, table):
    if name and 'google' in name: return table['g']
    if name and 'amazon' in name: return table['a']
    return table['d']
def sni(table):
    def cb(sock, name, c): sock.context = pick(name, table)
    return cb
BASE = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); BASE.load_cert_chain(os.path.join(D, 'd_chain.pem'), os.path.join(D, 'd_leaf.key')); BASE.sni_callback = sni(CTX)
BASE12 = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); BASE12.load_cert_chain(os.path.join(D, 'd_chain.pem'), os.path.join(D, 'd_leaf.key')); BASE12.maximum_version = ssl.TLSVersion.TLSv1_2; BASE12.sni_callback = sni(CTX12)

def page(n):
    head = '<!doctype html><html><head><meta charset="utf-8"><title>Testseite</title></head><body><h1>Hallo vom Testserver</h1>'
    body = ''.join('<p>Zeile %d: Lorem ipsum dolor sit amet, <a href="/seite%d">Link %d</a></p>\n' % (i, i, i) for i in range(n))
    return (head + body + '<p>ENDE-MARKE</p></body></html>').encode()

def handle(conn, addr, port):
    try:
        conn.settimeout(10)
        req = b''
        while b'\r\n\r\n' not in req:
            d = conn.recv(4096)
            if not d: return
            req += d
        line = req.split(b'\r\n')[0].decode(errors='replace')
        path = line.split(' ')[1] if ' ' in line else '/'; fullpath = path; path = path.split('?')[0]
        host = ''
        for l in req.split(b'\r\n'):
            if l.lower().startswith(b'host:'): host = l[5:].strip().decode()
        print('REQ %s port=%d host=%s' % (line[:100], port, host), flush=True)
        def send(code, hdrs, body, chunked=False):
            h = 'HTTP/1.1 %s\r\n' % code + ''.join('%s: %s\r\n' % kv for kv in hdrs)
            if chunked:
                h += 'Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n'
                conn.sendall(h.encode())
                for i in range(0, len(body), 4000):
                    c = body[i:i+4000]; conn.sendall(b'%x\r\n' % len(c) + c + b'\r\n')
                conn.sendall(b'0\r\n\r\n')
            else:
                h += 'Content-Length: %d\r\nConnection: close\r\n\r\n' % len(body)
                conn.sendall(h.encode() + body)
        if path == '/':
            send('200 OK', [('Content-Type', 'text/html; charset=UTF-8'), ('Server', 'gws')], page(400), chunked=('google' in host))
        elif path == '/big':
            send('200 OK', [('Content-Type', 'text/html')], page(15000))
        elif path == '/abrupt':      # ohne Content-Length, Verbindung ohne close_notify kappen
            conn.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n' + page(300))
            try: conn.shutdown(socket.SHUT_RDWR)
            except Exception: pass
            return
        elif path == '/hdr':
            send('200 OK', [('Content-Type', 'text/html')] + [('Set-Cookie', 'session-%d=%s; Path=/; Secure; HttpOnly' % (i, 'x' * 300)) for i in range(40)], page(100))
        elif path == '/rel':
            send('302 Found', [('Location', '/seite1')], b'')
        elif path == '/seite1':
            send('200 OK', [('Content-Type', 'text/html')], page(50))
        elif path == '/proto':
            send('302 Found', [('Location', '//www.amazon.test/seite1')], b'')
        elif path == '/slow':
            b = page(200)
            conn.sendall(('HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n' % len(b)).encode())
            for i in range(0, len(b), len(b) // 5 + 1):
                conn.sendall(b[i:i + len(b) // 5 + 1]); time.sleep(1.5)
        elif path == '/redir':
            send('301 Moved Permanently', [('Location', 'https://www.google.test/')], b'')
        else:
            send('404 Not Found', [('Content-Type', 'text/html')], b'<h1>404</h1>')
    except Exception as e:
        print('Fehler', addr, repr(e), flush=True)
    finally:
        try: conn.close()
        except Exception: pass

def serve(port, c):
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(('0.0.0.0', port)); s.listen(16)
    while True:
        raw, addr = s.accept()
        def t(raw=raw, addr=addr):
            try:
                t0 = time.time()
                conn = c.wrap_socket(raw, server_side=True)
                print('TLS %s %s %s port=%d' % (conn.version(), conn.cipher()[0], conn.selected_alpn_protocol(), port), flush=True)
            except Exception as e:
                print('Handshake-Fehler port=%d %r' % (port, e), flush=True); raw.close(); return
            handle(conn, addr, port)
        threading.Thread(target=t, daemon=True).start()

def serve_http(port):
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(('0.0.0.0', port)); s.listen(8)
    while True:
        c, a = s.accept()
        try:
            req = c.recv(4096).decode(errors='replace'); host = [l[5:].strip() for l in req.split('\r\n') if l.lower().startswith('host:')]
            print('HTTP', req.split('\r\n')[0], host, flush=True)
            c.sendall(('HTTP/1.1 301 Moved Permanently\r\nLocation: https://%s/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n' % (host[0] if host else 'www.google.test')).encode())
        except Exception as e: print(e)
        c.close()

for p, c in ((443, BASE), (8443, BASE12)):
    threading.Thread(target=serve, args=(p, c), daemon=True).start()
threading.Thread(target=serve_http, args=(80,), daemon=True).start()
print('bereit', flush=True)
while True: time.sleep(3600)
