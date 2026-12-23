#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Virtueller Bluetooth-USB-Adapter (usbredir-Server) fuer QEMU, dahinter ein Bumble-Controller
mit einer Gegenstelle ("Peer"-Geraeten) auf einem virtuellen Link.
Aufruf: dongle.py <unix-socket> [peer-skript.py]
QEMU: -chardev socket,id=r,path=<unix-socket> -device usb-redir,chardev=r
"""
import asyncio, struct, sys, os, logging, importlib.util, types

from bumble.controller import Controller
from bumble.link import LocalLink
from bumble.device import Device
from bumble.host import Host
from bumble import hci

logging.basicConfig(level=os.environ.get('BTLOG', 'WARNING'))
log = logging.getLogger('dongle')

HELLO, DEVICE_CONNECT, DEVICE_DISCONNECT, RESET, INTERFACE_INFO, EP_INFO, SET_CONFIGURATION, GET_CONFIGURATION, \
    CONFIGURATION_STATUS, SET_ALT_SETTING, GET_ALT_SETTING, ALT_SETTING_STATUS = 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11
START_INT, STOP_INT, INT_STATUS = 15, 16, 17
CANCEL = 21
START_ISO, STOP_ISO, ISO_STATUS = 12, 13, 14
START_BULK_RECV, STOP_BULK_RECV, BULK_RECV_STATUS = 25, 26, 27
CONTROL_PACKET, BULK_PACKET, ISO_PACKET, INTERRUPT_PACKET, BUFFERED_BULK = 100, 101, 102, 103, 104
CAP_CONNECT_VERSION, CAP_EP_INFO_MPS, CAP_64IDS, CAP_32BULK = 1, 4, 5, 6
HDR = '<IIQ'
HDRN = 16

DEV_DESC = bytes([18, 1, 0x00, 0x02, 0xE0, 0x01, 0x01, 64, 0x12, 0x0A, 0x01, 0x00, 0x00, 0x88, 0, 0, 0, 1])
if os.environ.get('INTEL'):
    DEV_DESC = DEV_DESC[:8] + bytes([0x87, 0x80]) + DEV_DESC[10:]
CFG_DESC_BODY = (bytes([9, 4, 0, 0, 3, 0xE0, 1, 1, 0]) +
                 bytes([7, 5, 0x81, 3, 16, 0, 1]) +
                 bytes([7, 5, 0x82, 2, 64, 0, 0]) +
                 bytes([7, 5, 0x02, 2, 64, 0, 0]))
# zweite Schnittstelle: Sprachkanal (isochron), Alternativen wie in Bluetooth Core Vol 4 Teil B
SCO_MPS = [0, 9, 17, 25, 33, 49]
for _alt, _m in enumerate(SCO_MPS):
    CFG_DESC_BODY += bytes([9, 4, 1, _alt, 2, 0xE0, 1, 1, 0]) + bytes([7, 5, 0x83, 1, _m, 0, 1]) + bytes([7, 5, 0x03, 1, _m, 0, 1])
CFG_DESC = bytes([9, 2]) + struct.pack('<H', 9 + len(CFG_DESC_BODY)) + bytes([2, 1, 0, 0x80, 50]) + CFG_DESC_BODY


class DongleController(Controller):
    # aeltere Befehle fuer den Sprachkanal (0x0428/0x0429); Bumble kennt nur die "Enhanced"-Form
    def on_hci_setup_synchronous_connection_command(self, command):
        p = command.parameters
        log.warning('SCO: Setup, Pakettypen %04x', p[15] | (p[16] << 8))
        ersatz = types.SimpleNamespace(connection_handle=p[0] | (p[1] << 8), op_code=command.op_code)
        return self.on_hci_enhanced_setup_synchronous_connection_command(ersatz)

    def on_hci_accept_synchronous_connection_request_command(self, command):
        ersatz = types.SimpleNamespace(bd_addr=hci.Address(command.parameters[:6], hci.Address.PUBLIC_DEVICE_ADDRESS),
                                       op_code=command.op_code)
        return self.on_hci_enhanced_accept_synchronous_connection_request_command(ersatz)

    def on_hci_inquiry_command(self, command):
        self._send_hci_command_status(0, command.op_code)
        async def run():
            await asyncio.sleep(0.5)
            for c in list(self.link.controllers):
                if c is self or not (getattr(c, 'classic_scan_enable', 0) & 1):
                    continue
                eir = bytes([len(c.local_name) + 1, 0x09]) + c.local_name.encode()
                self.send_hci_packet(hci.HCI_Extended_Inquiry_Result_Event(
                    num_responses=1, bd_addr=c.public_address, page_scan_repetition_mode=1, reserved=0,
                    class_of_device=getattr(c, 'cod', 0x000104), clock_offset=0, rssi=-50,
                    extended_inquiry_response=eir.ljust(240, b'\0')))
                await asyncio.sleep(0.2)
            await asyncio.sleep(1.0)
            self.send_hci_packet(hci.HCI_Inquiry_Complete_Event(status=0))
        asyncio.get_running_loop().create_task(run())


def _enc(self, command):
    self._send_hci_command_status(0, command.op_code)
    self.send_hci_packet(hci.HCI_Encryption_Change_Event(status=0, connection_handle=command.connection_handle, encryption_enabled=1))
DongleController.on_hci_set_connection_encryption_command = _enc

INTEL = os.environ.get('INTEL', '')      # '', 'legacy', 'tlv', 'tlv2'
REALTEK = os.environ.get('REALTEK', '')  # '' | 'rom' (ungepatchter RTL8822B) | 'warm' (schon gepatcht, Reset 0xFC66 stellt das ROM her)
if REALTEK:
    DEV_DESC = DEV_DESC[:8] + bytes([0xDA, 0x0B]) + DEV_DESC[10:]


# Ein echter Funkchip fragt bei "Authentication Requested" zuerst den Host nach dem gespeicherten Schluessel
# (Core Spec Vol 2, Part F, 4.2.10). bumbles Nachbau faengt sofort mit der Neukopplung an; das wuerde das
# Wiederverbinden nach einem Neustart unmoeglich machen.
def _auth(self, command):
    v = self.find_classic_connection_by_handle(command.connection_handle)
    if not v:
        self._send_hci_command_status(hci.HCI_ErrorCode.UNKNOWN_CONNECTION_IDENTIFIER_ERROR, command.op_code)
        return
    self._send_hci_command_status(hci.HCI_COMMAND_STATUS_PENDING, command.op_code)
    v.ssp_state.is_initiator = True
    self.send_hci_packet(hci.HCI_Link_Key_Request_Event(bd_addr=v.peer_address))


DongleController.on_hci_authentication_requested_command = _auth


class RealtekSim:
    """Realtek-Befehle (ROM -> Patch per 0xFC20) fuer den Test von bt_realtek.c (RTL8822B, ROM-Version 1)."""
    def __init__(self, redir):
        self.r = redir
        self.gepatcht = (REALTEK == 'warm')
        self.empfangen = bytearray()
        self.idx_ok = True
        self.letzter = 0
        self.frag_n = 0
        fw = open(os.environ.get('RTLFW', os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'firmware', 'rtl8822b_fw.bin')), 'rb').read()
        # erwartet: Patch fuer Chip-ID 2 (ROM-Version 1 + 1), Version am Ende
        n = struct.unpack_from('<H', fw, 12)[0]
        ids = struct.unpack_from('<%dH' % n, fw, 14)
        ls = struct.unpack_from('<%dH' % n, fw, 14 + 2 * n)
        of = struct.unpack_from('<%dI' % n, fw, 14 + 4 * n)
        i = ids.index(2)
        self.erwartet = bytes(fw[of[i]:of[i] + ls[i] - 4]) + fw[8:12]

    def cc(self, op, params=b'\0'):
        self.r.ev_queue.append(bytes([0x0E, 3 + len(params), 1, op & 0xFF, op >> 8]) + params)
        self.r.pump()

    def handle(self, op, par):
        """True = behandelt"""
        if op == 0x1001:
            if self.gepatcht:
                self.cc(op, bytes([0, 7, 0x0b, 0, 7, 0x5d, 0x00, 0x34, 0x12]))     # nach dem Patch: anderer lmp_subver
            else:
                self.cc(op, bytes([0, 7, 0x0b, 0, 7, 0x5d, 0x00, 0x22, 0x88]))     # hci_ver 7, hci_rev 0xb, lmp_subver 0x8822
            return True
        if op == 0xFC6D:
            self.cc(op, bytes([0, 1])); return True
        if op == 0xFC61:
            self.cc(op, bytes([0, 0, 0])); return True
        if op == 0xFC66:
            log.warning('RTL Reset 0xFC66'); self.gepatcht = False; self.cc(op); return True
        if op == 0xFC20:
            idx = par[0]; daten = par[1:]
            if len(daten) > 252: log.warning('RTL FEHLER: Stueck zu lang %d', len(daten))
            erw = (self.letzter + 1) if self.letzter else 0
            if self.letzter == 0x7f: erw = 1
            real = idx & 0x7f
            if self.frag_n and real != (1 if self.letzter == 0x7f else (self.letzter + 1)):
                self.idx_ok = False; log.warning('RTL FEHLER: Index %02x nach %02x', idx, self.letzter)
            self.letzter = real
            self.frag_n += 1
            self.empfangen += daten
            if idx & 0x80:
                ok = (bytes(self.empfangen) == self.erwartet) or (bytes(self.empfangen).startswith(self.erwartet))
                log.warning('RTL Ende: %d Stuecke, %d Byte (erwartet %d), Inhalt %s, Index %s',
                            self.frag_n, len(self.empfangen), len(self.erwartet), 'OK' if ok else 'FALSCH', 'OK' if self.idx_ok else 'FALSCH')
                self.gepatcht = True
            self.cc(op, bytes([0, idx])); return True
        return False


class IntelSim:
    """Intel-Befehle (Bootloader -> Firmware laden -> Betrieb) fuer den Test von bt_intel.c."""
    def __init__(self, redir):
        self.r = redir
        self.stufe = 0              # 0 Bootloader; bei tlv2: 1 Zwischenlader; 2/1 Betrieb
        self.frag = {}
        self.daten_timer = None
        self.fw_ok = INTEL != 'fail'

    def cc(self, op, params=b'\0'):
        self.r.ev_queue.append(bytes([0x0E, 3 + len(params), 1, op & 0xFF, op >> 8]) + params)
        self.r.pump()

    def vend(self, sub, rest):
        self.r.ev_queue.append(bytes([0xFF, 1 + len(rest), sub]) + rest)
        self.r.pump()

    def tlv_version(self):
        def t(typ, val): return bytes([typ, len(val)]) + val
        betrieb = (self.stufe >= (2 if INTEL == 'tlv2' else 1))
        zw = (INTEL == 'tlv2' and self.stufe == 1)
        img = 3 if betrieb else (2 if zw else 1)
        variant = 0x1e if INTEL == 'tlv2' else 0x19
        o = b'\0'
        o += t(0x10, struct.pack('<I', 0x310)) + t(0x11, struct.pack('<I', 0x310))
        o += t(0x12, struct.pack('<I', (variant << 16) | (0x37 << 8))) + t(0x13, struct.pack('<I', 0))
        o += t(0x1c, bytes([img])) + t(0x28, b'\0') + t(0x2e, b'\0') + t(0x2f, b'\0')
        if INTEL == 'tlv2': o += t(0x50, b'abc')
        return o

    def handle(self, op, par):
        log.warning('INTEL op %04x len %d', op, len(par))
        if op == 0xFC05:
            if INTEL == 'legacy':
                fwv = 0x23 if self.stufe else 0x06
                self.cc(op, bytes([0, 0x37, 0x12, 0, fwv, 1, 0, 0, 0, 0]))
            else:
                self.cc(op, self.tlv_version())
        elif op == 0xFC0D:
            self.cc(op, bytes([0, 0, 0, 0, 0x34, 0x12]) + bytes(17))
        elif op == 0xFC09:
            typ = par[0]
            self.frag[typ] = self.frag.get(typ, 0) + len(par) - 1
            if typ == 0x01:
                if len(par) - 1 > 252 or (len(par) - 1) % 4: log.warning('FEHLER: Datenstueck %d', len(par) - 1)
                loop = asyncio.get_event_loop()
                if self.daten_timer: self.daten_timer.cancel()
                self.daten_timer = loop.call_later(0.4, lambda: self.vend(0x06, bytes([0 if self.fw_ok else 1, 0x09, 0xFC, 0])))
            self.cc(op)
        elif op == 0xFC01:
            self.cc(op)
            log.warning('Intel Reset %r; Fragmente %r', par.hex(), self.frag)
            if par[0] == 0 and par[3] == 1:
                self.stufe += 1
                self.frag = {}
                asyncio.get_event_loop().call_later(0.3, lambda: self.vend(0x02, bytes(8)))
        else:
            self.cc(op)

class Redir:
    def __init__(self, reader, writer, controller):
        self.r, self.w = reader, writer
        self.controller = controller
        self.int_active = False
        self.bulk_pending = []      # (id, laenge)
        self.acl_queue = []
        self.ev_queue = []
        self.alt = 0
        self.iso_task = None
        self.sco_handle = None
        self.sco_rx = bytearray()
        self.sco_datei = open(os.environ.get('SCOAUS', '/tmp/sco_hin.raw'), 'wb')
        self.ton_n = 0
        controller.host = self
        self.intel = IntelSim(self) if INTEL else None
        self.rtl = RealtekSim(self) if REALTEK else None

    # --- Bumble -> Gast ---
    def on_packet(self, data: bytes):
        t, body = data[0], data[1:]
        if t == 4:
            if body[0] == 0x2C and body[2] == 0:
                self.sco_handle = body[3] | (body[4] << 8)
                log.warning('SCO steht, Handle %d', self.sco_handle)
            if body[0] == 0x05 and self.sco_handle is not None and (body[3] | (body[4] << 8)) == self.sco_handle:
                log.warning('SCO getrennt')
                self.sco_handle = None
            self.ev_queue.append(body)
        elif t == 2:
            self.acl_queue.append(body)
        self.pump()

    # --- Sprachkanal ---
    def endpunkte_melden(self):
        types = bytearray([255] * 32); ivl = bytearray(32); ifs = bytearray(32); mps = [0] * 32
        types[0] = 0; mps[0] = 64; types[16] = 0; mps[16] = 64
        types[1 + 16] = 3; ivl[1 + 16] = 1; mps[1 + 16] = 16     # 0x81
        types[2 + 16] = 2; mps[2 + 16] = 64                      # 0x82
        types[2] = 2; mps[2] = 64                                # 0x02
        if self.alt:
            types[3 + 16] = 1; ivl[3 + 16] = 1; ifs[3 + 16] = 1; mps[3 + 16] = SCO_MPS[self.alt]
            types[3] = 1; ivl[3] = 1; ifs[3] = 1; mps[3] = SCO_MPS[self.alt]
        self.send(EP_INFO, 0, bytes(types) + bytes(ivl) + bytes(ifs) + struct.pack('<32H', *mps))

    async def iso_lauf(self):
        """Eingang: 1-kHz-Ton (Rechteck) als SCO-Pakete, ein isochrones Paket je Millisekunde."""
        loop = asyncio.get_running_loop()
        start = loop.time(); gesendet = 0; nr = 0; puf = bytearray()
        while True:
            await asyncio.sleep(0.008)
            soll = int((loop.time() - start) * 1000)
            while gesendet < soll:
                m = SCO_MPS[self.alt] or 17
                if self.sco_handle is not None:
                    while len(puf) < m:
                        daten = bytearray()
                        for i in range(24):
                            daten += struct.pack('<h', 6000 if ((self.ton_n // 4) & 1) else -6000)
                            self.ton_n += 1
                        puf += struct.pack('<HB', self.sco_handle, len(daten)) + daten
                    d = bytes(puf[:m]); del puf[:m]
                else:
                    d = b''
                self.send(ISO_PACKET, nr, struct.pack('<BBH', 0x83, 0, len(d)) + d)
                gesendet += 1; nr += 1

    def sco_heraus(self, d):
        self.sco_rx += d
        while len(self.sco_rx) >= 3:
            h = self.sco_rx[0] | (self.sco_rx[1] << 8); n = self.sco_rx[2]
            if h != self.sco_handle:
                del self.sco_rx[0]; continue
            if len(self.sco_rx) < 3 + n: break
            self.sco_datei.write(bytes(self.sco_rx[3:3 + n])); self.sco_datei.flush()
            del self.sco_rx[:3 + n]

    def send(self, typ, ident, payload=b''):
        self.w.write(struct.pack(HDR, typ, len(payload), ident) + payload)

    def pump(self):
        while self.int_active and self.ev_queue:
            ev = self.ev_queue.pop(0)
            for i in range(0, len(ev), 16):
                ch = ev[i:i + 16]
                self.send(INTERRUPT_PACKET, 0, struct.pack('<BBH', 0x81, 0, len(ch)) + ch)
        while self.acl_queue and self.bulk_pending:
            ident, n = self.bulk_pending.pop(0)
            d = self.acl_queue.pop(0)[:n]
            self.send(BULK_PACKET, ident, struct.pack('<BBHIH', 0x82, 0, len(d), 0, 0) + d)

    async def run(self):
        caps = (1 << CAP_CONNECT_VERSION) | (1 << CAP_EP_INFO_MPS) | (1 << CAP_64IDS) | (1 << CAP_32BULK)
        self.w.write(struct.pack('<III', HELLO, 68, 0) + b'bttest dongle'.ljust(64, b'\0') + struct.pack('<I', caps))
        hdr = await self.r.readexactly(12)
        t, ln, _ = struct.unpack('<III', hdr)
        hello = await self.r.readexactly(ln)
        gcaps = struct.unpack_from('<I', hello, 64)[0] if ln >= 68 else 0
        log.warning('Gast-Hello: %r caps=%x', hello[:20], gcaps)
        ifi = struct.pack('<I', 2) + bytes([0, 1]) + bytes(30) + bytes([0xE0, 0xE0]) + bytes(30) + bytes([1, 1]) + bytes(30) + bytes([1, 1]) + bytes(30)
        self.send(INTERFACE_INFO, 0, ifi)
        self.endpunkte_melden()
        self.send(DEVICE_CONNECT, 0, struct.pack('<BBBBHHH', 2, 0xE0, 1, 1, 0x8087 if INTEL else (0x0BDA if REALTEK else 0x0A12), 0x0001, 0x8800))
        await self.w.drain()
        while True:
            hdr = await self.r.readexactly(HDRN)
            t, ln, ident = struct.unpack(HDR, hdr)
            p = await self.r.readexactly(ln) if ln else b''
            self.handle(t, ident, p)
            await self.w.drain()

    def handle(self, t, ident, p):
        if t == CONTROL_PACKET:
            ep, req, rt, st, val, idx, ln = struct.unpack_from('<BBBBHHH', p)
            data = p[10:]
            out = b''
            if rt == 0x80 and req == 6:     # GET_DESCRIPTOR
                typ = val >> 8
                if typ == 1: out = DEV_DESC
                elif typ == 2: out = CFG_DESC
                out = out[:ln]
            elif rt == 0x20 and req == 0 and self.intel and (struct.unpack_from('<H', data)[0] >> 10) == 0x3F:
                self.intel.handle(struct.unpack_from('<H', data)[0], data[3:])
            elif rt == 0x20 and req == 0 and self.rtl and self.rtl.handle(struct.unpack_from('<H', data)[0], data[3:]):
                pass
            elif rt == 0x20 and req == 0:   # HCI-Befehl
                self.controller.on_hci_packet(hci.HCI_Packet.from_bytes(b'\x01' + data))
            elif rt == 0x00 and req == 9:
                pass
            hd = struct.pack('<BBBBHHH', ep, req, rt, 0, val, idx, len(out))
            self.send(CONTROL_PACKET, ident, hd + out)
        elif t == START_INT:
            self.int_active = True
            self.send(INT_STATUS, ident, struct.pack('<BB', 0, p[0]))
            self.pump()
        elif t == STOP_INT:
            self.int_active = False
            self.send(INT_STATUS, ident, struct.pack('<BB', 0, p[0]))
        elif t == BULK_PACKET:
            ep, st, ln, sid, lnh = struct.unpack_from('<BBHIH', p)
            ln |= lnh << 16
            if ep & 0x80:
                self.bulk_pending.append((ident, ln))
                self.pump()
            else:
                data = p[10:]
                self.controller.on_hci_packet(hci.HCI_Packet.from_bytes(b'\x02' + data))
                self.send(BULK_PACKET, ident, struct.pack('<BBHIH', ep, 0, ln & 0xFFFF, 0, ln >> 16))
        elif t == CANCEL:
            self.bulk_pending = [b for b in self.bulk_pending if b[0] != ident]
        elif t == SET_CONFIGURATION:
            self.send(CONFIGURATION_STATUS, ident, struct.pack('<BB', 0, p[0]))
        elif t == GET_CONFIGURATION:
            self.send(CONFIGURATION_STATUS, ident, struct.pack('<BB', 0, 1))
        elif t == SET_ALT_SETTING:
            if p[0] == 1:
                self.alt = p[1]; self.endpunkte_melden()
                log.warning('Schnittstelle 1, Alternative %d', self.alt)
            self.send(ALT_SETTING_STATUS, ident, struct.pack('<BBB', 0, p[0], p[1]))
        elif t == START_ISO:
            self.send(ISO_STATUS, ident, struct.pack('<BB', 0, p[0]))
            if p[0] & 0x80 and not self.iso_task:
                self.iso_task = asyncio.get_running_loop().create_task(self.iso_lauf())
        elif t == STOP_ISO:
            if p[0] & 0x80 and self.iso_task:
                self.iso_task.cancel(); self.iso_task = None
            self.send(ISO_STATUS, ident, struct.pack('<BB', 0, p[0]))
        elif t == ISO_PACKET:
            self.sco_heraus(p[4:])
        elif t == GET_ALT_SETTING:
            self.send(ALT_SETTING_STATUS, ident, struct.pack('<BBB', 0, p[0], 0))
        elif t in (RESET, 24):
            pass
        else:
            log.warning('unbehandelter usbredir-Typ %d', t)


async def main():
    path = sys.argv[1]
    peer_script = sys.argv[2] if len(sys.argv) > 2 else None
    link = LocalLink()
    controller = DongleController('dongle', link=link, public_address='00:11:22:33:44:55')
    controller.random_address = controller.public_address   # Testaufbau: LocalLink nutzt fuer LE die Zufallsadresse als Absender
    controller.le_features &= ~int(hci.LeFeatureMask.LE_EXTENDED_ADVERTISING)   # Legacy-Berichte wie ein einfacher Adapter
    if peer_script:
        spec = importlib.util.spec_from_file_location('peer', peer_script)
        mod = importlib.util.module_from_spec(spec); spec.loader.exec_module(mod)
        asyncio.get_event_loop().create_task(mod.start(link))
    if os.path.exists(path): os.unlink(path)

    async def on_conn(r, w):
        log.warning('QEMU verbunden')
        try:
            await Redir(r, w, controller).run()
        except asyncio.IncompleteReadError:
            log.warning('QEMU getrennt')
    srv = await asyncio.start_unix_server(on_conn, path)
    async with srv:
        await srv.serve_forever()

asyncio.run(main())
