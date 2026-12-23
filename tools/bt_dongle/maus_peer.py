# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Nachgebildete LE-Maus (HID over GATT) als Gegenprobe
import asyncio, struct
from bumble.controller import Controller
from bumble.device import Device
from bumble.host import Host
from bumble.hci import Address
from bumble.gatt import Service, Characteristic, Descriptor
from bumble.pairing import PairingConfig, PairingDelegate
from bumble.transport.common import AsyncPipeSink
from bumble.core import AdvertisingData, UUID
from bumble.keys import MemoryKeyStore

MAP = bytes([0x05,0x01,0x09,0x02,0xA1,0x01,0x85,0x01,0x09,0x01,0xA1,0x00,0x05,0x09,0x19,0x01,0x29,0x03,0x15,0x00,0x25,0x01,0x95,0x03,0x75,0x01,0x81,0x02,
             0x95,0x01,0x75,0x05,0x81,0x03,0x05,0x01,0x09,0x30,0x09,0x31,0x15,0x81,0x25,0x7F,0x75,0x08,0x95,0x02,0x81,0x06,0xC0,0xC0])
def sagen(*a): print('[maus]', *a, flush=True)

async def start(link):
    c = Controller('maus', link=link)
    d = Device(name='Testmaus', address=Address('F0:F1:F2:F3:F4:F6'), host=Host(c, AsyncPipeSink(c)))
    d.keystore = MemoryKeyStore()
    rep = Characteristic(UUID.from_16_bits(0x2A4D), Characteristic.Properties.READ | Characteristic.Properties.NOTIFY, Characteristic.READABLE, bytes(3),
                         [Descriptor(UUID.from_16_bits(0x2908), Descriptor.READABLE, bytes([1, 1]))])
    d.add_service(Service(UUID.from_16_bits(0x1812), [
        Characteristic(UUID.from_16_bits(0x2A4A), Characteristic.Properties.READ, Characteristic.READABLE, bytes([0x11,0x01,0,2])),
        Characteristic(UUID.from_16_bits(0x2A4B), Characteristic.Properties.READ, Characteristic.READABLE, MAP),
        rep]))
    d.pairing_config_factory = lambda x: PairingConfig(sc=True, mitm=False, bonding=True, delegate=PairingDelegate(PairingDelegate.NO_OUTPUT_NO_INPUT))
    verb = []
    d.on('connection', lambda x: (sagen('verbunden'), verb.append(x), x.on('pairing', lambda *a: sagen('gekoppelt'))))
    await d.power_on()
    d.advertising_data = bytes(AdvertisingData([(AdvertisingData.FLAGS, bytes([6])), (AdvertisingData.INCOMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS, bytes([0x12,0x18])),
                                                (AdvertisingData.APPEARANCE, bytes([0xC2,0x03])), (AdvertisingData.COMPLETE_LOCAL_NAME, b'Testmaus')]))
    await d.start_advertising(auto_restart=True)
    sagen('wirbt')
    async def bewegen():
        while True:
            await asyncio.sleep(1)
            if verb:
                await d.notify_subscribers(rep, struct.pack('<Bbb', 0, 4, 2))
    asyncio.get_running_loop().create_task(bewegen())
