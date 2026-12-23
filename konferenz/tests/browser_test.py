# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import asyncio
from playwright.async_api import async_playwright
async def main():
    async with async_playwright() as p:
        b = await p.chromium.launch(args=["--use-fake-ui-for-media-stream","--use-fake-device-for-media-stream","--ignore-certificate-errors"])
        c = await b.new_context(ignore_https_errors=True, permissions=["camera","microphone"])
        pg = await c.new_page()
        await pg.goto("https://127.0.0.1:8443/")
        await pg.fill("#raum","test"); await pg.fill("#name","chrom")
        await pg.click("#los")
        await asyncio.sleep(100)
        print(await pg.inner_text("#status"))
        await pg.screenshot(path="/tmp/ktest/shot3.png")
        await b.close()
asyncio.run(main())
