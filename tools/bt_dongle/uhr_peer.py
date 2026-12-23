# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Nachgebildete Retro Watch (Bluetooth LE, Protokoll 1 nach docs/protokoll-v1.md im Uhr-Repo) als Gegenstelle fuer dongle.py.
Aufruf: dongle.py <unix-socket> uhr_peer.py      Adresse ist ein erfundener Platzhalter.
UHR_FEHLTEST=1: vor jeder Antwort erst ein Rahmen mit falscher Pruefsumme, einer mit unbekanntem Typ, einer mit Version 2.
UHR_FIRMWARE=<Pfad zu build/wirt aus dem Uhr-Repo, "make wirt">: die Bytes gehen an die echte Firmware-Logik,
ihre Antworten zurueck an Win95OS; die nachgebildete Logik hier ist dann aus."""
import asyncio, os, struct, sys

from bumble.controller import Controller
from bumble.device import Device
from bumble.host import Host
from bumble.hci import Address
from bumble.gatt import Service, Characteristic, CharacteristicValue
from bumble.pairing import PairingConfig, PairingDelegate
from bumble.transport.common import AsyncPipeSink
from bumble.core import AdvertisingData, UUID
from bumble.keys import MemoryKeyStore, JsonKeyStore

DIENST = '8519cb0e-d7a4-4c31-9d5d-3b2d9a730aba'
SCHREIBEN = '880a34cf-5ac8-4141-9892-09f94884eb7a'
MELDEN = '82cd4839-644f-4eea-8ec5-acbf28f8cd1e'


def sagen(*a):
    print('[uhr]', *a, flush=True)


def crc16(d):
    c = 0xFFFF
    for b in d:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


def rahmen(typ, nutz, version=1, kaputt=False):
    f = bytes([version, typ, len(nutz)]) + nutz
    return b'\xa5' + f + struct.pack('<H', crc16(f) ^ (0x5A5A if kaputt else 0))


class Uhr:
    def __init__(self, device):
        self.device = device
        self.puffer = bytearray()
        self.zeit = bytes([27, 1, 1, 0, 0, 0])
        self.wecker = bytes([1, 1, 6, 30, 0x1F, 1])
        self.mtu_teil = 20
        self.schlange = asyncio.Queue()
        self.notify = None
        self.firmware = None
        self.verbindung = None

    async def firmware_starten(self, pfad):
        self.firmware = await asyncio.create_subprocess_exec(pfad, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE)
        asyncio.get_running_loop().create_task(self.firmware_lesen())
        sagen('Firmware-Logik laeuft:', pfad)

    async def firmware_lesen(self):
        while True:
            b = await self.firmware.stdout.read(200)
            if not b:
                return
            sagen('Firmware antwortet', b.hex())
            self.schlange.put_nowait((self.verbindung, b))

    def schreiben(self, connection, value):
        sagen('Stueck empfangen:', len(value), 'Byte', value.hex())
        self.mtu_teil = max(20, connection.att_mtu - 3)
        self.verbindung = connection
        if self.firmware:
            self.firmware.stdin.write(value)
            return
        self.puffer += value
        while self.puffer:
            if self.puffer[0] != 0xA5:
                del self.puffer[0]; continue
            if len(self.puffer) < 4:
                return
            n = self.puffer[3]
            if n > 65:
                sagen('zu lang, verworfen'); self.puffer.clear(); return
            if len(self.puffer) < 6 + n:
                return
            f = bytes(self.puffer[1:4 + n]); soll = struct.unpack_from('<H', self.puffer, 4 + n)[0]
            del self.puffer[:6 + n]
            if crc16(f) != soll:
                sagen('FALSCHE PRUEFSUMME'); continue
            self.verarbeiten(f[1], f[3:], connection)

    def verarbeiten(self, typ, nutz, connection):
        art = typ | 0x80
        if typ == 1:
            self.zeit = bytes(nutz); sagen('ZEIT_SETZEN', list(nutz)); antwort = b''
        elif typ == 2:
            sagen('ZEIT_LESEN'); antwort = self.zeit
        elif typ == 3:
            sagen('MELDUNG prio', nutz[0], repr(nutz[1:].decode('ascii', 'replace'))); antwort = b''
        elif typ == 4:
            sagen('WECKER_SETZEN', nutz.hex())
            if nutz[0] > 1:
                art, antwort = 0xFF, bytes([4, 5])
            else:
                self.wecker = bytes(nutz); antwort = b''
        elif typ == 5:
            sagen('WECKER_LESEN'); antwort = self.wecker
        elif typ == 6:
            sagen('STOPPUHR_STATUS'); antwort = bytes([1, 0, 1, 23, 40])
        else:
            sagen('unbekannter Typ', typ); art, antwort = 0xFF, bytes([typ, 2])
        if os.environ.get('UHR_FEHLTEST'):
            for f in (rahmen(art, antwort, kaputt=True), rahmen(99, b'x'), rahmen(art, antwort, version=2)):
                self.schlange.put_nowait((connection, f))
        self.schlange.put_nowait((connection, rahmen(art, antwort)))

    async def sender(self):
        while True:
            connection, f = await self.schlange.get()
            for i in range(0, len(f), self.mtu_teil):
                await asyncio.sleep(0.03)
                await self.device.notify_subscriber(connection, self.notify, f[i:i + self.mtu_teil])


async def start(link):
    controller = Controller('uhr', link=link)
    device = Device(name='Retro Watch', address=Address('F0:F1:F2:F3:F4:F5'), host=Host(controller, AsyncPipeSink(controller)))
    ks = os.environ.get('UHR_SCHLUESSEL')     # Datei: Schluessel ueberleben einen Neustart der Gegenstelle (Test Wiederverbinden)
    device.keystore = JsonKeyStore('uhr', ks) if ks else MemoryKeyStore()
    uhr = Uhr(device)
    wr = Characteristic(SCHREIBEN, Characteristic.Properties.WRITE | Characteristic.Properties.WRITE_WITHOUT_RESPONSE,
                        Characteristic.WRITE_REQUIRES_ENCRYPTION, CharacteristicValue(write=uhr.schreiben))
    nt = Characteristic(MELDEN, Characteristic.Properties.NOTIFY, Characteristic.READABLE, b'')
    uhr.notify = nt
    device.add_service(Service(DIENST, [wr, nt]))
    device.pairing_config_factory = lambda c: PairingConfig(sc=True, mitm=False, bonding=True,
                                                            delegate=PairingDelegate(PairingDelegate.NO_OUTPUT_NO_INPUT))
    device.on('connection', lambda c: (sagen('verbunden'), c.on('disconnection', lambda r: sagen('getrennt', r)),
                                       c.on('pairing', lambda *a: sagen('gekoppelt')),
                                       c.on('pairing_failure', lambda r: sagen('Kopplung fehlgeschlagen', r))))
    if os.environ.get('UHR_FIRMWARE'):
        await uhr.firmware_starten(os.environ['UHR_FIRMWARE'])
    await device.power_on()
    device.advertising_data = bytes(AdvertisingData([(AdvertisingData.FLAGS, bytes([6])),
        (AdvertisingData.COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS, bytes(UUID(DIENST)))]))
    device.scan_response_data = bytes(AdvertisingData([(AdvertisingData.COMPLETE_LOCAL_NAME, b'Retro Watch')]))
    await device.start_advertising(auto_restart=True)
    asyncio.get_running_loop().create_task(uhr.sender())
    sagen('wirbt')
