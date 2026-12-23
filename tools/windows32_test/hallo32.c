/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <windows.h>
void __stdcall start(void) {
    HANDLE o = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD n;
    const char* t = "Hallo aus 32-Bit-Windows!\r\n";
    WriteFile(o, t, lstrlenA(t), &n, 0);
    char* c = GetCommandLineA();
    WriteFile(o, c, lstrlenA(c), &n, 0);
    WriteFile(o, "\r\n", 2, &n, 0);
    DWORD tk = GetTickCount(); (void)tk;
    HANDLE h = GetProcessHeap();
    char* p = HeapAlloc(h, 0, 100);
    if (p) { lstrcpyA(p, "Heap ok\r\n"); WriteFile(o, p, lstrlenA(p), &n, 0); }
    ExitProcess(7);
}
