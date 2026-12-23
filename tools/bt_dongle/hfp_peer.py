#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Nachgebildete Freisprech-Uhr (Bluetooth Classic, HFP "Hands-Free") fuer Tests mit dongle.py.
Aufruf: dongle.py <unix-socket> hfp_peer.py      Adresse ist ein erfundener Platzhalter.
HFP_STEUER=Datei: Zeilen darin werden als AT-Befehl an Win95OS geschickt (z. B. ATA, AT+CHUP, ATD123;)."""
import asyncio, os
from bumble import hci, rfcomm, hfp
from bumble.controller import Controller
from bumble.device import Device, DeviceConfiguration
from bumble.hci import Address
from bumble.host import Host
from bumble.keys import MemoryKeyStore, JsonKeyStore
from bumble.pairing import PairingConfig, PairingDelegate
from bumble.transport.common import AsyncPipeSink


def sagen(*a):
    print('[hfp]', *a, flush=True)


async def steuerung(protokoll):
    pfad = os.environ.get('HFP_STEUER', '/tmp/hfp.steuer')
    gelesen = 0
    while True:
        await asyncio.sleep(0.3)
        try:
            zeilen = open(pfad).read().splitlines()
        except FileNotFoundError:
            continue
        for z in zeilen[gelesen:]:
            sagen('sende', z)
            try:
                await protokoll.execute_command(z, timeout=3)
                sagen('OK')
            except Exception as e:
                sagen('Fehler', e)
        gelesen = len(zeilen)


async def start(link):
    controller = Controller('hfp', link=link, public_address='F0:F1:F2:F3:F4:F6')
    controller.cod = 0x200404                       # Audio / Headset
    config = DeviceConfiguration(name='Test-Uhr Ton', address=Address('F0:F1:F2:F3:F4:F6'), classic_enabled=True,
                                 class_of_device=0x200404)
    device = Device(config=config, host=Host(controller, AsyncPipeSink(controller)))
    ablage = os.environ.get('HFP_SCHLUESSEL')      # Datei: Kopplung ueberdauert den Neustart dieses Skripts
    device.keystore = JsonKeyStore('hfp', ablage) if ablage else MemoryKeyStore()
    device.pairing_config_factory = lambda c: PairingConfig(sc=False, mitm=False, bonding=True,
                                                            delegate=PairingDelegate(PairingDelegate.NO_OUTPUT_NO_INPUT))
    cfg = hfp.HfConfiguration(supported_hf_features=[hfp.HfFeature.CLI_PRESENTATION_CAPABILITY, hfp.HfFeature.ENHANCED_CALL_STATUS],
                              supported_hf_indicators=[], supported_audio_codecs=[hfp.AudioCodec.CVSD])

    def angenommen(dlc):
        sagen('RFCOMM offen')
        p = hfp.HfProtocol(dlc, cfg)
        p.on('ag_indicator', lambda i: sagen('Anzeige', i.indicator.value if hasattr(i.indicator, 'value') else i.indicator, i.current_status))
        p.on('ring', lambda: sagen('RING'))
        p.on('cli_notification', lambda c: sagen('Anrufer', c.number))
        asyncio.get_running_loop().create_task(p.run())
        asyncio.get_running_loop().create_task(steuerung(p))

    server = rfcomm.Server(device)
    kanal = server.listen(angenommen, channel=7)
    device.sdp_service_records = {0x10001: hfp.make_hf_sdp_records(0x10001, kanal, cfg)}
    device.on('connection', lambda c: (sagen('verbunden'), c.on('disconnection', lambda r: sagen('getrennt', r)),
                                       c.on('pairing', lambda *a: sagen('gekoppelt')),
                                       c.on('pairing_failure', lambda r: sagen('Kopplung fehlgeschlagen', r))))

    async def ton_annehmen(connection):
        sagen('Sprachkanal angefragt')
        try:
            p = hfp.ESCO_PARAMETERS[hfp.DefaultCodecParameters.ESCO_CVSD_S3]
            await device.send_async_command(hci.HCI_Enhanced_Accept_Synchronous_Connection_Request_Command(
                bd_addr=connection.peer_address, **p.asdict()))
            sagen('Sprachkanal angenommen')
        except Exception as e:
            sagen('Sprachkanal Fehler', repr(e))

    device.on('sco_request', lambda c, t: asyncio.get_running_loop().create_task(ton_annehmen(c)))
    await device.power_on()
    await device.set_discoverable(True)
    await device.set_connectable(True)
    sagen('bereit, Kanal', kanal)
