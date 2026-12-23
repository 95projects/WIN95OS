/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Schicht: Infoprogramm (Paket WINDOWS.PKG). Laeuft selbst in der Windows-Schicht und zeigt, was sie meldet. */
#include <windows.h>
#include <stdio.h>
int main(void) {
    SYSTEM_INFO si; GetNativeSystemInfo(&si);
    OSVERSIONINFOA v; ZeroMemory(&v, sizeof v); v.dwOSVersionInfoSize = sizeof v;
    char cwd[MAX_PATH]; GetCurrentDirectoryA(sizeof cwd, cwd);
    printf("Windows-Schicht von Win95OS\n");
    printf("  Architektur : x64 (%lu Prozessoren)\n", (unsigned long)si.dwNumberOfProcessors);
    printf("  Aktuelles Verzeichnis: %s\n", cwd);
    printf("\nWas die Schicht ausfuehrt:\n");
    printf("  - x64-Programme (PE32+, Konsole und Fenster), .EXE per Doppelklick im Explorer oder 'run'\n");
    printf("  - eigene Welt je Programm unter C:\\DATEN\\<Name>\\WINDOWS (Laufwerk Z: = Win95OS C:)\n");
    printf("Nicht ausgefuehrt: 32-Bit-Programme (PE32), DLL-Dateien, Treiber.\n");
    return 0;
}
