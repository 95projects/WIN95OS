/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PRUEFSUMME_EFI_H
#define PRUEFSUMME_EFI_H

/*
 * Win95OS — Pruefsummen-Dialog (gemeinsam fuer bootx64.c und bootmgr.c).
 *
 * "Der Nutzer hat das letzte Wort": eine Datei, die nicht zu ihrer
 * Pruefsumme passt, wird NIE still blockiert. Der Dialog zeigt sofort und
 * vollstaendig, was los ist (keine "Details >>"-Stufe, kein Zeiger noetig:
 * der Bootloader soll nicht noch mehr Eingabe-Logik bekommen), und
 * wartet unbegrenzt auf eine Taste. Nichts laeuft von selbst weiter.
 *
 * Voraussetzung: <efi.h>/<efilib.h> und "pruefsumme.h" sind schon
 * eingebunden.
 */

#define PSD_STARTEN      1   /* S: trotzdem starten */
#define PSD_AKTUALISIEREN 2  /* A: Summe erneuern (Datei ist absichtlich so), dann starten */
#define PSD_SICHERUNG    3   /* B: Sicherung nehmen */
#define PSD_ABBRECHEN    4   /* Esc: zurueck / Neustart */

/* Bildschirm leeren. ClearScreen allein reicht nicht: Wechselt der Loader die GOP-Aufloesung
 * (SetMode), passt das Zeichenraster der OVMF-Konsole nicht mehr zum Bildschirm, ClearScreen
 * scheitert still und der schon gedruckte Loader-Text bleibt stehen. Deshalb zuerst den
 * Bildschirm ueber GOP selbst schwarz fuellen, danach ClearScreen (setzt das Raster der
 * Konsole zurueck) und den Cursor nach oben links. */
static void psd_leeren(void) {
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = NULL;
    EFI_GUID gg = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    if (!EFI_ERROR(uefi_call_wrapper(BS->LocateProtocol, 3, &gg, NULL, (void**)&gop)) && gop
        && gop->Mode && gop->Mode->Info) {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL schwarz = { 0, 0, 0, 0 };
        uefi_call_wrapper(gop->Blt, 10, gop, &schwarz, EfiBltVideoFill, 0, 0, 0, 0,
                          (UINTN)gop->Mode->Info->HorizontalResolution,
                          (UINTN)gop->Mode->Info->VerticalResolution, 0);
    }
    uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);
    uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, 0, 0);
}

static int psd_taste(void) {
    for (;;) {
        UINTN idx;
        uefi_call_wrapper(BS->WaitForEvent, 3, 1, &ST->ConIn->WaitForKey, &idx);
        EFI_INPUT_KEY k;
        if (EFI_ERROR(uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, &k))) continue;
        if (k.ScanCode == 0x17) return 27;            /* Esc */
        if (k.UnicodeChar == 27) return 27;
        if (k.UnicodeChar == L's' || k.UnicodeChar == L'S') return 'S';
        if (k.UnicodeChar == L'a' || k.UnicodeChar == L'A') return 'A';
        if (k.UnicodeChar == L'b' || k.UnicodeChar == L'B') return 'B';
    }
}

/* datei/sumdatei: Anzeigenamen (z.B. L"\\kernel.bin"), soll_da=1 wenn die Summe
 * lesbar war (sonst "unlesbar"), sicherung_ok=1 bietet B an, aktualisieren_ok=1 bietet A an. */
static int psd_zeigen(const CHAR16* datei, const CHAR16* sumdatei, int soll_da,
                      const struct ps_summe* soll, const struct ps_summe* ist,
                      int sicherung_ok, int aktualisieren_ok) {
    psd_leeren();
    Print(L"=== Pruefsummen-Warnung ===\n\n");
    if (soll_da) {
        Print(L"Die Datei %s passt nicht zu ihrer Pruefsumme (%s).\n\n", datei, sumdatei);
        Print(L"  Erwartet: %lu Bytes, CRC-32 %08X\n", soll->groesse, soll->crc);
        Print(L"  Gefunden: %lu Bytes, CRC-32 %08X\n\n", ist->groesse, ist->crc);
    } else {
        Print(L"Die Pruefsummen-Datei %s ist vorhanden, aber unlesbar.\n", sumdatei);
        Print(L"Die Datei %s kann deshalb nicht geprueft werden.\n\n", datei);
        Print(L"  Gefunden: %lu Bytes, CRC-32 %08X\n\n", ist->groesse, ist->crc);
    }
    Print(L"Moegliche Ursachen: die Datei ist beschaedigt (Schreibfehler, abgebrochenes\n"
          L"Kopieren, Datentraeger-Fehler) - oder sie wurde absichtlich geaendert bzw.\n"
          L"ersetzt, ohne die Pruefsumme zu erneuern.\n"
          L"Ein Start kann trotzdem gelingen, aber auch abstuerzen oder haengen.\n\n");
    Print(L"  S    Trotzdem starten\n");
    if (aktualisieren_ok)
        Print(L"  A    Die Datei ist so gewollt: Pruefsumme erneuern und starten\n");
    if (sicherung_ok)
        Print(L"  B    Letzte funktionierende Version (Sicherung) starten\n");
    Print(L"  Esc  Abbrechen (zurueck zum Menue bzw. Neustart)\n\n");
    Print(L"Es geschieht nichts, bis Sie eine Taste druecken.\n");
    for (;;) {
        int t = psd_taste();
        if (t == 'S') return PSD_STARTEN;
        if (t == 'A' && aktualisieren_ok) return PSD_AKTUALISIEREN;
        if (t == 'B' && sicherung_ok) return PSD_SICHERUNG;
        if (t == 27) return PSD_ABBRECHEN;
    }
}

#endif /* PRUEFSUMME_EFI_H */
