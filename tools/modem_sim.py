#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# Gegenstelle fuer Tests (QEMU: -device usb-serial,chardev=...): spielt ein Mobilfunkmodem mit Standard-AT-Befehlen.
# Verbindet sich als Client mit dem QEMU-Socket. Alle Werte sind erfunden.
# Aufruf: modem_sim.py PORT [--pin] [--ohne-sim] [--steuer DATEI]
#   --pin        SIM verlangt zuerst die PIN "0000" (AT+CPIN="0000" -> READY)
#   --ohne-sim   AT+CPIN? antwortet +CME ERROR: 10
#   SMS <hex> in der Steuerdatei legt eine empfangene SMS (PDU mit SMSC-Byte) ab und meldet +CMTI
#   --steuer F   Zeilen in der Datei F werden als unaufgeforderte Meldung gesendet (z. B. RING, +CLIP: "+49301234567",145)
# Eingegangene Befehle (ohne SMS-Inhalt) stehen in /tmp/modem_sim_befehle.txt
import socket, sys, time, threading, os
port = int(sys.argv[1]); opt = sys.argv[2:]
steuer = opt[opt.index("--steuer") + 1] if "--steuer" in opt else None
pin_noetig = "--pin" in opt; ohne_sim = "--ohne-sim" in opt
s = socket.create_connection(("127.0.0.1", port))
log = open("/tmp/modem_sim_befehle.txt", "w")
sim_bereit = not pin_noetig
echo = True
def senden(t): s.sendall(t.replace("\n", "\r\n").encode("latin-1"))
def ausgabe(zeilen, ende="OK"):
    senden("\n" + "".join(z + "\n" for z in zeilen) + ("\n" + ende + "\n" if ende else ""))
def antwort(cmd):
    global sim_bereit, echo
    u = cmd.upper()
    if u == "AT": ausgabe([])
    elif u == "ATE0": echo = False; ausgabe([])
    elif u == "AT+CMEE=1": ausgabe([])
    elif u == "AT+CGMM": ausgabe(["SIM-Test-Modul"])
    elif u == "AT+CPIN?":
        if ohne_sim: ausgabe([], "+CME ERROR: 10")
        else: ausgabe(["+CPIN: READY" if sim_bereit else "+CPIN: SIM PIN"])
    elif u.startswith("AT+CPIN="):
        if u == 'AT+CPIN="0000"': sim_bereit = True; ausgabe([])
        else: ausgabe([], "+CME ERROR: 16")
    elif u == "AT+CSQ": ausgabe(["+CSQ: 17,99"])
    elif u == "AT+CREG?": ausgabe(['+CREG: 1,1,"00A1","0B2C"'])
    elif u == "AT+CEREG?": ausgabe(['+CEREG: 1,1,"1A2B","0000C3D4",7'])
    elif u == "AT+COPS?": ausgabe(['+COPS: 0,0,"Testnetz",7'])
    elif u in ("AT+CLIP=1", "AT+CMGF=0", "AT+CNMI=2,1,0,0,0", "AT+CREG=1", "AT+CEREG=1"): ausgabe([])
    elif u == "AT+CGSN": ausgabe(["490154203237518"])
    elif u == "AT+CIMI": ausgabe(["262019999999999"])
    elif u.startswith("AT+CRSM=176,12258"): ausgabe(['+CRSM: 144,0,"98101032547698103254"'])
    elif u == "AT+CNUM": ausgabe(['+CNUM: "","+491511234567",145'])
    elif u.startswith('AT+CPINR='): ausgabe(['+CPINR: SIM PIN,3,3'])
    elif u == "AT+CLCC": ausgabe([])
    elif u.startswith("AT+CMGL="):
        ausgabe(["+CMGL: %d,%d,,%d\n%s" % (i, st, sms_tpdu_laenge(h), h) for i, (st, h) in sorted(sms_liste.items())])
    elif u.startswith("AT+CMGD="):
        sms_liste.pop(int(u.split("=")[1].split(",")[0]), None); ausgabe([])
    elif u.startswith("AT+CMGS="):
        global warte_cmgs
        warte_cmgs = True; senden("\n> ")
    elif u in ("AT+CHUP", "ATA") or u.startswith("AT+CGDCONT=") or u.startswith("AT+CGACT="): ausgabe([])
    elif u.startswith("ATD"):
        ausgabe([]); threading.Timer(3, lambda: senden("\nNO CARRIER\n")).start()
    else: ausgabe([], "ERROR")
puf = b""
sms_liste = {}      # Index -> (Zustand, PDU-Hex mit SMSC-Byte); nur im Speicher des Simulators
sms_naechster = 1
warte_cmgs = False
def sms_tpdu_laenge(h): return len(h) // 2 - int(h[0:2], 16) - 1
def steuer_lesen():
    pos = 0
    while steuer:
        time.sleep(0.5)
        try: d = open(steuer, "rb").read()
        except OSError: continue
        if len(d) > pos:
            for z in d[pos:].decode().splitlines():
                if z.startswith("SMS "):   # SMS <hex>: legt eine empfangene Nachricht ab und meldet sie
                    global sms_naechster
                    sms_liste[sms_naechster] = (0, z[4:].strip()); senden('\n+CMTI: "SM",%d\n' % sms_naechster); sms_naechster += 1
                elif z.strip(): senden("\n" + z + "\n")
            pos = len(d)
threading.Thread(target=steuer_lesen, daemon=True).start()
while True:
    d = s.recv(4096)
    if not d: break
    puf += d
    if warte_cmgs:
        if b"\x1a" not in puf: continue
        pdu, puf = puf.split(b"\x1a", 1); warte_cmgs = False
        log.write("[PDU %d Zeichen]\n" % len(pdu.strip())); log.flush()   # Inhalt wird bewusst nicht protokolliert
        ausgabe(["+CMGS: 1"]); continue
    while b"\r" in puf:
        z, puf = puf.split(b"\r", 1)
        c = z.decode("latin-1").strip()
        if not c: continue
        log.write(c + "\n"); log.flush()
        if echo: senden(c + "\n")
        antwort(c)
