/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Win95OS Bootmanager (BOOTMGR.EFI)
 *
 * Eigenstaendiges EFI-Programm, getrennt von boot/bootx64.c. Wird
 * spaeter das eigentliche NVRAM-Standardziel (siehe
 * installer_boot.h, Installer-Schritt 7) — zeigt ein Textmenue mit
 * eigenen Win95OS-Startoptionen sowie erkannten fremden
 * EFI-Bootloadern auf anderen ESPs an und chainlaedt die Wahl per
 * LoadImage()/StartImage().
 *
 * Stand (Schritt 2+3+4 von BOOTMANAGER_STATUS.md):
 *   - Schritt 2: echtes Textmenue (Pfeiltasten hoch/runter, Enter
 *     bestaetigt, Timeout mit hervorgehobenem Default-Eintrag, der
 *     durch jeden Tastendruck abgebrochen wird — Standardverhalten
 *     wie bei GRUB/den meisten Bootmanagern).
 *   - Schritt 3: echtes Chainload der eigenen Win95OS-Option
 *     (LoadImage()+StartImage() auf \EFI\WIN95OS\BOOTX64.EFI auf der
 *     eigenen ESP, ueber FileDevicePath() — dasselbe Muster wie
 *     bootx64.c es fuer den NVRAM-Boot-Eintrag selbst verwendet).
 *   - Schritt 4: Suche nach fremden EFI-Bootloadern auf ALLEN
 *     sichtbaren Datentraegern (ausser dem eigenen), anhand einer
 *     kleinen Liste bekannter Pfade (Windows Boot Manager, GRUB unter
 *     ubuntu/fedora/debian) plus einem generischen Fallback
 *     (\EFI\BOOT\BOOTX64.EFI = "Unbekanntes System"), falls keiner
 *     der bekannten Pfade passte. Rein lesend — es wird nie etwas an
 *     einem fremden Datentraeger veraendert oder geloescht.
 *
 *   - Schritt 5: Abgesicherter Modus / Offline-Modus jetzt echt
 *     waehlbar. Vor dem Chainload der eigenen Win95OS-Option wird
 *     \EFI\WIN95OS\BOOTMODUS.REQ mit einer einzigen ASCII-Ziffer
 *     ('1' bzw. '2') geschrieben; bootx64.c liest sie vor
 *     ExitBootServices (lies_bootmodus_marker()) und reicht sie im
 *     boot_info an den Kernel weiter. Die Datei gilt nur fuer diesen
 *     einen Start und wird vom Bootloader sofort wieder geloescht —
 *     kein dauerhafter Zustand, jeder Boot geht wieder durch das
 *     Bootmanager-Menue mit dem Normal-Default. Kernel-seitige
 *     Auswertung (keine ELFs, kein C:\TREIBER im abgesicherten und
 *     offline Modus, zusaetzlich kein Netzwerk im Offline-Modus)
 *     siehe kernel/kernel.c und kernel/programme.c.
 *
 *   - Schritt 6: an installer_boot.h/.c angeschlossen — wird beim
 *     Bootfaehig-Machen einer Zielplatte zusammen mit BOOTX64.EFI mit
 *     kopiert (EFI\WIN95OS\BOOTMGR.EFI), und der NVRAM-Boot-Eintrag
 *     sowie die firmware-weite Rueckfalldatei EFI\BOOT\BOOTX64.EFI
 *     zeigen jetzt auf/enthalten den Bootmanager statt direkt den
 *     Kernel-Bootloader (siehe boot/bootx64.c, process_setboot_request()).
 *     Auch ins normale Boot-Image (win95os.img) aufgenommen, dort aber
 *     ungenutzt — das Live-Medium bootet weiterhin direkt BOOTX64.EFI.
 *
 *   - Schritt 7: Timeout und Standardeintrag sind jetzt editierbar und
 *     werden dauerhaft auf der eigenen ESP gespeichert
 *     (\EFI\WIN95OS\BOOTMGR.CFG, zwei rohe Bytes: Timeout in Sekunden,
 *     Index des Standardeintrags — siehe bootmgr_cfg_lesen()/
 *     -schreiben()). Im Menue: Taste 'S' merkt sich den aktuell
 *     markierten Eintrag als neuen Standard, Taste 'T' schaltet den
 *     Timeout durch eine feste Werteliste (5/10/20/30/60s). Fehlt die
 *     Datei (z.B. frisch installiertes System), gelten die bisherigen
 *     Festwerte (10s, Eintrag 0 = "Win95OS normal starten") unveraendert
 *     weiter.
 *
 * "Live-Medium" wurde bewusst NICHT als eigener Menuepunkt gebaut:
 * die Live/Installiert-Entscheidung (installer.h/setup.c,
 * PHASE9_PLAN.md Abschnitt 9) passiert bereits INNERHALB des Kernels
 * beim ersten Boot (Startauswahl-Fenster) — ein zusaetzlicher
 * Bootmanager-Menuepunkt dafuer wuerde denselben Kernel/dieselbe
 * BOOTX64.EFI erneut anbieten und nur zwei Entscheidungspunkte fuer
 * dieselbe Sache schaffen. Siehe BOOTMANAGER_STATUS.md fuer die
 * Begruendung.
 *
 */

#include <efi.h>
#include <efilib.h>
#include "pruefsumme.h"
#include "pruefsumme_efi.h"
#include "sicherung_efi.h"
#define EXF_MIT_DISKPART
#define EXF_SCHREIBEN      /* Nov 2026: exFAT-Laufwerke auch schreibend (Rettungsfunktionen bei "EFI + exFAT") */
#include "exfat_efi.h"
#include "../kernel/fat32.h"
#include "../kernel/scandisk.h"

/* ---- Sprache des Bootmanagers ---------------------------------------------------------------------------
 * Der Quelltext enthaelt die deutschen Texte. T(L"...") ersetzt sie zur Laufzeit durch die englische Fassung
 * aus bootmgr_en.h (generierte Tabelle, Schluessel = deutscher Text), solange die Sprache Englisch ist. Ein Text
 * ohne Tabelleneintrag bleibt unveraendert (Befehlsnamen, Dateipfade, Fachbegriffe). Standard: English
 * (International). Die Wahl wird in BOOTMGR.CFG (Version 3) gespeichert, Taste L bzw. Knopf "Language" im Menue.
 * Beschriftungen der Menueeintraege bleiben intern deutsch (ihr Hash identifiziert den Standardeintrag in
 * BOOTMGR.CFG und BOOTEINTR.CFG sprachunabhaengig) und werden erst bei der Anzeige uebersetzt. */
static int bm_sprache_de = 0;   /* 0 = English (International), 1 = Deutsch */
#include "bootmgr_en.h"
static const CHAR16* bm_t(const CHAR16* de) {
    if (!bm_sprache_de && de && de[0]) {
        for (UINTN i = 0; i < BM_TAB_ANZAHL; i++) {
            const CHAR16* a = de; const CHAR16* b = bm_tab[i].de;
            while (*a && *a == *b) { a++; b++; }
            if (*a == 0 && *b == 0) return bm_tab[i].en;
        }
    }
    return de;
}
#define T(x) bm_t(x)

/* ---- Rueckwaerts-Puffer der Shell (nur Textmodus) ----------------------------------------------------
 * Alles, was die Shell ausgibt, wird zusaetzlich in einem Ringpuffer mitgefuehrt (letzte 500 Zeilen). Damit
 * laesst sich der Bildschirm zurueckblaettern (Pfeil hoch / Bild hoch an der Eingabeaufforderung). Das Modell
 * bildet die Konsole nach: \r = Spalte 0, \b = eine Spalte zurueck, \n = Zeile abschliessen, Umbruch bei
 * voller Zeile. Ist der Puffer aus (sb_aktiv = 0), kostet Print() nichts ausser dem Weiterreichen. */
#include <stdarg.h>
#ifndef va_copy
#define va_copy(d, s) __builtin_va_copy(d, s)
#endif
#define SB_ZEILEN 500
#define SB_BREITE 200
static CHAR16 sb_ring[SB_ZEILEN][SB_BREITE];
static UINTN sb_total = 0;                 /* abgeschlossene Zeilen seit dem letzten Leeren */
static CHAR16 sb_cur[SB_BREITE];           /* die Zeile, in die gerade geschrieben wird */
static UINTN sb_col = 0, sb_len = 0, sb_cols = 80;
static int sb_aktiv = 0;

static void sb_leeren(void) { sb_total = 0; sb_col = 0; sb_len = 0; }
static void sb_abschliessen(void) {
    UINTN n = sb_len;
    while (n > 0 && sb_cur[n - 1] == L' ') n--;
    CHAR16* z = sb_ring[sb_total % SB_ZEILEN];
    for (UINTN i = 0; i < n; i++) z[i] = sb_cur[i];
    z[n] = 0;
    sb_total++; sb_col = 0; sb_len = 0;
}
static void sb_zeichen(CHAR16 c) {
    if (c == L'\n') { sb_abschliessen(); return; }
    if (c == L'\r') { sb_col = 0; return; }
    if (c == L'\b') { if (sb_col > 0) sb_col--; return; }
    if (c < 32) return;
    if (sb_col < SB_BREITE - 1) { sb_cur[sb_col++] = c; if (sb_col > sb_len) sb_len = sb_col; }
    if (sb_col >= sb_cols) sb_abschliessen();            /* Zeilenumbruch wie die Konsole */
}
static UINTN bm_print(const CHAR16* fmt, ...) {
    va_list a, b;
    va_start(a, fmt);
    va_copy(b, a);
    UINTN r = VPrint(fmt, a);
    va_end(a);
    if (sb_aktiv) {
        CHAR16 buf[1024];
        UnicodeVSPrint(buf, sizeof(buf), fmt, b);
        for (CHAR16* q = buf; *q; q++) sb_zeichen(*q);
    }
    va_end(b);
    return r;
}
static void bm_cls(void) {
    uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);
    sb_leeren();
}
#define Print bm_print

#define BOOTMGR_TIMEOUT_SEK 10
#define BOOTMGR_MAX_EINTRAEGE 16
#define BOOTMGR_TIMER_PERIODE_100NS 10000000ULL  /* 1 Sekunde */

enum bootmgr_eintrag_typ {
    EINTRAG_WIN95OS_NORMAL,
    EINTRAG_WIN95OS_ABGESICHERT,
    EINTRAG_WIN95OS_OFFLINE,
    EINTRAG_FREMD,
    EINTRAG_ERWEITERT,   /* Untermenue "Erweiterter Start..." */
    EINTRAG_RETTUNG,     /* Untermenue "Wiederherstellung..." */
    EINTRAG_REPARATUR,   /* Untermenue "Reparatur..." */
};

struct bootmgr_eintrag {
    CHAR16 beschriftung[80];
    enum bootmgr_eintrag_typ typ;
    /* NULL = nicht waehlbar (aktuell kein Fall mehr, aber die
     * Pruefung bleibt als Absicherung stehen). Fuer waehlbare
     * Eintraege der volle Geraete+Dateipfad, bereit fuer
     * LoadImage(). */
    EFI_DEVICE_PATH* pfad;
    /* '0' = kein Marker schreiben (normal starten, fremde Systeme).
     * '1'/'2' = vor dem Chainload BOOTMODUS.REQ mit dieser Ziffer auf
     * der eigenen ESP anlegen (Abgesicherter/Offline-Modus, siehe
     * bootmodus_marker_schreiben()). */
    CHAR8 modus_ziffer;
    /* Eintragsverwaltung (Taste V): Anpassungen des Nutzers. orig_hash/original
     * bleiben die URSPRUENGLICHE Beschriftung (stabile Identitaet). */
    UINT32 orig_hash;
    UINT8 orig_pos;
    UINT8 versteckt;
    UINT8 umbenannt;
    CHAR16 original[80];
};

static struct bootmgr_eintrag eintraege[BOOTMGR_MAX_EINTRAEGE];
static UINTN eintraege_anzahl = 0;
static EFI_HANDLE bm_image_handle = NULL;       /* das eigene Abbild (fuer LoadImage aus der Shell) */
static EFI_HANDLE eigenes_device_handle = NULL;  /* fuer den Marker-Schreibpfad */

/* Schritt 7: editierbare Werte, mit den bisherigen Festwerten als
 * Vorgabe, solange BOOTMGR.CFG (noch) nicht existiert oder nicht
 * gelesen werden konnte. */
static CHAR8 bootmgr_timeout_sekunden = BOOTMGR_TIMEOUT_SEK;
static CHAR8 bootmgr_standard_index = 0;

/* ═══════════════════════════════════════════
 * Eintraege sammeln
 * ═══════════════════════════════════════════ */

/*
 * Eigene Win95OS-Eintraege. Gibt das eigene Geraete-Handle zurueck,
 * damit fremde_systeme_suchen() dieselbe ESP nicht ein zweites Mal
 * als "Unbekanntes System" auflistet.
 */
static EFI_HANDLE eigene_eintraege_hinzufuegen(EFI_HANDLE image_handle) {
    EFI_LOADED_IMAGE* loaded_image;
    EFI_GUID lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_STATUS status = uefi_call_wrapper(BS->HandleProtocol, 3,
                                          image_handle, &lip_guid, (void**)&loaded_image);
    if (EFI_ERROR(status)) {
        Print(T(L"WARNUNG: eigenes LoadedImage-Protokoll nicht gefunden (%r).\n"), status);
        return NULL;
    }

    EFI_DEVICE_PATH* pfad = FileDevicePath(loaded_image->DeviceHandle,
                                           L"\\EFI\\WIN95OS\\BOOTX64.EFI");
    if (pfad != NULL && eintraege_anzahl < BOOTMGR_MAX_EINTRAEGE) {
        struct bootmgr_eintrag* e = &eintraege[eintraege_anzahl++];
        StrCpy(e->beschriftung, L"Win95OS normal starten");
        e->typ = EINTRAG_WIN95OS_NORMAL;
        e->pfad = pfad;
        e->modus_ziffer = '0';
    }

    /* Abgesicherter/Offline-Modus chainladen dieselbe Datei wie
     * "Normal starten" — der Unterschied entsteht ausschliesslich
     * durch den vorher geschriebenen BOOTMODUS.REQ-Marker (siehe
     * bootmodus_marker_schreiben()), den bootx64.c vor
     * ExitBootServices ausliest. */
    if (pfad != NULL && eintraege_anzahl < BOOTMGR_MAX_EINTRAEGE) {
        struct bootmgr_eintrag* e = &eintraege[eintraege_anzahl++];
        StrCpy(e->beschriftung, L"Win95OS - Abgesicherter Modus");
        e->typ = EINTRAG_WIN95OS_ABGESICHERT;
        e->pfad = pfad;
        e->modus_ziffer = '1';
    }
    if (pfad != NULL && eintraege_anzahl < BOOTMGR_MAX_EINTRAEGE) {
        struct bootmgr_eintrag* e = &eintraege[eintraege_anzahl++];
        StrCpy(e->beschriftung, L"Win95OS - Offline-Modus");
        e->typ = EINTRAG_WIN95OS_OFFLINE;
        e->pfad = pfad;
        e->modus_ziffer = '2';
    }

    return loaded_image->DeviceHandle;
}

/*
 * Schreibt \EFI\WIN95OS\BOOTMODUS.REQ mit einer einzigen ASCII-Ziffer
 * ('1' oder '2') auf der eigenen ESP. Nur fuer den unmittelbar
 * folgenden Chainload gedacht — bootx64.c liest die Datei vor
 * ExitBootServices und loescht sie sofort wieder (siehe dortiger
 * Kommentar). Best-effort: schlaegt das Schreiben fehl (z.B. keine
 * Schreibrechte), wird trotzdem normal weiter gebootet — dann eben
 * ohne den gewuenschten Modus, statt den Start ganz zu verweigern.
 */
static void bootmodus_marker_text_schreiben(const CHAR8* text, UINTN n) {
    if (eigenes_device_handle == NULL) return;

    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    EFI_FILE* root;
    EFI_FILE* marker;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;

    EFI_STATUS status = uefi_call_wrapper(BS->HandleProtocol, 3,
                                          eigenes_device_handle, &fs_guid, (void**)&fs);
    if (EFI_ERROR(status)) return;
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return;

    status = uefi_call_wrapper(root->Open, 5, root, &marker,
                               L"\\EFI\\WIN95OS\\BOOTMODUS.REQ",
                               EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE |
                               EFI_FILE_MODE_CREATE, 0);
    if (EFI_ERROR(status)) {
        Print(T(L"WARNUNG: BOOTMODUS.REQ konnte nicht angelegt werden (%r).\n"), status);
        uefi_call_wrapper(root->Close, 1, root);
        return;
    }

    UINTN len = n;
    uefi_call_wrapper(marker->Write, 3, marker, &len, (void*)text);
    uefi_call_wrapper(marker->Close, 1, marker);
    uefi_call_wrapper(root->Close, 1, root);
}

static void bootmodus_marker_schreiben(CHAR8 ziffer) {
    bootmodus_marker_text_schreiben(&ziffer, 1);
}

/* ═══════════════════════════════════════════
 * Erweiterter Start (Untermenue, einmalig fuer den naechsten Start)
 *
 * Optionen werden als Buchstaben hinter die Modusziffer in
 * BOOTMODUS.REQ geschrieben (siehe boot/bootx64.c:
 * lies_bootmodus_marker()): N=USB aus, U=USB erzwingen, S=nur
 * Eingabeaufforderung, L=Startprotokoll, V=niedrige Aufloesung,
 * C=schrittweise, A=ohne Audio, K=ein CPU-Kern.
 * ═══════════════════════════════════════════ */

static CHAR8 erw_marker[24];
static UINTN erw_marker_len = 0;

#define ERW_ANZAHL_OPTIONEN 9   /* Index 0 = Grundmodus, 1..8 = Schalter */
static const CHAR16* erw_namen[ERW_ANZAHL_OPTIONEN] = {
    L"Grundmodus",
    L"USB ausschalten (umgeht USB-Haenger)",
    L"USB erzwingen (auch bei PS/2-Maus)",
    L"Nur Eingabeaufforderung",
    L"Startprotokoll (C:\\BOOTLOG.TXT)",
    L"Niedrige Aufloesung (800x600 / 640x480)",
    L"Schrittweise Bestaetigung der Treiber",
    L"Ohne Audio",
    L"Nur ein CPU-Kern",
};
static const CHAR8 erw_buchstaben[ERW_ANZAHL_OPTIONEN] = { 0, 'N', 'U', 'S', 'L', 'V', 'C', 'A', 'K' };

/* ═══════════════════════════════════════════
 * Maus (Variante A, nur Textmodus)
 *
 * Die Firmware bietet (manchmal) EFI_SIMPLE_POINTER_PROTOCOL (Maus, relative
 * Bewegung) und EFI_ABSOLUTE_POINTER_PROTOCOL (Tablet/Touch). Im Textmodus
 * laesst sich kein Zeiger zeichnen und die Pixel->Zeile-Zuordnung ist je
 * Firmware verschieden. Darum wird die Maus bewusst als "Auswahlrad"
 * umgesetzt: Bewegung nach oben/unten schiebt die Markierung (wie die Pfeil-
 * tasten), Linksklick = Enter, Rechtsklick = Esc, Mausrad schiebt ebenfalls.
 * Intern werden daraus einfach Tastendruecke gemacht, alle Menues bleiben
 * unveraendert. Ohne Maus-Protokoll in der Firmware passiert nichts.
 * ═══════════════════════════════════════════ */
#define MAUS_MAX 8
static EFI_SIMPLE_POINTER_PROTOCOL*   maus_rel[MAUS_MAX];
static EFI_ABSOLUTE_POINTER_PROTOCOL* maus_abs[MAUS_MAX];
static UINTN maus_rel_n = 0, maus_abs_n = 0;
static UINT8 maus_rel_l[MAUS_MAX], maus_rel_r[MAUS_MAX], maus_abs_l[MAUS_MAX], maus_abs_r[MAUS_MAX];
static INT64 maus_rel_acc[MAUS_MAX], maus_abs_acc[MAUS_MAX];
static UINT64 maus_abs_letzte[MAUS_MAX];
static UINT8 maus_abs_hat[MAUS_MAX];
static INT64 maus_abs_schritt = 1;
static int maus_offen = 0;   /* noch nicht abgeholte Schritte (+ = abwaerts) */



static void maus_init(void) {
    EFI_GUID g1 = EFI_SIMPLE_POINTER_PROTOCOL_GUID;
    EFI_GUID g2 = EFI_ABSOLUTE_POINTER_PROTOCOL_GUID;
    UINTN n = 0; EFI_HANDLE* h = NULL;
    if (!EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol, &g1, NULL, &n, &h))) {
        for (UINTN i = 0; i < n && maus_rel_n < MAUS_MAX; i++) {
            EFI_SIMPLE_POINTER_PROTOCOL* p;
            if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h[i], &g1, (void**)&p)) || !p) continue;
            int da = 0;
            for (UINTN j = 0; j < maus_rel_n; j++) if (maus_rel[j] == p) da = 1;
            if (da) continue;
            uefi_call_wrapper(p->Reset, 2, p, FALSE);
            maus_rel[maus_rel_n++] = p;
        }
        uefi_call_wrapper(BS->FreePool, 1, h);
    }
    h = NULL; n = 0;
    if (!EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol, &g2, NULL, &n, &h))) {
        for (UINTN i = 0; i < n && maus_abs_n < MAUS_MAX; i++) {
            EFI_ABSOLUTE_POINTER_PROTOCOL* p;
            if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h[i], &g2, (void**)&p)) || !p) continue;
            int da = 0;
            for (UINTN j = 0; j < maus_abs_n; j++) if (maus_abs[j] == p) da = 1;
            if (da) continue;
            uefi_call_wrapper(p->Reset, 2, p, FALSE);
            maus_abs[maus_abs_n++] = p;
        }
        uefi_call_wrapper(BS->FreePool, 1, h);
    }
    /* Absolute Zeiger: eine Markierungszeile entspricht etwa einer Textzeile (19 Pixel). */
    UINT64 hoehe = 800;
    EFI_GUID gg = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop;
    if (!EFI_ERROR(uefi_call_wrapper(BS->LocateProtocol, 3, &gg, NULL, (void**)&gop)) && gop && gop->Mode && gop->Mode->Info
        && gop->Mode->Info->VerticalResolution > 0)
        hoehe = gop->Mode->Info->VerticalResolution;
    for (UINTN i = 0; i < maus_abs_n; i++) {
        UINT64 bereich = 32768;
        if (maus_abs[i]->Mode && maus_abs[i]->Mode->AbsoluteMaxY > maus_abs[i]->Mode->AbsoluteMinY)
            bereich = maus_abs[i]->Mode->AbsoluteMaxY - maus_abs[i]->Mode->AbsoluteMinY;
        maus_abs_schritt = (INT64)(bereich * 19 / hoehe);
        if (maus_abs_schritt < 1) maus_abs_schritt = 1;
    }
}

/* Alle Zeiger abfragen. Setzt *klick / *rechts bei einer frischen Taste und
 * erhoeht maus_offen um die Markierungsschritte. */
static void maus_poll(int* klick, int* rechts) {
    for (UINTN i = 0; i < maus_rel_n; i++) {
        EFI_SIMPLE_POINTER_STATE st;
        UINT64 res = (maus_rel[i]->Mode && maus_rel[i]->Mode->ResolutionY) ? maus_rel[i]->Mode->ResolutionY : 8;
        INT64 schritt = (INT64)res * 3;     /* ca. 3 mm je Zeile */
        while (!EFI_ERROR(uefi_call_wrapper(maus_rel[i]->GetState, 2, maus_rel[i], &st))) {
            maus_rel_acc[i] += st.RelativeMovementY;
            if (st.RelativeMovementZ > 0) maus_offen++;      /* Mausrad: eine Zeile je Rastung */
            else if (st.RelativeMovementZ < 0) maus_offen--;
            if (st.LeftButton && !maus_rel_l[i]) *klick = 1;
            if (st.RightButton && !maus_rel_r[i]) *rechts = 1;
            maus_rel_l[i] = st.LeftButton ? 1 : 0;
            maus_rel_r[i] = st.RightButton ? 1 : 0;
        }
        while (maus_rel_acc[i] >= schritt)  { maus_rel_acc[i] -= schritt; maus_offen++; }
        while (maus_rel_acc[i] <= -schritt) { maus_rel_acc[i] += schritt; maus_offen--; }
    }
    for (UINTN i = 0; i < maus_abs_n; i++) {
        EFI_ABSOLUTE_POINTER_STATE st;
        while (!EFI_ERROR(uefi_call_wrapper(maus_abs[i]->GetState, 2, maus_abs[i], &st))) {
            if (maus_abs_hat[i]) maus_abs_acc[i] += (INT64)st.CurrentY - (INT64)maus_abs_letzte[i];
            maus_abs_letzte[i] = st.CurrentY;
            maus_abs_hat[i] = 1;
            UINT8 l = (st.ActiveButtons & EFI_ABSP_TouchActive) ? 1 : 0;
            UINT8 r = (st.ActiveButtons & EFI_ABS_AltActive) ? 1 : 0;
            if (l && !maus_abs_l[i]) *klick = 1;
            if (r && !maus_abs_r[i]) *rechts = 1;
            maus_abs_l[i] = l; maus_abs_r[i] = r;
        }
        while (maus_abs_acc[i] >= maus_abs_schritt)  { maus_abs_acc[i] -= maus_abs_schritt; maus_offen++; }
        while (maus_abs_acc[i] <= -maus_abs_schritt) { maus_abs_acc[i] += maus_abs_schritt; maus_offen--; }
    }
}

/* GUI-Modus (siehe bootgui.h, wird weiter unten eingebunden) */
static int gui_aktiv;
static int gui_klick_enter;
static int gui_beliebige_taste;
static int gui_vorab_da;
static EFI_INPUT_KEY gui_vorab_taste;
static void gui_zeiger_poll(int* klick, int* rechts, int* rad);
static EFI_EVENT gui_poll_timer;
static void gui_ausgabe_echt(int echt);
static void gui_konsole_titel(const CHAR16* titel);

/*
 * Wartet auf Taste, Maus oder (optional) ein Zusatzereignis (Timer).
 * Rueckgabe 0: *k ist gefuellt (echte Taste oder aus der Maus gemacht:
 *   Linksklick = Enter, Rechtsklick = Esc, Bewegung = Hoch/Runter);
 * Rueckgabe 1: das Zusatzereignis ist eingetreten.
 * bewegung = 0: nur Klicks zaehlen (fuer "Beliebige Taste"-Seiten).
 */
static int warte_eingabe(EFI_INPUT_KEY* k, EFI_EVENT extra, int bewegung) {
    for (;;) {
        if (gui_vorab_da) { gui_vorab_da = 0; *k = gui_vorab_taste; return 0; }
        if (maus_offen != 0) {
            int schritt = maus_offen;
            maus_offen = 0;
            if (bewegung) {
                if (schritt > 0) { maus_offen = schritt - 1; k->ScanCode = SCAN_DOWN; }
                else { maus_offen = schritt + 1; k->ScanCode = SCAN_UP; }
                k->UnicodeChar = 0;
                return 0;
            }
        }
        EFI_EVENT ev[3 + 2 * MAUS_MAX];
        UINTN n = 0, extra_idx = (UINTN)-1;
        ev[n++] = ST->ConIn->WaitForKey;
        if (extra) { extra_idx = n; ev[n++] = extra; }
        if (gui_aktiv && gui_poll_timer) ev[n++] = gui_poll_timer;
        for (UINTN i = 0; i < maus_rel_n; i++) ev[n++] = maus_rel[i]->WaitForInput;
        for (UINTN i = 0; i < maus_abs_n; i++) ev[n++] = maus_abs[i]->WaitForInput;
        UINTN idx;
        if (EFI_ERROR(uefi_call_wrapper(BS->WaitForEvent, 3, n, ev, &idx))) continue;
        if (idx == 0) {
            if (EFI_ERROR(uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, k))) continue;
            return 0;
        }
        if (idx == extra_idx) { return 1; }
        int klick = 0, rechts = 0;
        if (gui_aktiv) {
            /* GUI: echter Zeiger; das Rad schiebt die Markierung, Klick = Enter nur in Menues
             * (gui_klick_enter) und auf "Beliebige Taste"-Seiten */
            int rad = 0;
            gui_zeiger_poll(&klick, &rechts, &rad);
            maus_offen += rad;
            if (klick && !gui_klick_enter && !gui_beliebige_taste) klick = 0;
        } else maus_poll(&klick, &rechts);
        if (klick)  { k->ScanCode = 0; k->UnicodeChar = CHAR_CARRIAGE_RETURN; maus_offen = 0; return 0; }
        if (rechts) { k->ScanCode = SCAN_ESC; k->UnicodeChar = 0; maus_offen = 0; return 0; }
    }
}

static void warte_taste(void) {
    EFI_INPUT_KEY dummy;
    gui_beliebige_taste = 1;
    warte_eingabe(&dummy, NULL, 0);
    gui_beliebige_taste = 0;
}

/* Neustart direkt in die UEFI-Firmware-Einstellungen (OsIndications Bit 0).
 * Nur wenn die Firmware es laut OsIndicationsSupported kann — sonst ehrlicher Hinweis. */
static void uefi_einstellungen_neustart(void) {
    EFI_GUID g = { 0x8BE4DF61, 0x93CA, 0x11D2, { 0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C } };
    UINT64 unterstuetzt = 0;
    UINTN sz = sizeof(unterstuetzt);
    EFI_STATUS st = uefi_call_wrapper(RT->GetVariable, 5, L"OsIndicationsSupported", &g, NULL, &sz, &unterstuetzt);
    if (EFI_ERROR(st) || !(unterstuetzt & 1)) {
        Print(T(L"\nDiese Firmware kann nicht direkt in die UEFI-Einstellungen neu starten.\n"
              L"Bitte beim Einschalten die BIOS-Taste (meist Entf oder F2) druecken.\n\n"
              L"Beliebige Taste druecken...\n"));
        warte_taste();
        return;
    }
    UINT64 aktuell = 0;
    sz = sizeof(aktuell);
    uefi_call_wrapper(RT->GetVariable, 5, L"OsIndications", &g, NULL, &sz, &aktuell);
    aktuell |= 1;
    st = uefi_call_wrapper(RT->SetVariable, 5, L"OsIndications", &g,
                           EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                           sizeof(aktuell), &aktuell);
    if (EFI_ERROR(st)) {
        Print(T(L"\nFEHLER: Variable konnte nicht gesetzt werden (%r).\n\nBeliebige Taste druecken...\n"), st);
        warte_taste();
        return;
    }
    Print(T(L"\nStarte neu in die UEFI-Einstellungen...\n"));
    uefi_call_wrapper(BS->Stall, 1, 1000000);
    uefi_call_wrapper(RT->ResetSystem, 4, EfiResetCold, EFI_SUCCESS, 0, NULL);
}

/* Rueckgabe: 1 = "Mit diesen Optionen starten" (erw_marker gefuellt), 0 = zurueck. */
static int erweiterter_start_menue(void) {
    int an[ERW_ANZAHL_OPTIONEN] = { 0 };   /* an[0] = Grundmodus 0..2 */
    UINTN sel = 0;
    const UINTN ZEILEN = ERW_ANZAHL_OPTIONEN + 3;   /* + Starten, UEFI, Zurueck */
    static const CHAR16* modus_namen[3] = { L"Normal", L"Abgesichert", L"Offline" };

    for (;;) {
        bm_cls();
        Print(T(L"=== Erweiterter Start ===\n"
              L"Die Optionen gelten nur fuer den naechsten Start.\n\n"));
        for (UINTN i = 0; i < ZEILEN; i++) {
            const CHAR16* marke = (i == sel) ? L"  > " : L"    ";
            if (i == 0) {
                Print(L"%s%s: %s\n", marke, bm_t(erw_namen[0]), bm_t(modus_namen[an[0]]));
            } else if (i < ERW_ANZAHL_OPTIONEN) {
                Print(L"%s[%s] %s\n", marke, an[i] ? L"X" : L" ", bm_t(erw_namen[i]));
            } else if (i == ERW_ANZAHL_OPTIONEN) {
                Print(T(L"\n%s>> Mit diesen Optionen starten\n"), marke);
            } else if (i == ERW_ANZAHL_OPTIONEN + 1) {
                Print(T(L"%sNeustart in die UEFI-Einstellungen\n"), marke);
            } else {
                Print(T(L"%sZurueck zum Bootmanager\n"), marke);
            }
        }
        Print(T(L"\nPfeiltasten: waehlen, Leertaste/Enter: ein/aus bzw. ausfuehren, Esc: zurueck\n"));

        EFI_INPUT_KEY k;
        warte_eingabe(&k, NULL, 1);

        if (k.ScanCode == SCAN_UP) sel = (sel == 0) ? ZEILEN - 1 : sel - 1;
        else if (k.ScanCode == SCAN_DOWN) sel = (sel + 1) % ZEILEN;
        else if (k.ScanCode == SCAN_ESC) return 0;
        else if (k.UnicodeChar == L' ' || k.UnicodeChar == CHAR_CARRIAGE_RETURN) {
            if (sel == 0) {
                an[0] = (an[0] + 1) % 3;
            } else if (sel < ERW_ANZAHL_OPTIONEN) {
                an[sel] = !an[sel];
                if (an[sel] && sel == 1) an[2] = 0;   /* USB aus <-> USB erzwingen schliessen sich aus */
                if (an[sel] && sel == 2) an[1] = 0;
            } else if (sel == ERW_ANZAHL_OPTIONEN) {
                UINTN n = 0;
                erw_marker[n++] = (CHAR8)('0' + an[0]);
                for (UINTN i = 1; i < ERW_ANZAHL_OPTIONEN; i++)
                    if (an[i]) erw_marker[n++] = erw_buchstaben[i];
                erw_marker_len = n;
                return 1;
            } else if (sel == ERW_ANZAHL_OPTIONEN + 1) {
                uefi_einstellungen_neustart();
            } else {
                return 0;
            }
        }
    }
}

/* ═══════════════════════════════════════════
 * Wiederherstellung (Rettungsmenue + Bootmanager-Shell)
 *
 * GRUNDREGEL (Quadrat): nichts hier laeuft von selbst. Das Rettungsmenue
 * oeffnet sich nur auf Tastendruck (R) / Menuepunkt / Systemsteuerung
 * (ERWSTART.REQ) — oder, NUR wenn der Nutzer "Automatische Reparatur" in der
 * Systemsteuerung eingeschaltet hat, nach 3 gescheiterten Starts. Auch dann
 * wird nur das Menue angeboten, nichts veraendert. Jede veraendernde Aktion
 * fragt vorher nach (Enter = ja, Esc = nein).
 *
 * Alle Dateioperationen betreffen die EIGENE ESP (= C: des Kernels).
 * ═══════════════════════════════════════════ */

#define PFAD_SICHERUNG_DIR    L"\\WIN95OS\\SICHERUNG"
#define PFAD_WH_CFG           L"\\EFI\\WIN95OS\\WIEDERH.CFG"
#define PFAD_STARTZAEHLER     L"\\EFI\\WIN95OS\\STARTZAEHLER.DAT"
#define PFAD_ERWSTART         L"\\EFI\\WIN95OS\\ERWSTART.REQ"
#define WH_AUTO_SICHERN    0x01   /* vom Kernel ausgewertet */
#define WH_AUTO_REPARATUR  0x02   /* Startzaehler + automatisches Rettungsmenue */

/* Welches Laufwerk gerade gemeint ist (siehe vol_setzen); NULL = eigene ESP. Die Bootmanager-Shell und - ueber "Laufwerk waehlen..." -
 * Reparatur und Wiederherstellung setzen es fuer die Dauer einer Aktion; danach steht es wieder auf der eigenen ESP. */
static EFI_HANDLE aktives_vol = NULL;

/* Installationsart "EFI + exFAT": das System (kernel.bin, \WIN95OS) liegt auf der exFAT-Partition, Loader und
 * Startdateien (\EFI\...) auf der eigenen ESP. system_vol ist dann diese exFAT-Partition; ist sie gerade gewaehlt,
 * gehen alle Pfade unter \EFI auf die ESP. In der Bootmanager-Shell ist das aus: dort zeigt jedes Laufwerk sich selbst. */
static EFI_HANDLE system_vol = NULL;
static int esp_umleiten = 1;

static int sicherung_des_systems_da(void);
static int staende_lesen(void);

static int ist_efi_pfad(const CHAR16* p) {
    if (!p) return 0;
    if (*p == L'\\') p++;
    return (p[0] == L'E' || p[0] == L'e') && (p[1] == L'F' || p[1] == L'f') && (p[2] == L'I' || p[2] == L'i') &&
           (p[3] == 0 || p[3] == L'\\');
}

static EFI_FILE* wurzel_oeffnen_fuer(const CHAR16* pfad);

static EFI_FILE* wurzel_oeffnen(void) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    EFI_FILE* root;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    EFI_HANDLE vh = aktives_vol ? aktives_vol : eigenes_device_handle;
    if (vh == NULL) return NULL;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, vh, &fs_guid, (void**)&fs))) return NULL;
    if (EFI_ERROR(uefi_call_wrapper(fs->OpenVolume, 2, fs, &root))) return NULL;
    return root;
}

/* Wurzel des Laufwerks, auf dem 'pfad' fuer das gewaehlte System wirklich liegt. */
static EFI_FILE* wurzel_oeffnen_fuer(const CHAR16* pfad) {
    if (esp_umleiten && system_vol && aktives_vol == system_vol && ist_efi_pfad(pfad)) {
        aktives_vol = NULL;
        EFI_FILE* r = wurzel_oeffnen();
        aktives_vol = system_vol;
        return r;
    }
    return wurzel_oeffnen();
}

static int datei_da(const CHAR16* pfad) {
    EFI_FILE* root = wurzel_oeffnen_fuer(pfad);
    if (!root) return 0;
    EFI_FILE* f;
    EFI_STATUS st = uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad, EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR(st)) uefi_call_wrapper(f->Close, 1, f);
    uefi_call_wrapper(root->Close, 1, root);
    return !EFI_ERROR(st);
}

/* Ganze Datei in einen Pool-Puffer lesen (Aufrufer: FreePool). 1 = ok. */
static int datei_lesen_ganz(const CHAR16* pfad, void** daten, UINTN* groesse) {
    EFI_FILE* root = wurzel_oeffnen_fuer(pfad);
    if (!root) return 0;
    EFI_FILE* f;
    if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad, EFI_FILE_MODE_READ, 0))) {
        uefi_call_wrapper(root->Close, 1, root);
        return 0;
    }
    EFI_FILE_INFO* fi = LibFileInfo(f);
    int ok = 0;
    if (fi) {
        UINTN n = (UINTN)fi->FileSize;
        void* puf = AllocatePool(n + 1);
        if (puf) {
            UINTN gel = n;
            if (n == 0 || !EFI_ERROR(uefi_call_wrapper(f->Read, 3, f, &gel, puf))) {
                ((CHAR8*)puf)[gel] = 0;
                *daten = puf; *groesse = gel; ok = 1;
            } else FreePool(puf);
        }
        FreePool(fi);
    }
    uefi_call_wrapper(f->Close, 1, f);
    uefi_call_wrapper(root->Close, 1, root);
    return ok;
}

static int datei_loeschen(const CHAR16* pfad) {
    EFI_FILE* root = wurzel_oeffnen_fuer(pfad);
    if (!root) return 0;
    EFI_FILE* f;
    int ok = 0;
    if (!EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad,
                                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) {
        ok = !EFI_ERROR(uefi_call_wrapper(f->Delete, 1, f));   /* Delete schliesst das Handle */
    }
    uefi_call_wrapper(root->Close, 1, root);
    return ok;
}

static int ordner_anlegen(const CHAR16* pfad) {
    EFI_FILE* root = wurzel_oeffnen_fuer(pfad);
    if (!root) return 0;
    EFI_FILE* d;
    EFI_STATUS st = uefi_call_wrapper(root->Open, 5, root, &d, (CHAR16*)pfad,
                                      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                                      EFI_FILE_DIRECTORY);
    if (!EFI_ERROR(st)) uefi_call_wrapper(d->Close, 1, d);
    uefi_call_wrapper(root->Close, 1, root);
    return !EFI_ERROR(st);
}

/* Ganze Datei schreiben: erst NACH erfolgreichem Lesen der Quelle (siehe
 * datei_kopieren) wird ein altes Ziel geloescht; dann neu anlegen. */
static int datei_schreiben_ganz(const CHAR16* pfad, const void* daten, UINTN n) {
    datei_loeschen(pfad);
    EFI_FILE* root = wurzel_oeffnen_fuer(pfad);
    if (!root) return 0;
    EFI_FILE* f;
    EFI_STATUS st = uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad,
                                      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
    if (EFI_ERROR(st)) { uefi_call_wrapper(root->Close, 1, root); return 0; }
    UINTN len = n;
    st = (n == 0) ? EFI_SUCCESS : uefi_call_wrapper(f->Write, 3, f, &len, (void*)daten);
    uefi_call_wrapper(f->Flush, 1, f);
    uefi_call_wrapper(f->Close, 1, f);
    uefi_call_wrapper(root->Close, 1, root);
    return !EFI_ERROR(st) && len == n;
}

static int datei_kopieren(const CHAR16* von, const CHAR16* nach) {
    void* d; UINTN n;
    if (!datei_lesen_ganz(von, &d, &n)) return 0;
    int ok = datei_schreiben_ganz(nach, d, n);
    FreePool(d);
    return ok;
}

/* ---- Pruefsumme (boot/pruefsumme.h): <datei>.SUM neben der Datei ---- */

/* "<pfad ohne Endung>.SUM" (Endung der letzten Pfadkomponente ersetzen, sonst anhaengen). */
static void sum_name(const CHAR16* datei, CHAR16* out, UINTN max) {
    UINTN n = StrLen((CHAR16*)datei), punkt = n;
    for (UINTN i = n; i > 0; i--) {
        if (datei[i - 1] == L'\\') break;
        if (datei[i - 1] == L'.') { punkt = i - 1; break; }
    }
    if (punkt + 5 > max) punkt = max - 5;
    for (UINTN i = 0; i < punkt; i++) out[i] = datei[i];
    out[punkt] = L'.'; out[punkt + 1] = L'S'; out[punkt + 2] = L'U'; out[punkt + 3] = L'M'; out[punkt + 4] = 0;
}

static int summe_schreiben(const CHAR16* sumpfad, const struct ps_summe* s) {
    char zeile[64];
    int n = ps_format(s, zeile);
    return datei_schreiben_ganz(sumpfad, zeile, (UINTN)n);
}

/* Vor dem Chainload: Loader gegen seine .SUM pruefen. Rueckgabe: PSD_STARTEN (weiter, auch
 * wenn keine Summe da ist oder alles stimmt), PSD_SICHERUNG (Sicherung gewaehlt), PSD_ABBRECHEN.
 * Eine falsche Summe blockiert NIE: der Dialog fragt, der Nutzer entscheidet. */
static int loader_summe_pruefen(const CHAR16* datei, int sicherung_ok) {
    void* d; UINTN n;
    if (!datei_lesen_ganz(datei, &d, &n)) return PSD_STARTEN;   /* fehlt: LoadImage meldet das */
    CHAR16 sp[300];
    sum_name(datei, sp, 300);
    void* t = NULL; UINTN tn = 0;
    int hat = datei_lesen_ganz(sp, &t, &tn);
    struct ps_summe soll = {0, 0}, ist = {0, 0};
    int erg = ps_pruefen((const unsigned char*)d, n, hat ? (const char*)t : 0, hat ? tn : 0, &soll, &ist);
    int r = PSD_STARTEN;
    if (erg == PS_FALSCH || (hat && erg == PS_FEHLT)) {
        r = psd_zeigen(datei, sp, erg == PS_FALSCH, &soll, &ist, sicherung_ok, 1);
        if (r == PSD_AKTUALISIEREN) {
            if (!summe_schreiben(sp, &ist)) Print(T(L"WARNUNG: Pruefsumme konnte nicht geschrieben werden.\n"));
            r = PSD_STARTEN;
        }
        psd_leeren();
    }
    FreePool(d);
    if (hat) FreePool(t);
    return r;
}

/* Shell: sum <datei> prueft gegen <datei>.SUM, sum -w <datei> schreibt die Summe neu. */
static void shell_sum(const CHAR16* pfad, int schreiben) {
    void* d; UINTN n;
    if (!datei_lesen_ganz(pfad, &d, &n)) { Print(T(L"Datei nicht lesbar: %s\n"), pfad); return; }
    CHAR16 sp[300];
    sum_name(pfad, sp, 300);
    struct ps_summe ist;
    ps_berechnen((const unsigned char*)d, n, &ist);
    Print(T(L"%s: %lu Bytes, CRC-32 %08X\n"), pfad, ist.groesse, ist.crc);
    if (schreiben) {
        if (summe_schreiben(sp, &ist)) Print(T(L"Pruefsumme geschrieben: %s\n"), sp);
        else Print(T(L"FEHLER: %s konnte nicht geschrieben werden (schreibgeschuetzt?).\n"), sp);
    } else {
        void* t = NULL; UINTN tn = 0;
        int hat = datei_lesen_ganz(sp, &t, &tn);
        struct ps_summe soll = {0, 0}, ist2;
        int erg = ps_pruefen((const unsigned char*)d, n, hat ? (const char*)t : 0, hat ? tn : 0, &soll, &ist2);
        if (erg == PS_OK) Print(T(L"OK - passt zu %s\n"), sp);
        else if (erg == PS_FALSCH) Print(T(L"FALSCH - %s erwartet %lu Bytes, CRC-32 %08X\n  ('sum -w' erneuert die Summe, wenn die Datei so gewollt ist)\n"), sp, soll.groesse, soll.crc);
        else if (hat) Print(T(L"%s ist vorhanden, aber unlesbar ('sum -w' schreibt sie neu).\n"), sp);
        else Print(T(L"Keine Pruefsumme (%s) vorhanden ('sum -w' legt sie an).\n"), sp);
        if (hat) FreePool(t);
    }
    FreePool(d);
}

/* Datei/Ordner im selben Verzeichnis umbenennen (EFI_FILE_INFO.FileName). */
static int umbenennen(const CHAR16* pfad, const CHAR16* neuer_name) {
    EFI_FILE* root = wurzel_oeffnen_fuer(pfad);
    if (!root) return 0;
    EFI_FILE* f;
    int ok = 0;
    if (!EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad,
                                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) {
        EFI_FILE_INFO* fi = LibFileInfo(f);
        if (fi) {
            UINTN namelen = (StrLen((CHAR16*)neuer_name) + 1) * sizeof(CHAR16);
            UINTN gesamt = SIZE_OF_EFI_FILE_INFO + namelen;
            EFI_FILE_INFO* neu = AllocatePool(gesamt);
            if (neu) {
                CopyMem(neu, fi, SIZE_OF_EFI_FILE_INFO);
                CopyMem(neu->FileName, (CHAR16*)neuer_name, namelen);
                neu->Size = gesamt;
                EFI_GUID gi = EFI_FILE_INFO_ID;
                ok = !EFI_ERROR(uefi_call_wrapper(f->SetInfo, 4, f, &gi, gesamt, neu));
                FreePool(neu);
            }
            FreePool(fi);
        }
        uefi_call_wrapper(f->Close, 1, f);
    }
    uefi_call_wrapper(root->Close, 1, root);
    return ok;
}

static CHAR8 wh_cfg_lesen(void) {
    void* d; UINTN n;
    CHAR8 w = 0;
    if (datei_lesen_ganz(PFAD_WH_CFG, &d, &n)) {
        if (n >= 1) w = ((CHAR8*)d)[0];
        FreePool(d);
    }
    return w;
}

static int startzaehler_lesen(void) {
    void* d; UINTN n;
    int z = 0;
    if (datei_lesen_ganz(PFAD_STARTZAEHLER, &d, &n)) {
        if (n >= 1) z = ((CHAR8*)d)[0];
        FreePool(d);
    }
    return z;
}

static void startzaehler_schreiben(int z) {
    CHAR8 b = (CHAR8)z;
    datei_schreiben_ganz(PFAD_STARTZAEHLER, &b, 1);
}

static int bestaetigen(const CHAR16* frage) {
    Print(T(L"\n%s\n  Enter = ja, Esc = nein\n"), frage);
    for (;;) {
        EFI_INPUT_KEY k;
        warte_eingabe(&k, NULL, 0);
        if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) return 1;
        if (k.ScanCode == SCAN_ESC) return 0;
    }
}

/* Text seitenweise anzeigen (beliebige Taste = weiter, Esc = Ende). */
static void text_seitenweise(const CHAR8* t, UINTN n) {
    UINTN zeilen_pro_seite = 22, z = 0;
    UINTN i = 0;
    bm_cls();
    while (i < n) {
        CHAR16 zeile[200];
        UINTN l = 0;
        while (i < n && t[i] != '\n') {
            CHAR8 c = t[i++];
            if (c == '\r') continue;
            if (c == 0x1B) { while (i < n && t[i] != 'm' && t[i] != 'H' && t[i] != 'J' && t[i] != '\n') i++; if (i < n && t[i] != '\n') i++; continue; }
            if (l < 198) zeile[l++] = (c >= 32 && c < 127) ? (CHAR16)c : L'?';
        }
        if (i < n) i++;
        zeile[l] = 0;
        Print(L"%s\n", zeile);
        if (++z >= zeilen_pro_seite && i < n) {
            Print(T(L"-- weiter: beliebige Taste, Ende: Esc --"));
            EFI_INPUT_KEY k;
            warte_eingabe(&k, NULL, 0);
            if (k.ScanCode == SCAN_ESC) return;
            bm_cls();
            z = 0;
        }
    }
    Print(T(L"\n-- Ende: beliebige Taste --"));
    warte_taste();
}

/* ---- Bootmanager-Shell ------------------------------------------------ */

/* Befehlsverlauf (Pfeil hoch/runter) - nur fuer die Hauptzeile der Shell */
#define VERL_N 20
static CHAR16 verlauf[VERL_N][300];
static int verlauf_n = 0;

static void zeile_ersetzen(CHAR16* puf, UINTN* l, const CHAR16* neu, UINTN max) {
    while (*l > 0) { Print(L"\b \b"); (*l)--; }
    UINTN i = 0;
    for (; neu[i] && i + 1 < max; i++) puf[i] = neu[i];
    puf[i] = 0; *l = i;
    if (i) Print(L"%s", puf);
}

/* Nur auf eine TASTE warten. Im GUI-Modus wird dabei der Mauszeiger nachgefuehrt
 * (sonst stuende er in der Eingabeaufforderung still). */
static void warte_eingabe_tastatur(EFI_INPUT_KEY* k, int* a, int* b, int* c) {
    for (;;) {
        if (gui_vorab_da) { gui_vorab_da = 0; *k = gui_vorab_taste; return; }
        EFI_EVENT ev[2 + 2 * MAUS_MAX];
        UINTN n = 0, idx;
        ev[n++] = ST->ConIn->WaitForKey;
        if (gui_aktiv) {
            if (gui_poll_timer) ev[n++] = gui_poll_timer;
            for (UINTN i = 0; i < maus_rel_n; i++) ev[n++] = maus_rel[i]->WaitForInput;
            for (UINTN i = 0; i < maus_abs_n; i++) ev[n++] = maus_abs[i]->WaitForInput;
        }
        if (EFI_ERROR(uefi_call_wrapper(BS->WaitForEvent, 3, n, ev, &idx))) continue;
        if (idx == 0) {
            if (EFI_ERROR(uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, k))) continue;
            return;
        }
        *a = *b = *c = 0;
        gui_zeiger_poll(a, b, c);
    }
}

/* Bildschirm zurueckblaettern. start_offset: wie viele Zeilen es zuerst nach oben geht (gross = ganz nach oben).
 * Hoch/Runter = Zeile, Bild hoch/runter = Seite, Pos1/Ende = Anfang/Ende, jede andere Taste = zurueck zur Eingabe. */
static void sb_reihe(UINTN reihe, const CHAR16* z) {
    uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, 0, reihe);
    uefi_call_wrapper(ST->ConOut->OutputString, 2, ST->ConOut, (CHAR16*)z);
}
static void sb_scroll_ansicht(UINTN start_offset) {
    UINTN cols = 80, rows = 25;
    uefi_call_wrapper(ST->ConOut->QueryMode, 4, ST->ConOut, ST->ConOut->Mode->Mode, &cols, &rows);
    if (rows < 8) rows = 25;
    UINTN avail = sb_total < SB_ZEILEN ? sb_total : SB_ZEILEN;      /* abgeschlossene Zeilen im Puffer */
    UINTN gesamt = avail + 1;                                        /* + die Zeile mit der Eingabe */
    UINTN vr = rows - 1;                                             /* letzte Bildschirmzeile = Hinweis */
    if (gesamt <= vr) return;                                        /* es passt alles auf den Bildschirm */
    UINTN max_off = gesamt - vr;
    UINTN off = start_offset > max_off ? max_off : start_offset;
    CHAR16 teil[SB_BREITE];
    {   UINTN i = 0; for (; i < sb_col && i < SB_BREITE - 1; i++) teil[i] = sb_cur[i]; teil[i] = 0; }
    for (;;) {
        uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);
        UINTN erste = gesamt - vr - off;
        for (UINTN r = 0; r < vr; r++) {
            UINTN idx = erste + r;
            sb_reihe(r, idx < avail ? sb_ring[(sb_total - avail + idx) % SB_ZEILEN] : teil);
        }
        {
            CHAR16 h[SB_BREITE];
            const CHAR16* t = T(L" Zurueckblaettern: Hoch/Runter/Bild/Pos1/Ende - andere Taste: zurueck zur Eingabe");
            UINTN n = 0;
            while (t[n] && n + 1 < cols && n + 1 < SB_BREITE) { h[n] = t[n]; n++; }
            while (n + 1 < cols && n + 1 < SB_BREITE) h[n++] = L' ';
            h[n] = 0;
            uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, EFI_BLACK | EFI_BACKGROUND_LIGHTGRAY);
            sb_reihe(rows - 1, h);
            uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK);
        }
        EFI_INPUT_KEY k; int a = 0, b = 0, c = 0;
        warte_eingabe_tastatur(&k, &a, &b, &c);
        if (k.ScanCode == SCAN_UP)             { if (off < max_off) off++; }
        else if (k.ScanCode == SCAN_DOWN)      { if (off > 0) off--; }
        else if (k.ScanCode == SCAN_PAGE_UP)   { off = (off + vr - 1 > max_off) ? max_off : off + vr - 1; }
        else if (k.ScanCode == SCAN_PAGE_DOWN) { off = (off > vr - 1) ? off - (vr - 1) : 0; }
        else if (k.ScanCode == SCAN_HOME)      { off = max_off; }
        else if (k.ScanCode == SCAN_END)       { off = 0; }
        else break;
    }
    /* zurueck: die letzten Zeilen und die Eingabezeile wieder dorthin zeichnen, wo sie waren */
    uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);
    UINTN zeigen = avail < vr ? avail : vr;
    for (UINTN i = 0; i < zeigen; i++) sb_reihe(i, sb_ring[(sb_total - zeigen + i) % SB_ZEILEN]);
    sb_reihe(zeigen, teil);
}

static void shell_zeile_lesen_v(CHAR16* puf, UINTN max, int mit_verlauf) {
    UINTN l = 0;
    int pos = verlauf_n;
    CHAR16 entwurf[300]; entwurf[0] = 0;
    for (;;) {
        EFI_INPUT_KEY k;
        {   /* Tastatur; im GUI-Modus bleibt dabei der Mauszeiger lebendig (Klicks zaehlen hier nicht) */
            int sk = 0, sr = 0, srad = 0;
            do { warte_eingabe_tastatur(&k, &sk, &sr, &srad); } while (0);
        }
        if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) { Print(L"\n"); break; }
        /* Textmodus: Pfeil links/rechts blaettert durch die Befehle, hoch/runter blaettert den Bildschirm.
         * GUI-Konsole: wie bisher hoch/runter = Befehle. */
        int tm = mit_verlauf && sb_aktiv && !gui_aktiv;
        int hist = 0;
        if (mit_verlauf && max <= 300) {
            if (tm) { if (k.ScanCode == SCAN_LEFT) hist = 1; else if (k.ScanCode == SCAN_RIGHT) hist = 2; }
            else    { if (k.ScanCode == 1) hist = 1; else if (k.ScanCode == 2) hist = 2; }
        }
        if (tm && (k.ScanCode == SCAN_UP || k.ScanCode == SCAN_PAGE_UP || k.ScanCode == SCAN_HOME)) {
            sb_scroll_ansicht(k.ScanCode == SCAN_UP ? 1 : k.ScanCode == SCAN_PAGE_UP ? 20 : 100000);
            continue;
        }
        if (tm && (k.ScanCode == SCAN_DOWN || k.ScanCode == SCAN_PAGE_DOWN || k.ScanCode == SCAN_END)) continue;
        if (hist) {
            if (hist == 1 && pos > 0) {
                if (pos == verlauf_n) { puf[l] = 0; { UINTN q = 0; for (; puf[q] && q < 299; q++) entwurf[q] = puf[q]; entwurf[q] = 0; } }
                pos--; zeile_ersetzen(puf, &l, verlauf[pos], max);
            } else if (hist == 2 && pos < verlauf_n) {
                pos++; zeile_ersetzen(puf, &l, pos == verlauf_n ? entwurf : verlauf[pos], max);
            }
            continue;
        }
        if (k.UnicodeChar == CHAR_BACKSPACE) {
            if (l > 0) { l--; Print(L"\b \b"); }
        } else if (k.UnicodeChar >= 32 && l + 1 < max) {
            puf[l++] = k.UnicodeChar;
            Print(L"%c", k.UnicodeChar);
        }
    }
    puf[l] = 0;
    if (mit_verlauf && l > 0 && max <= 300 && !(verlauf_n > 0 && StrCmp(verlauf[verlauf_n - 1], puf) == 0)) {
        if (verlauf_n == VERL_N) { for (int i = 1; i < VERL_N; i++) StrCpy(verlauf[i - 1], verlauf[i]); verlauf_n--; }
        StrCpy(verlauf[verlauf_n++], puf);
    }
}

static void shell_zeile_lesen(CHAR16* puf, UINTN max) { shell_zeile_lesen_v(puf, max, 0); }

/* Seitenweise Ausgabe (dir, help, peinfo ...): nach einer Bildschirmseite anhalten. Esc = Abbruch. */
static UINTN pg_n = 0;
static int pg_stop = 0;
static void pg_start(void) { pg_n = 0; pg_stop = 0; }
/* nach jeder ausgegebenen Zeile aufrufen; 0 = Anwender hat abgebrochen */
static int pg_zeile(void) {
    if (pg_stop) return 0;
    UINTN cols = 80, rows = 25;
    uefi_call_wrapper(ST->ConOut->QueryMode, 4, ST->ConOut, ST->ConOut->Mode->Mode, &cols, &rows);
    if (rows < 8) rows = 25;
    if (++pg_n >= rows - 2) {
        Print(T(L"-- weiter: beliebige Taste, Esc: Abbruch --"));
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 0);
        Print(L"\r                                          \r");
        pg_n = 0;
        if (k.ScanCode == SCAN_ESC) { pg_stop = 1; return 0; }
    }
    return 1;
}

/* ---- Laufwerke der Shell ------------------------------------------------
 * Alle Dateisysteme, die die Firmware bereitstellt (FAT-Partitionen, USB-Sticks), werden durchnummeriert:
 * 0: ist IMMER die eigene ESP (Standard), 1:, 2: ... sind die uebrigen. Pfade duerfen mit "N:" beginnen. */
#define VOL_MAX 16
static EFI_HANDLE vol_liste[VOL_MAX];
static UINTN vol_n = 0;

static void vol_setzen(int v) { aktives_vol = (v > 0 && (UINTN)v < vol_n) ? vol_liste[v] : NULL; }

static void volumes_suchen(void) {
    EFI_GUID g = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    UINTN n = 0; EFI_HANDLE* h = NULL;
    vol_n = 0;
    vol_liste[vol_n++] = eigenes_device_handle;
    if (EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol, &g, NULL, &n, &h)) || !h) return;
    for (UINTN i = 0; i < n && vol_n < VOL_MAX; i++) if (h[i] != eigenes_device_handle) vol_liste[vol_n++] = h[i];
    FreePool(h);
}

static void shell_vols(void) {
    volumes_suchen();
    Print(T(L"  Nr  Name              Groesse   Inhalt\n"));
    for (UINTN i = 0; i < vol_n; i++) {
        vol_setzen((int)i);
        CHAR16 name[24]; name[0] = 0;
        UINT64 mb = 0;
        EFI_FILE* root = wurzel_oeffnen();
        if (root) {
            EFI_FILE_SYSTEM_INFO* si = LibFileSystemInfo(root);
            if (si) {
                UINTN k = 0;
                for (; si->VolumeLabel[k] && k < 17; k++) name[k] = si->VolumeLabel[k];
                name[k] = 0; mb = si->VolumeSize / (1024 * 1024);
                FreePool(si);
            }
            uefi_call_wrapper(root->Close, 1, root);
        }
        if (!name[0]) StrCpy(name, T(L"(ohne Name)"));
        UINTN nl = StrLen(name); while (nl < 16) name[nl++] = L' '; name[nl] = 0;
        Print(L"  %d:  %s %6ld MB  %s%s%s\n", (int)i, name, (INT64)mb,
              i == 0 ? T(L"[eigene ESP] ") : L"",
              datei_da(L"\\kernel.bin") ? L"kernel.bin " : L"",
              datei_da(L"\\EFI\\WIN95OS\\BOOTX64.EFI") || datei_da(L"\\EFI\\BOOT\\BOOTX64.EFI") ? T(L"Loader") : L"");
    }
    vol_setzen(0);
}

/* "N:" am Anfang abtrennen. Rueckgabe: Zeiger hinter dem Praefix; *v = Laufwerk (standard, wenn keins angegeben). */
static const CHAR16* vol_praefix(const CHAR16* s, int* v, int standard, int* hatte) {
    if (s[0] >= L'0' && s[0] <= L'9' && s[1] == L':') { *v = s[0] - L'0'; if (hatte) *hatte = 1; return s + 2; }
    *v = standard; if (hatte) *hatte = 0;
    return s;
}

/* Pfad relativ zu cwd aufloesen ("..", ".", absolute und relative Angaben). */
static void pfad_aufloesen(const CHAR16* cwd, const CHAR16* eingabe, CHAR16* aus, UINTN max) {
    CHAR16 roh[300];
    if (eingabe[0] == L'\\' || eingabe[0] == L'/') StrCpy(roh, (CHAR16*)eingabe);
    else { StrCpy(roh, (CHAR16*)cwd); if (roh[StrLen(roh) - 1] != L'\\') StrCat(roh, L"\\"); StrCat(roh, (CHAR16*)eingabe); }
    for (UINTN i = 0; roh[i]; i++) if (roh[i] == L'/') roh[i] = L'\\';
    CHAR16 teile[16][64]; UINTN tn = 0;
    UINTN i = 0;
    while (roh[i]) {
        while (roh[i] == L'\\') i++;
        if (!roh[i]) break;
        UINTN l = 0; CHAR16 t[64];
        while (roh[i] && roh[i] != L'\\' && l < 63) t[l++] = roh[i++];
        t[l] = 0;
        if (StrCmp(t, L".") == 0) continue;
        if (StrCmp(t, L"..") == 0) { if (tn) tn--; continue; }
        if (tn < 16) StrCpy(teile[tn++], t);
    }
    UINTN p = 0;
    aus[p++] = L'\\';
    for (UINTN k = 0; k < tn; k++) {
        for (UINTN j = 0; teile[k][j] && p + 2 < max; j++) aus[p++] = teile[k][j];
        if (k + 1 < tn && p + 2 < max) aus[p++] = L'\\';
    }
    aus[p] = 0;
}

/* Eingabe (evtl. mit "N:") zu Laufwerk + Pfad aufloesen. cur/cwd = aktuelles Laufwerk und Ordner.
 * Rueckgabe: Laufwerk, oder -1 (Meldung ausgegeben), wenn es das Laufwerk nicht gibt. */
static int shell_pfad(int cur, const CHAR16* cwd, const CHAR16* eingabe, CHAR16* aus, UINTN max) {
    int v, hat;
    const CHAR16* rest = vol_praefix(eingabe, &v, cur, &hat);
    if (v < 0 || (UINTN)v >= vol_n) { Print(T(L"Laufwerk %d: gibt es nicht ('vols' zeigt die Liste).\n"), v); return -1; }
    pfad_aufloesen(v == cur ? cwd : L"\\", rest, aus, max);
    return v;
}

static void shell_dir(const CHAR16* pfad) {
    EFI_FILE* root = wurzel_oeffnen();
    if (!root) { Print(T(L"Datentraeger nicht lesbar.\n")); return; }
    EFI_FILE* d;
    if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &d, (CHAR16*)pfad, EFI_FILE_MODE_READ, 0))) {
        Print(T(L"Pfad nicht gefunden: %s\n"), pfad);
        uefi_call_wrapper(root->Close, 1, root);
        return;
    }
    UINT8 puf[1024];
    UINTN anz = 0;
    pg_start();
    for (;;) {
        UINTN sz = sizeof(puf);
        if (EFI_ERROR(uefi_call_wrapper(d->Read, 3, d, &sz, puf)) || sz == 0) break;
        EFI_FILE_INFO* fi = (EFI_FILE_INFO*)puf;
        if (fi->Attribute & EFI_FILE_DIRECTORY) Print(T(L"  <DIR>        %s\n"), fi->FileName);
        else Print(L"  %10ld   %s\n", (INT64)fi->FileSize, fi->FileName);
        anz++;
        if (!pg_zeile()) break;
    }
    uefi_call_wrapper(d->Close, 1, d);
    uefi_call_wrapper(root->Close, 1, root);
}

/* Kopieren, auch zwischen Laufwerken. Existiert das Ziel, wird vorher gefragt. */
static int shell_kopieren(int vs, const CHAR16* von, int vd, const CHAR16* nach, int fragen) {
    vol_setzen(vs);
    void* d; UINTN n;
    if (!datei_lesen_ganz(von, &d, &n)) { vol_setzen(0); Print(T(L"Quelle nicht lesbar: %s\n"), von); return 0; }
    vol_setzen(vd);
    int ok = 0;
    if (fragen && datei_da(nach) && !bestaetigen(T(L"Die Zieldatei existiert schon - ueberschreiben?"))) { FreePool(d); vol_setzen(0); Print(T(L"Abgebrochen.\n")); return 1; }
    ok = datei_schreiben_ganz(nach, d, n);
    FreePool(d);
    vol_setzen(0);
    return ok;
}

/* 'boot': ein anderes System / EFI-Programm starten.
 *   boot N:        startet das auf Laufwerk N: installierte Win95OS mit DEREN Loader und Kernel
 *                  (\EFI\WIN95OS\BOOTX64.EFI, sonst \EFI\BOOT\BOOTX64.EFI)
 *   boot N:\pfad   startet die angegebene .EFI-Datei */
/* LoadImage-Fehler verstaendlich melden. Bei Secure Boot (EFI_SECURITY_VIOLATION) ein Klartext-Hinweis;
 * der technische Code nur auf Wunsch (Taste D) bzw. in der Shell. interaktiv=1: wartet auf eine Taste,
 * Rueckgabe egal. */
static void loadimage_fehler_zeigen(EFI_STATUS st, int interaktiv) {
    int sicher = (st == EFI_SECURITY_VIOLATION || st == EFI_ACCESS_DENIED);
    if (sicher) {
        Print(T(L"Secure Boot blockiert diesen Eintrag: Das Programm ist nicht signiert oder sein\n"
              L"Zertifikat ist in der Firmware nicht hinterlegt.\n"
              L"Abhilfe: das Win95OS-Zertifikat (win95os_signing.cer) in die Firmware eintragen\n"
              L"oder Secure Boot im Firmware-Setup ausschalten.\n"));
    } else {
        Print(T(L"Der Eintrag konnte nicht geladen werden (keine gueltige EFI-Datei oder Datentraeger-Fehler).\n"));
    }
    if (!interaktiv) { Print(L"Details: %r\n", st); return; }
    Print(T(L"D = Details anzeigen, andere Taste = zurueck zum Menue...\n"));
    EFI_INPUT_KEY k;
    warte_eingabe(&k, NULL, 0);
    if (k.UnicodeChar == L'd' || k.UnicodeChar == L'D') {
        Print(T(L"Details: LoadImage lieferte %r (0x%lx)\nBeliebige Taste druecken...\n"), st, (UINT64)st);
        warte_eingabe(&k, NULL, 0);
    }
}

static void shell_boot(int cur, const CHAR16* cwd, const CHAR16* arg) {
    int v, hat;
    const CHAR16* rest = vol_praefix(arg, &v, cur, &hat);
    if (v < 0 || (UINTN)v >= vol_n) { Print(T(L"Laufwerk %d: gibt es nicht.\n"), v); return; }
    CHAR16 pfad[300];
    vol_setzen(v);
    if (hat && rest[0] == 0) {
        if (datei_da(L"\\EFI\\WIN95OS\\BOOTX64.EFI")) StrCpy(pfad, L"\\EFI\\WIN95OS\\BOOTX64.EFI");
        else if (datei_da(L"\\EFI\\BOOT\\BOOTX64.EFI")) StrCpy(pfad, L"\\EFI\\BOOT\\BOOTX64.EFI");
        else { vol_setzen(0); Print(T(L"Auf Laufwerk %d: gibt es keinen Loader (\\EFI\\WIN95OS\\BOOTX64.EFI oder \\EFI\\BOOT\\BOOTX64.EFI).\n"), v); return; }
    } else {
        pfad_aufloesen(v == cur ? cwd : L"\\", rest, pfad, 300);
        if (!datei_da(pfad)) { vol_setzen(0); Print(T(L"Datei nicht gefunden: %d:%s\n"), v, pfad); return; }
    }
    Print(T(L"Starte %d:%s ...\n"), v, pfad);
    EFI_DEVICE_PATH* dp = FileDevicePath(vol_liste[v], pfad);
    vol_setzen(0);
    if (!dp) { Print(T(L"Geraetepfad konnte nicht gebildet werden.\n")); return; }
    EFI_HANDLE img;
    EFI_STATUS st = uefi_call_wrapper(BS->LoadImage, 6, FALSE, bm_image_handle, dp, NULL, 0, &img);
    if (EFI_ERROR(st)) { loadimage_fehler_zeigen(st, 0); return; }
    gui_ausgabe_echt(1);                         /* das gestartete Programm bekommt die echte Konsole */
    uefi_call_wrapper(BS->StartImage, 3, img, NULL, NULL);
    gui_ausgabe_echt(0);
    Print(T(L"Das gestartete Programm wurde beendet.\n"));
}


/* ---- Platzhalter, xcopy, edit, hexdump ----------------------------------- */
typedef struct { CHAR16 name[64]; UINT8 ist_dir; UINT64 groesse; } dent_t;

static int hat_wild(const CHAR16* s) { for (; *s; s++) if (*s == L'*' || *s == L'?') return 1; return 0; }
static CHAR16 gross16(CHAR16 c) { return (c >= L'a' && c <= L'z') ? (CHAR16)(c - 32) : c; }
static int wild_passt(const CHAR16* p, const CHAR16* t) {            /* * und ?, ohne Beachtung der Gross-/Kleinschreibung */
    while (*p) {
        if (*p == L'*') {
            while (*p == L'*') p++;
            if (!*p) return 1;
            for (; *t; t++) if (wild_passt(p, t)) return 1;
            return 0;
        }
        if (!*t) return 0;
        if (*p != L'?' && gross16(*p) != gross16(*t)) return 0;
        p++; t++;
    }
    return *t == 0;
}
/* "\a\b\*.cfg" -> dir "\a\b", muster "*.cfg" */
static void pfad_teilen(const CHAR16* voll, CHAR16* dir, CHAR16* muster) {
    UINTN n = StrLen((CHAR16*)voll), k = n;
    while (k > 0 && voll[k - 1] != L'\\') k--;
    StrCpy(muster, (CHAR16*)&voll[k]);
    if (k <= 1) StrCpy(dir, L"\\");
    else { UINTN i = 0; for (; i < k - 1; i++) dir[i] = voll[i]; dir[i] = 0; }
}
static void pfad_zusammen(const CHAR16* dir, const CHAR16* name, CHAR16* aus, UINTN max) {
    UINTN n = 0;
    for (; dir[n] && n < max - 2; n++) aus[n] = dir[n];
    if (n == 0 || aus[n - 1] != L'\\') aus[n++] = L'\\';
    for (UINTN i = 0; name[i] && n < max - 1; i++) aus[n++] = name[i];
    aus[n] = 0;
}
/* Ordnerinhalt (ohne . und ..) einlesen. Namen ab 64 Zeichen werden uebersprungen (*abg = 1). */
static UINTN dir_sammeln(const CHAR16* pfad, dent_t* out, UINTN max, int* abg) {
    UINTN n = 0;
    if (abg) *abg = 0;
    EFI_FILE* root = wurzel_oeffnen_fuer(pfad);
    if (!root) return 0;
    EFI_FILE* d;
    if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &d, (CHAR16*)pfad, EFI_FILE_MODE_READ, 0))) {
        uefi_call_wrapper(root->Close, 1, root); return 0;
    }
    UINT8 puf[1024];
    for (;;) {
        UINTN sz = sizeof(puf);
        if (EFI_ERROR(uefi_call_wrapper(d->Read, 3, d, &sz, puf)) || sz == 0) break;
        EFI_FILE_INFO* fi = (EFI_FILE_INFO*)puf;
        if (StrCmp(fi->FileName, L".") == 0 || StrCmp(fi->FileName, L"..") == 0) continue;
        if (StrLen(fi->FileName) >= 64) { if (abg) *abg = 1; continue; }
        if (n >= max) { if (abg) *abg = 1; break; }
        StrCpy(out[n].name, fi->FileName);
        out[n].ist_dir = (fi->Attribute & EFI_FILE_DIRECTORY) ? 1 : 0;
        out[n].groesse = fi->FileSize;
        n++;
    }
    uefi_call_wrapper(d->Close, 1, d);
    uefi_call_wrapper(root->Close, 1, root);
    return n;
}
static int ist_ordner(const CHAR16* pfad) {                          /* auf dem aktiven Laufwerk */
    if (StrCmp((CHAR16*)pfad, L"\\") == 0) return 1;
    EFI_FILE* root = wurzel_oeffnen_fuer(pfad); EFI_FILE* f; int r = 0;
    if (!root) return 0;
    if (!EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad, EFI_FILE_MODE_READ, 0))) {
        EFI_FILE_INFO* fi = LibFileInfo(f);
        if (fi) { r = (fi->Attribute & EFI_FILE_DIRECTORY) ? 1 : 0; FreePool(fi); }
        uefi_call_wrapper(f->Close, 1, f);
    }
    uefi_call_wrapper(root->Close, 1, root);
    return r;
}

#define DENT_MAX 256
/* dir mit Platzhalter */
static void shell_dir_wild(const CHAR16* dir, const CHAR16* muster) {
    dent_t* e = AllocatePool(sizeof(dent_t) * DENT_MAX);
    if (!e) { Print(T(L"Zu wenig Speicher.\n")); return; }
    int abg; UINTN n = dir_sammeln(dir, e, DENT_MAX, &abg), treffer = 0;
    pg_start();
    for (UINTN i = 0; i < n; i++) {
        if (!wild_passt(muster, e[i].name)) continue;
        if (e[i].ist_dir) Print(T(L"  <DIR>        %s\n"), e[i].name);
        else Print(L"  %10ld   %s\n", (INT64)e[i].groesse, e[i].name);
        treffer++;
        if (!pg_zeile()) break;
    }
    if (!treffer) Print(T(L"Keine passende Datei in %s\n"), dir);
    if (abg) Print(T(L"(Hinweis: sehr viele oder sehr lange Namen - nicht alles angezeigt)\n"));
    FreePool(e);
}

/* del mit Platzhalter: nur Dateien, einmal fragen */
static void shell_del_wild(int v, const CHAR16* dir, const CHAR16* muster) {
    dent_t* e = AllocatePool(sizeof(dent_t) * DENT_MAX);
    if (!e) { Print(T(L"Zu wenig Speicher.\n")); return; }
    vol_setzen(v);
    int abg; UINTN n = dir_sammeln(dir, e, DENT_MAX, &abg), treffer = 0, geloescht = 0;
    for (UINTN i = 0; i < n; i++) if (!e[i].ist_dir && wild_passt(muster, e[i].name)) treffer++;
    if (!treffer) { Print(T(L"Keine passende Datei in %d:%s\n"), v, dir); FreePool(e); return; }
    CHAR16 frage[200]; UnicodeSPrint(frage, sizeof(frage), T(L"%d Datei(en) in %d:%s loeschen (%s)?"), (int)treffer, v, dir, muster);
    if (bestaetigen(frage)) {
        for (UINTN i = 0; i < n; i++) if (!e[i].ist_dir && wild_passt(muster, e[i].name)) {
            CHAR16 pf[300]; pfad_zusammen(dir, e[i].name, pf, 300);
            if (datei_loeschen(pf)) geloescht++; else Print(T(L"  FEHLER: %s\n"), e[i].name);
        }
        Print(T(L"%d Datei(en) geloescht.\n"), (int)geloescht);
    }
    FreePool(e);
}

/* copy mit Platzhalter (Ziel = Ordner) */
static void shell_copy_wild(int vs, const CHAR16* sdir, const CHAR16* muster, int vd, const CHAR16* zdir) {
    dent_t* e = AllocatePool(sizeof(dent_t) * DENT_MAX);
    if (!e) { Print(T(L"Zu wenig Speicher.\n")); return; }
    vol_setzen(vs);
    int abg; UINTN n = dir_sammeln(sdir, e, DENT_MAX, &abg), treffer = 0, vorhanden = 0, ok = 0;
    vol_setzen(vd);
    if (!ist_ordner(zdir)) {
        if (!ordner_anlegen(zdir)) { Print(T(L"Zielordner %d:%s konnte nicht angelegt werden.\n"), vd, zdir); FreePool(e); vol_setzen(0); return; }
    }
    for (UINTN i = 0; i < n; i++) if (!e[i].ist_dir && wild_passt(muster, e[i].name)) {
        treffer++;
        CHAR16 zp[300]; pfad_zusammen(zdir, e[i].name, zp, 300);
        if (datei_da(zp)) vorhanden++;
    }
    if (!treffer) { Print(T(L"Keine passende Datei in %d:%s\n"), vs, sdir); FreePool(e); vol_setzen(0); return; }
    if (vorhanden) {
        CHAR16 frage[160]; UnicodeSPrint(frage, sizeof(frage), T(L"%d von %d Datei(en) existieren im Ziel schon - ueberschreiben?"), (int)vorhanden, (int)treffer);
        if (!bestaetigen(frage)) { Print(T(L"Abgebrochen.\n")); FreePool(e); vol_setzen(0); return; }
    }
    for (UINTN i = 0; i < n; i++) if (!e[i].ist_dir && wild_passt(muster, e[i].name)) {
        CHAR16 sp[300], zp[300]; pfad_zusammen(sdir, e[i].name, sp, 300); pfad_zusammen(zdir, e[i].name, zp, 300);
        if (shell_kopieren(vs, sp, vd, zp, 0)) ok++; else Print(T(L"  FEHLER: %s\n"), e[i].name);
    }
    Print(T(L"%d von %d Datei(en) kopiert.\n"), (int)ok, (int)treffer);
    FreePool(e);
    vol_setzen(0);
}

/* xcopy: Ordner samt Unterordnern kopieren */
static void xcopy_rek(int vs, const CHAR16* sp, int vd, const CHAR16* dp, int tiefe, UINTN* nd, UINTN* nf) {
    if (tiefe > 10) { Print(T(L"  (zu tief verschachtelt: %s)\n"), sp); (*nf)++; return; }
    dent_t* e = AllocatePool(sizeof(dent_t) * DENT_MAX);
    if (!e) { (*nf)++; return; }
    int abg; vol_setzen(vs);
    UINTN n = dir_sammeln(sp, e, DENT_MAX, &abg);
    if (abg) { Print(T(L"  (Hinweis: %s zu gross/zu lange Namen - nicht alles kopiert)\n"), sp); (*nf)++; }
    vol_setzen(vd);
    if (StrCmp((CHAR16*)dp, L"\\") != 0 && !ordner_anlegen(dp)) { Print(T(L"  FEHLER Ordner: %d:%s\n"), vd, dp); (*nf)++; FreePool(e); return; }
    for (UINTN i = 0; i < n; i++) {
        CHAR16 s2[300], d2[300];
        pfad_zusammen(sp, e[i].name, s2, 300); pfad_zusammen(dp, e[i].name, d2, 300);
        if (e[i].ist_dir) xcopy_rek(vs, s2, vd, d2, tiefe + 1, nd, nf);
        else if (shell_kopieren(vs, s2, vd, d2, 0)) { (*nd)++; Print(L"  %s\n", d2); }
        else { Print(T(L"  FEHLER: %s\n"), s2); (*nf)++; }
    }
    FreePool(e);
}
static void shell_xcopy(int vs, const CHAR16* sp, int vd, const CHAR16* dp) {
    vol_setzen(vs);
    if (!ist_ordner(sp)) { vol_setzen(0); Print(T(L"%d:%s ist kein Ordner (fuer einzelne Dateien: copy).\n"), vs, sp); return; }
    if (vs == vd) {                                                   /* nicht in sich selbst hinein kopieren */
        UINTN l = StrLen((CHAR16*)sp);
        int innen = StrCmp((CHAR16*)sp, L"\\") == 0 || (StrnCmp((CHAR16*)dp, (CHAR16*)sp, l) == 0 && (dp[l] == 0 || dp[l] == L'\\'));
        if (innen) { vol_setzen(0); Print(T(L"Ein Ordner kann nicht in sich selbst kopiert werden.\n")); return; }
    }
    vol_setzen(vd);
    CHAR16 frage[330];
    UnicodeSPrint(frage, sizeof(frage), T(L"Ordner %d:%s samt Inhalt nach %d:%s kopieren? Vorhandene Dateien werden ueberschrieben."), vs, sp, vd, dp);
    if (!bestaetigen(frage)) { vol_setzen(0); Print(T(L"Abgebrochen.\n")); return; }
    UINTN nd = 0, nf = 0;
    xcopy_rek(vs, sp, vd, dp, 0, &nd, &nf);
    vol_setzen(0);
    Print(T(L"%d Datei(en) kopiert, %d Fehler/Hinweis(e).\n"), (int)nd, (int)nf);
}

/* ---- hexdump ---- */
static void hexdump_zeile(const UINT8* d, UINTN n, UINT64 off, CHAR16* z) {
    static const CHAR16 hx[] = L"0123456789ABCDEF";
    UINTN p = 0;
    for (int i = 7; i >= 0; i--) z[p++] = hx[(off >> (i * 4)) & 15];
    z[p++] = L' '; z[p++] = L' ';
    for (UINTN i = 0; i < 16; i++) {
        if (i < n) { z[p++] = hx[d[i] >> 4]; z[p++] = hx[d[i] & 15]; } else { z[p++] = L' '; z[p++] = L' '; }
        z[p++] = L' ';
        if (i == 7) z[p++] = L' ';
    }
    z[p++] = L' '; z[p++] = L'|';
    for (UINTN i = 0; i < n; i++) z[p++] = (d[i] >= 32 && d[i] < 127) ? (CHAR16)d[i] : L'.';
    z[p++] = L'|'; z[p] = 0;
}
static void shell_hexdump(const CHAR16* pfad, UINT64 start) {
    void* d; UINTN n;
    if (!datei_lesen_ganz(pfad, &d, &n)) { Print(T(L"Datei nicht lesbar: %s\n"), pfad); return; }
    UINTN cols = 80, rows = 25;
    uefi_call_wrapper(ST->ConOut->QueryMode, 4, ST->ConOut, ST->ConOut->Mode->Mode, &cols, &rows);
    UINTN seite = rows > 5 ? rows - 3 : 16;
    UINT64 pos = start & ~15ULL;
    if (pos >= n) pos = 0;
    for (;;) {
        bm_cls();
        Print(T(L"%s  (%ld Bytes)\n"), pfad, (INT64)n);
        for (UINTN r = 0; r < seite && pos + r * 16 < n; r++) {
            UINT64 o = pos + r * 16; UINTN k = (n - o) < 16 ? (UINTN)(n - o) : 16;
            CHAR16 z[120]; hexdump_zeile((UINT8*)d + o, k, o, z);
            Print(L"%s\n", z);
        }
        Print(T(L"-- Enter/Leer/Bild runter: weiter   b/Bild hoch: zurueck   Esc: Ende --"));
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 0);
        if (k.ScanCode == SCAN_ESC) break;
        if (k.ScanCode == 0x09 || k.UnicodeChar == L'b' || k.UnicodeChar == L'B') { pos = pos >= seite * 16 ? pos - seite * 16 : 0; }
        else if (pos + seite * 16 < n) pos += seite * 16;
        else break;
    }
    FreePool(d);
    bm_cls();
}

/* ---- edit: einfacher Vollbild-Texteditor ---- */
#define EDIT_MAX 49152
static void edit_zeichnen(const CHAR8* t, UINTN len, UINTN cur, UINTN* top, UINTN* links, UINTN cols, UINTN rows,
                          const CHAR16* name, int dirty, const CHAR16* meld) {
    UINTN sicht = rows - 2;
    /* Zeile/Spalte des Cursors */
    UINTN cz = 0, cs = 0, ls = 0;
    for (UINTN i = 0; i < cur; i++) if (t[i] == '\n') { cz++; ls = i + 1; }
    cs = cur - ls;
    if (cz < *top) *top = cz;
    if (cz >= *top + sicht) *top = cz - sicht + 1;
    if (cs < *links) *links = cs;
    if (cs >= *links + cols - 1) *links = cs - (cols - 2);
    uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, FALSE);
    CHAR16 zl[260];
    /* Kopfzeile */
    uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, 0, 0);
    uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, EFI_BLACK | EFI_BACKGROUND_LIGHTGRAY);
    UnicodeSPrint(zl, sizeof(zl), T(L" EDIT %s%s   F2/Strg+S speichern  Esc beenden"), name, dirty ? L" *" : L"");
    UINTN l = StrLen(zl); while (l < cols - 1 && l < 250) zl[l++] = L' '; zl[l] = 0; if (l > cols - 1) zl[cols - 1] = 0;
    Print(L"%s", zl);
    uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK);
    /* Text ab Zeile *top */
    UINTN i = 0, z = 0;
    while (z < *top && i < len) { if (t[i] == '\n') z++; i++; }
    for (UINTN r = 0; r < sicht; r++) {
        uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, 0, r + 1);
        UINTN k = 0, sp = 0;
        if (i <= len && (z + r < *top + sicht)) {
            while (i < len && t[i] != '\n') { if (sp >= *links && k < cols - 1) zl[k++] = (t[i] >= 32 && t[i] < 127) ? (CHAR16)t[i] : L'?'; sp++; i++; }
            if (i < len) i++;
            else if (i == len) i = len + 1;                         /* Ende erreicht: restliche Zeilen leer */
        }
        while (k < cols - 1) zl[k++] = L' ';
        zl[k] = 0;
        Print(L"%s", zl);
    }
    /* Statuszeile */
    uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, 0, rows - 1);
    uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, EFI_BLACK | EFI_BACKGROUND_LIGHTGRAY);
    UnicodeSPrint(zl, sizeof(zl), T(L" Zeile %d, Spalte %d   %s"), (int)cz + 1, (int)cs + 1, meld ? meld : L"");
    l = StrLen(zl); while (l < cols - 1 && l < 250) zl[l++] = L' '; zl[l] = 0; if (l > cols - 1) zl[cols - 1] = 0;
    Print(L"%s", zl);
    uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK);
    uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, cs - *links, cz - *top + 1);
    uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, TRUE);
}
static void shell_edit(const CHAR16* pfad) {
    CHAR8* t = AllocatePool(EDIT_MAX + 16);
    if (!t) { Print(T(L"Zu wenig Speicher.\n")); return; }
    UINTN len = 0; int crlf = 0, neu = 0;
    void* d; UINTN n;
    if (datei_lesen_ganz(pfad, &d, &n)) {
        if (n > EDIT_MAX - 1024) { Print(T(L"Datei zu gross fuer edit (hoechstens %d Bytes).\n"), EDIT_MAX - 1024); FreePool(d); FreePool(t); return; }
        for (UINTN i = 0; i < n; i++) if (((CHAR8*)d)[i] == 0) { Print(T(L"Das sieht nach einer Binaerdatei aus - 'hexdump' zeigt sie an.\n")); FreePool(d); FreePool(t); return; }
        for (UINTN i = 0; i + 1 < n; i++) if (((CHAR8*)d)[i] == '\r' && ((CHAR8*)d)[i + 1] == '\n') { crlf = 1; break; }
        for (UINTN i = 0; i < n; i++) if (((CHAR8*)d)[i] != '\r') t[len++] = ((CHAR8*)d)[i];
        FreePool(d);
    } else {
        if (datei_da(pfad)) { Print(T(L"Datei nicht lesbar: %s\n"), pfad); FreePool(t); return; }
        neu = 1;
    }
    UINTN cols = 80, rows = 25;
    uefi_call_wrapper(ST->ConOut->QueryMode, 4, ST->ConOut, ST->ConOut->Mode->Mode, &cols, &rows);
    if (cols < 40) cols = 40;
    if (rows < 8) rows = 8;
    if (cols > 250) cols = 250;
    UINTN cur = 0, top = 0, links = 0, wunsch = 0; int dirty = 0;
    const CHAR16* meld = neu ? T(L"Neue Datei") : NULL;
    bm_cls();
    for (;;) {
        edit_zeichnen(t, len, cur, &top, &links, cols, rows, pfad, dirty, meld);
        meld = NULL;
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 0);
        /* Zeilenanfang / -ende des Cursors */
        UINTN ls = cur; while (ls > 0 && t[ls - 1] != '\n') ls--;
        UINTN le = cur; while (le < len && t[le] != '\n') le++;
        if (k.UnicodeChar == 0x13 || (k.UnicodeChar == 0 && k.ScanCode == 0x0C)) {                 /* Strg+S / F2 */
            UINTN extra = 0; if (crlf) for (UINTN i = 0; i < len; i++) if (t[i] == '\n') extra++;
            CHAR8* o = AllocatePool(len + extra + 1);
            if (o) {
                UINTN p = 0; for (UINTN i = 0; i < len; i++) { if (crlf && t[i] == '\n') o[p++] = '\r'; o[p++] = t[i]; }
                if (datei_schreiben_ganz(pfad, o, p)) { dirty = 0; meld = T(L"Gespeichert."); } else meld = T(L"FEHLER beim Speichern!");
                FreePool(o);
            } else meld = T(L"Zu wenig Speicher.");
        } else if (k.ScanCode == SCAN_ESC) {
            if (dirty) {
                uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, 0, rows - 1);
                Print(T(L" Aenderungen verwerfen?  Enter = ja, Esc = nein"));
                for (;;) { EFI_INPUT_KEY q; warte_eingabe(&q, NULL, 0); if (q.UnicodeChar == CHAR_CARRIAGE_RETURN) goto ende; if (q.ScanCode == SCAN_ESC) break; }
                bm_cls();
            } else goto ende;
        } else if (k.ScanCode == SCAN_LEFT) { if (cur > 0) cur--; }
        else if (k.ScanCode == SCAN_RIGHT) { if (cur < len) cur++; }
        else if (k.ScanCode == SCAN_HOME) { cur = ls; }
        else if (k.ScanCode == SCAN_END) { cur = le; }
        else if (k.ScanCode == SCAN_UP || k.ScanCode == SCAN_DOWN || k.ScanCode == 0x09 || k.ScanCode == 0x0A) {
            UINTN sprung = (k.ScanCode == 0x09 || k.ScanCode == 0x0A) ? rows - 3 : 1;
            int hoch = (k.ScanCode == SCAN_UP || k.ScanCode == 0x09);
            UINTN sp = cur - ls; if (wunsch > sp) sp = wunsch; 
            for (UINTN s = 0; s < sprung; s++) {
                if (hoch) { if (ls == 0) break; UINTN pe = ls - 1; UINTN ps = pe; while (ps > 0 && t[ps - 1] != '\n') ps--; ls = ps; le = pe; }
                else { if (le >= len) break; ls = le + 1; le = ls; while (le < len && t[le] != '\n') le++; }
            }
            cur = ls + ((le - ls) < sp ? (le - ls) : sp);
            wunsch = sp;                                              /* gewuenschte Spalte merken */
            goto weiter;
        }
        else if (k.ScanCode == SCAN_DELETE) { if (cur < len) { for (UINTN i = cur; i + 1 < len; i++) t[i] = t[i + 1]; len--; dirty = 1; } }
        else if (k.UnicodeChar == CHAR_BACKSPACE) { if (cur > 0) { for (UINTN i = cur - 1; i + 1 < len; i++) t[i] = t[i + 1]; len--; cur--; dirty = 1; } }
        else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN || (k.UnicodeChar >= 32 && k.UnicodeChar < 127) || k.UnicodeChar == CHAR_TAB) {
            UINTN anz = (k.UnicodeChar == CHAR_TAB) ? 4 : 1;
            if (len + anz < EDIT_MAX) {
                for (UINTN i = len; i > cur; i--) t[i - 1 + anz] = t[i - 1];
                for (UINTN a = 0; a < anz; a++) t[cur + a] = (k.UnicodeChar == CHAR_CARRIAGE_RETURN) ? '\n' : (k.UnicodeChar == CHAR_TAB ? ' ' : (CHAR8)k.UnicodeChar);
                len += anz; cur += anz; dirty = 1;
            } else meld = T(L"Datei zu gross.");
        }
        wunsch = 0;
        weiter: ;
    }
ende:
    uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, TRUE);
    bm_cls();
    FreePool(t);
}

/* diskpart (kernel/diskpart.c + boot/diskpart_efi.c) */
void dp_start(void);
const char* dp_prompt(void);
int dp_zeile(const char* zeile);
void dp_efi_init(EFI_HANDLE eigene_partition);

static void shell_diskpart(void) {
    dp_efi_init(eigenes_device_handle);
    dp_start();
    for (;;) {
        CHAR16 z[200]; char a[200];
        const char* pr = dp_prompt();
        for (UINTN i = 0; pr[i]; i++) { CHAR16 c[2] = { (unsigned char)pr[i], 0 }; Print(L"%s", c); }
        shell_zeile_lesen(z, 200);
        UINTN i = 0; for (; z[i] && i < 199; i++) a[i] = z[i] < 128 ? (char)z[i] : '?'; a[i] = 0;
        if (!dp_zeile(a)) break;
    }
    volumes_suchen();
}

/* ======================================================================
 * Erweiterte Shell-Werkzeuge: rd, hexedit, peinfo, elfinfo, bootorder
 * (Seitenweise Ausgabe pg_*, Befehlsverlauf: siehe shell_zeile_lesen_v)
 * ====================================================================== */

static int endet_auf(const CHAR16* s, const CHAR16* ext) {
    UINTN a = StrLen((CHAR16*)s), b = StrLen((CHAR16*)ext);
    if (a < b) return 0;
    for (UINTN i = 0; i < b; i++) if (gross16(s[a - b + i]) != gross16(ext[i])) return 0;
    return 1;
}

static void kuerzen(CHAR16* dst, const CHAR16* src, UINTN max) {      /* max = Zeichen ohne Ende */
    UINTN i = 0;
    for (; src[i] && i < max; i++) dst[i] = src[i];
    dst[i] = 0;
}

static void auffuellen(CHAR16* s, UINTN breite) {                      /* rechts mit Leerzeichen auf 'breite' */
    UINTN l = StrLen(s);
    while (l < breite) s[l++] = L' ';
    s[l] = 0;
}

/* ---- rd / rmdir ---- */
static void rd_zaehlen(const CHAR16* pfad, int tiefe, UINTN* nd, UINTN* nf) {
    if (tiefe > 12) return;
    dent_t* e = AllocatePool(sizeof(dent_t) * DENT_MAX);
    if (!e) return;
    int abg; UINTN n = dir_sammeln(pfad, e, DENT_MAX, &abg);
    for (UINTN i = 0; i < n; i++) {
        if (e[i].ist_dir) { CHAR16 p2[300]; pfad_zusammen(pfad, e[i].name, p2, 300); (*nd)++; rd_zaehlen(p2, tiefe + 1, nd, nf); }
        else (*nf)++;
    }
    FreePool(e);
}

static void rd_rek(const CHAR16* pfad, int tiefe, UINTN* fehler) {
    if (tiefe > 12) { (*fehler)++; return; }
    dent_t* e = AllocatePool(sizeof(dent_t) * DENT_MAX);
    if (!e) { (*fehler)++; return; }
    for (int durchgang = 0; durchgang < 50; durchgang++) {
        int abg; UINTN n = dir_sammeln(pfad, e, DENT_MAX, &abg), ok = 0;
        if (n == 0) break;
        for (UINTN i = 0; i < n; i++) {
            CHAR16 p2[300]; pfad_zusammen(pfad, e[i].name, p2, 300);
            if (e[i].ist_dir) rd_rek(p2, tiefe + 1, fehler);
            if (datei_loeschen(p2)) ok++;
        }
        if (!ok) break;                                                /* kein Fortschritt */
    }
    FreePool(e);
}

static void shell_rd(int v, const CHAR16* pfad, int rek) {
    vol_setzen(v);
    dent_t* e = AllocatePool(sizeof(dent_t) * DENT_MAX);
    if (!e) { Print(T(L"Zu wenig Speicher.\n")); return; }
    int abg; UINTN n = dir_sammeln(pfad, e, DENT_MAX, &abg);
    FreePool(e);
    CHAR16 frage[400];
    if (n == 0 && !abg) {
        UnicodeSPrint(frage, sizeof(frage), T(L"Leeren Ordner %d:%s entfernen?"), v, pfad);
        if (bestaetigen(frage)) Print(datei_loeschen(pfad) ? T(L"Ordner entfernt.\n") : T(L"FEHLER beim Entfernen.\n"));
        else Print(T(L"Abgebrochen.\n"));
        return;
    }
    if (!rek) {
        Print(T(L"Der Ordner ist nicht leer. Mit 'rd /s %s' wird er samt Inhalt geloescht.\n"), pfad);
        return;
    }
    UINTN nd = 0, nf = 0;
    rd_zaehlen(pfad, 0, &nd, &nf);
    UnicodeSPrint(frage, sizeof(frage), T(L"ALLES in %d:%s loeschen: %d Datei(en), %d Unterordner?\nDas kann nicht rueckgaengig gemacht werden."),
                  v, pfad, (int)nf, (int)nd);
    if (!bestaetigen(frage)) { Print(T(L"Abgebrochen.\n")); return; }
    if (StriCmp((CHAR16*)pfad, L"\\EFI") == 0 || StriCmp((CHAR16*)pfad, L"\\EFI\\BOOT") == 0 ||
        StriCmp((CHAR16*)pfad, L"\\EFI\\WIN95OS") == 0 || StriCmp((CHAR16*)pfad, L"\\EFI\\Microsoft") == 0) {
        if (!bestaetigen(T(L"ACHTUNG: Das ist ein Boot-Ordner - danach startet dieses System evtl. nicht mehr.\nWirklich loeschen?"))) { Print(T(L"Abgebrochen.\n")); return; }
    }
    UINTN fehler = 0;
    rd_rek(pfad, 0, &fehler);
    if (datei_loeschen(pfad) && !fehler) Print(T(L"Ordner samt Inhalt geloescht.\n"));
    else Print(T(L"Nicht alles konnte geloescht werden (Schreibschutz oder zu viele/zu lange Namen).\n"));
}

/* ---- Hilfsfunktionen: Zahlen / Bytes ---- */
static int hx_ziffer(CHAR16 c) {
    return (c >= L'0' && c <= L'9') ? c - L'0' : (c >= L'a' && c <= L'f') ? c - L'a' + 10 : (c >= L'A' && c <= L'F') ? c - L'A' + 10 : -1;
}

/* Hex ("1F40", "0x1F40") oder dezimal mit vorangestelltem "+" ("+8000"). */
static int zahl_parsen(const CHAR16* s, UINT64* out) {
    UINT64 v = 0; int dez = 0, n = 0;
    while (*s == L' ') s++;
    if (*s == L'+') { dez = 1; s++; }
    else if (s[0] == L'0' && (s[1] == L'x' || s[1] == L'X')) s += 2;
    for (; *s && *s != L' '; s++, n++) {
        int d = hx_ziffer(*s);
        if (d < 0 || (dez && d > 9)) return 0;
        v = v * (dez ? 10 : 16) + d;
    }
    if (!n) return 0;
    *out = v;
    return 1;
}

static UINT64 le_n(const UINT8* d, UINTN n, UINTN off, UINTN bytes) {
    if (off + bytes > n || off + bytes < off) return 0;
    UINT64 v = 0;
    for (UINTN i = bytes; i > 0; i--) v = (v << 8) | d[off + i - 1];
    return v;
}

/* ---- hexedit: Hex-Editor (Bytes ueberschreiben, Gehe zu, Suchen, Speichern mit .BAK) ---- */
#define HX_MAX (16u * 1024 * 1024)
#define HX_UP 1
#define HX_DOWN 2
#define HX_RIGHT 3
#define HX_LEFT 4
#define HX_HOME 5
#define HX_END 6
#define HX_PGUP 9
#define HX_PGDN 10
#define HX_F2 12
#define HX_F3 13
#define HX_F4 14
#define HX_F5 15

typedef struct { UINT8* d; UINT8* orig; UINTN n; UINTN cur; int nib; int ascii; UINTN top; UINTN geaend; } hx_t;
typedef struct { CHAR16 b[96]; UINTN l; int k; } hx_buf_t;

static UINT8 hx_muster[64];
static UINTN hx_mlen = 0;

static void hx_attr(int k) {
    UINTN a = k == 0 ? (EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK) :
              k == 1 ? (EFI_YELLOW | EFI_BACKGROUND_BLACK) :
              k == 2 ? (EFI_BLACK | EFI_BACKGROUND_LIGHTGRAY) :
                       (EFI_BLACK | EFI_BACKGROUND_CYAN);
    uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, a);
}
static void hx_flush(hx_buf_t* B) { if (B->l) { B->b[B->l] = 0; hx_attr(B->k); Print(L"%s", B->b); B->l = 0; } }
static void hx_putc(hx_buf_t* B, int k, CHAR16 c) {
    if (B->l && B->k != k) hx_flush(B);
    B->k = k;
    if (B->l < 94) B->b[B->l++] = c;
}

static void hx_set(hx_t* h, UINTN i, UINT8 v) {
    int war = h->d[i] != h->orig[i];
    h->d[i] = v;
    int ist = h->d[i] != h->orig[i];
    if (ist && !war) h->geaend++; else if (!ist && war) h->geaend--;
}

static void hx_zeile(hx_t* h, UINTN off) {
    static const CHAR16 hz[] = L"0123456789ABCDEF";
    hx_buf_t B; B.l = 0; B.k = 0;
    CHAR16 t[16]; UnicodeSPrint(t, sizeof(t), L"%08lx: ", (UINT64)off);
    for (UINTN i = 0; t[i]; i++) hx_putc(&B, 0, t[i]);
    for (UINTN i = 0; i < 16; i++) {
        hx_putc(&B, 0, L' ');
        if (i == 8) hx_putc(&B, 0, L' ');
        UINTN p = off + i;
        if (p >= h->n) { hx_putc(&B, 0, L' '); hx_putc(&B, 0, L' '); continue; }
        int k = (p == h->cur) ? (h->ascii ? 3 : 2) : (h->d[p] != h->orig[p] ? 1 : 0);
        hx_putc(&B, k, hz[h->d[p] >> 4]); hx_putc(&B, k, hz[h->d[p] & 15]);
    }
    hx_putc(&B, 0, L' '); hx_putc(&B, 0, L' ');
    for (UINTN i = 0; i < 16; i++) {
        UINTN p = off + i;
        if (p >= h->n) { hx_putc(&B, 0, L' '); continue; }
        int k = (p == h->cur) ? (h->ascii ? 2 : 3) : (h->d[p] != h->orig[p] ? 1 : 0);
        UINT8 c = h->d[p];
        hx_putc(&B, k, (c >= 32 && c < 127) ? (CHAR16)c : L'.');
    }
    hx_flush(&B);
    hx_attr(0);
}

static void hx_balken(UINTN zeile, const CHAR16* text, UINTN cols) {
    CHAR16 zl[200];
    kuerzen(zl, text, cols > 2 ? (cols - 1 < 190 ? cols - 1 : 190) : 60);
    auffuellen(zl, cols - 1 < 190 ? cols - 1 : 190);
    uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, 0, zeile);
    hx_attr(2);
    Print(L"%s", zl);
    hx_attr(0);
}

static void hx_zeichnen(hx_t* h, const CHAR16* name, const CHAR16* meld, UINTN cols, UINTN rows) {
    UINTN sicht = rows - 3;
    UINTN crow = h->cur / 16;
    if (crow < h->top) h->top = crow;
    if (crow >= h->top + sicht) h->top = crow - sicht + 1;
    uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, FALSE);
    CHAR16 zl[260];
    UnicodeSPrint(zl, sizeof(zl), T(L" HEXEDIT %s  (%ld Bytes)%s"), name, (INT64)h->n, h->geaend ? T(L"  [geaendert]") : L"");
    hx_balken(0, zl, cols);
    for (UINTN r = 0; r < sicht; r++) {
        uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, 0, r + 1);
        UINTN off = (h->top + r) * 16;
        if (off < h->n) hx_zeile(h, off);
        else { CHAR16 leer[100]; leer[0] = 0; auffuellen(leer, 77); hx_attr(0); Print(L"%s", leer); }
    }
    UnicodeSPrint(zl, sizeof(zl), T(L" Adresse %08lx  Wert %02x (%d)  Modus %s  Aenderungen: %d   %s"),
                  (UINT64)h->cur, (UINT32)h->d[h->cur], (int)h->d[h->cur], h->ascii ? L"TEXT" : L"HEX", (int)h->geaend, meld ? meld : L"");
    hx_balken(rows - 2, zl, cols);
    hx_balken(rows - 1, T(L" Pfeile  0-9/A-F Wert  Tab Hex/Text  F2 Speichern  F3 Gehe zu  F4 Suche  F5 weiter  Esc Ende"), cols);
}

/* Einzeilige Eingabe in der letzten Bildschirmzeile (ohne Zeilenumbruch, damit nichts scrollt). 0 = Esc. */
static int hx_eingabe(const CHAR16* prompt, CHAR16* buf, UINTN max, UINTN cols, UINTN rows) {
    UINTN l = 0, pl = StrLen((CHAR16*)prompt);
    for (;;) {
        CHAR16 zl[200];
        buf[l] = 0;
        UnicodeSPrint(zl, sizeof(zl), L"%s%s", prompt, buf);
        auffuellen(zl, cols - 1 < 190 ? cols - 1 : 190);
        uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, 0, rows - 1);
        hx_attr(2); Print(L"%s", zl); hx_attr(0);
        uefi_call_wrapper(ST->ConOut->SetCursorPosition, 3, ST->ConOut, pl + l, rows - 1);
        uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, TRUE);
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 0);
        if (k.ScanCode == SCAN_ESC) return 0;
        if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) { buf[l] = 0; return 1; }
        if (k.UnicodeChar == CHAR_BACKSPACE) { if (l) l--; }
        else if (k.UnicodeChar >= 32 && l + 1 < max && pl + l + 2 < cols) buf[l++] = k.UnicodeChar;
    }
}

/* Suchmuster: Text in Anfuehrungszeichen ("ELF") oder Hex-Bytes (7F 45 4C 46). */
static int hx_muster_parsen(const CHAR16* s) {
    UINTN n = 0;
    while (*s == L' ') s++;
    if (*s == L'"') {
        s++;
        while (*s && *s != L'"' && n < sizeof(hx_muster)) { if (*s > 127) return 0; hx_muster[n++] = (UINT8)*s++; }
    } else {
        for (;;) {
            while (*s == L' ') s++;
            if (!*s) break;
            int a = hx_ziffer(s[0]), b = s[1] ? hx_ziffer(s[1]) : -1;
            if (a < 0 || b < 0 || n >= sizeof(hx_muster)) return 0;
            hx_muster[n++] = (UINT8)(a * 16 + b);
            s += 2;
        }
    }
    if (!n) return 0;
    hx_mlen = n;
    return 1;
}

static int hx_suche(hx_t* h, UINTN von, UINTN* fund) {
    if (hx_mlen == 0 || hx_mlen > h->n) return 0;
    UINTN total = h->n - hx_mlen + 1;
    for (UINTN t = 0; t < total; t++) {
        UINTN i = (von + t) % total;
        if (h->d[i] == hx_muster[0] && CompareMem(h->d + i, hx_muster, hx_mlen) == 0) { *fund = i; return 1; }
    }
    return 0;
}

/* Speichern: .BAK (nur beim ersten Mal, damit das echte Original erhalten bleibt) -> schreiben -> zurueckLesen und vergleichen. */
static int hx_speichern(hx_t* h, const CHAR16* pfad, CHAR16* meld) {
    if (endet_auf(pfad, L".EFI")) {
        bm_cls();
        if (!bestaetigen(T(L"Dies ist eine .EFI-Datei: nach der Aenderung ist ihre Secure-Boot-Signatur ungueltig.\n"
                         L"Der PC startet sie dann nur noch mit ausgeschaltetem Secure Boot. Trotzdem speichern?"))) {
            StrCpy(meld, T(L"Nicht gespeichert.")); return 0;
        }
    }
    CHAR16 bak[330];
    UnicodeSPrint(bak, sizeof(bak), L"%s.BAK", pfad);
    int neu_bak = 0;
    if (!datei_da(bak)) {
        if (!datei_kopieren(pfad, bak) || !datei_da(bak)) { StrCpy(meld, T(L"FEHLER: .BAK nicht anlegbar - NICHT gespeichert.")); return 0; }
        neu_bak = 1;
    }
    if (!datei_schreiben_ganz(pfad, h->d, h->n)) {
        StrCpy(meld, T(L"FEHLER beim Schreiben! Original: .BAK (Datei evtl. defekt)")); return 0;
    }
    void* rb; UINTN rn;
    int ok = datei_lesen_ganz(pfad, &rb, &rn);
    if (ok) { ok = (rn == h->n && CompareMem(rb, h->d, h->n) == 0); FreePool(rb); }
    if (!ok) { StrCpy(meld, T(L"FEHLER: Kontrolle nach dem Schreiben stimmt nicht! Original: .BAK")); return 0; }
    CopyMem(h->orig, h->d, h->n);
    h->geaend = 0;
    StrCpy(meld, neu_bak ? T(L"Gespeichert. Original als .BAK gesichert.") : T(L"Gespeichert (.BAK = erstes Original bleibt)."));
    return 1;
}

static void shell_hexedit(const CHAR16* pfad) {
    void* dv; UINTN n;
    if (!datei_lesen_ganz(pfad, &dv, &n)) { Print(T(L"Datei nicht lesbar: %s\n"), pfad); return; }
    if (n == 0) { Print(T(L"Die Datei ist leer.\n")); FreePool(dv); return; }
    if (n > HX_MAX) { Print(T(L"Datei zu gross (%ld Bytes, Maximum 16 MB).\n"), (INT64)n); FreePool(dv); return; }
    UINT8* orig = AllocatePool(n);
    if (!orig) { Print(T(L"Zu wenig Speicher.\n")); FreePool(dv); return; }
    CopyMem(orig, dv, n);
    hx_t h; h.d = dv; h.orig = orig; h.n = n; h.cur = 0; h.nib = 0; h.ascii = 0; h.top = 0; h.geaend = 0;
    UINTN cols = 80, rows = 25;
    uefi_call_wrapper(ST->ConOut->QueryMode, 4, ST->ConOut, ST->ConOut->Mode->Mode, &cols, &rows);
    if (rows < 8) rows = 25;
    if (cols < 80) cols = 80;
    UINTN sicht = rows - 3;
    CHAR16 meld[100]; meld[0] = 0;
    bm_cls();
    for (;;) {
        hx_zeichnen(&h, pfad, meld, cols, rows);
        meld[0] = 0;
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 0);
        UINT16 sc = k.ScanCode; CHAR16 uc = k.UnicodeChar;
        int bewegt = 0;
        if (sc == SCAN_ESC) {
            if (h.geaend) {
                bm_cls();
                if (!bestaetigen(T(L"Es gibt ungespeicherte Aenderungen. Verwerfen und beenden?"))) continue;
            }
            break;
        }
        else if (sc == HX_UP)    { if (h.cur >= 16) h.cur -= 16; bewegt = 1; }
        else if (sc == HX_DOWN)  { if (h.cur + 16 < n) h.cur += 16; else if (h.cur / 16 < (n - 1) / 16) h.cur = n - 1; bewegt = 1; }
        else if (sc == HX_LEFT)  { if (h.cur > 0) h.cur--; bewegt = 1; }
        else if (sc == HX_RIGHT) { if (h.cur + 1 < n) h.cur++; bewegt = 1; }
        else if (sc == HX_HOME)  { h.cur -= h.cur % 16; bewegt = 1; }
        else if (sc == HX_END)   { h.cur = (h.cur | 15) < n ? (h.cur | 15) : n - 1; bewegt = 1; }
        else if (sc == HX_PGUP)  { UINTN s = sicht * 16; h.cur = h.cur >= s ? h.cur - s : h.cur % 16; bewegt = 1; }
        else if (sc == HX_PGDN)  { UINTN s = sicht * 16; h.cur = h.cur + s < n ? h.cur + s : n - 1; bewegt = 1; }
        else if (sc == HX_F2 || uc == 0x13) { hx_speichern(&h, pfad, meld); bm_cls(); }
        else if (sc == HX_F3 || uc == 0x07) {
            CHAR16 z[40]; z[0] = 0; UINT64 a;
            if (hx_eingabe(T(L" Gehe zu Adresse (hex, +dez fuer Dezimal): "), z, 30, cols, rows)) {
                if (zahl_parsen(z, &a) && a < n) { h.cur = (UINTN)a; h.top = (h.cur / 16 > sicht / 2) ? h.cur / 16 - sicht / 2 : 0; bewegt = 1; }
                else StrCpy(meld, T(L"Ungueltige Adresse."));
            }
        }
        else if (sc == HX_F4 || uc == 0x06) {
            CHAR16 z[80]; z[0] = 0;
            if (hx_eingabe(T(L" Suche (Hex: 7F 45 4C 46   oder Text: \"ELF\"): "), z, 70, cols, rows)) {
                UINTN f;
                if (!hx_muster_parsen(z)) StrCpy(meld, T(L"Ungueltiges Suchmuster."));
                else if (hx_suche(&h, h.cur + 1, &f)) { h.cur = f; h.top = (f / 16 > sicht / 2) ? f / 16 - sicht / 2 : 0; bewegt = 1; StrCpy(meld, T(L"Gefunden.")); }
                else StrCpy(meld, T(L"Nicht gefunden."));
            }
        }
        else if (sc == HX_F5) {
            UINTN f;
            if (!hx_mlen) StrCpy(meld, T(L"Erst mit F4 suchen."));
            else if (hx_suche(&h, h.cur + 1, &f)) { h.cur = f; h.top = (f / 16 > sicht / 2) ? f / 16 - sicht / 2 : 0; bewegt = 1; StrCpy(meld, T(L"Naechster Treffer.")); }
            else StrCpy(meld, T(L"Nicht gefunden."));
        }
        else if (uc == CHAR_TAB) { h.ascii = !h.ascii; bewegt = 1; }
        else if (uc == CHAR_BACKSPACE) { if (h.cur > 0) h.cur--; bewegt = 1; }
        else if (!h.ascii && hx_ziffer(uc) >= 0) {
            int dz = hx_ziffer(uc);
            if (h.nib == 0) { hx_set(&h, h.cur, (UINT8)((dz << 4) | (h.d[h.cur] & 15))); h.nib = 1; }
            else { hx_set(&h, h.cur, (UINT8)((h.d[h.cur] & 0xF0) | dz)); h.nib = 0; if (h.cur + 1 < n) h.cur++; }
        }
        else if (h.ascii && uc >= 32 && uc < 127) {
            hx_set(&h, h.cur, (UINT8)uc);
            if (h.cur + 1 < n) h.cur++;
        }
        if (bewegt) h.nib = 0;
    }
    FreePool(dv); FreePool(orig);
    hx_attr(0);
    uefi_call_wrapper(ST->ConOut->EnableCursor, 2, ST->ConOut, TRUE);
    bm_cls();
}

/* ---- peinfo: PE32/PE32+ (EFI-Programme), nur lesen ---- */
#define PZ() do { if (!pg_zeile()) goto ende; } while (0)

static void shell_peinfo(const CHAR16* pfad) {
    void* dv; UINTN n;
    if (!datei_lesen_ganz(pfad, &dv, &n)) { Print(T(L"Datei nicht lesbar: %s\n"), pfad); return; }
    UINT8* d = dv;
    pg_start();
    if (n < 64 || d[0] != 'M' || d[1] != 'Z') { Print(T(L"Keine PE-Datei (kein 'MZ'-Kopf).\n")); goto ende; }
    UINTN pe = (UINTN)le_n(d, n, 0x3C, 4);
    if (pe + 24 > n || d[pe] != 'P' || d[pe + 1] != 'E' || d[pe + 2] != 0 || d[pe + 3] != 0) { Print(T(L"Kein gueltiger PE-Kopf (Signatur 'PE' fehlt).\n")); goto ende; }
    UINT32 mach = (UINT32)le_n(d, n, pe + 4, 2), nsec = (UINT32)le_n(d, n, pe + 6, 2);
    UINT32 stamp = (UINT32)le_n(d, n, pe + 8, 4), optsz = (UINT32)le_n(d, n, pe + 20, 2), chars = (UINT32)le_n(d, n, pe + 22, 2);
    UINTN opt = pe + 24;
    UINT32 magic = (UINT32)le_n(d, n, opt, 2);
    int plus = (magic == 0x20B);
    const CHAR16* mn = mach == 0x8664 ? L"x86-64 (AMD64)" : mach == 0x14C ? T(L"x86 (32 Bit)") : mach == 0xAA64 ? L"ARM64" :
                       mach == 0x1C4 ? L"ARM (Thumb-2)" : mach == 0x5064 ? L"RISC-V 64" : T(L"unbekannt");
    Print(T(L"%s  (%ld Bytes)\n"), pfad, (INT64)n); PZ();
    Print(T(L"  Format          %s\n"), plus ? T(L"PE32+ (64 Bit)") : magic == 0x10B ? T(L"PE32 (32 Bit)") : T(L"unbekannte Optional-Header-Kennung")); PZ();
    Print(T(L"  Architektur     %s (0x%04x)\n"), mn, mach); PZ();
    Print(T(L"  Zeitstempel     0x%08x%s\n"), stamp, stamp == 0 ? T(L"  (0 = reproduzierbarer Build)") : L""); PZ();
    Print(T(L"  Merkmale        0x%04x%s%s\n"), chars, (chars & 2) ? T(L"  ausfuehrbar") : L"", (chars & 0x2000) ? T(L"  DLL") : L""); PZ();
    if (magic != 0x20B && magic != 0x10B) goto ende;
    UINT32 entry = (UINT32)le_n(d, n, opt + 16, 4);
    UINT64 base = plus ? le_n(d, n, opt + 24, 8) : le_n(d, n, opt + 28, 4);
    UINT32 sub = (UINT32)le_n(d, n, opt + 68, 2), dllc = (UINT32)le_n(d, n, opt + 70, 2);
    const CHAR16* sn = sub == 10 ? T(L"EFI-Anwendung") : sub == 11 ? T(L"EFI-Bootdienst-Treiber") : sub == 12 ? T(L"EFI-Laufzeit-Treiber") :
                       sub == 13 ? T(L"EFI-ROM") : sub == 3 ? T(L"Windows-Konsole") : sub == 2 ? T(L"Windows-GUI") : T(L"anderes");
    Print(T(L"  Subsystem       %s (%d)\n"), sn, (int)sub); PZ();
    Print(T(L"  Einstiegspunkt  RVA 0x%x\n"), entry); PZ();
    Print(T(L"  Ladeadresse     0x%lx   Abbildgroesse %d Bytes\n"), base, (int)le_n(d, n, opt + 56, 4)); PZ();
    Print(T(L"  Ausrichtung     Sektion %d, Datei %d\n"), (int)le_n(d, n, opt + 32, 4), (int)le_n(d, n, opt + 36, 4)); PZ();
    Print(T(L"  Schutz          ASLR %s, NX %s\n"), (dllc & 0x40) ? L"ja" : T(L"nein"), (dllc & 0x100) ? L"ja" : T(L"nein")); PZ();
    UINT32 ndd = (UINT32)le_n(d, n, opt + (plus ? 108 : 92), 4);
    UINTN dd = opt + (plus ? 112 : 96);
    if (ndd > 4 && dd + 40 <= n) {
        UINT32 so = (UINT32)le_n(d, n, dd + 32, 4), ss = (UINT32)le_n(d, n, dd + 36, 4);
        if (ss) Print(T(L"  Signatur        JA - Authenticode-Block %d Bytes bei Dateioffset 0x%x%s\n                  (vorhanden, aber das Zertifikat wird hier NICHT geprueft)\n"),
                      (int)ss, so, ((UINT64)so + ss > n) ? T(L"  [liegt ausserhalb der Datei!]") : L"");
        else Print(T(L"  Signatur        nein (fuer Secure Boot ungeeignet)\n"));
    } else Print(T(L"  Signatur        nein (fuer Secure Boot ungeeignet)\n"));
    PZ();
    Print(T(L"\n  Sektionen: %d\n  Name      Groesse(RAM)  Groesse(Datei)  RVA        Dateioffs.  Rechte\n"), (int)nsec); PZ(); PZ();
    UINTN sh = opt + optsz;
    for (UINT32 i = 0; i < nsec; i++) {
        UINTN o = sh + (UINTN)i * 40;
        if (o + 40 > n) { Print(T(L"  (Sektionstabelle endet vorzeitig - Datei abgeschnitten?)\n")); break; }
        CHAR16 nm[12]; UINTN k = 0;
        for (; k < 8 && d[o + k]; k++) nm[k] = (d[o + k] >= 32 && d[o + k] < 127) ? (CHAR16)d[o + k] : L'?';
        nm[k] = 0; auffuellen(nm, 8);
        UINT32 fl = (UINT32)le_n(d, n, o + 36, 4);
        Print(L"  %s  %12d  %14d  0x%08x 0x%08x  %c%c%c\n", nm, (int)le_n(d, n, o + 8, 4), (int)le_n(d, n, o + 16, 4),
              (UINT32)le_n(d, n, o + 12, 4), (UINT32)le_n(d, n, o + 20, 4),
              (fl & 0x40000000) ? L'R' : L'-', (fl & 0x80000000) ? L'W' : L'-', (fl & 0x20000000) ? L'X' : L'-');
        PZ();
    }
ende:
    FreePool(dv);
    Print(L"\n");
}

/* ---- elfinfo: ELF32/ELF64 (little endian), nur lesen ---- */
static void shell_elfinfo(const CHAR16* pfad) {
    void* dv; UINTN n;
    if (!datei_lesen_ganz(pfad, &dv, &n)) { Print(T(L"Datei nicht lesbar: %s\n"), pfad); return; }
    UINT8* d = dv;
    pg_start();
    if (n < 52 || d[0] != 0x7F || d[1] != 'E' || d[2] != 'L' || d[3] != 'F') { Print(T(L"Keine ELF-Datei (Kennung 7F 'ELF' fehlt).\n")); goto ende; }
    int is64 = (d[4] == 2);
    if (d[4] != 1 && d[4] != 2) { Print(T(L"Unbekannte ELF-Klasse %d.\n"), (int)d[4]); goto ende; }
    if (d[5] != 1) { Print(T(L"Nur Little-Endian-ELF wird unterstuetzt.\n")); goto ende; }
    if (is64 && n < 64) { Print(T(L"ELF64-Kopf abgeschnitten.\n")); goto ende; }
    UINT32 type = (UINT32)le_n(d, n, 16, 2), mach = (UINT32)le_n(d, n, 18, 2);
    UINT64 entry = is64 ? le_n(d, n, 24, 8) : le_n(d, n, 24, 4);
    UINT64 phoff = is64 ? le_n(d, n, 32, 8) : le_n(d, n, 28, 4);
    UINT64 shoff = is64 ? le_n(d, n, 40, 8) : le_n(d, n, 32, 4);
    UINT32 phent = (UINT32)le_n(d, n, is64 ? 54 : 42, 2), phnum = (UINT32)le_n(d, n, is64 ? 56 : 44, 2);
    UINT32 shent = (UINT32)le_n(d, n, is64 ? 58 : 46, 2), shnum = (UINT32)le_n(d, n, is64 ? 60 : 48, 2), shstr = (UINT32)le_n(d, n, is64 ? 62 : 50, 2);
    const CHAR16* tn = type == 1 ? T(L"REL (Objektdatei)") : type == 2 ? T(L"EXEC (ausfuehrbar)") : type == 3 ? T(L"DYN (Bibliothek/PIE)") : type == 4 ? T(L"CORE (Speicherabzug)") : T(L"unbekannt");
    const CHAR16* mn = mach == 62 ? L"x86-64" : mach == 3 ? L"x86 (i386)" : mach == 183 ? L"AArch64" : mach == 40 ? L"ARM" : mach == 243 ? L"RISC-V" : T(L"unbekannt");
    Print(T(L"%s  (%ld Bytes)\n"), pfad, (INT64)n); PZ();
    Print(T(L"  Format          ELF%d, Little Endian\n"), is64 ? 64 : 32); PZ();
    Print(T(L"  Typ             %s\n"), tn); PZ();
    Print(T(L"  Architektur     %s (%d)\n"), mn, (int)mach); PZ();
    Print(T(L"  Einstiegspunkt  0x%lx\n"), entry); PZ();

    Print(T(L"\n  Programmkopf-Eintraege (Segmente): %d\n"), (int)phnum); PZ(); PZ();
    if (phnum) { Print(T(L"  Typ        Offset       Virt.Adresse       Datei     Speicher   Rechte\n")); PZ(); }
    for (UINT32 i = 0; i < phnum && phent >= (is64 ? 56u : 32u); i++) {
        UINTN o = (UINTN)phoff + (UINTN)i * phent;
        if (o + (is64 ? 56 : 32) > n) { Print(T(L"  (Tabelle ausserhalb der Datei)\n")); break; }
        UINT32 pt = (UINT32)le_n(d, n, o, 4), fl;
        UINT64 poff, pva, pfs, pms;
        if (is64) { fl = (UINT32)le_n(d, n, o + 4, 4); poff = le_n(d, n, o + 8, 8); pva = le_n(d, n, o + 16, 8); pfs = le_n(d, n, o + 32, 8); pms = le_n(d, n, o + 40, 8); }
        else      { poff = le_n(d, n, o + 4, 4); pva = le_n(d, n, o + 8, 4); pfs = le_n(d, n, o + 16, 4); pms = le_n(d, n, o + 20, 4); fl = (UINT32)le_n(d, n, o + 24, 4); }
        const CHAR16* pn = pt == 1 ? L"LOAD   " : pt == 2 ? L"DYNAMIC" : pt == 3 ? L"INTERP " : pt == 4 ? L"NOTE   " : pt == 6 ? L"PHDR   " : pt == 7 ? L"TLS    " :
                           pt == 0x6474e550 ? L"EH_FRAM" : pt == 0x6474e551 ? L"STACK  " : pt == 0x6474e552 ? L"RELRO  " : pt == 0x6474e553 ? L"PROP   " : T(L"andere ");
        Print(L"  %s  0x%08lx  0x%016lx  %8ld  %8ld   %c%c%c%s\n", pn, poff, pva, (INT64)pfs, (INT64)pms,
              (fl & 4) ? L'R' : L'-', (fl & 2) ? L'W' : L'-', (fl & 1) ? L'X' : L'-', (poff + pfs > n) ? T(L"  [Datei zu kurz]") : L"");
        PZ();
    }

    Print(T(L"\n  Sektionen: %d\n"), (int)shnum); PZ(); PZ();
    if (shnum && shent >= (is64 ? 64u : 40u)) {
        UINTN stroff = 0, strsz = 0;
        if (shstr < shnum) {
            UINTN so = (UINTN)shoff + (UINTN)shstr * shent;
            stroff = (UINTN)(is64 ? le_n(d, n, so + 24, 8) : le_n(d, n, so + 16, 4));
            strsz = (UINTN)(is64 ? le_n(d, n, so + 32, 8) : le_n(d, n, so + 20, 4));
            if (stroff + strsz > n) { stroff = 0; strsz = 0; }
        }
        Print(T(L"  Nr  Name                 Typ        Adresse             Offset     Groesse\n")); PZ();
        for (UINT32 i = 0; i < shnum; i++) {
            UINTN o = (UINTN)shoff + (UINTN)i * shent;
            if (o + (is64 ? 64 : 40) > n) { Print(T(L"  (Tabelle ausserhalb der Datei)\n")); break; }
            UINT32 nm_off = (UINT32)le_n(d, n, o, 4), st = (UINT32)le_n(d, n, o + 4, 4);
            UINT64 addr = is64 ? le_n(d, n, o + 16, 8) : le_n(d, n, o + 12, 4);
            UINT64 off = is64 ? le_n(d, n, o + 24, 8) : le_n(d, n, o + 16, 4);
            UINT64 sz = is64 ? le_n(d, n, o + 32, 8) : le_n(d, n, o + 20, 4);
            CHAR16 nm[24]; UINTN k = 0;
            if (strsz && nm_off < strsz)
                for (; k < 20 && nm_off + k < strsz && d[stroff + nm_off + k]; k++) { UINT8 c = d[stroff + nm_off + k]; nm[k] = (c >= 32 && c < 127) ? (CHAR16)c : L'?'; }
            nm[k] = 0; auffuellen(nm, 20);
            const CHAR16* tn2 = st == 0 ? L"NULL    " : st == 1 ? L"PROGBITS" : st == 2 ? L"SYMTAB  " : st == 3 ? L"STRTAB  " : st == 4 ? L"RELA    " :
                                st == 6 ? L"DYNAMIC " : st == 7 ? L"NOTE    " : st == 8 ? L"NOBITS  " : st == 9 ? L"REL     " : T(L"andere  ");
            Print(L"  %2d  %s %s  0x%016lx  0x%08lx %8ld\n", (int)i, nm, tn2, addr, off, (INT64)sz);
            PZ();
        }
    } else if (shnum) Print(T(L"  (Sektionstabelle unbrauchbar)\n"));
ende:
    FreePool(dv);
    Print(L"\n");
}

/* ---- bootorder: UEFI-Boot-Eintraege (wie efibootmgr) ---- */
#define BO_MAX 32
#define BO_ATTR (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)
typedef struct { UINT16 slot; int da; UINT32 attr; CHAR16 desc[40]; CHAR16 pfad[100]; } bo_e_t;
static EFI_GUID bo_guid = EFI_GLOBAL_VARIABLE;
static bo_e_t bo_e[BO_MAX];
static UINTN bo_n = 0;
static UINT16 bo_order[BO_MAX];
static UINTN bo_order_n = 0;
static int bo_zu_viele = 0;

static void bo_slotname(UINT16 s, CHAR16* nm) {
    static const CHAR16 hz[] = L"0123456789ABCDEF";
    nm[0] = L'B'; nm[1] = L'o'; nm[2] = L'o'; nm[3] = L't';
    nm[4] = hz[(s >> 12) & 15]; nm[5] = hz[(s >> 8) & 15]; nm[6] = hz[(s >> 4) & 15]; nm[7] = hz[s & 15]; nm[8] = 0;
}

static int bo_slot_aus_name(const CHAR16* nm, UINT16* s) {
    if (StrLen((CHAR16*)nm) != 8 || nm[0] != L'B' || nm[1] != L'o' || nm[2] != L'o' || nm[3] != L't') return 0;
    UINT16 v = 0;
    for (int i = 4; i < 8; i++) {
        CHAR16 c = nm[i];
        int d = (c >= L'0' && c <= L'9') ? c - L'0' : (c >= L'A' && c <= L'F') ? c - L'A' + 10 : -1;
        if (d < 0) return 0;
        v = (UINT16)(v * 16 + d);
    }
    *s = v;
    return 1;
}

static int bo_dp_ok(const UINT8* b, UINTN len) {
    UINTN off = 0;
    while (off + 4 <= len) {
        UINTN l = b[off + 2] | (b[off + 3] << 8);
        if (l < 4) return 0;
        if (b[off] == 0x7F && b[off + 1] == 0xFF) return 1;
        off += l;
    }
    return 0;
}

static void bo_parsen(UINT16 slot, bo_e_t* e) {
    CHAR16 nm[16]; bo_slotname(slot, nm);
    UINTN sz = 0;
    UINT8* v = LibGetVariableAndSize(nm, &bo_guid, &sz);
    e->slot = slot; e->da = (v != NULL); e->attr = 0;
    StrCpy(e->desc, T(L"(Eintrag fehlt)")); e->pfad[0] = 0;
    if (!v) return;
    if (sz >= 8) {
        e->attr = (UINT32)le_n(v, sz, 0, 4);
        UINTN fpl = (UINTN)le_n(v, sz, 4, 2), p = 6, k = 0;
        while (p + 1 < sz && !(v[p] == 0 && v[p + 1] == 0)) { if (k < 39) e->desc[k++] = (CHAR16)(v[p] | (v[p + 1] << 8)); p += 2; }
        e->desc[k] = 0; p += 2;
        if (p + fpl <= sz && fpl >= 4 && bo_dp_ok(v + p, fpl)) {
            CHAR16* t = DevicePathToStr((EFI_DEVICE_PATH*)(v + p));
            if (t) { kuerzen(e->pfad, t, 99); FreePool(t); }
        }
    } else StrCpy(e->desc, T(L"(unlesbar)"));
    FreePool(v);
}

static void bo_laden(void) {
    UINTN sz = 0;
    UINT16* o = LibGetVariableAndSize(L"BootOrder", &bo_guid, &sz);
    bo_zu_viele = 0; bo_order_n = 0; bo_n = 0;
    if (o) {
        UINTN m = sz / 2;
        if (m > BO_MAX) { m = BO_MAX; bo_zu_viele = 1; }
        for (UINTN i = 0; i < m; i++) bo_order[i] = o[i];
        bo_order_n = m;
        FreePool(o);
    }
    UINT16 alle[64]; UINTN an = 0;
    CHAR16 nm[256]; EFI_GUID g; nm[0] = 0; SetMem(&g, sizeof(g), 0);
    for (;;) {
        UINTN nsz = sizeof(nm);
        EFI_STATUS st = uefi_call_wrapper(RT->GetNextVariableName, 3, &nsz, nm, &g);
        if (EFI_ERROR(st)) break;
        UINT16 s;
        if (CompareGuid(&g, &bo_guid) == 0 && bo_slot_aus_name(nm, &s) && an < 64) alle[an++] = s;
    }
    for (UINTN i = 0; i < bo_order_n && bo_n < BO_MAX; i++) bo_parsen(bo_order[i], &bo_e[bo_n++]);
    for (UINTN i = 0; i < an && bo_n < BO_MAX; i++) {
        int drin = 0;
        for (UINTN j = 0; j < bo_order_n; j++) if (bo_order[j] == alle[i]) drin = 1;
        if (!drin) bo_parsen(alle[i], &bo_e[bo_n++]);
    }
}

static void bo_zeigen(void) {
    UINTN cols = 80, rows = 25;
    uefi_call_wrapper(ST->ConOut->QueryMode, 4, ST->ConOut, ST->ConOut->Mode->Mode, &cols, &rows);
    UINTN sz = 0; UINT16 cur = 0xFFFF, nxt = 0xFFFF;
    UINT16* p = LibGetVariableAndSize(L"BootCurrent", &bo_guid, &sz); if (p && sz >= 2) cur = *p; if (p) FreePool(p);
    sz = 0; p = LibGetVariableAndSize(L"BootNext", &bo_guid, &sz); if (p && sz >= 2) nxt = *p; if (p) FreePool(p);
    UINTN pmax = cols > 62 ? cols - 50 : 12;
    pg_start();
    Print(T(L"     Nr  Slot  Aktiv  Beschreibung            Pfad\n"));
    for (UINTN i = 0; i < bo_n; i++) {
        CHAR16 ds[40], pf[100];
        kuerzen(ds, bo_e[i].desc, 22); auffuellen(ds, 22);
        kuerzen(pf, bo_e[i].pfad, pmax);
        int in_order = i < bo_order_n;
        Print(L"  %c%c %2d  %04x  %s  %s  %s\n", bo_e[i].slot == cur ? L'*' : L' ', bo_e[i].slot == nxt ? L'N' : L' ', (int)i + 1,
              (UINT32)bo_e[i].slot, bo_e[i].da ? ((bo_e[i].attr & 1) ? L"ja   " : T(L"nein ")) : L"-    ", ds, pf);
        if (!in_order && i == bo_order_n) { /* Hinweis erst nach der Liste */ }
        if (!pg_zeile()) return;
    }
    if (bo_n == 0) Print(T(L"  (keine Boot-Eintraege gefunden)\n"));
    CHAR16 zl[200]; UINTN l = 0;
    StrCpy(zl, T(L"  Reihenfolge:"));
    for (UINTN i = 0; i < bo_order_n && l < 150; i++) { CHAR16 t[12]; UnicodeSPrint(t, sizeof(t), L" %04x", (UINT32)bo_order[i]); StrCat(zl, t); l = StrLen(zl); }
    Print(L"%s%s\n", zl, bo_order_n ? L"" : T(L" (leer - die Firmware waehlt selbst)"));
    if (bo_n > bo_order_n && !bo_zu_viele) Print(T(L"  Eintraege unterhalb der Reihenfolge sind NICHT in der Boot-Reihenfolge ('first Nr' nimmt sie auf).\n"));
    Print(T(L"  * = diesmal gestartet   N = naechster Start (BootNext)\n"));
    if (bo_zu_viele) Print(T(L"  ACHTUNG: mehr als %d Eintraege - Aenderungen der Reihenfolge sind gesperrt.\n"), BO_MAX);
}

static int bo_order_schreiben(const UINT16* o, UINTN n) {
    EFI_STATUS st = uefi_call_wrapper(RT->SetVariable, 5, L"BootOrder", &bo_guid, BO_ATTR, n * 2, (void*)o);
    if (EFI_ERROR(st)) { Print(T(L"FEHLER beim Schreiben der Reihenfolge (%r).\n"), st); return 0; }
    return 1;
}

static void bo_zeile_teilen(CHAR16* z, CHAR16** cmd, CHAR16** a1, CHAR16** rest) {
    UINTN i = 0;
    *cmd = *a1 = *rest = NULL;
    while (z[i] == L' ') i++;
    if (!z[i]) return;
    *cmd = &z[i];
    while (z[i] && z[i] != L' ') i++;
    if (z[i]) z[i++] = 0;
    while (z[i] == L' ') i++;
    if (!z[i]) return;
    *a1 = &z[i];
    while (z[i] && z[i] != L' ') i++;
    if (z[i]) z[i++] = 0;
    while (z[i] == L' ') i++;
    if (z[i]) *rest = &z[i];
}

static int bo_nr(const CHAR16* s, UINTN* idx) {              /* "Nr" aus der Liste (1-basiert) -> Index */
    if (!s) { Print(T(L"Nr fehlt (siehe 'list').\n")); return 0; }
    UINTN v = 0;
    for (const CHAR16* c = s; *c; c++) { if (*c < L'0' || *c > L'9') { Print(T(L"'%s' ist keine Nummer.\n"), s); return 0; } v = v * 10 + (*c - L'0'); }
    if (v < 1 || v > bo_n) { Print(T(L"Nr %d gibt es nicht (1 bis %d).\n"), (int)v, (int)bo_n); return 0; }
    *idx = v - 1;
    return 1;
}

static void shell_bootorder(void) {
    static const CHAR16* hilfe =
        L"  list              Eintraege zeigen\n"
        L"  up Nr / down Nr   Eintrag in der Reihenfolge verschieben\n"
        L"  first Nr          Eintrag an die erste Stelle (nimmt ihn auch in die Reihenfolge auf)\n"
        L"  next Nr           nur beim naechsten Start diesen Eintrag benutzen (BootNext)\n"
        L"  active Nr / inactive Nr   Eintrag ein-/ausschalten\n"
        L"  del Nr            Eintrag loeschen (die Dateien bleiben unberuehrt)\n"
        L"  add <laufwerk:\\pfad\\datei.efi> [Name]   neuen Eintrag anlegen (z.B. add 0:\\EFI\\BOOT\\BOOTMGR.EFI)\n"
        L"  exit              zurueck zur Shell\n"
        L"  Nr = Nummer aus der Liste. Jede Aenderung wird erst nach Enter bestaetigt.\n";
    bo_laden();
    Print(T(L"UEFI-Boot-Eintraege (NVRAM der Firmware):\n"));
    bo_zeigen();
    for (;;) {
        Print(L"bootorder> ");
        CHAR16 z[300];
        shell_zeile_lesen(z, 300);
        CHAR16 *c, *a1, *rest;
        bo_zeile_teilen(z, &c, &a1, &rest);
        if (!c) continue;
        UINTN ix;
        CHAR16 frage[400];
        if (StriCmp(c, L"exit") == 0 || StriCmp(c, L"quit") == 0) break;
        else if (StriCmp(c, L"help") == 0 || StriCmp(c, L"?") == 0) Print(L"%s", bm_t(hilfe));
        else if (StriCmp(c, L"list") == 0) { bo_laden(); bo_zeigen(); }
        else if (StriCmp(c, L"up") == 0 || StriCmp(c, L"down") == 0 || StriCmp(c, L"first") == 0) {
            if (!bo_nr(a1, &ix)) continue;
            if (bo_zu_viele) { Print(T(L"Gesperrt: zu viele Eintraege.\n")); continue; }
            int auf = StriCmp(c, L"up") == 0, erst = StriCmp(c, L"first") == 0;
            UINT16 neu[BO_MAX + 1]; UINTN nn = 0, pos = (UINTN)-1;
            for (UINTN i = 0; i < bo_order_n; i++) { neu[nn++] = bo_order[i]; if (bo_order[i] == bo_e[ix].slot && pos == (UINTN)-1) pos = nn - 1; }
            if (erst) {
                if (pos == 0) { Print(T(L"Steht schon an erster Stelle.\n")); continue; }
                if (pos != (UINTN)-1) { for (UINTN i = pos; i > 0; i--) neu[i] = neu[i - 1]; }
                else { for (UINTN i = nn; i > 0; i--) neu[i] = neu[i - 1]; nn++; }
                neu[0] = bo_e[ix].slot;
            } else {
                if (pos == (UINTN)-1) { Print(T(L"Dieser Eintrag ist nicht in der Reihenfolge ('first %d' nimmt ihn auf).\n"), (int)ix + 1); continue; }
                if (auf) { if (pos == 0) { Print(T(L"Steht schon ganz oben.\n")); continue; } UINT16 t = neu[pos]; neu[pos] = neu[pos - 1]; neu[pos - 1] = t; }
                else { if (pos + 1 >= nn) { Print(T(L"Steht schon ganz unten.\n")); continue; } UINT16 t = neu[pos]; neu[pos] = neu[pos + 1]; neu[pos + 1] = t; }
            }
            UnicodeSPrint(frage, sizeof(frage), T(L"Boot-Reihenfolge aendern ('%s' %s)?"), bo_e[ix].desc, erst ? T(L"nach vorn") : auf ? T(L"hoeher") : T(L"tiefer"));
            if (!bestaetigen(frage)) { Print(T(L"Abgebrochen.\n")); continue; }
            if (bo_order_schreiben(neu, nn)) { bo_laden(); bo_zeigen(); }
        }
        else if (StriCmp(c, L"next") == 0) {
            if (!bo_nr(a1, &ix)) continue;
            UnicodeSPrint(frage, sizeof(frage), T(L"Beim naechsten Start einmalig '%s' (Boot%04x) benutzen?"), bo_e[ix].desc, (UINT32)bo_e[ix].slot);
            if (!bestaetigen(frage)) { Print(T(L"Abgebrochen.\n")); continue; }
            UINT16 s = bo_e[ix].slot;
            EFI_STATUS st = uefi_call_wrapper(RT->SetVariable, 5, L"BootNext", &bo_guid, BO_ATTR, sizeof(s), &s);
            if (EFI_ERROR(st)) Print(T(L"FEHLER (%r).\n"), st); else Print(T(L"BootNext gesetzt.\n"));
        }
        else if (StriCmp(c, L"active") == 0 || StriCmp(c, L"inactive") == 0) {
            if (!bo_nr(a1, &ix)) continue;
            if (!bo_e[ix].da) { Print(T(L"Dieser Eintrag existiert nicht.\n")); continue; }
            int an = StriCmp(c, L"active") == 0;
            UnicodeSPrint(frage, sizeof(frage), T(L"Eintrag '%s' %s?"), bo_e[ix].desc, an ? T(L"einschalten") : T(L"ausschalten"));
            if (!bestaetigen(frage)) { Print(T(L"Abgebrochen.\n")); continue; }
            CHAR16 nm[16]; bo_slotname(bo_e[ix].slot, nm);
            UINTN sz = 0; UINT8* v = LibGetVariableAndSize(nm, &bo_guid, &sz);
            if (!v || sz < 6) { Print(T(L"Eintrag nicht lesbar.\n")); if (v) FreePool(v); continue; }
            UINT32 at = (UINT32)le_n(v, sz, 0, 4);
            at = an ? (at | 1) : (at & ~1u);
            v[0] = (UINT8)at; v[1] = (UINT8)(at >> 8); v[2] = (UINT8)(at >> 16); v[3] = (UINT8)(at >> 24);
            EFI_STATUS st = uefi_call_wrapper(RT->SetVariable, 5, nm, &bo_guid, BO_ATTR, sz, v);
            FreePool(v);
            if (EFI_ERROR(st)) Print(T(L"FEHLER (%r).\n"), st); else { bo_laden(); bo_zeigen(); }
        }
        else if (StriCmp(c, L"del") == 0 || StriCmp(c, L"delete") == 0) {
            if (!bo_nr(a1, &ix)) continue;
            if (bo_zu_viele) { Print(T(L"Gesperrt: zu viele Eintraege.\n")); continue; }
            UnicodeSPrint(frage, sizeof(frage), T(L"Boot-Eintrag %d '%s' (Boot%04x) LOESCHEN?%s"), (int)ix + 1, bo_e[ix].desc, (UINT32)bo_e[ix].slot,
                          bo_order_n <= 1 ? T(L"\nACHTUNG: Das ist der letzte Eintrag der Reihenfolge!") : L"");
            if (!bestaetigen(frage)) { Print(T(L"Abgebrochen.\n")); continue; }
            CHAR16 nm[16]; bo_slotname(bo_e[ix].slot, nm);
            if (bo_e[ix].da) {
                EFI_STATUS st = uefi_call_wrapper(RT->SetVariable, 5, nm, &bo_guid, 0, 0, NULL);
                if (EFI_ERROR(st)) { Print(T(L"FEHLER beim Loeschen (%r).\n"), st); continue; }
            }
            UINT16 neu[BO_MAX]; UINTN nn = 0;
            for (UINTN i = 0; i < bo_order_n; i++) if (bo_order[i] != bo_e[ix].slot) neu[nn++] = bo_order[i];
            if (nn != bo_order_n) bo_order_schreiben(neu, nn);
            bo_laden(); bo_zeigen();
        }
        else if (StriCmp(c, L"add") == 0) {
            if (!a1) { Print(T(L"add <laufwerk:\\pfad\\datei.efi> [Name]\n")); continue; }
            CHAR16 pf[300];
            int v = shell_pfad(0, L"\\", a1, pf, 300); if (v < 0) continue;
            vol_setzen(v);
            int da = datei_da(pf);
            vol_setzen(0);
            if (!da) { Print(T(L"Datei nicht gefunden: %d:%s\n"), v, pf); continue; }
            CHAR16 name[40];
            if (rest) kuerzen(name, rest, 39);
            else { const CHAR16* b = pf; for (const CHAR16* p = pf; *p; p++) if (*p == L'\\') b = p + 1; kuerzen(name, b, 39);
                   for (UINTN i = 0; name[i]; i++) if (name[i] == L'.') { name[i] = 0; break; } }
            if (!name[0]) StrCpy(name, T(L"Eintrag"));
            if (bo_zu_viele) { Print(T(L"Gesperrt: zu viele Eintraege.\n")); continue; }
            UnicodeSPrint(frage, sizeof(frage), T(L"Neuen Boot-Eintrag '%s' fuer %d:%s anlegen?\n(Er wird ans ENDE der Reihenfolge gestellt.)"), name, v, pf);
            if (!bestaetigen(frage)) { Print(T(L"Abgebrochen.\n")); continue; }
            EFI_DEVICE_PATH* dp = FileDevicePath(vol_liste[v], pf);
            if (!dp) { Print(T(L"Geraetepfad konnte nicht gebildet werden.\n")); continue; }
            UINTN dps = DevicePathSize(dp), bb = (StrLen(name) + 1) * sizeof(CHAR16);
            UINTN osz = 6 + bb + dps;
            UINT8* opt = AllocatePool(osz);
            if (!opt) { FreePool(dp); Print(T(L"Zu wenig Speicher.\n")); continue; }
            opt[0] = 1; opt[1] = 0; opt[2] = 0; opt[3] = 0; opt[4] = (UINT8)dps; opt[5] = (UINT8)(dps >> 8);
            CopyMem(opt + 6, name, bb);
            CopyMem(opt + 6 + bb, dp, dps);
            UINT16 slot = 0xFFFF; CHAR16 nm[16];
            for (UINT32 kand = 0; kand <= 0xFFFE; kand++) {
                bo_slotname((UINT16)kand, nm);
                VOID* vorh = LibGetVariable(nm, &bo_guid);
                if (!vorh) { slot = (UINT16)kand; break; }
                FreePool(vorh);
            }
            if (slot == 0xFFFF) Print(T(L"Kein freier Slot.\n"));
            else {
                bo_slotname(slot, nm);
                EFI_STATUS st = uefi_call_wrapper(RT->SetVariable, 5, nm, &bo_guid, BO_ATTR, osz, opt);
                if (EFI_ERROR(st)) Print(T(L"FEHLER beim Anlegen (%r).\n"), st);
                else {
                    UINT16 neu[BO_MAX + 1]; UINTN nn = 0;
                    for (UINTN i = 0; i < bo_order_n; i++) neu[nn++] = bo_order[i];
                    neu[nn++] = slot;
                    bo_order_schreiben(neu, nn);
                    Print(T(L"Angelegt als %s.\n"), nm);
                    bo_laden(); bo_zeigen();
                }
            }
            FreePool(opt); FreePool(dp);
        }
        else Print(T(L"Unbekannt. 'help' zeigt die Befehle.\n"));
    }
}

static void bootmgr_shell_innen(void);
static void bootmgr_shell(void) {
    int alt_klick = gui_klick_enter;
    gui_klick_enter = 0;                         /* in der Eingabeaufforderung loest ein Klick nichts aus */
    gui_konsole_titel(T(L"Eingabeaufforderung"));
    esp_umleiten = 0; bootmgr_shell_innen(); esp_umleiten = 1;
    sb_aktiv = 0; sb_leeren();
    gui_klick_enter = alt_klick;
}
static void bootmgr_shell_innen(void) {
    CHAR16 cwd[300] = L"\\";
    int cur = 0;
    volumes_suchen();
    bm_cls();
    {   UINTN c = 80, r = 25;
        uefi_call_wrapper(ST->ConOut->QueryMode, 4, ST->ConOut, ST->ConOut->Mode->Mode, &c, &r);
        sb_cols = c < SB_BREITE - 1 ? c : SB_BREITE - 1;
        sb_leeren(); sb_aktiv = 1;
    }
    Print(T(L"Win95OS Bootmanager-Shell - 'help' fuer Hilfe, 'exit' zurueck.\n"
          L"Achtung: Aenderungen wirken direkt auf die Datentraeger. 'vols' zeigt alle Laufwerke.\n\n"));
    for (;;) {
        Print(L"BM:%d:%s> ", cur, cwd);
        CHAR16 zeile[300];
        shell_zeile_lesen_v(zeile, 300, 1);
        /* Wortweise zerlegen */
        CHAR16* w[4] = { 0, 0, 0, 0 };
        UINTN wn = 0; UINTN i = 0;
        while (zeile[i] && wn < 4) {
            while (zeile[i] == L' ') i++;
            if (!zeile[i]) break;
            w[wn++] = &zeile[i];
            while (zeile[i] && zeile[i] != L' ') i++;
            if (zeile[i]) zeile[i++] = 0;
        }
        if (wn == 0) continue;
        CHAR16 a[300], b[300];
        vol_setzen(cur);
        if (StriCmp(w[0], L"exit") == 0) { vol_setzen(0); return; }
        else if (w[0][0] >= L'0' && w[0][0] <= L'9' && w[0][1] == L':' && w[0][2] == 0) {      /* "1:" = Laufwerk wechseln */
            int v = w[0][0] - L'0';
            if ((UINTN)v >= vol_n) { Print(T(L"Laufwerk %d: gibt es nicht ('vols' zeigt die Liste).\n"), v); continue; }
            cur = v; StrCpy(cwd, L"\\");
        }
        else if (StriCmp(w[0], L"help") == 0) {
            if (wn > 1 && StriCmp(w[1], L"hexedit") == 0) {
                Print(T(L"hexedit <datei>   Hex-Editor (Bytes ueberschreiben, Dateigroesse bleibt gleich, bis 16 MB)\n"
                      L"  Pfeile/Bild/Pos1/Ende bewegen    0-9 A-F   Wert eingeben (2 Ziffern = 1 Byte)\n"
                      L"  Tab   zwischen HEX- und TEXT-Spalte wechseln (im TEXT-Modus Zeichen direkt tippen)\n"
                      L"  F3 (Strg+G)   zu Adresse springen: hex (1F40 / 0x1F40) oder +dezimal (+8000)\n"
                      L"  F4 (Strg+F)   suchen: Hex-Bytes (7F 45 4C 46) oder Text (\"ELF\");  F5 = naechster Treffer\n"
                      L"  F2 (Strg+S)   speichern. Vorher entsteht <datei>.BAK (nur beim ersten Mal = echtes Original),\n"
                      L"                danach wird die Datei neu gelesen und verglichen.\n"
                      L"  Gelb = geaenderte Bytes.  Esc = Ende (fragt bei ungespeicherten Aenderungen).\n"
                      L"  .EFI-Dateien: Aenderung macht die Secure-Boot-Signatur ungueltig (Warnung vor dem Speichern).\n"));
            } else if (wn > 1 && StriCmp(w[1], L"bootorder") == 0) {
                Print(T(L"bootorder         UEFI-Boot-Eintraege der Firmware (wie efibootmgr) - eigene Eingabe 'bootorder>':\n"
                      L"  list | up Nr | down Nr | first Nr | next Nr | active Nr | inactive Nr | del Nr\n"
                      L"  add <laufwerk:\\pfad\\datei.efi> [Name]   exit\n"
                      L"  Jede Aenderung wird vorher mit Enter bestaetigt. Geloescht wird nur der Firmware-Eintrag,\n"
                      L"  nie eine Datei. Manche Firmwares ordnen Eintraege beim Start selbst neu.\n"));
            } else {
                static const CHAR16* hilfe[] = {
                    L"  vols              alle Laufwerke    0: 1: ...    Laufwerk wechseln",
                    L"  <laufwerk>:       Laufwerk wechseln, z.B. D:  (Kernel-Shell)",
                    L"  dir [pfad]        Ordnerinhalt (haelt seitenweise an)   cd <pfad>   Ordner wechseln",
                    L"  type <datei>      Textdatei lesen (auch: more <datei>)  copy <von> <nach>",
                    L"  del <datei>       loeschen          ren <alt> <neuername>",
                    L"  md <ordner>       anlegen           rd <ordner>   leeren Ordner entfernen",
                    L"  rd /s <ordner>    Ordner samt Inhalt loeschen (mit Rueckfrage)",
                    L"  xcopy <von> <nach>  Ordner samt Inhalt kopieren",
                    L"  edit <datei>      Texteditor        hexdump <datei> [offset]   Hex nur ansehen",
                    L"  hexedit <datei>   Hex-Editor: aendern, suchen, speichern mit .BAK   (help hexedit)",
                    L"  sum [-w] <datei>  Pruefsumme (CRC-32) gegen <datei>.SUM pruefen / mit -w neu schreiben",
                    L"  peinfo <datei>    EFI/PE-Datei ansehen: Einstieg, Sektionen, Signatur (nur lesen)",
                    L"  elfinfo <datei>   ELF-Datei ansehen: Typ, Einstieg, Segmente, Sektionen (nur lesen)",
                    L"  bootorder         UEFI-Boot-Eintraege ansehen/umsortieren/anlegen/loeschen (help bootorder)",
                    L"  Platzhalter * und ? bei dir, del, copy:  del *.tmp   copy *.cfg 1:\\backup\\",
                    L"  diskpart          Partitionswerkzeug (list disk, create, format, delete ...)",
                    L"  boot N:           Win95OS von Laufwerk N: starten (eigener Loader + Kernel)",
                    L"  boot <datei.efi>  EFI-Programm starten",
                    L"  Textmodus: Pfeil links/rechts = letzte Befehle durchblaettern (Verlauf),",
                    L"             Pfeil hoch / Bild hoch = Bildschirm zurueckblaettern (500 Zeilen).",
                    L"  GUI-Konsole: Pfeil hoch/runter = letzte Befehle durchblaettern.",
                    L"  reboot            Neustart          ver   Version        exit   zurueck zum Menue",
                    L"  cls               Bildschirm leeren",
                    L"  Pfade duerfen mit Laufwerk beginnen: copy 1:\\kernel.bin 0:\\kernel.bin",
                    L"  0: ist immer die eigene Systemplatte (ESP).   'help <befehl>' fuer hexedit / bootorder.",
                };
                pg_start();
                for (UINTN hi = 0; hi < sizeof(hilfe) / sizeof(hilfe[0]); hi++) { Print(L"%s\n", bm_t(hilfe[hi])); if (!pg_zeile()) break; }
            }
        } else if (StriCmp(w[0], L"vols") == 0 || StriCmp(w[0], L"vol") == 0) {
            shell_vols();
        } else if (StriCmp(w[0], L"diskpart") == 0) {
            shell_diskpart(); sb_leeren(); cur = 0; StrCpy(cwd, L"\\");
        } else if (StriCmp(w[0], L"cls") == 0) {
            bm_cls(); sb_leeren(); cur = 0;
        } else if (StriCmp(w[0], L"ver") == 0) {
            Print(T(L"Win95OS Bootmanager-Shell (%d Laufwerk(e), 0: = eigene Systemplatte)\n"), (int)vol_n);
        } else if (StriCmp(w[0], L"dir") == 0 || StriCmp(w[0], L"ls") == 0) {
            int v = cur;
            if (wn > 1 && StriCmp(w[1], L"/p") == 0) { w[1] = w[2]; wn--; }       /* /p: seitenweise ist ohnehin Standard */
            if (wn > 1) { v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue; } else StrCpy(a, cwd);
            vol_setzen(v);
            { CHAR16 dd[300], mm[300]; pfad_teilen(a, dd, mm);
              if (hat_wild(mm)) shell_dir_wild(dd, mm); else shell_dir(a); }
        } else if (StriCmp(w[0], L"cd") == 0) {
            if (wn < 2) { Print(L"%d:%s\n", cur, cwd); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            vol_setzen(v);
            EFI_FILE* root = wurzel_oeffnen(); EFI_FILE* d;
            if (root && !EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &d, a, EFI_FILE_MODE_READ, 0))) {
                EFI_FILE_INFO* fi = LibFileInfo(d);
                if (fi && (fi->Attribute & EFI_FILE_DIRECTORY)) { cur = v; StrCpy(cwd, a); } else Print(T(L"Kein Ordner.\n"));
                if (fi) FreePool(fi);
                uefi_call_wrapper(d->Close, 1, d);
            } else Print(T(L"Pfad nicht gefunden.\n"));
            if (root) uefi_call_wrapper(root->Close, 1, root);
        } else if (StriCmp(w[0], L"type") == 0 || StriCmp(w[0], L"more") == 0) {
            if (wn < 2) { Print(T(L"type <datei>   (auch: more <datei>)\n")); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            vol_setzen(v);
            void* d; UINTN n;
            if (datei_lesen_ganz(a, &d, &n)) { text_seitenweise((CHAR8*)d, n); FreePool(d); bm_cls(); }
            else Print(T(L"Datei nicht lesbar: %s\n"), a);
        } else if (StriCmp(w[0], L"copy") == 0) {
            if (wn < 3) { Print(T(L"copy <von> <nach>\n")); continue; }
            int vs = shell_pfad(cur, cwd, w[1], a, 300); if (vs < 0) continue;
            int vd = shell_pfad(cur, cwd, w[2], b, 300); if (vd < 0) continue;
            CHAR16 sd[300], sm[300]; pfad_teilen(a, sd, sm);
            vol_setzen(vd); int ziel_ordner = ist_ordner(b) || w[2][StrLen(w[2]) - 1] == L'\\' || w[2][StrLen(w[2]) - 1] == L'/'; vol_setzen(0);
            if (hat_wild(sm)) {
                if (!ziel_ordner && wn >= 3) { Print(T(L"Bei Platzhaltern muss das Ziel ein Ordner sein (z.B. 1:\\BACKUP\\).\n")); continue; }
                shell_copy_wild(vs, sd, sm, vd, b);
            } else if (ziel_ordner) {
                CHAR16 zp[300]; pfad_zusammen(b, sm, zp, 300);
                Print(shell_kopieren(vs, a, vd, zp, 1) ? T(L"Kopiert.\n") : T(L"FEHLER beim Kopieren.\n"));
            } else Print(shell_kopieren(vs, a, vd, b, 1) ? T(L"Kopiert.\n") : T(L"FEHLER beim Kopieren.\n"));
        } else if (StriCmp(w[0], L"del") == 0) {
            if (wn < 2) { Print(T(L"del <datei>\n")); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            { CHAR16 dd[300], mm[300]; pfad_teilen(a, dd, mm);
              if (hat_wild(mm)) { shell_del_wild(v, dd, mm); continue; } }
            vol_setzen(v);
            CHAR16 frage[330]; UnicodeSPrint(frage, sizeof(frage), L"%d:%s", v, a);
            if (bestaetigen(frage)) Print(datei_loeschen(a) ? T(L"Geloescht.\n") : T(L"FEHLER (Ordner nicht leer?).\n"));
        } else if (StriCmp(w[0], L"ren") == 0) {
            if (wn < 3) { Print(T(L"ren <alt> <neuername>\n")); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            vol_setzen(v);
            Print(umbenennen(a, w[2]) ? T(L"Umbenannt.\n") : T(L"FEHLER beim Umbenennen.\n"));
        } else if (StriCmp(w[0], L"md") == 0 || StriCmp(w[0], L"mkdir") == 0) {
            if (wn < 2) { Print(T(L"md <ordner>\n")); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            vol_setzen(v);
            Print(ordner_anlegen(a) ? T(L"Angelegt.\n") : T(L"FEHLER.\n"));
        } else if (StriCmp(w[0], L"xcopy") == 0) {
            if (wn < 3) { Print(T(L"xcopy <quellordner> <zielordner>\n")); continue; }
            int vs = shell_pfad(cur, cwd, w[1], a, 300); if (vs < 0) continue;
            int vd = shell_pfad(cur, cwd, w[2], b, 300); if (vd < 0) continue;
            shell_xcopy(vs, a, vd, b);
        } else if (StriCmp(w[0], L"edit") == 0) {
            if (wn < 2) { Print(T(L"edit <datei>\n")); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            vol_setzen(v); shell_edit(a); sb_leeren();
        } else if (StriCmp(w[0], L"hexdump") == 0 || StriCmp(w[0], L"hex") == 0) {
            if (wn < 2) { Print(T(L"hexdump <datei> [offset]\n")); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            UINT64 off = 0;
            if (wn > 2) {                                          /* Offset: dezimal oder 0x... */
                const CHAR16* o = w[2]; int hexa = (o[0] == L'0' && (o[1] == L'x' || o[1] == L'X')); if (hexa) o += 2;
                for (; *o; o++) { int dz = (*o >= L'0' && *o <= L'9') ? *o - L'0' : (*o >= L'a' && *o <= L'f') ? *o - L'a' + 10 : (*o >= L'A' && *o <= L'F') ? *o - L'A' + 10 : -1;
                                  if (dz < 0 || (!hexa && dz > 9)) break;
                                  off = off * (hexa ? 16 : 10) + dz; }
            }
            vol_setzen(v); shell_hexdump(a, off);
        } else if (StriCmp(w[0], L"rd") == 0 || StriCmp(w[0], L"rmdir") == 0) {
            int rek = 0; const CHAR16* ziel = NULL;
            for (UINTN q = 1; q < wn; q++) { if (StriCmp(w[q], L"/s") == 0) rek = 1; else ziel = w[q]; }
            if (!ziel) { Print(T(L"rd [/s] <ordner>\n")); continue; }
            int v = shell_pfad(cur, cwd, ziel, a, 300); if (v < 0) continue;
            vol_setzen(v);
            if (StrCmp(a, L"\\") == 0) { Print(T(L"Die Wurzel eines Laufwerks kann nicht entfernt werden.\n")); continue; }
            if (!ist_ordner(a)) { Print(T(L"Kein Ordner: %d:%s\n"), v, a); continue; }
            shell_rd(v, a, rek);
            vol_setzen(cur);
            if (!ist_ordner(cwd)) StrCpy(cwd, L"\\");
        } else if (StriCmp(w[0], L"hexedit") == 0) {
            if (wn < 2) { Print(T(L"hexedit <datei>   ('help hexedit' erklaert die Tasten)\n")); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            vol_setzen(v); shell_hexedit(a); sb_leeren();
        } else if (StriCmp(w[0], L"sum") == 0) {
            int schr = (wn > 1 && StriCmp(w[1], L"-w") == 0);
            if (wn < (UINTN)(schr ? 3 : 2)) { Print(T(L"sum <datei>      Pruefsumme gegen <datei>.SUM pruefen\nsum -w <datei>   Pruefsumme neu schreiben (Datei ist so gewollt)\n")); continue; }
            int v = shell_pfad(cur, cwd, w[schr ? 2 : 1], a, 300); if (v < 0) continue;
            vol_setzen(v); shell_sum(a, schr); vol_setzen(cur);
        } else if (StriCmp(w[0], L"peinfo") == 0) {
            if (wn < 2) { Print(T(L"peinfo <datei.efi>\n")); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            vol_setzen(v); shell_peinfo(a);
        } else if (StriCmp(w[0], L"elfinfo") == 0) {
            if (wn < 2) { Print(T(L"elfinfo <datei.elf>\n")); continue; }
            int v = shell_pfad(cur, cwd, w[1], a, 300); if (v < 0) continue;
            vol_setzen(v); shell_elfinfo(a);
        } else if (StriCmp(w[0], L"bootorder") == 0 || StriCmp(w[0], L"efibootmgr") == 0) {
            shell_bootorder();
        } else if (StriCmp(w[0], L"boot") == 0) {
            if (wn < 2) { Print(T(L"boot N:  oder  boot <datei.efi>\n")); continue; }
            shell_boot(cur, cwd, w[1]);
        } else if (StriCmp(w[0], L"reboot") == 0) {
            uefi_call_wrapper(RT->ResetSystem, 4, EfiResetCold, EFI_SUCCESS, 0, NULL);
        } else {
            Print(T(L"Unbekannter Befehl. 'help' zeigt die Liste.\n"));
        }
        vol_setzen(0);
    }
}

/* ---- Rettungsmenue ------------------------------------------------------ */

static const CHAR16* rettung_namen[] = {
    L"Letzte funktionierende Version starten (nur dieses System)",
    L"Sicherung zurueckspielen (Kernel + Bootloader)",
    L"Sicherung pruefen (Pruefsummen, nur lesen)",
    L"Erweiterte Sicherung zurueckspielen",
    L"Ordner Programme aus einer erweiterten Sicherung wiederherstellen",
    L"Systemdateien von anderem Laufwerk erneuern ...",
    L"Systemdateien pruefen (Pruefsummen, nur lesen)",
    L"Lesetest aller Dateien (nur lesen)",
    L"Dateisystem pruefen (FAT32, exFAT) ...",
    L"Boot-Eintrag neu anlegen (nur eigene ESP)",
    L"Einstellungen zuruecksetzen",
    L"Startprotokoll anzeigen (\\BOOTLOG.TXT)",
    L"Eigene Treiber (\\TREIBER) aus/ein",
    L"Eingabeaufforderung (Bootmanager-Shell)",
    L"Laufwerk waehlen ...",
    L"Zurueck zum Bootmanager",
};
#define RETTUNG_ANZAHL 16

/* Merker fuer "Letzte funktionierende Version starten": der Aufrufer
 * (menu/main) nimmt ihn nach der Rueckkehr und setzt Marker 'B' + ggf.
 * gesicherten Bootloader. */
static int rettung_sicherung_starten = 0;
static int rettung_boot_eintrag_neu = 0;

static void einstellungen_zuruecksetzen(void) {
    static const CHAR16* dateien[] = {
        L"\\EFI\\WIN95OS\\ANZEIGE.CFG", L"\\EFI\\WIN95OS\\BOOTMGR.CFG", L"\\EFI\\WIN95OS\\BOOTEINTR.CFG",
        L"\\WIN95OS\\USBCFG.DAT", L"\\WIN95OS\\NETWORK.CFG", L"\\WIN95OS\\UPDATE.CFG",
        L"\\SYSTEM\\USBCFG.DAT", L"\\SYSTEM\\NETWORK.CFG", L"\\SYSTEM\\UPDATE.CFG",
        L"\\WIN95OS\\TOENE.DAT",
        L"\\WIN95OS\\SYSTEM\\USBCFG.DAT", L"\\WIN95OS\\SYSTEM\\NETWORK.CFG", L"\\WIN95OS\\SYSTEM\\UPDATE.CFG",
        L"\\WIN95OS\\SYSTEM\\TOENE.DAT",
    };
    bm_cls();
    Print(T(L"Einstellungen zuruecksetzen\n\n"
          L"Folgende Einstellungsdateien werden entfernt (Kopien landen in\n"
          L"\\WIN95OS\\ZURUECKGESETZT, damit nichts verloren geht):\n"
          L"  Anzeige, Bootmanager (inkl. Eintraege), USB, Netzwerk, Updates, Toene.\n"
          L"Konten, Passwoerter und Ihre Dateien bleiben unberuehrt.\n"));
    if (!bestaetigen(T(L"Jetzt zuruecksetzen?"))) return;
    ordner_anlegen(L"\\WIN95OS");
    ordner_anlegen(L"\\WIN95OS\\ZURUECKGESETZT");
    int n = 0;
    for (UINTN i = 0; i < sizeof(dateien) / sizeof(dateien[0]); i++) {
        if (!datei_da(dateien[i])) continue;
        const CHAR16* name = dateien[i];
        for (const CHAR16* p = dateien[i]; *p; p++) if (*p == L'\\') name = p + 1;
        CHAR16 ziel[120];
        StrCpy(ziel, L"\\WIN95OS\\ZURUECKGESETZT\\");
        StrCat(ziel, (CHAR16*)name);
        if (datei_kopieren(dateien[i], ziel) && datei_loeschen(dateien[i])) { n++; Print(T(L"  zurueckgesetzt: %s\n"), dateien[i]); }
        else Print(T(L"  FEHLER bei %s\n"), dateien[i]);
    }
    Print(T(L"\n%d Datei(en) zurueckgesetzt. Beliebige Taste...\n"), n);
    warte_taste();
}

/* Pruefsumme zur zurueckgespielten Datei mitnehmen; gibt es in der Sicherung keine, wird eine
 * vorhandene (nun falsche) Summe entfernt, damit sie keinen falschen Alarm ausloest. */
static void summe_zurueckspielen(const CHAR16* von, const CHAR16* nach) {
    if (datei_da(von)) datei_kopieren(von, nach);
    else if (datei_da(nach)) datei_loeschen(nach);
}

/* ---- Sicherungsstaende (boot/sicherung_ordner.h) ---- */
static struct sg_efi staende[SG_EFI_MAX];
static int staende_n;
static int start_stand;   /* Stand fuer "Letzte funktionierende Version starten" (0 = neuester) */

/* Staende auf dem gerade aktiven Laufwerk neu lesen. */
static int staende_lesen(void) {
    EFI_FILE* root = wurzel_oeffnen();
    staende_n = root ? sg_efi_liste(root, staende, SG_EFI_MAX) : 0;
    if (root) uefi_call_wrapper(root->Close, 1, root);
    return staende_n;
}

/* Version aus der Marke im Kernel; "?" bei Kerneln bis v0.3.1 bzw. wenn die Datei fehlt. */
static void kernel_version(const CHAR16* pfad, CHAR16* out) {
    void* d; UINTN n;
    struct sg_vsuche v;
    SetMem(&v, sizeof(v), 0);
    if (datei_lesen_ganz(pfad, &d, &n)) { sg_vsuchen(&v, d, n); FreePool(d); }
    int i = 0;
    if (v.fertig) { out[i++] = L'v'; while (v.v[i - 1]) { out[i] = (CHAR16)v.v[i - 1]; i++; } }
    else out[i++] = L'?';
    out[i] = 0;
}

/* "23.12.2026 18:15  v0.3.2" */
static void stand_zeile(const struct sg_efi* g, CHAR16* z, UINTN max) {
    CHAR16 pfad[96], version[20], datum[24];
    void* d; UINTN n;
    version[0] = L'?'; version[1] = 0;
    sg_efi_pfad(g, L"VERSION.TXT", pfad);
    if (datei_lesen_ganz(pfad, &d, &n)) {
        UINTN i = 0;
        version[0] = L'v';
        for (; i < n && i < 16 && ((CHAR8*)d)[i] >= '.'; i++) version[i + 1] = (CHAR16)((CHAR8*)d)[i];
        version[i + 1] = 0;
        FreePool(d);
    }
    if (g->name[0] == '-') StrCpy(datum, T(L"aeltere Sicherung"));
    else {
        const int von[16] = { 8, 9, -1, 5, 6, -1, 0, 1, 2, 3, -2, 11, 12, -3, 14, 15 };
        for (int i = 0; i < 16; i++)
            datum[i] = von[i] >= 0 ? (CHAR16)g->name[10 + von[i]] : (von[i] == -1 ? L'.' : (von[i] == -2 ? L' ' : L':'));
        datum[16] = 0;
    }
    UnicodeSPrint(z, max * sizeof(CHAR16), L"%s  %s", datum, version);
}

/* Stand waehlen (bei nur einem ohne Rueckfrage). -1 = abgebrochen oder keiner vorhanden. */
static int stand_waehlen(const CHAR16* ueberschrift) {
    if (staende_lesen() == 0) return -1;
    if (staende_n == 1) return 0;
    CHAR16 zeilen[SG_EFI_MAX][60], laeuft[20];
    for (int i = 0; i < staende_n; i++) stand_zeile(&staende[i], zeilen[i], 60);
    kernel_version(L"\\kernel.bin", laeuft);
    int sel = 0;
    for (;;) {
        bm_cls();
        Print(L"%s\n\n", ueberschrift);
        Print(T(L"Installiert ist: %s\n\nSicherungsstand waehlen (neuester zuerst):\n\n"), laeuft);
        for (int i = 0; i < staende_n; i++) Print(i == sel ? L"  > %s\n" : L"    %s\n", zeilen[i]);
        Print(T(L"\nPfeiltasten: waehlen, Enter: weiter, Esc: zurueck\n"));
        EFI_INPUT_KEY k;
        warte_eingabe(&k, NULL, 1);
        if (k.ScanCode == SCAN_UP) sel = sel ? sel - 1 : staende_n - 1;
        else if (k.ScanCode == SCAN_DOWN) sel = (sel + 1) % staende_n;
        else if (k.ScanCode == SCAN_ESC) return -1;
        else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) return sel;
    }
}

static void pruef_zeile(const CHAR16* datei);

static void sicherung_zurueckspielen(void) {
    bm_cls();
    Print(T(L"Sicherung zurueckspielen\n\n"));
    if (staende_lesen() == 0) {
        Print(T(L"Es gibt keine Sicherung (\\WIN95OS\\SICHERUNG).\n"
              L"Sie wird in der Systemsteuerung unter 'Wiederherstellung' angelegt.\n\n"
              L"Beliebige Taste...\n"));
        warte_taste();
        return;
    }
    int w = stand_waehlen(T(L"Sicherung zurueckspielen"));
    if (w < 0) return;
    CHAR16 kernel[96], lader[96], ks[96], ls[96], zeile[60], von[20], jetzt[20];
    sg_efi_pfad(&staende[w], L"KERNEL.BIN", kernel);
    sg_efi_pfad(&staende[w], L"KERNEL.SUM", ks);
    sg_efi_pfad(&staende[w], L"BOOTX64.EFI", lader);
    sg_efi_pfad(&staende[w], L"BOOTX64.SUM", ls);
    stand_zeile(&staende[w], zeile, 60);
    kernel_version(kernel, von);
    kernel_version(L"\\kernel.bin", jetzt);
    bm_cls();
    Print(T(L"Sicherung zurueckspielen\n\n"));
    Print(T(L"Sicherung: %s\nKernel darin: %s, installiert: %s\n\n"), zeile, von, jetzt);
    /* Vor der Frage sagen, was die Pruefsummen dieses Stands ergeben - entschieden wird trotzdem vom Nutzer. */
    pruef_zeile(kernel);
    if (datei_da(lader)) pruef_zeile(lader);
    Print(L"\n");
    Print(T(L"Der Kernel (\\kernel.bin) und - falls gesichert - der Bootloader\n"
          L"(\\EFI\\WIN95OS\\BOOTX64.EFI) werden durch die gesicherten Versionen ersetzt.\n"));
    if (!bestaetigen(T(L"Jetzt zurueckspielen?"))) return;
    int ok = datei_kopieren(kernel, L"\\kernel.bin");
    Print(ok ? T(L"  Kernel zurueckgespielt.\n") : T(L"  FEHLER: Kernel konnte nicht zurueckgespielt werden!\n"));
    summe_zurueckspielen(ks, L"\\kernel.sum");
    if (datei_da(lader)) {
        int ok2 = datei_kopieren(lader, L"\\EFI\\WIN95OS\\BOOTX64.EFI");
        Print(ok2 ? T(L"  Bootloader zurueckgespielt.\n") : T(L"  FEHLER: Bootloader konnte nicht zurueckgespielt werden!\n"));
        summe_zurueckspielen(ls, L"\\EFI\\WIN95OS\\BOOTX64.SUM");
    }
    Print(T(L"\nBeliebige Taste...\n"));
    warte_taste();
}

/* Gesicherten Loader nur starten, wenn er die Sicherungsordner kennt - ein aelterer faende den Kernel nicht. */
static int loader_kennt_staende(const CHAR16* pfad) {
    void* d; UINTN n;
    if (!datei_lesen_ganz(pfad, &d, &n)) return 0;
    const CHAR8* b = d;
    static const char marke[] = "W95SICHERUNG2";
    int da = 0;
    for (UINTN i = 0; !da && i + 13 <= n; i++) {
        UINTN k = 0;
        while (k < 13 && b[i + k] == (CHAR8)marke[k]) k++;
        da = (k == 13);
    }
    FreePool(d);
    return da;
}


/* ---- Erweiterte Sicherung zurueckspielen -------------------------------------
 * Die Sicherungen entstehen in der Systemsteuerung (Wiederherstellung > Erweiterte Sicherung...):
 *   \WIN95OS\SICHERUNGEN\<JJJJMMTT_HHMMSS>\DATEN\<Originalpfad>   und   ...\STAND.TXT (ART=K|G|M).
 * Nur Sicherungen MIT STAND.TXT (= vollstaendig) werden angeboten. Zurueckgespielt wird nach Wahl alles
 * oder nur die angehakten Eintraege der obersten Ebene; vorhandene Dateien gleichen Namens werden ersetzt,
 * Dateien, die es nur jetzt gibt, bleiben unberuehrt. */
#define SE_VERZ   L"\\WIN95OS\\SICHERUNGEN"
#define SE_MAXLISTE 64
#define SE_DENT   512
typedef struct { CHAR16 name[20]; CHAR8 art; } se_ein_t;

static UINTN se_liste(se_ein_t* out, UINTN max) {
    UINTN k = 0;
    dent_t* e = AllocatePool(sizeof(dent_t) * SE_DENT);
    if (!e) return 0;
    int abg;
    UINTN n = dir_sammeln(SE_VERZ, e, SE_DENT, &abg);
    for (UINTN i = 0; i < n && k < max; i++) {
        if (!e[i].ist_dir || StrLen(e[i].name) != 15) continue;
        CHAR16 sp[160];
        UnicodeSPrint(sp, sizeof(sp), L"%s\\%s\\STAND.TXT", SE_VERZ, e[i].name);
        void* d; UINTN dn;
        if (!datei_lesen_ganz(sp, &d, &dn)) continue;
        CHAR8 art = 0; CHAR8* t = (CHAR8*)d;
        for (UINTN q = 0; q + 4 < dn; q++)
            if (t[q] == 'A' && t[q + 1] == 'R' && t[q + 2] == 'T' && t[q + 3] == '=') { art = t[q + 4]; break; }
        FreePool(d);
        if (art != 'K' && art != 'G' && art != 'M') continue;
        StrCpy(out[k].name, e[i].name);
        out[k].art = art;
        k++;
    }
    FreePool(e);
    for (UINTN i = 1; i < k; i++) {                        /* neueste zuerst */
        se_ein_t t = out[i]; UINTN j = i;
        while (j > 0 && StrCmp(out[j - 1].name, t.name) < 0) { out[j] = out[j - 1]; j--; }
        out[j] = t;
    }
    return k;
}

static const CHAR16* se_art_text(CHAR8 a) {
    return a == 'K' ? T(L"Kernel + Bootloader") : (a == 'G' ? T(L"Ganze Platte") : T(L"Manuell"));
}

static void se_zeile(const se_ein_t* s, CHAR16* z, UINTN max) {
    const CHAR16* n = s->name;
    UnicodeSPrint(z, max * sizeof(CHAR16), L"%c%c.%c%c.%c%c%c%c %c%c:%c%c   %s",
                  n[6], n[7], n[4], n[5], n[0], n[1], n[2], n[3], n[9], n[10], n[11], n[12], se_art_text(s->art));
}

static void se_rek(const CHAR16* sp, const CHAR16* dp, int tiefe, UINTN* nd, UINTN* nf) {
    if (tiefe > 24) { Print(T(L"  (zu tief verschachtelt: %s)\n"), sp); (*nf)++; return; }
    dent_t* e = AllocatePool(sizeof(dent_t) * SE_DENT);
    if (!e) { (*nf)++; return; }
    int abg;
    UINTN n = dir_sammeln(sp, e, SE_DENT, &abg);
    if (abg) { Print(T(L"  (Hinweis: %s hat zu viele oder zu lange Namen - nicht alles zurueckgespielt)\n"), dp); (*nf)++; }
    if (StrCmp((CHAR16*)dp, L"\\") != 0 && !ordner_anlegen(dp)) { Print(T(L"  FEHLER Ordner: %s\n"), dp); (*nf)++; FreePool(e); return; }
    if (tiefe <= 1) Print(L"  %s\n", dp);
    for (UINTN i = 0; i < n; i++) {
        CHAR16 s2[300], d2[300];
        pfad_zusammen(sp, e[i].name, s2, 300); pfad_zusammen(dp, e[i].name, d2, 300);
        if (e[i].ist_dir) se_rek(s2, d2, tiefe + 1, nd, nf);
        else if (datei_kopieren(s2, d2)) (*nd)++;
        else { Print(T(L"  FEHLER: %s\n"), d2); (*nf)++; }
    }
    FreePool(e);
}

/* Auswahl der obersten Ebene: Pfeile, Leertaste = Haken, Enter = weiter, Esc = abbrechen. 1 = bestaetigt. */
static int se_auswahl(const CHAR16* daten, dent_t* e, UINTN n, UINT8* an) {
    UINTN cur = 0, erst = 0;
    for (UINTN i = 0; i < n; i++) an[i] = 0;
    for (;;) {
        bm_cls();
        UINTN anz = 0; for (UINTN i = 0; i < n; i++) anz += an[i];
        Print(T(L"Auswahl aus %s\n"
              L"Pfeiltasten: bewegen, Leertaste: Haken setzen/entfernen, Enter: weiter, Esc: abbrechen\n"
              L"(Ordner werden mit ihrem ganzen Inhalt zurueckgespielt.)  Angehakt: %d\n\n"), daten, (int)anz);
        if (cur < erst) erst = cur;
        if (cur >= erst + 16) erst = cur - 15;
        for (UINTN i = erst; i < n && i < erst + 16; i++)
            Print(L"%s [%s] %s%s\n", i == cur ? L" >" : L"  ", an[i] ? L"x" : L" ", e[i].name, e[i].ist_dir ? L"\\" : L"");
        EFI_INPUT_KEY k;
        warte_eingabe(&k, NULL, 1);
        if (k.ScanCode == SCAN_UP) cur = (cur == 0) ? n - 1 : cur - 1;
        else if (k.ScanCode == SCAN_DOWN) cur = (cur + 1) % n;
        else if (k.ScanCode == SCAN_ESC) return 0;
        else if (k.UnicodeChar == L' ') an[cur] = !an[cur];
        else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) {
            if (anz == 0) { Print(T(L"\nEs ist nichts angehakt.\n")); warte_taste(); continue; }
            return 1;
        }
    }
}

static void se_zurueckspielen_aus(const se_ein_t* s) {
    CHAR16 daten[140];
    UnicodeSPrint(daten, sizeof(daten), L"%s\\%s\\DATEN", SE_VERZ, s->name);
    dent_t* e = AllocatePool(sizeof(dent_t) * SE_DENT);
    UINT8* an = AllocatePool(SE_DENT);
    if (!e || !an) { if (e) FreePool(e); if (an) FreePool(an); Print(T(L"Zu wenig Speicher.\n")); warte_taste(); return; }
    int abg;
    UINTN n = dir_sammeln(daten, e, SE_DENT, &abg);

    bm_cls();
    CHAR16 z[80]; se_zeile(s, z, 80);
    Print(T(L"Erweiterte Sicherung zurueckspielen\n\nSicherung: %s\n\n"), z);
    if (n == 0) { Print(T(L"Diese Sicherung enthaelt keine Dateien.\n\nBeliebige Taste...\n")); warte_taste(); FreePool(e); FreePool(an); return; }
    Print(T(L"  1  Alles zurueckspielen\n  2  Auswahl treffen (welche Ordner/Dateien der obersten Ebene)\n\n  Esc  zurueck\n"));
    int alles = -1;
    while (alles < 0) {
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 0);
        if (k.ScanCode == SCAN_ESC) { FreePool(e); FreePool(an); return; }
        if (k.UnicodeChar == L'1') alles = 1;
        else if (k.UnicodeChar == L'2') alles = 0;
    }
    if (alles) for (UINTN i = 0; i < n; i++) an[i] = 1;
    else if (!se_auswahl(daten, e, n, an)) { FreePool(e); FreePool(an); return; }

    bm_cls();
    Print(T(L"Folgendes wird nach C: zurueckgespielt:\n"));
    for (UINTN i = 0; i < n; i++) if (an[i]) Print(L"  \\%s%s\n", e[i].name, e[i].ist_dir ? L"\\" : L"");
    Print(T(L"\nDateien mit gleichem Namen werden ersetzt. Dateien, die es nur jetzt gibt,\n"
          L"bleiben unberuehrt.\n"));
    if (!bestaetigen(T(L"Jetzt zurueckspielen?"))) { FreePool(e); FreePool(an); return; }

    UINTN nd = 0, nf = 0;
    int kern = 0, boot = 0;
    for (UINTN i = 0; i < n; i++) {
        if (!an[i]) continue;
        CHAR16 s2[300], d2[300];
        pfad_zusammen(daten, e[i].name, s2, 300); pfad_zusammen(L"\\", e[i].name, d2, 300);
        if (e[i].ist_dir) se_rek(s2, d2, 1, &nd, &nf);
        else if (datei_kopieren(s2, d2)) nd++;
        else { Print(T(L"  FEHLER: %s\n"), d2); nf++; }
        if (StriCmp(e[i].name, L"kernel.bin") == 0) kern = 1;
        if (StriCmp(e[i].name, L"EFI") == 0) boot = 1;
    }
    /* Pruefsummen: gab es in der Sicherung keine, wird eine nun falsche entfernt (kein falscher Alarm). */
    CHAR16 pk[200], pb[200];
    UnicodeSPrint(pk, sizeof(pk), L"%s\\kernel.sum", daten);
    UnicodeSPrint(pb, sizeof(pb), L"%s\\EFI\\WIN95OS\\BOOTX64.SUM", daten);
    if (kern && !datei_da(pk) && datei_da(L"\\kernel.sum")) datei_loeschen(L"\\kernel.sum");
    if (boot && !datei_da(pb) && datei_da(L"\\EFI\\WIN95OS\\BOOTX64.SUM")) datei_loeschen(L"\\EFI\\WIN95OS\\BOOTX64.SUM");

    Print(T(L"\n%d Datei(en) zurueckgespielt, %d Fehler/Hinweis(e).\nBeliebige Taste...\n"), (int)nd, (int)nf);
    warte_taste();
    FreePool(e); FreePool(an);
}

static void erweiterte_sicherung_zurueckspielen(void) {
    se_ein_t* l = AllocatePool(sizeof(se_ein_t) * SE_MAXLISTE);
    if (!l) { Print(T(L"Zu wenig Speicher.\n")); return; }
    UINTN n = se_liste(l, SE_MAXLISTE), sel = 0;
    if (n == 0) {
        bm_cls();
        Print(T(L"Erweiterte Sicherung zurueckspielen\n\n"
              L"Es gibt keine vollstaendige Sicherung in \\WIN95OS\\SICHERUNGEN.\n"
              L"Sie werden in der Systemsteuerung unter Wiederherstellung >\n"
              L"Erweiterte Sicherung... angelegt.\n\nBeliebige Taste...\n"));
        warte_taste(); FreePool(l); return;
    }
    for (;;) {
        bm_cls();
        Print(T(L"Erweiterte Sicherung zurueckspielen\n\nSicherung waehlen (neueste zuerst):\n\n"));
        UINTN erst = sel >= 16 ? sel - 15 : 0;
        for (UINTN i = erst; i < n && i < erst + 16; i++) {
            CHAR16 z[80]; se_zeile(&l[i], z, 80);
            Print(i == sel ? L"  > %s\n" : L"    %s\n", z);
        }
        Print(T(L"\nPfeiltasten: waehlen, Enter: weiter, Esc: zurueck\n"));
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 1);
        if (k.ScanCode == SCAN_UP) sel = (sel == 0) ? n - 1 : sel - 1;
        else if (k.ScanCode == SCAN_DOWN) sel = (sel + 1) % n;
        else if (k.ScanCode == SCAN_ESC) break;
        else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) se_zurueckspielen_aus(&l[sel]);
    }
    FreePool(l);
}

static void treiber_umschalten(void) {
    bm_cls();
    if (datei_da(L"\\TREIBER")) {
        Print(T(L"Der Ordner \\TREIBER (eigene Treiber) wird in TREIBER.AUS umbenannt,\n"
              L"damit beim naechsten Start keine eigenen Treiber geladen werden.\n"));
        if (bestaetigen(T(L"Jetzt deaktivieren?")))
            Print(umbenennen(L"\\TREIBER", L"TREIBER.AUS") ? T(L"Deaktiviert.\n") : T(L"FEHLER beim Umbenennen.\n"));
    } else if (datei_da(L"\\TREIBER.AUS")) {
        Print(T(L"Der Ordner \\TREIBER.AUS wird wieder in TREIBER umbenannt.\n"));
        if (bestaetigen(T(L"Jetzt wieder aktivieren?")))
            Print(umbenennen(L"\\TREIBER.AUS", L"TREIBER") ? T(L"Aktiviert.\n") : T(L"FEHLER beim Umbenennen.\n"));
    } else {
        Print(T(L"Es gibt keinen Ordner \\TREIBER (keine eigenen Treiber installiert).\n"));
    }
    Print(T(L"\nBeliebige Taste...\n"));
    warte_taste();
}


static void startprotokoll_zeigen(void) {
    void* d; UINTN n;
    if (datei_lesen_ganz(L"\\BOOTLOG.TXT", &d, &n)) { text_seitenweise((CHAR8*)d, n); FreePool(d); }
    else {
        Print(T(L"\nKein Startprotokoll vorhanden. Es entsteht, wenn im Erweiterten Start\n"
              L"'Startprotokoll' gewaehlt wurde.\n\nBeliebige Taste...\n"));
        warte_taste();
    }
}

/* 1 = bestaetigt (Marker geschrieben, Aufrufer startet danach normal), 0 = nicht. */
static int boot_eintrag_neu_anbieten(void) {
    bm_cls();
    Print(T(L"Der UEFI-Boot-Eintrag 'Win95OS' wird beim naechsten Start neu angelegt\n"
          L"(der Bootloader erledigt das) und an die erste Stelle der Boot-Reihenfolge\ngesetzt. Win95OS startet danach ganz normal.\n"));
    if (bestaetigen(T(L"Jetzt neu anlegen und starten?"))) {
        CHAR8 b = '1';
        datei_schreiben_ganz(L"\\EFI\\WIN95OS\\SETBOOT.REQ", &b, 1);
        rettung_boot_eintrag_neu = 1;
        return 1;
    }
    return 0;
}

/* ---- Reparatur (eigenes Menue; Text und GUI-Konsole) ---------------------------
 * Alles fragt vor jeder Aenderung nach, nichts wird empfohlen. Die Pruefungen lesen nur. */

/* Lesetest einer Datei in Bloecken (ohne alles im Speicher zu halten). 1 = lesbar. */
static int datei_lesetest(const CHAR16* pfad, UINT64* bytes) {
    EFI_FILE* root = wurzel_oeffnen_fuer(pfad);
    if (!root) return 0;
    EFI_FILE* f;
    if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad, EFI_FILE_MODE_READ, 0))) {
        uefi_call_wrapper(root->Close, 1, root); return 0;
    }
    static UINT8 puf[32768];
    int ok = 1;
    for (;;) {
        UINTN n = sizeof(puf);
        if (EFI_ERROR(uefi_call_wrapper(f->Read, 3, f, &n, puf))) { ok = 0; break; }
        if (n == 0) break;
        *bytes += n;
    }
    uefi_call_wrapper(f->Close, 1, f);
    uefi_call_wrapper(root->Close, 1, root);
    return ok;
}

static void lesetest_rek(const CHAR16* dir, int tiefe, UINT64* dateien, UINT64* ordner, UINT64* bytes, UINT64* fehler) {
    if (tiefe > 24) { (*fehler)++; return; }
    dent_t* e = AllocatePool(sizeof(dent_t) * SE_DENT);
    if (!e) { (*fehler)++; return; }
    int abg;
    UINTN n = dir_sammeln(dir, e, SE_DENT, &abg);
    if (abg) { Print(T(L"  Hinweis: %s hat zu viele oder zu lange Namen - nicht alles geprueft.\n"), dir); (*fehler)++; }
    for (UINTN i = 0; i < n; i++) {
        CHAR16 p[300]; pfad_zusammen(dir, e[i].name, p, 300);
        if (e[i].ist_dir) { (*ordner)++; lesetest_rek(p, tiefe + 1, dateien, ordner, bytes, fehler); }
        else {
            (*dateien)++;
            if (!datei_lesetest(p, bytes)) { Print(T(L"  NICHT LESBAR: %s\n"), p); (*fehler)++; }
        }
    }
    FreePool(e);
}

static void reparatur_lesetest(void) {
    bm_cls();
    Print(T(L"Lesetest aller Dateien (nur lesen)\n\n"
          L"Jede Datei auf dem gewaehlten Laufwerk (FAT32 oder exFAT) wird einmal ganz gelesen, um Lesefehler zu finden.\n"
          L"Es wird nichts veraendert. Das kann dauern. Es prueft NICHT die innere\n"
          L"Ordnung des Dateisystems (Cluster-Ketten, Querverweise): dafuer gibt es\n"
          L"Scandisk im laufenden System oder im Reparaturmodus des Live-Mediums.\n"));
    if (!bestaetigen(T(L"Jetzt pruefen?"))) return;
    UINT64 dateien = 0, ordner = 0, bytes = 0, fehler = 0;
    lesetest_rek(L"\\", 0, &dateien, &ordner, &bytes, &fehler);
    Print(T(L"\nGeprueft: %ld Datei(en) in %ld Ordner(n), %ld MB gelesen.\n"), dateien, ordner, bytes >> 20);
    if (fehler) Print(T(L"%ld Fehler/Hinweis(e) - siehe oben.\n"), fehler);
    else Print(T(L"Keine Lesefehler gefunden.\n"));
    Print(T(L"\nBeliebige Taste...\n"));
    warte_taste();
}

static void pruef_zeile(const CHAR16* datei) {
    void* d; UINTN n;
    if (!datei_lesen_ganz(datei, &d, &n)) { Print(T(L"  %s: nicht vorhanden/lesbar\n"), datei); return; }
    CHAR16 sp[300]; sum_name(datei, sp, 300);
    void* t = NULL; UINTN tn = 0;
    int hat = datei_lesen_ganz(sp, &t, &tn);
    struct ps_summe soll = {0, 0}, ist = {0, 0};
    int erg = ps_pruefen((const unsigned char*)d, n, hat ? (const char*)t : 0, hat ? tn : 0, &soll, &ist);
    if (erg == PS_OK) Print(T(L"  %s: OK (passt zu %s)\n"), datei, sp);
    else if (erg == PS_FALSCH) Print(T(L"  %s: FALSCH, erwartet %lu Bytes / CRC %08X, gefunden %lu / %08X\n"), datei, soll.groesse, soll.crc, ist.groesse, ist.crc);
    else if (hat) Print(T(L"  %s: Pruefsumme vorhanden, aber unlesbar\n"), datei);
    else Print(T(L"  %s: keine Pruefsumme vorhanden (kein Urteil moeglich)\n"), datei);
    FreePool(d);
    if (hat) FreePool(t);
}

/* Jeden Stand gegen seine Pruefsummen lesen (nur lesen). */
static void staende_pruefen(void) {
    if (staende_lesen() == 0) { Print(T(L"\nKeine Sicherung vorhanden.\n")); return; }
    for (int i = 0; i < staende_n; i++) {
        CHAR16 z[60], pfad[96];
        stand_zeile(&staende[i], z, 60);
        Print(T(L"\nSicherung %s:\n"), z);
        sg_efi_pfad(&staende[i], L"KERNEL.BIN", pfad);
        pruef_zeile(pfad);
        sg_efi_pfad(&staende[i], L"BOOTX64.EFI", pfad);
        if (datei_da(pfad)) pruef_zeile(pfad);
    }
}

static void reparatur_systemdateien_pruefen(void) {
    bm_cls();
    Print(T(L"Systemdateien pruefen (nur lesen)\n\n"
          L"Vergleicht Kernel, Bootloader und Bootmanager mit ihren .SUM-Pruefsummen.\n"
          L"Eine fehlende Summe ist kein Fehler; eine falsche zeigt, dass die Datei\n"
          L"anders ist als zum Zeitpunkt der Summe (beschaedigt oder absichtlich geaendert).\n\n"));
    pruef_zeile(L"\\kernel.bin");
    pruef_zeile(L"\\EFI\\WIN95OS\\BOOTX64.EFI");
    if (datei_da(L"\\EFI\\WIN95OS\\BOOTMGR.EFI")) pruef_zeile(L"\\EFI\\WIN95OS\\BOOTMGR.EFI");
    if (datei_da(L"\\EFI\\BOOT\\BOOTMGR.EFI")) pruef_zeile(L"\\EFI\\BOOT\\BOOTMGR.EFI");
    staende_pruefen();
    Print(T(L"\nBeliebige Taste...\n"));
    warte_taste();
}

static void reparatur_programme(void) {
    bm_cls();
    Print(T(L"Ordner Programme wiederherstellen\n\n"));
    se_ein_t* l = AllocatePool(sizeof(se_ein_t) * SE_MAXLISTE);
    se_ein_t* g = AllocatePool(sizeof(se_ein_t) * SE_MAXLISTE);
    if (!l || !g) { if (l) FreePool(l); if (g) FreePool(g); Print(T(L"Zu wenig Speicher.\n")); warte_taste(); return; }
    UINTN n = se_liste(l, SE_MAXLISTE), k = 0, ohne = 0;
    for (UINTN i = 0; i < n; i++) {
        CHAR16 pp[160];
        UnicodeSPrint(pp, sizeof(pp), L"%s\\%s\\DATEN\\Programme", SE_VERZ, l[i].name);
        if (datei_da(pp)) g[k++] = l[i]; else ohne++;
    }
    if (k == 0) {
        Print(T(L"Keine passende Sicherung gefunden. Es wurde nichts veraendert.\n\n"
              L"Gesucht: \\WIN95OS\\SICHERUNGEN (Systemsteuerung > Wiederherstellung >\n"
              L"Erweiterte Sicherung) mit dem Ordner Programme.\n"));
        if (ohne) Print(T(L"%d vorhandene Sicherung(en) enthalten Programme nicht (z.B. 'Nur Kernel + Bootloader').\n"), (int)ohne);
        Print(T(L"\nBeliebige Taste...\n"));
        warte_taste(); FreePool(l); FreePool(g); return;
    }
    UINTN sel = 0;
    for (;;) {
        bm_cls();
        Print(T(L"Ordner Programme wiederherstellen\n\nSicherung waehlen (neueste zuerst, nur solche mit dem Ordner Programme):\n\n"));
        UINTN erst = sel >= 16 ? sel - 15 : 0;
        for (UINTN i = erst; i < k && i < erst + 16; i++) {
            CHAR16 z[80]; se_zeile(&g[i], z, 80);
            Print(i == sel ? L"  > %s\n" : L"    %s\n", z);
        }
        if (ohne) Print(T(L"\n%d weitere Sicherung(en) enthalten Programme nicht.\n"), (int)ohne);
        Print(T(L"\nPfeiltasten: waehlen, Enter: weiter, Esc: zurueck\n"));
        EFI_INPUT_KEY key; warte_eingabe(&key, NULL, 1);
        if (key.ScanCode == SCAN_UP) sel = (sel == 0) ? k - 1 : sel - 1;
        else if (key.ScanCode == SCAN_DOWN) sel = (sel + 1) % k;
        else if (key.ScanCode == SCAN_ESC) break;
        else if (key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
            bm_cls();
            CHAR16 z[80]; se_zeile(&g[sel], z, 80);
            Print(T(L"Ordner Programme aus der Sicherung %s zurueckspielen\n\n"
                  L"Fehlende Dateien und Ordner kommen wieder; vorhandene Dateien gleichen\n"
                  L"Namens werden durch die gesicherten ERSETZT. Dateien, die es nur jetzt\n"
                  L"gibt, bleiben unberuehrt. Alles andere wird nicht angefasst.\n"), z);
            if (!bestaetigen(T(L"Jetzt zurueckspielen?"))) continue;
            CHAR16 quelle[160];
            UnicodeSPrint(quelle, sizeof(quelle), L"%s\\%s\\DATEN\\Programme", SE_VERZ, g[sel].name);
            UINTN nd = 0, nf = 0;
            se_rek(quelle, L"\\Programme", 1, &nd, &nf);
            Print(T(L"\n%d Datei(en) zurueckgespielt, %d Fehler/Hinweis(e).\nBeliebige Taste...\n"), (int)nd, (int)nf);
            warte_taste();
            break;
        }
    }
    FreePool(l); FreePool(g);
}

/* ---- Laufwerk fuer Reparatur und Wiederherstellung ------------------------------------------------------
 * Vorgabe ist die eigene ESP (0:). Mit "Laufwerk waehlen..." arbeiten Reparatur und Wiederherstellung auf einem anderen
 * Dateisystem (zweite Platte, USB-Stick, andere Win95OS-Installation). Punkte, die nur fuer die eigene ESP gelten, sind im Menue so
 * beschriftet. Die Nummern sind dieselben wie bei 'vols' in der Eingabeaufforderung. */
static int rep_laufwerk = 0;

static void laufwerk_info(int v, CHAR16* name, UINTN max, UINT64* mb) {
    name[0] = 0; *mb = 0;
    vol_setzen(v);
    EFI_FILE* root = wurzel_oeffnen();
    if (root) {
        EFI_FILE_SYSTEM_INFO* si = LibFileSystemInfo(root);
        if (si) {
            UINTN k = 0;
            for (; si->VolumeLabel[k] && k + 1 < max; k++) name[k] = si->VolumeLabel[k];
            name[k] = 0; *mb = si->VolumeSize / (1024 * 1024);
            FreePool(si);
        }
        uefi_call_wrapper(root->Close, 1, root);
    }
    if (!name[0]) StrCpy(name, T(L"(ohne Name)"));
    vol_setzen(0);
}

/* Text linksbuendig auf Breite w auffuellen (die %-Breite von Print() verhaelt sich hier nicht wie erwartet). */
static void pad_w(CHAR16* d, const CHAR16* s, UINTN w) {
    UINTN i = 0;
    for (; s[i] && i < w; i++) d[i] = s[i];
    for (; i < w; i++) d[i] = L' ';
    d[w] = 0;
}

static void laufwerk_zeile(int v, CHAR16* z, UINTN max) {
    CHAR16 name[24]; UINT64 mb;
    laufwerk_info(v, name, 24, &mb);
    vol_setzen(v);
    int kern = datei_da(L"\\kernel.bin");
    int lader = datei_da(L"\\EFI\\WIN95OS\\BOOTX64.EFI");
    int sich = staende_lesen() > 0;
    vol_setzen(0);
    CHAR16 np[20]; pad_w(np, name, 16);
    UnicodeSPrint(z, max * sizeof(CHAR16), L"%d: %s %6ld MB  %s%s%s%s", v, np, (INT64)mb,
                  v == 0 ? T(L"[eigene ESP] ") : L"", kern ? L"kernel.bin " : L"", lader ? T(L"Loader ") : L"", sich ? T(L"Sicherung") : L"");
}

/* Setzt system_vol: auf der eigenen ESP liegt kein kernel.bin, auf demselben Datentraeger aber eine exFAT-Partition damit. */
static void system_vol_suchen(void) {
    static int fertig = 0;
    if (fertig) return;
    fertig = 1;
    EFI_HANDLE vorher = aktives_vol;
    aktives_vol = NULL;
    int eigen_kern = datei_da(L"\\kernel.bin");
    aktives_vol = vorher;
    EFI_FILE* st = 0; UINT8 g[16]; UINT64 sl = 0;
    if (eigen_kern || !eigenes_device_handle || !exf_systempartition(eigenes_device_handle, &st, g, &sl) || !st) return;
    uefi_call_wrapper(st->Close, 1, st);
    for (int k = 0; k < exf_anzahl; k++) {
        HARDDRIVE_DEVICE_PATH* hd = 0; EFI_DEVICE_PATH* dp = DevicePathFromHandle(exf_handle[k]);
        if (dp && exf_platten_praefix(dp, &hd) && hd && hd->PartitionStart == sl) { system_vol = exf_handle[k]; return; }
    }
}

/* Liegt auf dem System (auch bei "EFI + exFAT") ein gesicherter Kernel? */
static int sicherung_des_systems_da(void) {
    system_vol_suchen();
    EFI_HANDLE vorher = aktives_vol;
    aktives_vol = system_vol;
    int r = staende_lesen() > 0;
    aktives_vol = vorher;
    return r;
}

/* Sorgt dafuer, dass die Laufwerksliste aktuell ist und rep_laufwerk auf ein vorhandenes Laufwerk zeigt. */
static void laufwerk_pruefen(void) {
    static int erstmal = 1;
    volumes_suchen();
    if (rep_laufwerk < 0 || (UINTN)rep_laufwerk >= vol_n) rep_laufwerk = 0;
    /* Installationsart "EFI + exFAT": die Systempartition ist beim ersten Aufruf vorgewaehlt (umstellbar wie immer). */
    if (erstmal) {
        erstmal = 0;
        system_vol_suchen();
        for (UINTN v = 1; system_vol && v < vol_n; v++) if (vol_liste[v] == system_vol) rep_laufwerk = (int)v;
    }
}

static void laufwerk_kopfzeile(void) {
    CHAR16 z[120];
    laufwerk_zeile(rep_laufwerk, z, 120);
    Print(T(L"Laufwerk: %s\n"), z);
}

static void laufwerk_waehlen(void) {
    laufwerk_pruefen();
    UINTN sel = (UINTN)rep_laufwerk;
    for (;;) {
        bm_cls();
        Print(T(L"=== Laufwerk waehlen ===\n"
              L"Die Wiederherstellung arbeitet auf dem gewaehlten Laufwerk. Alles, was die Firmware als Dateisystem\n"
              L"bereitstellt, steht in der Liste (0: ist die ESP, von der der Bootmanager gestartet wurde).\n\n"));
        for (UINTN i = 0; i < vol_n; i++) {
            CHAR16 z[120];
            laufwerk_zeile((int)i, z, 120);
            Print(i == sel ? L"  > %s\n" : L"    %s\n", z);
        }
        Print(T(L"\nPfeiltasten: waehlen, Enter: dieses Laufwerk nehmen, Esc: zurueck\n"));
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 1);
        if (k.ScanCode == SCAN_UP) sel = (sel == 0) ? vol_n - 1 : sel - 1;
        else if (k.ScanCode == SCAN_DOWN) sel = (sel + 1) % vol_n;
        else if (k.ScanCode == SCAN_ESC) return;
        else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) { rep_laufwerk = (int)sel; return; }
    }
}

/* ---- Dateisystem pruefen (FAT32) -------------------------------------------------------------------------
 * Derselbe FAT32-Treiber und dasselbe ScanDisk wie im Kernel (kernel/fat32.c, kernel/scandisk.c), hier ueber BlockIO auf einer
 * PARTITION - auch auf solchen, die die Firmware gar nicht als Dateisystem einbinden konnte.
 * Pruefen liest nur. Repariert wird nur, was angekreuzt ist, nach Bestaetigung; ein Querverweis verlangt eine zweite.
 * Geprueft wird: Cluster-Ketten aller Dateien und Ordner (ungueltige Verweise, Querverweise), verlorene Ketten, die FAT-Kopien
 * untereinander. NICHT geprueft: Dateigroessen gegen Kettenlaenge, lange Namen, Zeitstempel, die Eintraege '.' und '..'.
 * Nur FAT32 mit 512-Byte-Sektoren und Clustern bis 64 KB (Grenze des Kernel-Treibers). */
int dp_efi_ziel_setzen(EFI_HANDLE partition);
void dp_efi_ziel_frei(void);
int dp_efi_ziel_schreibgeschuetzt(void);

#define FP_MAX 24
struct fp_eintrag {
    EFI_HANDLE h;
    UINT64 mb;
    int vol;            /* Nummer wie bei 'vols', -1 = von der Firmware nicht als Dateisystem eingebunden */
    int fat32;
    int exfat;
    CHAR16 text[100];
};

static UINTN fp_liste(struct fp_eintrag* out, UINTN max) {
    EFI_GUID bg = EFI_BLOCK_IO_PROTOCOL_GUID, fg = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    UINTN n = 0, k = 0; EFI_HANDLE* h = NULL;
    volumes_suchen();
    if (EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol, &bg, NULL, &n, &h)) || !h) return 0;
    UINT8* s0 = AllocatePool(4096);
    for (UINTN i = 0; i < n && k < max && s0; i++) {
        EFI_BLOCK_IO* b;
        if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h[i], &bg, (void**)&b)) || !b || !b->Media || !b->Media->MediaPresent) continue;
        void* dummy;
        int hat_fs = !EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h[i], &fg, &dummy));
        if (!b->Media->LogicalPartition && !hat_fs) continue;     /* ganze Platte ohne Dateisystem */
        struct fp_eintrag* e = &out[k];
        e->h = h[i]; e->vol = -1; e->fat32 = 0; e->exfat = 0;
        for (UINTN v = 0; v < vol_n; v++) if (vol_liste[v] == h[i]) e->vol = (int)v;
        e->mb = ((UINT64)b->Media->LastBlock + 1) * b->Media->BlockSize / (1024 * 1024);
        CHAR16 art[48]; StrCpy(art, T(L"unbekannt (nicht pruefbar)"));
        CHAR16 name[14]; name[0] = 0;
        if (b->Media->BlockSize >= 512 && b->Media->BlockSize <= 4096 &&
            !EFI_ERROR(uefi_call_wrapper(b->ReadBlocks, 5, b, b->Media->MediaId, (EFI_LBA)0, (UINTN)b->Media->BlockSize, s0)) && exfat_ist_exfat(s0)) {
            e->exfat = 1; StrCpy(art, L"exFAT");
        } else if (b->Media->BlockSize != 512) StrCpy(art, T(L"Sektorgroesse nicht 512 (nicht pruefbar)"));
        else if (!EFI_ERROR(uefi_call_wrapper(b->ReadBlocks, 5, b, b->Media->MediaId, (EFI_LBA)0, (UINTN)512, s0)) && s0[510] == 0x55 && s0[511] == 0xAA) {
            if (CompareMem(s0 + 82, "FAT32   ", 8) == 0) {
                e->fat32 = 1; StrCpy(art, L"FAT32");
                UINTN q = 0;
                for (; q < 11 && s0[71 + q]; q++) name[q] = (CHAR16)s0[71 + q];
                while (q > 0 && name[q - 1] == L' ') q--;
                name[q] = 0;
            } else if (CompareMem(s0 + 54, "FAT", 3) == 0) StrCpy(art, T(L"FAT12/16 (nicht pruefbar)"));
        }
        CHAR16 ap[28], np[14]; pad_w(ap, art, 26); pad_w(np, name, 12);
        if (e->vol < 0) UnicodeSPrint(e->text, sizeof(e->text), T(L"%s %6ld MB  %s von der Firmware nicht eingebunden"), ap, (INT64)e->mb, np);
        else if (e->vol == 0) UnicodeSPrint(e->text, sizeof(e->text), T(L"%s %6ld MB  %s [eigene ESP]"), ap, (INT64)e->mb, np);
        else UnicodeSPrint(e->text, sizeof(e->text), T(L"%s %6ld MB  %s Laufwerk %d:"), ap, (INT64)e->mb, np, e->vol);
        k++;
    }
    if (s0) FreePool(s0);
    FreePool(h);
    return k;
}

static void a2w(const char* s, CHAR16* d, UINTN max) { UINTN i = 0; for (; s[i] && i + 1 < max; i++) d[i] = (unsigned char)s[i]; d[i] = 0; }

static int fp_abbruch = 0;
static UINTN fp_punkte = 0;
/* Zwischenhalt von scandisk_pruefen(): Fortschrittspunkte, Esc bricht ab. Der Abbruch geht ueber den Schreibzaehler des Treibers:
 * fat32_write_cluster(0, ...) zaehlt einen "Zugriff", schreibt aber nichts (Cluster 0 gibt es nicht) - ScanDisk wertet das als
 * "Datentraeger hat sich veraendert" und hoert mit -2 auf. */
static void fp_hook(void) {
    if ((++fp_punkte & 0xFF) == 0) Print(L".");
    EFI_INPUT_KEY k;
    if (!EFI_ERROR(uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, &k)) && k.ScanCode == SCAN_ESC) {
        fp_abbruch = 1;
        fat32_write_cluster(0, 0);
    }
}

static int fp_scan(struct scandisk_problem* pr) {
    fp_abbruch = 0; fp_punkte = 0;
    scandisk_zwischenhalt = fp_hook;
    Print(T(L"Pruefe (Esc = abbrechen) "));
    int n = -2;
    for (int v = 0; v < 3 && n == -2 && !fp_abbruch; v++) n = scandisk_pruefen(pr, SCANDISK_MAX_PROBLEME);
    scandisk_zwischenhalt = 0;
    Print(L"\n");
    return n;
}

static int fp_reparierbar(const struct scandisk_problem* p) {
    if (p->typ == SCANDISK_QUERVERWEIS || p->typ == SCANDISK_UNGUELTIGE_REFERENZ)
        return p->vorgaenger >= 2 || (p->eintrag_cluster >= 2 && !p->eintrag_ordner);
    return 1;
}

static const CHAR16* fp_typ_kurz(enum scandisk_problem_typ t) {
    switch (t) {
    case SCANDISK_VERLORENE_KETTE: return T(L"VERLOREN   ");
    case SCANDISK_QUERVERWEIS: return T(L"QUERVERWEIS");
    case SCANDISK_UNGUELTIGE_REFERENZ: return T(L"UNGUELTIG  ");
    case SCANDISK_FAT_ABWEICHUNG: return T(L"FAT-ABWEICH");
    default: return L"?          ";
    }
}

/* Ausfuehrliche, sachliche Beschreibung des markierten Problems und was die Reparatur taete (ohne Empfehlung). */
static void fp_detail(const struct scandisk_problem* p, CHAR16* t, UINTN max) {
    CHAR16 dn[16]; a2w(p->dateiname, dn, 16);
    UINT64 bpc = fat32_bytes_pro_cluster_lesen();
    UINT64 neu = (UINT64)p->kette_gueltig * bpc;
    if (neu > p->eintrag_groesse) neu = p->eintrag_groesse;
    switch (p->typ) {
    case SCANDISK_VERLORENE_KETTE:
        UnicodeSPrint(t, max * sizeof(CHAR16), T(L"Eine Folge von %ld Cluster(n) ab Cluster %ld ist belegt, gehoert aber keiner Datei und keinem Ordner (Rest einer "
                      L"geloeschten oder abgebrochenen Datei). Reparatur: die Cluster werden als frei markiert; ihr Inhalt wird nicht gerettet "
                      L"und ueberschrieben, sobald der Platz gebraucht wird."), (INT64)p->laenge, (INT64)p->cluster);
        break;
    case SCANDISK_FAT_ABWEICHUNG:
        UnicodeSPrint(t, max * sizeof(CHAR16), T(L"Die beiden FAT-Kopien haben bei Cluster %ld verschiedene Werte. Reparatur: der Wert der ersten Kopie wird in die "
                      L"anderen Kopien uebernommen."), (INT64)p->cluster);
        break;
    case SCANDISK_UNGUELTIGE_REFERENZ:
        if (!fp_reparierbar(p))
            UnicodeSPrint(t, max * sizeof(CHAR16), T(L"%s%s zeigt auf einen Cluster (%ld), den es nicht gibt. Hier ist keine automatische Reparatur moeglich "
                          L"(Ordner bzw. Eintrag nicht bekannt)."), dn[0] ? L"" : T(L"Eine Kette"), dn, (INT64)p->cluster);
        else if (p->vorgaenger >= 2)
            UnicodeSPrint(t, max * sizeof(CHAR16), T(L"%s%s zeigt hinter Cluster %ld auf einen Cluster (%ld), den es nicht gibt. Reparatur: die Kette endet nach "
                          L"Cluster %ld; %s"), dn[0] ? L"" : T(L"Eine Kette "), dn, (INT64)p->vorgaenger, (INT64)p->cluster, (INT64)p->vorgaenger,
                          p->eintrag_ordner ? T(L"Eintraege des Ordners hinter dieser Stelle gehen verloren.") : T(L"die Datei wird entsprechend gekuerzt."));
        else
            UnicodeSPrint(t, max * sizeof(CHAR16), T(L"Schon der Startcluster (%ld) von %s ist ungueltig. Reparatur: die Datei wird eine leere Datei (0 Byte, vorher %ld)."),
                          (INT64)p->cluster, dn, (INT64)p->eintrag_groesse);
        break;
    case SCANDISK_QUERVERWEIS:
        if (!fp_reparierbar(p))
            UnicodeSPrint(t, max * sizeof(CHAR16), T(L"Cluster %ld gehoert zu mehr als einer Kette. Hier ist keine automatische Reparatur moeglich (Ordner bzw. Eintrag "
                          L"nicht bekannt)."), (INT64)p->cluster);
        else if (p->vorgaenger >= 2)
            UnicodeSPrint(t, max * sizeof(CHAR16), T(L"Cluster %ld gehoert zu mehr als einer Datei; %s ist die zweite, die ihn nutzt. Reparatur: %s wird vor diesem Cluster "
                          L"abgeschnitten (Ende nach Cluster %ld) und auf %ld Byte gekuerzt (vorher %ld). Die andere Datei bleibt unveraendert. "
                          L"Welche Datei die zweite ist, haengt von der Reihenfolge im Ordner ab. Daten von %s gehen verloren."),
                          (INT64)p->cluster, dn[0] ? dn : T(L"eine Datei"), dn[0] ? dn : T(L"die Datei"), (INT64)p->vorgaenger, (INT64)neu,
                          (INT64)p->eintrag_groesse, dn[0] ? dn : T(L"der Datei"));
        else
            UnicodeSPrint(t, max * sizeof(CHAR16), T(L"%s beginnt bei Cluster %ld, der schon zu einer anderen Datei gehoert. Reparatur: %s wird eine leere Datei "
                          L"(0 Byte, vorher %ld); die andere Datei bleibt unveraendert. Daten von %s gehen verloren."),
                          dn, (INT64)p->cluster, dn, (INT64)p->eintrag_groesse, dn);
        break;
    default: t[0] = 0;
    }
}

/* Text mit Wortumbruch ausgeben (maximal 'zeilen' Zeilen). */
static void fp_umbruch(const CHAR16* t, UINTN breite, UINTN zeilen) {
    UINTN len = StrLen(t), i = 0, z = 0;
    while (i < len && z < zeilen) {
        UINTN ende = i + breite;
        if (ende >= len) ende = len;
        else { UINTN w = ende; while (w > i && t[w] != L' ') w--; if (w > i) ende = w; }
        CHAR16 zeile[130]; UINTN l = 0;
        for (UINTN q = i; q < ende && l < 128; q++) zeile[l++] = t[q];
        zeile[l] = 0;
        Print(L"  %s\n", zeile);
        i = ende; while (i < len && t[i] == L' ') i++;
        z++;
    }
    for (; z < zeilen; z++) Print(L"\n");
}

/* Firmware-Dateisystem leeren, damit nichts Ausstehendes spaeter ueber den Reparaturen liegt. */
static void fp_firmware_leeren(EFI_HANDLE h) {
    EFI_GUID fg = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs; EFI_FILE* root;
    if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h, &fg, (void**)&fs))) return;
    if (EFI_ERROR(uefi_call_wrapper(fs->OpenVolume, 2, fs, &root))) return;
    uefi_call_wrapper(root->Flush, 1, root);
    uefi_call_wrapper(root->Close, 1, root);
}

/* ---- exFAT pruefen (kernel/exfat_werkzeuge.inc, derselbe Code wie ScanDisk im System) ---- */
#define FPX_MAX 256
static struct exfat_problem* fpx_liste;
static int fpx_n;
static void fpx_melde(void* ctx, const struct exfat_problem* p) { (void)ctx; if (fpx_n < FPX_MAX) fpx_liste[fpx_n++] = *p; }
static void fpx_hook(void) { if ((++fp_punkte & 0xFF) == 0) Print(L"."); }

static const CHAR16* fpx_text(int typ) {
    switch (typ) {
    case EXP_VERLOREN: return T(L"belegt, aber keiner Datei zugeordnet (Reparatur: freigeben)");
    case EXP_BELEGT_ALS_FREI: return T(L"von einer Datei benutzt, aber als frei vermerkt (Reparatur: als belegt vermerken)");
    case EXP_QUERVERWEIS: return T(L"von zwei Dateien benutzt (Reparatur kuerzt diese Datei)");
    case EXP_UNGUELTIG: return T(L"Kette zeigt ins Leere (Reparatur kuerzt die Datei)");
    case EXP_KETTE_ZU_KURZ: return T(L"Kette kuerzer als die Datei (Reparatur kuerzt die Datei)");
    case EXP_KETTE_ZU_LANG: return T(L"Kette laenger als die Datei (Reparatur setzt das Ende)");
    case EXP_SATZ_PRUEFSUMME: return T(L"Pruefsumme des Eintrags falsch (Reparatur: neu berechnen)");
    case EXP_SATZ_KAPUTT: return T(L"Eintrag unlesbar (Reparatur entfernt ihn)");
    case EXP_EINTRAG_VERWAIST: return T(L"Eintragsrest ohne Datei (Reparatur: als unbenutzt markieren)");
    case EXP_GUELTIG_ZU_GROSS: return T(L"gueltige Laenge groesser als die Datei (Reparatur: angleichen)");
    case EXP_BOOT_PRUEFSUMME: return T(L"Pruefsumme des Bootbereichs falsch (Reparatur: neu berechnen)");
    default: return T(L"Sicherungskopie des Bootbereichs weicht ab (Reparatur: neu kopieren)");
    }
}

static void fp_exfat(struct fp_eintrag* e) {
    int v = -1;
    exf_einbinden(NULL, 0);
    for (int i = 0; i < exf_anzahl; i++) if (exf_handle[i] == e->h) v = i;
    if (v < 0) { Print(T(L"Das Dateisystem laesst sich nicht einhaengen (Boot-Sektor unplausibel).\n\nBeliebige Taste...\n")); warte_taste(); return; }
    uefi_call_wrapper(BS->SetWatchdogTimer, 4, 0, 0, 0, NULL);
    fpx_liste = AllocatePool(sizeof(struct exfat_problem) * FPX_MAX);
    if (!fpx_liste) { Print(T(L"Zu wenig Speicher.\n")); warte_taste(); return; }
    fpx_n = 0; fp_punkte = 0;
    Print(T(L"Pruefe (nur lesen) "));
    int n = exfat_pruefen(exf_vol[v], fpx_hook, fpx_melde, 0);
    Print(L"\n\n");
    int geschrieben = 0;
    if (n < 0) Print(T(L"Die Pruefung ist nicht moeglich (zu wenig Speicher oder das Dateisystem ist nicht lesbar).\n"));
    else if (n == 0) Print(T(L"Keine Probleme gefunden: Belegungsplan, Cluster-Ketten aller Dateien und Ordner, Eintraege und Bootbereich sind in Ordnung.\n"));
    else {
        int verlust = 0;
        for (int i = 0; i < fpx_n; i++) if (exfat_problem_verlust(fpx_liste[i].typ)) verlust++;
        Print(T(L"%d Problem(e) gefunden:\n"), n);
        for (int i = 0; i < fpx_n && i < 12; i++) {
            CHAR16 dn[48]; a2w(fpx_liste[i].name, dn, 48);
            Print(L"  %s%s%s\n", dn, dn[0] ? L": " : L"", fpx_text(fpx_liste[i].typ));
        }
        if (fpx_n > 12) Print(L"  ...\n");
        if (verlust) Print(T(L"\nBei %d davon gehen beim Reparieren Daten verloren.\n"), verlust);
        if (exf_bio[v]->Media->ReadOnly) Print(T(L"\nDer Datentraeger ist schreibgeschuetzt. Es wird nichts veraendert.\n"));
        else if (bestaetigen(T(L"Alle jetzt reparieren?"))) {
            int ok = 0, fehl = 0;
            for (int i = 0; i < fpx_n; i++) { if (exfat_reparieren(exf_vol[v], &fpx_liste[i]) == 0) ok++; else fehl++; }
            exfat_sync(exf_vol[v]);
            uefi_call_wrapper(exf_bio[v]->FlushBlocks, 1, exf_bio[v]);
            geschrieben = 1;
            Print(T(L"\n%d Reparatur(en) ausgefuehrt, %d Fehler.\n"), ok, fehl);
        }
    }
    FreePool(fpx_liste);
    if (geschrieben && e->vol >= 0) {
        Print(T(L"\nDie Firmware hat dieses Laufwerk eingebunden und kennt den neuen Zustand erst nach einem Neustart.\nBeliebige Taste: Neustart.\n"));
        warte_taste();
        uefi_call_wrapper(RT->ResetSystem, 4, EfiResetWarm, EFI_SUCCESS, 0, NULL);
        return;
    }
    Print(T(L"\nBeliebige Taste...\n"));
    warte_taste();
}

static void fp_pruefen_und_reparieren(struct fp_eintrag* e) {
    bm_cls();
    Print(T(L"=== Dateisystem pruefen ===\n%s\n\n"), e->text);
    if (e->exfat) { fp_exfat(e); return; }
    if (!e->fat32) {
        Print(T(L"Die Pruefung gibt es nur fuer exFAT und fuer FAT32 mit 512-Byte-Sektoren. Hier wurde etwas anderes gefunden.\n\nBeliebige Taste...\n"));
        warte_taste(); return;
    }
    uefi_call_wrapper(BS->SetWatchdogTimer, 4, 0, 0, 0, NULL);   /* lange Pruefungen sollen nicht vom Firmware-Watchdog (5 min) beendet werden */
    int drv = dp_efi_ziel_setzen(e->h);
    if (drv < 0) { Print(drv == -2 ? T(L"Die Sektorgroesse ist nicht 512 Byte.\n") : T(L"Der Datentraeger ist nicht lesbar.\n")); Print(T(L"\nBeliebige Taste...\n")); warte_taste(); return; }
    {   /* Clustergroesse vorab pruefen, damit die Meldung konkret ist */
        UINT8* s0 = AllocatePool(512); int zu_gross = 0; UINT32 cl = 0;
        EFI_GUID bg = EFI_BLOCK_IO_PROTOCOL_GUID; EFI_BLOCK_IO* b = NULL;
        if (s0 && !EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, e->h, &bg, (void**)&b)) && b &&
            !EFI_ERROR(uefi_call_wrapper(b->ReadBlocks, 5, b, b->Media->MediaId, (EFI_LBA)0, (UINTN)512, s0))) {
            cl = (UINT32)s0[13] * 512; zu_gross = cl > 65536;
        }
        if (s0) FreePool(s0);
        if (zu_gross) {
            Print(T(L"Die Cluster sind %d Byte gross; der Treiber des Bootmanagers kann bis 65536 Byte.\n\nBeliebige Taste...\n"), (int)cl);
            dp_efi_ziel_frei(); warte_taste(); return;
        }
    }
    if (fat32_mount(drv, 0) != 0) {
        Print(T(L"Das Dateisystem laesst sich nicht einhaengen (Boot-Sektor unplausibel).\n\nBeliebige Taste...\n"));
        dp_efi_ziel_frei(); warte_taste(); return;
    }
    fat32_enable_write(0);
    struct scandisk_problem* pr = AllocatePool(sizeof(struct scandisk_problem) * SCANDISK_MAX_PROBLEME);
    int* an = AllocatePool(sizeof(int) * SCANDISK_MAX_PROBLEME);
    if (!pr || !an) { Print(T(L"Zu wenig Speicher.\n")); if (pr) FreePool(pr); if (an) FreePool(an); dp_efi_ziel_frei(); warte_taste(); return; }

    int n = fp_scan(pr);
    int geschrieben = 0;
    for (;;) {
        if (n == -2 && fp_abbruch) { Print(T(L"Abgebrochen. Es wurde nichts veraendert.\n")); break; }
        if (n < 0) {
            Print(n == -2 ? T(L"Der Datentraeger hat sich waehrend der Pruefung veraendert (3 Versuche). Kein verwertbares Ergebnis.\n")
                          : T(L"Die Pruefung ist nicht moeglich (zu wenig Speicher oder das Dateisystem ist nicht lesbar).\n"));
            break;
        }
        if (n == 0) {
            Print(T(L"Keine Probleme gefunden: FAT-Kopien, Cluster-Ketten aller Dateien und Ordner und verlorene Ketten sind in Ordnung.\n"
                  L"(Nicht geprueft: Dateigroessen gegen Kettenlaenge, lange Namen, Zeitstempel.)\n"));
            break;
        }
        int anz = n > SCANDISK_MAX_PROBLEME ? SCANDISK_MAX_PROBLEME : n;
        for (int i = 0; i < anz; i++) an[i] = 0;
        UINTN zeilen_gesamt = 25, spalten = 80;
        uefi_call_wrapper(ST->ConOut->QueryMode, 4, ST->ConOut, ST->ConOut->Mode->Mode, &spalten, &zeilen_gesamt);
        if (zeilen_gesamt < 12) zeilen_gesamt = 25;
        if (spalten < 40) spalten = 80;
        UINTN det_z = zeilen_gesamt >= 24 ? 6 : 3;                 /* Zeilen fuer die Beschreibung */
        UINTN umbr = spalten > 80 ? 76 : spalten - 4;               /* Breite der Beschreibung */
        int fenster = (int)zeilen_gesamt - (int)(10 + det_z); if (fenster < 3) fenster = 3;
        int sel = 0, oben = 0, repariert_jetzt = 0;
        for (;;) {
            bm_cls();
            int ang = 0; for (int i = 0; i < anz; i++) ang += an[i];
            Print(T(L"=== Dateisystem pruefen ===\n%s\n"), e->text);
            Print(T(L"%d Problem(e) gefunden%s, %d angekreuzt.\n\n"), n, n > anz ? T(L" (die ersten 256 sind aufgelistet)") : L"", ang);
            if (sel < oben) oben = sel;
            if (sel >= oben + fenster) oben = sel - fenster + 1;
            for (int i = oben; i < anz && i < oben + fenster; i++) {
                CHAR16 desc[90]; a2w(pr[i].beschreibung, desc, 90);
                Print(L"%s%s %s %s\n", i == sel ? L" >" : L"  ", an[i] ? L"[X]" : (fp_reparierbar(&pr[i]) ? L"[ ]" : L"[-]"), fp_typ_kurz(pr[i].typ), desc);
            }
            for (int i = anz < oben + fenster ? anz : oben + fenster; i < oben + fenster; i++) Print(L"\n");
            CHAR16 det[600]; fp_detail(&pr[sel], det, 600);
            Print(L"\n");
            fp_umbruch(det, umbr, det_z);
            Print(T(L"\nPfeile: waehlen  Leertaste: ankreuzen  A: alle ausser Querverweise  N: keins\n"
                  L"Enter: Angekreuztes reparieren  Esc: zurueck\n"));
            EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 1);
            if (k.ScanCode == SCAN_UP) sel = sel == 0 ? anz - 1 : sel - 1;
            else if (k.ScanCode == SCAN_DOWN) sel = (sel + 1) % anz;
            else if (k.ScanCode == SCAN_ESC) break;
            else if (k.UnicodeChar == L' ') { if (fp_reparierbar(&pr[sel])) an[sel] = !an[sel]; }
            else if (k.UnicodeChar == L'a' || k.UnicodeChar == L'A') { for (int i = 0; i < anz; i++) an[i] = (pr[i].typ != SCANDISK_QUERVERWEIS && fp_reparierbar(&pr[i])) ? 1 : 0; }
            else if (k.UnicodeChar == L'n' || k.UnicodeChar == L'N') { for (int i = 0; i < anz; i++) an[i] = 0; }
            else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) {
                int c[4] = {0, 0, 0, 0}, kuerz = 0;
                for (int i = 0; i < anz; i++) if (an[i]) { c[pr[i].typ]++; if (pr[i].typ == SCANDISK_QUERVERWEIS || pr[i].typ == SCANDISK_UNGUELTIGE_REFERENZ) kuerz++; }
                if (!(c[0] + c[1] + c[2] + c[3])) { continue; }
                bm_cls();
                Print(T(L"Reparatur auf %s\n\nAngekreuzt: %d verlorene Kette(n), %d Querverweis(e), %d ungueltige Referenz(en), %d FAT-Abweichung(en).\n"),
                      e->text, c[SCANDISK_VERLORENE_KETTE], c[SCANDISK_QUERVERWEIS], c[SCANDISK_UNGUELTIGE_REFERENZ], c[SCANDISK_FAT_ABWEICHUNG]);
                if (kuerz) {
                    Print(T(L"Folgende Dateien werden dabei gekuerzt:"));
                    int gz = 0;
                    for (int i = 0; i < anz && gz < 8; i++) if (an[i] && (pr[i].typ == SCANDISK_QUERVERWEIS || pr[i].typ == SCANDISK_UNGUELTIGE_REFERENZ)) {
                        CHAR16 dn[16]; a2w(pr[i].dateiname, dn, 16); Print(L" %s", dn[0] ? dn : T(L"(Ordner)")); gz++;
                    }
                    Print(L"%s\n", kuerz > 8 ? L" ..." : L"");
                }
                Print(T(L"Geschrieben wird direkt auf den Datentraeger (an der Firmware vorbei).\n"));
                if (e->vol == 0) Print(T(L"Das ist die ESP, von der der Bootmanager gestartet wurde.\n"));
                if (e->vol >= 0) Print(T(L"Die Firmware kennt den neuen Zustand erst nach einem Neustart; der Rechner startet danach neu.\n"));
                if (dp_efi_ziel_schreibgeschuetzt()) { Print(T(L"\nDer Datentraeger ist schreibgeschuetzt. Es wird nichts veraendert.\n\nBeliebige Taste...\n")); warte_taste(); continue; }
                if (!bestaetigen(T(L"Jetzt reparieren?"))) continue;
                if (c[SCANDISK_QUERVERWEIS] && !bestaetigen(T(L"Bei einem Querverweis verliert eine der beiden Dateien Daten (siehe Beschreibung). Wirklich?"))) continue;
                if (e->vol >= 0) fp_firmware_leeren(e->h);
                fat32_enable_write(1);
                int ok = 0, fehl = 0;
                for (int i = 0; i < anz; i++) {
                    if (!an[i]) continue;
                    if (scandisk_reparieren(&pr[i]) == 0) ok++; else fehl++;
                }
                fat32_update_fsinfo();
                fat32_enable_write(0);
                geschrieben = 1;
                Print(T(L"\n%d Reparatur(en) ausgefuehrt, %d Fehler.\n"), ok, fehl);
                repariert_jetzt = 1;
                break;
            }
        }
        if (!repariert_jetzt) break;
        Print(T(L"\nKontrollpruefung "));
        n = fp_scan(pr);
        if (n == 0) { Print(T(L"Danach keine Probleme mehr.\n")); break; }
        if (n > 0) { Print(T(L"Danach noch %d Problem(e):\n"), n); for (int i = 0; i < n && i < 8; i++) { CHAR16 desc[90]; a2w(pr[i].beschreibung, desc, 90); Print(L"  %s\n", desc); } }
        Print(T(L"\nBeliebige Taste: Liste oeffnen...\n"));
        warte_taste();
        if (n < 0) break;
    }
    FreePool(pr); FreePool(an);
    dp_efi_ziel_frei();
    if (geschrieben && e->vol >= 0) {
        Print(T(L"\nDie Firmware hat dieses Laufwerk eingebunden und kennt den neuen Zustand erst nach einem Neustart.\nBeliebige Taste: Neustart.\n"));
        warte_taste();
        uefi_call_wrapper(RT->ResetSystem, 4, EfiResetWarm, EFI_SUCCESS, 0, NULL);
        return;
    }
    Print(T(L"\nBeliebige Taste...\n"));
    warte_taste();
}

static void dateisystem_pruefen(void) {
    struct fp_eintrag* liste = AllocatePool(sizeof(struct fp_eintrag) * FP_MAX);
    if (!liste) return;
    UINTN n = fp_liste(liste, FP_MAX), sel = 0;
    if (n == 0) {
        bm_cls();
        Print(T(L"=== Dateisystem pruefen ===\n\nEs wurden keine Partitionen gefunden.\n\nBeliebige Taste...\n"));
        warte_taste(); FreePool(liste); return;
    }
    for (;;) {
        bm_cls();
        Print(T(L"=== Dateisystem pruefen ===\nPartitionen (auch solche, die die Firmware nicht als Laufwerk einbinden konnte):\n\n"));
        for (UINTN i = 0; i < n; i++) Print(i == sel ? L"  > %s\n" : L"    %s\n", liste[i].text);
        Print(T(L"\nPruefen liest nur; repariert wird erst nach Ankreuzen und Bestaetigung.\nPfeiltasten: waehlen, Enter: pruefen, Esc: zurueck\n"));
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 1);
        if (k.ScanCode == SCAN_UP) sel = sel == 0 ? n - 1 : sel - 1;
        else if (k.ScanCode == SCAN_DOWN) sel = (sel + 1) % n;
        else if (k.ScanCode == SCAN_ESC) break;
        else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) {
            fp_pruefen_und_reparieren(&liste[sel]);
            n = fp_liste(liste, FP_MAX);
            if (n == 0) break;
            if (sel >= n) sel = 0;
        }
    }
    FreePool(liste);
}


/* ---- Systemdateien von einem anderen Laufwerk erneuern ----------------------------------------------------
 * Quelle: ein anderes Laufwerk (Live-USB, zweite Platte, andere Installation). Ziel: das gewaehlte Laufwerk (rep_laufwerk).
 * Erneuert werden kernel.bin, der Loader (EFI\WIN95OS\BOOTX64.EFI) und der Bootmanager (EFI\WIN95OS\BOOTMGR.EFI), jeweils samt .SUM.
 * Eine Quelldatei, die nicht zu ihrer .SUM passt, wird NICHT kopiert (sie ist nachweislich beschaedigt); fehlt die .SUM, wird
 * kopiert und als "ungeprueft" gekennzeichnet. Geschrieben wird erst in <Name>.NEU, nach dem Zurueckpruefen ersetzt es die alte Datei -
 * ein Abbruch mittendrin laesst die alte Datei heil. */
#define SE_N 3
static const CHAR16* se_name[SE_N] = { L"kernel.bin", L"Loader (BOOTX64.EFI)", L"Bootmanager (BOOTMGR.EFI)" };
static const CHAR16* se_ziel[SE_N] = { L"\\kernel.bin", L"\\EFI\\WIN95OS\\BOOTX64.EFI", L"\\EFI\\WIN95OS\\BOOTMGR.EFI" };

/* Pfad der Quelldatei i auf Laufwerk v (oder 0). Live-Medium: Loader/Bootmanager liegen unter EFI\BOOT. Installierte ESP (vor v0.3.3): dort lag
 * unter EFI\BOOT\BOOTX64.EFI der Bootmanager, deshalb gilt dieser Pfad nur, wenn es keinen EFI\WIN95OS\BOOTMGR.EFI gibt. */
static const CHAR16* se_quelle(int v, int i) {
    const CHAR16* r = NULL;
    vol_setzen(v);
    if (i == 0) { if (datei_da(L"\\kernel.bin")) r = L"\\kernel.bin"; }
    else if (i == 1) {
        if (datei_da(L"\\EFI\\WIN95OS\\BOOTX64.EFI")) r = L"\\EFI\\WIN95OS\\BOOTX64.EFI";
        else if (!datei_da(L"\\EFI\\WIN95OS\\BOOTMGR.EFI") && datei_da(L"\\EFI\\BOOT\\BOOTX64.EFI")) r = L"\\EFI\\BOOT\\BOOTX64.EFI";
    } else {
        if (datei_da(L"\\EFI\\WIN95OS\\BOOTMGR.EFI")) r = L"\\EFI\\WIN95OS\\BOOTMGR.EFI";
        else if (datei_da(L"\\EFI\\BOOT\\BOOTMGR.EFI")) r = L"\\EFI\\BOOT\\BOOTMGR.EFI";
    }
    vol_setzen(0);
    return r;
}

/* Liest Datei auf Laufwerk v samt Summe. Rueckgabe: 0 = Datei fehlt, sonst PS_OK/PS_FEHLT/PS_FALSCH (ist gefuellt). */
static int se_lesen(int v, const CHAR16* pfad, void** d, UINTN* n, struct ps_summe* ist) {
    vol_setzen(v);
    int erg = 0;
    *d = NULL;
    if (datei_lesen_ganz(pfad, d, n)) {
        CHAR16 sp[300]; sum_name(pfad, sp, 300);
        void* t = NULL; UINTN tn = 0;
        int hat = datei_lesen_ganz(sp, &t, &tn);
        struct ps_summe soll;
        erg = ps_pruefen((const unsigned char*)*d, *n, hat ? (const char*)t : 0, hat ? tn : 0, &soll, ist);
        if (hat) FreePool(t);
    }
    vol_setzen(0);
    return erg;
}

/* Schreibt d nach pfad auf Laufwerk v: erst <pfad>.NEU, zurueckpruefen, alte Datei loeschen, umbenennen; danach .SUM. */
static int se_schreiben(int v, const CHAR16* pfad, const void* d, UINTN n, const struct ps_summe* s) {
    CHAR16 tmp[300]; UINTN l = StrLen((CHAR16*)pfad);
    if (l + 5 >= 300) return 0;
    StrCpy(tmp, (CHAR16*)pfad); StrCat(tmp, L".NEU");
    const CHAR16* nur = pfad; for (UINTN i = 0; pfad[i]; i++) if (pfad[i] == L'\\') nur = pfad + i + 1;
    int ok = 0;
    vol_setzen(v);
    if (datei_schreiben_ganz(tmp, d, n)) {
        void* b; UINTN bn;
        if (datei_lesen_ganz(tmp, &b, &bn)) {
            struct ps_summe chk; ps_berechnen((const unsigned char*)b, bn, &chk);
            FreePool(b);
            if (chk.groesse == s->groesse && chk.crc == s->crc) {
                datei_loeschen(pfad);
                ok = umbenennen(tmp, nur);
            }
        }
        if (!ok) datei_loeschen(tmp);
    }
    if (ok) { CHAR16 sp[300]; sum_name(pfad, sp, 300); summe_schreiben(sp, s); }
    vol_setzen(0);
    return ok;
}

static void systemdateien_erneuern(void) {
    laufwerk_pruefen();
    int ziel = rep_laufwerk;
    int kand[VOL_MAX]; UINTN kn = 0;
    for (UINTN v = 0; v < vol_n; v++) {
        if ((int)v == ziel) continue;
        for (int i = 0; i < SE_N; i++) if (se_quelle((int)v, i)) { kand[kn++] = (int)v; break; }
    }
    if (kn == 0) {
        bm_cls();
        Print(T(L"=== Systemdateien erneuern ===\n")); laufwerk_kopfzeile();
        Print(T(L"\nAuf den anderen Laufwerken wurde weder kernel.bin noch ein Loader/Bootmanager gefunden.\n"
              L"(Das gewaehlte Laufwerk ist das Ziel; ein anderes waehlt man unter 'Laufwerk waehlen'.)\n\nBeliebige Taste...\n"));
        warte_taste(); return;
    }
    UINTN sel = 0;
    for (;;) {
        bm_cls();
        Print(T(L"=== Systemdateien erneuern: Quelle waehlen ===\n")); laufwerk_kopfzeile();
        Print(T(L"\nZiel ist das oben genannte Laufwerk. Quelle (hier liegt, was kopiert wuerde):\n\n"));
        for (UINTN i = 0; i < kn; i++) { CHAR16 z[120]; laufwerk_zeile(kand[i], z, 120); Print(i == sel ? L"  > %s\n" : L"    %s\n", z); }
        Print(T(L"\nPfeiltasten: waehlen, Enter: dieses Laufwerk als Quelle, Esc: zurueck\n"));
        EFI_INPUT_KEY k; warte_eingabe(&k, NULL, 1);
        if (k.ScanCode == SCAN_UP) sel = sel == 0 ? kn - 1 : sel - 1;
        else if (k.ScanCode == SCAN_DOWN) sel = (sel + 1) % kn;
        else if (k.ScanCode == SCAN_ESC) return;
        else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) break;
    }
    int quelle = kand[sel];
    int aktion[SE_N]; const CHAR16* qpfad[SE_N];
    int kopierbar = 0;
    bm_cls();
    Print(T(L"=== Systemdateien erneuern ===\n"));
    laufwerk_kopfzeile();
    { CHAR16 z[120]; laufwerk_zeile(quelle, z, 120); Print(T(L"Quelle:   %s\n\n"), z); }
    for (int i = 0; i < SE_N; i++) {
        qpfad[i] = se_quelle(quelle, i); aktion[i] = 0;
        CHAR16 nm[32]; pad_w(nm, bm_t(se_name[i]), 26);
        if (!qpfad[i]) { Print(T(L"  %s Quelle: nicht vorhanden - bleibt wie es ist\n"), nm); continue; }
        void* qd; UINTN qn; struct ps_summe qs;
        int qe = se_lesen(quelle, qpfad[i], &qd, &qn, &qs);
        if (!qd) { Print(T(L"  %s Quelle nicht lesbar - wird nicht kopiert\n"), nm); continue; }
        FreePool(qd);
        if (qe == PS_FALSCH) { Print(T(L"  %s Quelle passt NICHT zu ihrer .SUM - wird nicht kopiert\n"), nm); continue; }
        void* zd; UINTN zn; struct ps_summe zs = {0, 0};
        int ze = se_lesen(ziel, se_ziel[i], &zd, &zn, &zs);
        if (zd) FreePool(zd);
        CHAR16 zt[80];
        if (!ze && !zd) UnicodeSPrint(zt, sizeof(zt), T(L"Ziel: fehlt"));
        else UnicodeSPrint(zt, sizeof(zt), T(L"Ziel: %lu Bytes%s"), zs.groesse, ze == PS_OK ? T(L", Summe stimmt") : ze == PS_FALSCH ? T(L", Summe FALSCH") : T(L", ohne Summe"));
        if (zd && zs.groesse == qs.groesse && zs.crc == qs.crc) { Print(T(L"  %s schon identisch (%lu Bytes, CRC-32 %08X)\n"), nm, qs.groesse, qs.crc); continue; }
        Print(T(L"  %s Quelle: %lu Bytes, CRC-32 %08X, %s\n  %s %s\n"), nm, qs.groesse, qs.crc, qe == PS_OK ? T(L"Summe stimmt") : T(L"OHNE Summe (ungeprueft)"), L"                           ", zt);
        aktion[i] = 1; kopierbar++;
    }
    if (!kopierbar) { Print(T(L"\nNichts zu kopieren.\n\nBeliebige Taste...\n")); warte_taste(); return; }
    Print(T(L"\nKernel, Loader und Bootmanager gehoeren zusammen; sie stammen am besten aus derselben Version. Die alten Dateien werden\n"
          L"ersetzt (erst wird die neue Datei geschrieben und zurueckgelesen). Konten, Einstellungen und Programme bleiben unberuehrt.\n\n"));
    if (ziel != 0) Print(T(L"Hinweis: Die Firmware hat dieses Laufwerk eingebunden; die Dateien werden ueber sie geschrieben.\n\n"));
    if (!bestaetigen(T(L"Die genannten Dateien jetzt kopieren?"))) { Print(T(L"Abgebrochen.\n")); warte_taste(); return; }
    int fehler = 0;
    for (int i = 0; i < SE_N; i++) {
        if (!aktion[i]) continue;
        void* qd; UINTN qn; struct ps_summe qs;
        se_lesen(quelle, qpfad[i], &qd, &qn, &qs);
        if (!qd) { Print(T(L"  %s: Quelle nicht mehr lesbar\n"), bm_t(se_name[i])); fehler++; continue; }
        if (se_schreiben(ziel, se_ziel[i], qd, qn, &qs)) Print(T(L"  %s: erneuert\n"), bm_t(se_name[i]));
        else { Print(T(L"  %s: FEHLER beim Schreiben (die alte Datei ist unveraendert, wenn sie noch da ist)\n"), bm_t(se_name[i])); fehler++; }
        FreePool(qd);
    }
    Print(fehler ? T(L"\nMit Fehlern beendet.\n") : T(L"\nFertig.\n"));
    Print(T(L"Beliebige Taste...\n"));
    warte_taste();
}

/* Rueckgabe: 1 = "Weiter starten" (rettung_sicherung_starten / rettung_boot_eintrag_neu gesetzt), 0 = zurueck. */
static int rettungsmenue(void) {
    UINTN sel = 0;
    for (;;) {
        laufwerk_pruefen();
        bm_cls();
        Print(T(L"=== Wiederherstellung ===\n"
              L"Pruefungen lesen nur. Jede Aenderung fragt vorher nach. Konten und Passwoerter bleiben unberuehrt.\n\n"));
        laufwerk_kopfzeile();
        Print(L"\n");
        for (UINTN i = 0; i < RETTUNG_ANZAHL; i++)
            Print(i == sel ? L"  > %s\n" : L"    %s\n", bm_t(rettung_namen[i]));
        Print(T(L"\nPfeiltasten: waehlen, Enter: ausfuehren, Esc: zurueck\n"));

        EFI_INPUT_KEY k;
        warte_eingabe(&k, NULL, 1);
        if (k.ScanCode == SCAN_UP) sel = (sel == 0) ? RETTUNG_ANZAHL - 1 : sel - 1;
        else if (k.ScanCode == SCAN_DOWN) sel = (sel + 1) % RETTUNG_ANZAHL;
        else if (k.ScanCode == SCAN_ESC) return 0;
        else if (k.UnicodeChar == CHAR_CARRIAGE_RETURN) {
            switch (sel) {
            case 0:
                if (!sicherung_des_systems_da()) {
                    Print(T(L"\nKeine Sicherung vorhanden. Sie wird in der Systemsteuerung unter\n"
                          L"'Wiederherstellung' angelegt (manuell oder automatisch, wenn aktiviert).\n\nBeliebige Taste...\n"));
                    warte_taste();
                } else {
                    EFI_HANDLE vorher = aktives_vol;
                    aktives_vol = system_vol;
                    int w = stand_waehlen(T(L"Letzte funktionierende Version starten"));
                    aktives_vol = vorher;
                    if (w >= 0) { start_stand = w; rettung_sicherung_starten = 1; return 1; }
                }
                break;
            case 1: vol_setzen(rep_laufwerk); sicherung_zurueckspielen(); vol_setzen(0); break;
            case 2:
                vol_setzen(rep_laufwerk); bm_cls(); Print(T(L"Sicherung pruefen\n"));
                staende_pruefen(); Print(T(L"\nBeliebige Taste...\n")); warte_taste(); vol_setzen(0); break;
            case 3: vol_setzen(rep_laufwerk); erweiterte_sicherung_zurueckspielen(); vol_setzen(0); break;
            case 4: vol_setzen(rep_laufwerk); reparatur_programme(); vol_setzen(0); break;
            case 5: systemdateien_erneuern(); break;
            case 6: vol_setzen(rep_laufwerk); reparatur_systemdateien_pruefen(); vol_setzen(0); break;
            case 7: vol_setzen(rep_laufwerk); reparatur_lesetest(); vol_setzen(0); break;
            case 8: dateisystem_pruefen(); break;
            case 9: if (boot_eintrag_neu_anbieten()) return 1; break;
            case 10: vol_setzen(rep_laufwerk); einstellungen_zuruecksetzen(); vol_setzen(0); break;
            case 11: vol_setzen(rep_laufwerk); startprotokoll_zeigen(); vol_setzen(0); break;
            case 12: vol_setzen(rep_laufwerk); treiber_umschalten(); vol_setzen(0); break;
            case 13: bootmgr_shell(); break;
            case 14: laufwerk_waehlen(); break;
            default: return 0;
            }
        }
    }
}

/* ═══════════════════════════════════════════
 * BOOTMGR.CFG (Schritt 7: editierbarer Timeout/Standardeintrag)
 * ═══════════════════════════════════════════
 *
 * Bewusst nur zwei rohe Bytes statt eines Textformats — dieselbe
 * Ueberlegung wie bei BOOTMODUS.REQ (ein einzelnes ASCII-Zeichen):
 * kein sprintf()/atoi() noetig, kein Parser, keine Fehlerfaelle durch
 * kaputte Textsyntax. Byte 0 = Timeout in Sekunden, Byte 1 = Index des
 * Standardeintrags. Anders als BOOTMODUS.REQ/SETBOOT.REQ ist diese
 * Datei ausdruecklich DAUERHAFT gedacht (kein Einmal-Marker, der nach
 * dem Lesen geloescht wird) — sie soll ja genau den naechsten UND jeden
 * weiteren Boot beeinflussen, bis der Nutzer sie erneut aendert.
 */
#define BOOTMGR_CFG_PFAD L"\\EFI\\WIN95OS\\BOOTMGR.CFG"

/*
 * Dateiformat (Version 3, rohe Bytes, 10 Stueck):
 *   [0]='W' [1]='C' [2]=3  [3]=Timeout in Sekunden
 *   [4..7]=FNV-1a-Hash der Beschriftung des Standardeintrags (LE)
 *   [8]=Index des Standardeintrags (nur Rueckfall)
 *   [9]=Sprache des Bootmanagers (0 = English (International), 1 = Deutsch)
 * Version 2 (9 Bytes, ohne Sprache) wird weiter gelesen; die Sprache ist dann English (Standard).
 * Frueher (Version 1) stand hier nur "Timeout, Index" — der Index allein
 * ist aber nicht stabil: Steckt ein USB-Stick oder eine zweite Platte
 * mit anderem Bootloader, ordnet die Firmware die Dateisysteme anders an,
 * und "Standard" zeigte ploetzlich auf einen anderen Eintrag (oder, bei
 * weniger Eintraegen, still auf Eintrag 0). Jetzt zaehlt der EINTRAG
 * (seine Beschriftung), der Index ist nur noch Notnagel. Version-1-Dateien
 * (2 Bytes) werden weiter gelesen.
 *
 * Zweiter Speicherort: schlaegt das Schreiben der Datei fehl (oder
 * liest sich nicht zurueck), landet derselbe Inhalt in einer UEFI-
 * Variable (NVRAM). Gelesen wird zuerst die Datei, sonst die Variable.
 * Jeder Fehlschlag wird im Menue angezeigt (Design-Regel 5).
 */
#define BOOTMGR_CFG_LEN 10
static EFI_GUID bootmgr_var_guid =
    { 0x5a3f9c10, 0x7b2e, 0x4d11, { 0x9a, 0x6c, 0x57, 0x69, 0x6e, 0x39, 0x35, 0x01 } };
#define BOOTMGR_VAR_NAME L"Win95OSBootMgrCfg"

static UINT32 bootmgr_standard_hash = 0;
static int    bootmgr_standard_hash_gueltig = 0;
static CHAR16 bootmgr_status[120] = L"";   /* Statuszeile im Menue */

static UINT32 beschriftung_hash(const CHAR16* t) {
    UINT32 h = 2166136261u;
    for (; *t; t++) { h ^= (UINT32)(*t & 0xFF); h *= 16777619u;
                      h ^= (UINT32)(*t >> 8);   h *= 16777619u; }
    return h;
}

/* Rohe Datei lesen. Gibt EFI_NOT_FOUND zurueck, wenn es sie nicht gibt. */
static EFI_STATUS cfg_datei_lesen(CHAR8* puffer, UINTN* len) {
    if (eigenes_device_handle == NULL) return EFI_NOT_READY;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    EFI_FILE* root;
    EFI_FILE* datei;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;

    EFI_STATUS status = uefi_call_wrapper(BS->HandleProtocol, 3,
                                          eigenes_device_handle, &fs_guid, (void**)&fs);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(root->Open, 5, root, &datei, BOOTMGR_CFG_PFAD,
                               EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status)) {
        uefi_call_wrapper(root->Close, 1, root);
        return status;
    }
    status = uefi_call_wrapper(datei->Read, 3, datei, len, puffer);
    uefi_call_wrapper(datei->Close, 1, datei);
    uefi_call_wrapper(root->Close, 1, root);
    return status;
}

/* Datei neu schreiben (alte zuerst loeschen, damit keine Reste bleiben),
 * Flush, danach zuruecklesen und vergleichen. */
static EFI_STATUS cfg_datei_schreiben(const CHAR8* daten, UINTN n) {
    if (eigenes_device_handle == NULL) return EFI_NOT_READY;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    EFI_FILE* root;
    EFI_FILE* datei;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;

    EFI_STATUS status = uefi_call_wrapper(BS->HandleProtocol, 3,
                                          eigenes_device_handle, &fs_guid, (void**)&fs);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return status;

    /* Alte Datei entfernen (Delete schliesst das Handle selbst). */
    if (!EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &datei, BOOTMGR_CFG_PFAD,
                                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0)))
        uefi_call_wrapper(datei->Delete, 1, datei);

    status = uefi_call_wrapper(root->Open, 5, root, &datei, BOOTMGR_CFG_PFAD,
                               EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE |
                               EFI_FILE_MODE_CREATE, 0);
    if (EFI_ERROR(status)) {
        uefi_call_wrapper(root->Close, 1, root);
        return status;
    }
    UINTN len = n;
    status = uefi_call_wrapper(datei->Write, 3, datei, &len, (VOID*)daten);
    if (!EFI_ERROR(status) && len != n) status = EFI_VOLUME_FULL;
    if (!EFI_ERROR(status)) status = uefi_call_wrapper(datei->Flush, 1, datei);
    uefi_call_wrapper(datei->Close, 1, datei);
    uefi_call_wrapper(root->Close, 1, root);
    if (EFI_ERROR(status)) return status;

    /* Gegenprobe: wirklich lesbar und identisch? */
    CHAR8 zurueck[BOOTMGR_CFG_LEN + 4];
    UINTN zl = sizeof(zurueck);
    status = cfg_datei_lesen(zurueck, &zl);
    if (EFI_ERROR(status)) return status;
    if (zl != n) return EFI_COMPROMISED_DATA;
    for (UINTN i = 0; i < n; i++)
        if (zurueck[i] != daten[i]) return EFI_COMPROMISED_DATA;
    return EFI_SUCCESS;
}

/* Gelesene Rohdaten uebernehmen (Version 2 oder 1). Gibt 1 zurueck,
 * wenn sie brauchbar waren. */
static int bootmgr_cfg_geladen = 0;
static UINTN normal_index(void);
static int cfg_daten_uebernehmen(const CHAR8* d, UINTN len) {
    if (len >= 9 && d[0] == 'W' && d[1] == 'C' && (d[2] == 2 || (d[2] == 3 && len >= BOOTMGR_CFG_LEN))) {
        if (d[2] == 3) bm_sprache_de = (d[9] == 1) ? 1 : 0;
        if (d[3] > 0) bootmgr_timeout_sekunden = d[3];
        bootmgr_standard_hash = (UINT32)d[4] | ((UINT32)d[5] << 8) |
                                ((UINT32)d[6] << 16) | ((UINT32)d[7] << 24);
        bootmgr_standard_hash_gueltig = 1;
        bootmgr_standard_index = d[8];
        bootmgr_cfg_geladen = 1;
        return 1;
    }
    if (len == 2) {                                  /* Version 1 */
        if (d[0] > 0) bootmgr_timeout_sekunden = d[0];
        bootmgr_standard_index = d[1];
        bootmgr_cfg_geladen = 1;
        return 1;
    }
    return 0;
}

/* Laden: Datei, sonst NVRAM-Variable. Meldet Probleme in bootmgr_status. */
static void bootmgr_cfg_lesen(void) {
    CHAR8 puffer[BOOTMGR_CFG_LEN + 4];
    UINTN len = sizeof(puffer);
    EFI_STATUS st = cfg_datei_lesen(puffer, &len);
    if (!EFI_ERROR(st)) {
        if (cfg_daten_uebernehmen(puffer, len)) return;
        SPrint(bootmgr_status, sizeof(bootmgr_status),
               T(L"BOOTMGR.CFG unlesbar (falsche Laenge %d) - Standardwerte."), (int)len);
        /* weiter zur Variable */
    } else if (st != EFI_NOT_FOUND) {
        SPrint(bootmgr_status, sizeof(bootmgr_status),
               T(L"BOOTMGR.CFG nicht lesbar (%r)."), st);
    }

    len = sizeof(puffer);
    UINT32 attr;
    st = uefi_call_wrapper(RT->GetVariable, 5, BOOTMGR_VAR_NAME, &bootmgr_var_guid,
                           &attr, &len, puffer);
    if (!EFI_ERROR(st) && cfg_daten_uebernehmen(puffer, len)) {
        SPrint(bootmgr_status, sizeof(bootmgr_status),
               T(L"Einstellungen aus dem NVRAM geladen (Datei fehlt)."));
    }
}

/* Nach dem Laden den Standard auf einen echten Eintrag abbilden. */
static void bootmgr_standard_aufloesen(void) {
    /* Ohne gespeicherten Standard gilt wie bisher "Win95OS normal starten" - auch dann,
     * wenn der Nutzer die Reihenfolge geaendert hat. */
    if (!bootmgr_cfg_geladen) bootmgr_standard_index = (CHAR8)normal_index();
    if (bootmgr_standard_hash_gueltig) {
        for (UINTN i = 0; i < eintraege_anzahl; i++) {
            if (eintraege[i].orig_hash == bootmgr_standard_hash) {
                bootmgr_standard_index = (CHAR8)i;
                return;
            }
        }
        SPrint(bootmgr_status, sizeof(bootmgr_status),
               T(L"Gespeicherter Standard-Eintrag nicht mehr vorhanden."));
    }
    if (bootmgr_standard_index >= eintraege_anzahl) bootmgr_standard_index = 0;
    /* Ein ausgeblendeter Eintrag (oder ein Untermenue) taugt nicht als Auto-Start. */
    if (eintraege[bootmgr_standard_index].versteckt ||
        eintraege[bootmgr_standard_index].typ == EINTRAG_ERWEITERT ||
        eintraege[bootmgr_standard_index].typ == EINTRAG_RETTUNG ||
        eintraege[bootmgr_standard_index].typ == EINTRAG_REPARATUR) {
        for (UINTN i = 0; i < eintraege_anzahl; i++) {
            if (!eintraege[i].versteckt && eintraege[i].typ != EINTRAG_ERWEITERT &&
                eintraege[i].typ != EINTRAG_RETTUNG && eintraege[i].typ != EINTRAG_REPARATUR) { bootmgr_standard_index = (CHAR8)i; break; }
        }
    }
}

/* Speichern: Datei (mit Gegenprobe), sonst NVRAM. Das Ergebnis steht
 * ehrlich in bootmgr_status; die Werte gelten in jedem Fall fuer diese
 * Sitzung. */
static void bootmgr_cfg_schreiben(CHAR8 timeout_sekunden, CHAR8 standard_index) {
    bootmgr_timeout_sekunden = timeout_sekunden;
    bootmgr_standard_index = standard_index;
    UINT32 h = 0;
    if (standard_index < eintraege_anzahl)
        h = eintraege[standard_index].orig_hash;
    bootmgr_standard_hash = h;
    bootmgr_standard_hash_gueltig = 1;

    CHAR8 daten[BOOTMGR_CFG_LEN] = {
        'W', 'C', 3, timeout_sekunden,
        (CHAR8)(h & 0xFF), (CHAR8)((h >> 8) & 0xFF),
        (CHAR8)((h >> 16) & 0xFF), (CHAR8)((h >> 24) & 0xFF),
        standard_index, (CHAR8)(bm_sprache_de ? 1 : 0)
    };

    EFI_STATUS st = cfg_datei_schreiben(daten, sizeof(daten));
    if (!EFI_ERROR(st)) {
        SPrint(bootmgr_status, sizeof(bootmgr_status),
               T(L"Gespeichert (BOOTMGR.CFG, geprueft)."));
        return;
    }

    EFI_STATUS st2 = uefi_call_wrapper(RT->SetVariable, 5, BOOTMGR_VAR_NAME,
                                       &bootmgr_var_guid,
                                       EFI_VARIABLE_NON_VOLATILE |
                                       EFI_VARIABLE_BOOTSERVICE_ACCESS |
                                       EFI_VARIABLE_RUNTIME_ACCESS,
                                       sizeof(daten), daten);
    if (!EFI_ERROR(st2))
        SPrint(bootmgr_status, sizeof(bootmgr_status),
               T(L"Datei nicht schreibbar (%r) - im NVRAM gespeichert."), st);
    else
        SPrint(bootmgr_status, sizeof(bootmgr_status),
               T(L"NICHT gespeichert: Datei %r, NVRAM %r."), st, st2);
}

/* Sprache umschalten (English (International) <-> Deutsch) und dauerhaft in BOOTMGR.CFG speichern. Das Ergebnis
 * (auch ein Schreibfehler) steht in bootmgr_status, jetzt schon in der neuen Sprache. */
static void bm_sprache_umschalten(void) {
    bm_sprache_de = !bm_sprache_de;
    bootmgr_cfg_schreiben(bootmgr_timeout_sekunden, bootmgr_standard_index);
}

/* Prueft nur, ob eine Datei existiert (oeffnet+schliesst sofort
 * wieder) — kein Lesen/Schreiben, rein informativ fuer den Scan. */
static int datei_existiert(EFI_HANDLE fs_handle, CHAR16* pfad) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    EFI_FILE* root;
    EFI_FILE* datei;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;

    EFI_STATUS status = uefi_call_wrapper(BS->HandleProtocol, 3,
                                          fs_handle, &fs_guid, (void**)&fs);
    if (EFI_ERROR(status)) return 0;
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return 0;

    status = uefi_call_wrapper(root->Open, 5, root, &datei, pfad,
                               EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status)) {
        uefi_call_wrapper(root->Close, 1, root);
        return 0;
    }
    uefi_call_wrapper(datei->Close, 1, datei);
    uefi_call_wrapper(root->Close, 1, root);
    return 1;
}

struct bekannter_pfad {
    CHAR16* pfad;
    CHAR16* name;
};

/* Bekannte Pfade fremder Bootloader. Rein lesend geprueft — nichts
 * davon wird je veraendert. Reihenfolge = Prioritaet, der erste
 * Treffer gewinnt, damit dieselbe ESP nicht doppelt gelistet wird. */
static struct bekannter_pfad bekannte_pfade[] = {
    { L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", L"Windows Boot Manager" },
    { L"\\EFI\\ubuntu\\grubx64.efi",           L"Ubuntu (GRUB)" },
    { L"\\EFI\\fedora\\grubx64.efi",           L"Fedora (GRUB)" },
    { L"\\EFI\\debian\\grubx64.efi",           L"Debian (GRUB)" },
    { L"\\EFI\\LiberNT\\Boot\\bootmgfw.efi",   L"LiberNT" },
    { L"\\EFI\\freebsd\\loader.efi",           L"FreeBSD" },
};
#define BEKANNTE_PFADE_ANZAHL (sizeof(bekannte_pfade) / sizeof(bekannte_pfade[0]))

/*
 * Bindet Treiber an ALLE sichtbaren Geraete (rekursiv), bevor nach
 * Dateisystemen gesucht wird. Notwendig gefunden beim Testen mit
 * einer zweiten Platte: die Firmware verbindet beim normalen Booten
 * standardmaessig nur die Geraetekette des tatsaechlich gewaehlten
 * Boot-Eintrags (hier: die eigene ESP) — eine zweite, nicht als
 * Boot-Ziel benutzte Platte bekommt dabei nie einen
 * FAT/Partitions-Treiber zugewiesen und taucht deshalb bei
 * LocateHandleBuffer(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID) unten gar
 * nicht erst auf — unabhaengig davon, ob dort tatsaechlich ein
 * gueltiges Dateisystem liegt. Ohne diesen Schritt wuerde der
 * Fremd-Scan auf echter Hardware je nach Firmware-Verhalten
 * unzuverlaessig fremde Systeme uebersehen, die einfach nur nicht die
 * aktive Boot-Platte sind. Fehler hier sind bewusst folgenlos (best
 * effort) — ein Geraet, das sich nicht verbinden laesst, taucht dann
 * eben im Scan unten nicht auf, statt den ganzen Bootmanager zu stoppen.
 */
static void alle_geraete_verbinden(void) {
    UINTN anzahl = 0;
    EFI_HANDLE* handles = NULL;

    EFI_STATUS status = uefi_call_wrapper(BS->LocateHandleBuffer, 5,
                                          AllHandles, NULL, NULL,
                                          &anzahl, &handles);
    if (EFI_ERROR(status)) return;

    for (UINTN i = 0; i < anzahl; i++) {
        uefi_call_wrapper(BS->ConnectController, 4, handles[i], NULL, NULL, TRUE);
    }

    uefi_call_wrapper(BS->FreePool, 1, handles);
}

/*
 * Durchsucht ALLE sichtbaren Datentraeger mit Dateisystem (ausser dem
 * eigenen) nach bekannten fremden Bootloadern, mit generischem
 * Fallback \EFI\BOOT\BOOTX64.EFI ("Unbekanntes System"), falls keiner
 * der bekannten Pfade passte.
 */
static void fremde_systeme_suchen(EFI_HANDLE eigenes_handle) {
    alle_geraete_verbinden();

    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    UINTN anzahl = 0;
    EFI_HANDLE* handles = NULL;

    EFI_STATUS status = uefi_call_wrapper(BS->LocateHandleBuffer, 5,
                                          ByProtocol, &fs_guid, NULL,
                                          &anzahl, &handles);
    if (EFI_ERROR(status)) return;

    /* Die letzten beiden Plaetze bleiben fuer "Erweiterter Start..." und "Wiederherstellung...". */
    for (UINTN i = 0; i < anzahl && eintraege_anzahl < BOOTMGR_MAX_EINTRAEGE - 2; i++) {
        /* Die eigene ESP wird NICHT mehr uebersprungen: Windows legt seinen Boot Manager bei der Installation
         * gern in eine schon vorhandene ESP (also in unsere), statt eine eigene anzulegen. Dann liegt
         * \EFI\Microsoft\Boot\bootmgfw.efi auf demselben Dateisystem wie wir. "Normal starten" (Win95OS) ist ohnehin
         * schon gelistet; hier zaehlen auf der eigenen ESP nur die bekannten FREMDEN Pfade, nie der
         * generische Fallback (\EFI\BOOT\BOOTX64.EFI waere dort wir selbst). */
        int eigene_esp = (handles[i] == eigenes_handle);

        int gefunden = 0;
        /* Alle bekannten Loader eines Dateisystems: Windows und Linux teilen sich oft eine EFI-Partition. */
        for (UINTN j = 0; j < BEKANNTE_PFADE_ANZAHL && eintraege_anzahl < BOOTMGR_MAX_EINTRAEGE - 2; j++) {
            if (datei_existiert(handles[i], bekannte_pfade[j].pfad)) {
                EFI_DEVICE_PATH* pfad = FileDevicePath(handles[i], bekannte_pfade[j].pfad);
                if (pfad != NULL) {
                    struct bootmgr_eintrag* e = &eintraege[eintraege_anzahl++];
                    StrCpy(e->beschriftung, bekannte_pfade[j].name);
                    e->typ = EINTRAG_FREMD;
                    e->pfad = pfad;
                    e->modus_ziffer = '0';
                    gefunden = 1;
                }
            }
        }
        if (!gefunden && !eigene_esp && eintraege_anzahl < BOOTMGR_MAX_EINTRAEGE - 2) {
            if (datei_existiert(handles[i], L"\\EFI\\BOOT\\BOOTX64.EFI")) {
                EFI_DEVICE_PATH* pfad = FileDevicePath(handles[i], L"\\EFI\\BOOT\\BOOTX64.EFI");
                if (pfad != NULL) {
                    struct bootmgr_eintrag* e = &eintraege[eintraege_anzahl++];
                    StrCpy(e->beschriftung, L"Unbekanntes System");
                    e->typ = EINTRAG_FREMD;
                    e->pfad = pfad;
                    e->modus_ziffer = '0';
                }
            }
        }
    }

    if (handles != NULL) uefi_call_wrapper(BS->FreePool, 1, handles);
}

/* ═══════════════════════════════════════════
 * Eintragsverwaltung (Taste V): umbenennen, Reihenfolge, Standard,
 * Timeout, ausblenden. Alles nur auf Tastendruck; jede Aenderung wird
 * sofort in \EFI\WIN95OS\BOOTEINTR.CFG gespeichert.
 *
 * Dateiformat (rohe Bytes): 'W','E',1, Anzahl, dann je Eintrag:
 *   Hash (4 Bytes LE, FNV-1a der URSPRUENGLICHEN Beschriftung),
 *   Flags (Bit 0 = ausgeblendet), Namenslaenge (0 = nicht umbenannt),
 *   Name als UTF-16LE.
 * Die Reihenfolge der Datensaetze ist die Menue-Reihenfolge. Datensaetze
 * fuer gerade nicht vorhandene Eintraege (z.B. ein ausgesteckter USB-Stick)
 * bleiben erhalten. Eine kaputte Datei wird ignoriert (Standardmenue).
 * ═══════════════════════════════════════════ */
#define PFAD_EINTRAEGE_CFG L"\\EFI\\WIN95OS\\BOOTEINTR.CFG"
#define NAME_MAX_ZEICHEN   40
#define REC_MAX            32

struct eintrag_rec { UINT32 hash; UINT8 flags; UINT8 nlen; CHAR16 name[NAME_MAX_ZEICHEN + 1]; };
static struct eintrag_rec recs[REC_MAX];
static UINTN recs_anzahl = 0;
static UINT8 rec_benutzt[REC_MAX];

static void eintraege_basis_setzen(void) {
    for (UINTN i = 0; i < eintraege_anzahl; i++) {
        struct bootmgr_eintrag* e = &eintraege[i];
        e->orig_hash = beschriftung_hash(e->beschriftung);
        e->orig_pos = (UINT8)i;
        e->versteckt = 0;
        e->umbenannt = 0;
        StrCpy(e->original, e->beschriftung);
    }
}

static void recs_laden(void) {
    void* d; UINTN n;
    recs_anzahl = 0;
    if (!datei_lesen_ganz(PFAD_EINTRAEGE_CFG, &d, &n)) return;
    UINT8* b = (UINT8*)d;
    if (n >= 4 && b[0] == 'W' && b[1] == 'E' && b[2] == 1) {
        UINTN cnt = b[3], p = 4;
        for (UINTN i = 0; i < cnt && recs_anzahl < REC_MAX; i++) {
            if (p + 6 > n) break;
            struct eintrag_rec* r = &recs[recs_anzahl];
            r->hash = (UINT32)b[p] | ((UINT32)b[p + 1] << 8) | ((UINT32)b[p + 2] << 16) | ((UINT32)b[p + 3] << 24);
            r->flags = b[p + 4];
            r->nlen = b[p + 5];
            p += 6;
            if (r->nlen > NAME_MAX_ZEICHEN || p + 2 * (UINTN)r->nlen > n) break;
            for (UINTN j = 0; j < r->nlen; j++)
                r->name[j] = (CHAR16)(b[p + 2 * j] | (b[p + 2 * j + 1] << 8));
            r->name[r->nlen] = 0;
            p += 2 * (UINTN)r->nlen;
            recs_anzahl++;
        }
    }
    FreePool(d);
}

/* Gespeicherte Anpassungen auf die gesammelten Eintraege anwenden. */
static void eintraege_cfg_anwenden(void) {
    static struct bootmgr_eintrag neu[BOOTMGR_MAX_EINTRAEGE];
    UINT8 genommen[BOOTMGR_MAX_EINTRAEGE];
    UINTN nn = 0;
    for (UINTN i = 0; i < BOOTMGR_MAX_EINTRAEGE; i++) genommen[i] = 0;
    for (UINTN i = 0; i < REC_MAX; i++) rec_benutzt[i] = 0;

    recs_laden();
    for (UINTN k = 0; k < recs_anzahl; k++) {
        for (UINTN i = 0; i < eintraege_anzahl; i++) {
            if (genommen[i] || eintraege[i].orig_hash != recs[k].hash) continue;
            genommen[i] = 1;
            rec_benutzt[k] = 1;
            CopyMem(&neu[nn], &eintraege[i], sizeof(struct bootmgr_eintrag));
            neu[nn].versteckt = (recs[k].flags & 1) ? 1 : 0;
            if (recs[k].nlen > 0) {
                StrCpy(neu[nn].beschriftung, recs[k].name);
                neu[nn].umbenannt = 1;
            }
            nn++;
            break;
        }
    }
    for (UINTN i = 0; i < eintraege_anzahl; i++) {
        if (genommen[i]) continue;
        CopyMem(&neu[nn++], &eintraege[i], sizeof(struct bootmgr_eintrag));
    }
    CopyMem(eintraege, neu, nn * sizeof(struct bootmgr_eintrag));

    /* Sicherheitsnetz: nie ein Menue ohne sichtbaren Eintrag. */
    int sichtbar = 0;
    for (UINTN i = 0; i < eintraege_anzahl; i++) if (!eintraege[i].versteckt) sichtbar = 1;
    if (!sichtbar) for (UINTN i = 0; i < eintraege_anzahl; i++) eintraege[i].versteckt = 0;
}

static void eintraege_cfg_speichern(void) {
    static struct eintrag_rec neu[REC_MAX];
    static UINT8 buf[4 + REC_MAX * (6 + 2 * NAME_MAX_ZEICHEN)];
    UINTN nn = 0;
    for (UINTN i = 0; i < eintraege_anzahl && nn < REC_MAX; i++) {
        struct eintrag_rec* r = &neu[nn++];
        r->hash = eintraege[i].orig_hash;
        r->flags = eintraege[i].versteckt ? 1 : 0;
        r->nlen = 0;
        r->name[0] = 0;
        if (eintraege[i].umbenannt) {
            UINTN l = StrLen(eintraege[i].beschriftung);
            if (l > NAME_MAX_ZEICHEN) l = NAME_MAX_ZEICHEN;
            for (UINTN j = 0; j < l; j++) r->name[j] = eintraege[i].beschriftung[j];
            r->name[l] = 0;
            r->nlen = (UINT8)l;
        }
    }
    UINTN gegenwart = nn;
    for (UINTN k = 0; k < recs_anzahl && nn < REC_MAX; k++)
        if (!rec_benutzt[k]) CopyMem(&neu[nn++], &recs[k], sizeof(struct eintrag_rec));
    CopyMem(recs, neu, nn * sizeof(struct eintrag_rec));
    recs_anzahl = nn;
    for (UINTN k = 0; k < REC_MAX; k++) rec_benutzt[k] = (k < gegenwart) ? 1 : 0;

    UINTN p = 0;
    buf[p++] = 'W'; buf[p++] = 'E'; buf[p++] = 1; buf[p++] = (UINT8)nn;
    for (UINTN k = 0; k < nn; k++) {
        buf[p++] = (UINT8)(recs[k].hash & 0xFF);
        buf[p++] = (UINT8)((recs[k].hash >> 8) & 0xFF);
        buf[p++] = (UINT8)((recs[k].hash >> 16) & 0xFF);
        buf[p++] = (UINT8)((recs[k].hash >> 24) & 0xFF);
        buf[p++] = recs[k].flags;
        buf[p++] = recs[k].nlen;
        for (UINTN j = 0; j < recs[k].nlen; j++) {
            buf[p++] = (UINT8)(recs[k].name[j] & 0xFF);
            buf[p++] = (UINT8)(recs[k].name[j] >> 8);
        }
    }
    if (datei_schreiben_ganz(PFAD_EINTRAEGE_CFG, buf, p))
        SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"Gespeichert (BOOTEINTR.CFG)."));
    else
        SPrint(bootmgr_status, sizeof(bootmgr_status),
               T(L"NICHT gespeichert: BOOTEINTR.CFG nicht schreibbar (gilt nur bis zum Neustart)."));
}

static int ist_untermenue(UINTN i) {
    return eintraege[i].typ == EINTRAG_ERWEITERT || eintraege[i].typ == EINTRAG_RETTUNG || eintraege[i].typ == EINTRAG_REPARATUR;
}

static UINTN normal_index(void) {
    for (UINTN i = 0; i < eintraege_anzahl; i++)
        if (eintraege[i].typ == EINTRAG_WIN95OS_NORMAL) return i;
    for (UINTN i = 0; i < eintraege_anzahl; i++)
        if (!eintraege[i].versteckt && !ist_untermenue(i)) return i;
    return 0;
}

/* naechster/vorheriger SICHTBARER Eintrag (zyklisch). */
static UINTN sichtbar_weiter(UINTN i, int richtung) {
    for (UINTN s = 0; s < eintraege_anzahl; s++) {
        i = (richtung > 0) ? (i + 1) % eintraege_anzahl : (i == 0 ? eintraege_anzahl - 1 : i - 1);
        if (!eintraege[i].versteckt) return i;
    }
    return i;
}

static CHAR8 timeout_weiter(CHAR8 t) {
    if (t < 10) return 10;
    if (t < 20) return 20;
    if (t < 30) return 30;
    if (t < 60) return 60;
    if (t < 255) return 255;   /* 255 = kein automatischer Start */
    return 5;
}

static void eintraege_tauschen(UINTN a, UINTN b) {
    static struct bootmgr_eintrag tmp;
    CopyMem(&tmp, &eintraege[a], sizeof(tmp));
    CopyMem(&eintraege[a], &eintraege[b], sizeof(tmp));
    CopyMem(&eintraege[b], &tmp, sizeof(tmp));
    if (bootmgr_standard_index == a) bootmgr_standard_index = (CHAR8)b;
    else if (bootmgr_standard_index == b) bootmgr_standard_index = (CHAR8)a;
}

static void eintraege_zuruecksetzen(void) {
    for (UINTN i = 0; i < eintraege_anzahl; i++) {
        StrCpy(eintraege[i].beschriftung, eintraege[i].original);
        eintraege[i].umbenannt = 0;
        eintraege[i].versteckt = 0;
    }
    for (UINTN i = 1; i < eintraege_anzahl; i++) {   /* Einfuegesortierung nach Ursprungsposition */
        for (UINTN j = i; j > 0 && eintraege[j - 1].orig_pos > eintraege[j].orig_pos; j--)
            eintraege_tauschen(j - 1, j);
    }
    datei_loeschen(PFAD_EINTRAEGE_CFG);
    recs_anzahl = 0;
    for (UINTN k = 0; k < REC_MAX; k++) rec_benutzt[k] = 0;
    bootmgr_standard_aufloesen();
    SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"Alle Anpassungen zurueckgesetzt."));
}

static void eintraege_verwalten(void) {
    UINTN sel = 0;
    for (;;) {
        bm_cls();
        Print(T(L"=== Eintraege verwalten ===\n\n"));
        for (UINTN i = 0; i < eintraege_anzahl; i++) {
            Print(i == sel ? L"  > %s%s%s\n" : L"    %s%s%s\n", bm_t(eintraege[i].beschriftung),
                  i == bootmgr_standard_index ? T(L" (Standard)") : L"",
                  eintraege[i].versteckt ? T(L" [ausgeblendet]") : L"");
        }
        Print(T(L"\nPfeiltasten: waehlen    N oder F2: umbenennen    O / U: nach oben / unten\n"
              L"V: ausblenden / einblenden    S: als Standard    T: Timeout (aktuell "));
        if (bootmgr_timeout_sekunden == 255) Print(T(L"aus)\n")); else Print(L"%d s)\n", (int)bootmgr_timeout_sekunden);
        Print(T(L"R: alle Anpassungen zuruecksetzen    Esc: zurueck\n"));
        if (bootmgr_status[0]) Print(L"\n%s\n", bootmgr_status);

        EFI_INPUT_KEY k;
        warte_eingabe(&k, NULL, 1);
        bootmgr_status[0] = 0;
        CHAR16 c = k.UnicodeChar;
        if (k.ScanCode == SCAN_ESC) return;
        else if (k.ScanCode == SCAN_UP) sel = (sel == 0) ? eintraege_anzahl - 1 : sel - 1;
        else if (k.ScanCode == SCAN_DOWN) sel = (sel + 1) % eintraege_anzahl;
        else if (c == L'N' || c == L'n' || k.ScanCode == 0x0C /* F2 */) {
            CHAR16 name[NAME_MAX_ZEICHEN + 1];
            Print(T(L"\nNeuer Name (leer lassen = urspruenglicher Name):\n> "));
            shell_zeile_lesen(name, NAME_MAX_ZEICHEN + 1);
            if (name[0] == 0) {
                StrCpy(eintraege[sel].beschriftung, eintraege[sel].original);
                eintraege[sel].umbenannt = 0;
            } else {
                StrCpy(eintraege[sel].beschriftung, name);
                eintraege[sel].umbenannt = 1;
            }
            eintraege_cfg_speichern();
        } else if ((c == L'O' || c == L'o') && sel > 0) {
            eintraege_tauschen(sel, sel - 1); sel--;
            eintraege_cfg_speichern();
        } else if ((c == L'U' || c == L'u') && sel + 1 < eintraege_anzahl) {
            eintraege_tauschen(sel, sel + 1); sel++;
            eintraege_cfg_speichern();
        } else if (c == L'V' || c == L'v') {
            if (eintraege[sel].versteckt) {
                eintraege[sel].versteckt = 0;
                eintraege_cfg_speichern();
            } else {
                UINTN sichtbar = 0;
                for (UINTN i = 0; i < eintraege_anzahl; i++) if (!eintraege[i].versteckt) sichtbar++;
                if (sel == bootmgr_standard_index)
                    SPrint(bootmgr_status, sizeof(bootmgr_status),
                           T(L"Der Standard-Eintrag bleibt sichtbar (erst einen anderen Standard waehlen)."));
                else if (sichtbar <= 1)
                    SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"Mindestens ein Eintrag muss sichtbar bleiben."));
                else { eintraege[sel].versteckt = 1; eintraege_cfg_speichern(); }
            }
        } else if (c == L'S' || c == L's') {
            if (ist_untermenue(sel))
                SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"Untermenues taugen nicht als Auto-Start."));
            else if (eintraege[sel].versteckt)
                SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"Ein ausgeblendeter Eintrag kann nicht Standard sein."));
            else bootmgr_cfg_schreiben(bootmgr_timeout_sekunden, (CHAR8)sel);
        } else if (c == L'T' || c == L't') {
            bootmgr_cfg_schreiben(timeout_weiter(bootmgr_timeout_sekunden), bootmgr_standard_index);
        } else if (c == L'R' || c == L'r') {
            if (bestaetigen(T(L"Namen, Reihenfolge und Ausblenden auf den Ursprungszustand zuruecksetzen?")))
                eintraege_zuruecksetzen();
        }
    }
}

/* ═══════════════════════════════════════════
 * Speichertest (Taste M)
 *
 * Prueft den FREIEN Arbeitsspeicher, den die Firmware dem Bootmanager
 * gibt (per AllocatePages, also nichts, was Firmware oder Bootmanager
 * selbst brauchen). Aendert nichts am System; Esc bricht ab. Ehrlich:
 * kein Ersatz fuer ein ausfuehrliches Pruefprogramm, das den ganzen
 * Speicher ausserhalb eines Betriebssystems pruefen kann.
 * ═══════════════════════════════════════════ */
#define PFAD_SPEICHERTEST L"\\EFI\\WIN95OS\\SPEICHERTEST.TXT"
#define ST_CHUNK_SEITEN   16384          /* 64 MB je Block */
#define ST_MAX_BLOECKE    512            /* bis 32 GB */

static UINT64 st_basis[ST_MAX_BLOECKE];
static UINTN  st_seiten[ST_MAX_BLOECKE];
static UINTN  st_bloecke = 0;
static UINT64 st_fehler = 0;
static struct { UINT64 adr, soll, ist; } st_erste[10];
static int st_abbruch = 0;

static void st_fehler_melden(volatile UINT64* a, UINT64 soll, UINT64 ist) {
    if (st_fehler < 10) { st_erste[st_fehler].adr = (UINT64)(UINTN)a; st_erste[st_fehler].soll = soll; st_erste[st_fehler].ist = ist; }
    st_fehler++;
}

static void st_taste_pruefen(void) {
    if (!EFI_ERROR(uefi_call_wrapper(BS->CheckEvent, 1, ST->ConIn->WaitForKey))) {
        EFI_INPUT_KEY k;
        uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, &k);
        if (k.ScanCode == SCAN_ESC) st_abbruch = 1;
    }
}

/* Testart: 0 fest, 1 Adresse, 2 Zufall (xorshift), 3 wandernde Bits */
static void st_block(UINT64 base, UINTN seiten, int art, UINT64 muster) {
    volatile UINT64* p = (volatile UINT64*)(UINTN)base;
    UINTN n = seiten * 4096 / 8;
    UINT64 x = muster ? muster : 0x9E3779B97F4A7C15ULL;
    for (UINTN i = 0; i < n; i++) {
        UINT64 v;
        if (art == 0) v = muster;
        else if (art == 1) v = (UINT64)(UINTN)&p[i] ^ muster;
        else if (art == 2) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; v = x; }
        else v = ((UINT64)1 << (i & 63)) ^ muster;
        p[i] = v;
    }
    x = muster ? muster : 0x9E3779B97F4A7C15ULL;
    for (UINTN i = 0; i < n; i++) {
        UINT64 v;
        if (art == 0) v = muster;
        else if (art == 1) v = (UINT64)(UINTN)&p[i] ^ muster;
        else if (art == 2) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; v = x; }
        else v = ((UINT64)1 << (i & 63)) ^ muster;
        UINT64 g = p[i];
        if (g != v) st_fehler_melden(&p[i], v, g);
    }
}

static void st_ergebnis_schreiben(int gruendlich, UINT64 mb, int abgebrochen) {
    static CHAR8 t[1500];
    UINTN l = 0;
    EFI_TIME zeit;
    int zeit_ok = !EFI_ERROR(uefi_call_wrapper(RT->GetTime, 2, &zeit, NULL));
    CHAR16 z[200];
    #define ZEILE(...) do { SPrint(z, sizeof(z), __VA_ARGS__); \
        for (UINTN q = 0; z[q] && l + 2 < sizeof(t); q++) t[l++] = (z[q] >= 32 && z[q] < 127) ? (CHAR8)z[q] : '?'; \
        t[l++] = '\n'; } while (0)
    if (abgebrochen) ZEILE(T(L"Ergebnis: ABGEBROCHEN (%ld Fehler bis dahin)"), st_fehler);
    else if (st_fehler == 0) ZEILE(T(L"Ergebnis: OK - keine Fehler"));
    else ZEILE(T(L"Ergebnis: FEHLER - %ld fehlerhafte Speicherwoerter"), st_fehler);
    if (zeit_ok) ZEILE(T(L"Zeitpunkt: %02d.%02d.%04d %02d:%02d"), zeit.Day, zeit.Month, zeit.Year, zeit.Hour, zeit.Minute);
    ZEILE(T(L"Art: %s, geprueft: %ld MB freier Speicher"), gruendlich ? T(L"gruendlich") : T(L"schnell"), mb);
    for (UINTN i = 0; i < st_fehler && i < 10; i++)
        ZEILE(T(L"  Fehler bei 0x%lx: erwartet 0x%lx, gelesen 0x%lx"), st_erste[i].adr, st_erste[i].soll, st_erste[i].ist);
    ZEILE(T(L"Hinweis: nur der freie Speicher, den die Firmware dem Bootmanager gibt."));
    #undef ZEILE
    datei_schreiben_ganz(PFAD_SPEICHERTEST, t, l);
}

static void speichertest(void) {
    bm_cls();
    Print(T(L"=== Speichertest ===\n\n"
          L"Prueft den freien Arbeitsspeicher (was die Firmware dem Bootmanager gibt;\n"
          L"nicht den, den Firmware und Bootmanager selbst belegen). Es wird nichts\n"
          L"veraendert. Esc bricht jederzeit ab. Ergebnis: C:\\EFI\\WIN95OS\\SPEICHERTEST.TXT\n\n"
          L"  1 = Schnell     (3 Muster)\n"
          L"  2 = Gruendlich  (9 Muster, dauert deutlich laenger)\n"
          L"  Esc = zurueck\n"));
    int gruendlich;
    for (;;) {
        EFI_INPUT_KEY k;
        warte_eingabe(&k, NULL, 0);
        if (k.ScanCode == SCAN_ESC) return;
        if (k.UnicodeChar == L'1') { gruendlich = 0; break; }
        if (k.UnicodeChar == L'2') { gruendlich = 1; break; }
    }

    /* Freien Speicher blockweise reservieren. */
    st_bloecke = 0; st_fehler = 0; st_abbruch = 0;
    UINT64 mb = 0;
    for (; st_bloecke < ST_MAX_BLOECKE; ) {
        EFI_PHYSICAL_ADDRESS a = 0;
        UINTN seiten = ST_CHUNK_SEITEN;
        EFI_STATUS s = uefi_call_wrapper(BS->AllocatePages, 4, AllocateAnyPages, EfiLoaderData, seiten, &a);
        if (EFI_ERROR(s)) {
            seiten = 1024;   /* 4 MB als letzter Rest */
            s = uefi_call_wrapper(BS->AllocatePages, 4, AllocateAnyPages, EfiLoaderData, seiten, &a);
            if (EFI_ERROR(s)) break;
        }
        st_basis[st_bloecke] = a;
        st_seiten[st_bloecke] = seiten;
        st_bloecke++;
        mb += seiten * 4096 / (1024 * 1024);
    }
    if (st_bloecke == 0) {
        Print(T(L"\nKein freier Speicher reservierbar.\n\nBeliebige Taste...\n"));
        warte_taste();
        return;
    }

    static const struct { int art; UINT64 muster; const CHAR16* name; } tests[9] = {
        { 0, 0xAAAAAAAAAAAAAAAAULL, L"Muster AA" },
        { 0, 0x5555555555555555ULL, L"Muster 55" },
        { 1, 0, L"Adresse" },
        { 0, 0x0000000000000000ULL, L"Nullen" },
        { 0, 0xFFFFFFFFFFFFFFFFULL, L"Einsen" },
        { 2, 0x1234567887654321ULL, L"Zufall" },
        { 3, 0, L"Wandernde Bits" },
        { 3, 0xFFFFFFFFFFFFFFFFULL, L"Wandernde Bits (invertiert)" },
        { 0, 0x00FF00FF00FF00FFULL, L"Muster 00FF" },
    };
    UINTN testzahl = gruendlich ? 9 : 3;

    bm_cls();
    Print(T(L"=== Speichertest (%s) ===\n\n%ld MB freier Speicher in %d Bloecken. Esc = abbrechen.\n\n"),
          gruendlich ? T(L"gruendlich") : T(L"schnell"), mb, (int)st_bloecke);
    UINTN gesamt = testzahl * st_bloecke, fertig = 0;
    for (UINTN t = 0; t < testzahl && !st_abbruch; t++) {
        for (UINTN b = 0; b < st_bloecke && !st_abbruch; b++) {
            Print(T(L"\r  Test %d/%d (%s): Block %d/%d - %d %%  Fehler: %ld          "),
                  (int)t + 1, (int)testzahl, bm_t(tests[t].name), (int)b + 1, (int)st_bloecke,
                  (int)(fertig * 100 / gesamt), st_fehler);
            st_block(st_basis[b], st_seiten[b], tests[t].art, tests[t].muster);
            fertig++;
            st_taste_pruefen();
        }
    }
    for (UINTN b = 0; b < st_bloecke; b++)
        uefi_call_wrapper(BS->FreePages, 2, st_basis[b], st_seiten[b]);

    Print(T(L"\r  Fertig: %d %%                                                            \n\n"),
          st_abbruch ? (int)(fertig * 100 / gesamt) : 100);
    if (st_abbruch) Print(T(L"ABGEBROCHEN. Bis dahin %ld Fehler.\n"), st_fehler);
    else if (st_fehler == 0) Print(T(L"Ergebnis: OK - keine Fehler in %ld MB.\n"), mb);
    else {
        UINTN alt = ST->ConOut->Mode->Attribute;
        uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, EFI_TEXT_ATTR(EFI_LIGHTRED, EFI_BLACK));
        Print(T(L"FEHLER: %ld fehlerhafte Speicherwoerter gefunden!\n"), st_fehler);
        uefi_call_wrapper(ST->ConOut->SetAttribute, 2, ST->ConOut, alt);
        for (UINTN i = 0; i < st_fehler && i < 10; i++)
            Print(T(L"  bei 0x%lx: erwartet 0x%lx, gelesen 0x%lx\n"), st_erste[i].adr, st_erste[i].soll, st_erste[i].ist);
        Print(T(L"Das deutet auf defekten Arbeitsspeicher hin (oder einen Steckplatz/ein Modul).\n"));
    }
    st_ergebnis_schreiben(gruendlich, mb, st_abbruch);
    Print(T(L"\nBeliebige Taste...\n"));
    warte_taste();
}

/* ═══════════════════════════════════════════
 * Systeminfo (Taste I)
 * ═══════════════════════════════════════════ */
#define BOOTMGR_VERSION T(L"Bootmanager Stand 06.10.2026 (Pruefsumme)")

static CHAR8 info_puf[7168];
static UINTN info_len = 0;

static void ip(const CHAR16* fmt, ...) {
    CHAR16 z[200];
    va_list a;
    va_start(a, fmt);
    VSPrint(z, sizeof(z), fmt, a);
    va_end(a);
    for (UINTN i = 0; z[i] && info_len + 2 < sizeof(info_puf); i++)
        info_puf[info_len++] = (z[i] >= 32 && z[i] < 127) ? (CHAR8)z[i] : '?';
    if (info_len + 1 < sizeof(info_puf)) info_puf[info_len++] = '\n';
}

static int guid_gleich(const EFI_GUID* a, const EFI_GUID* b) {
    return CompareMem((VOID*)a, (VOID*)b, sizeof(EFI_GUID)) == 0;
}

static const UINT8* tabelle_suchen(const EFI_GUID* g) {
    for (UINTN i = 0; i < ST->NumberOfTableEntries; i++)
        if (guid_gleich(&ST->ConfigurationTable[i].VendorGuid, g))
            return (const UINT8*)ST->ConfigurationTable[i].VendorTable;
    return NULL;
}

/* SMBIOS-Text Nr. idx (1-basiert) der Struktur s. */
static void smb_text(const UINT8* s, UINT8 idx, CHAR16* aus, UINTN max) {
    aus[0] = 0;
    if (!idx) return;
    const UINT8* p = s + s[1];
    for (; idx > 1; idx--) { while (*p) p++; p++; }
    UINTN l = 0;
    while (*p && l + 1 < max) { aus[l++] = (*p >= 32 && *p < 127) ? (CHAR16)*p : L'?'; p++; }
    aus[l] = 0;
    while (l > 0 && aus[l - 1] == L' ') aus[--l] = 0;   /* Leerzeichen am Ende */
}

static void smbios_info(void) {
    static const EFI_GUID g3 = { 0xf2fd1544, 0x9794, 0x4a2c, { 0x99, 0x2e, 0xe5, 0xbb, 0xcf, 0x20, 0xe3, 0x94 } };
    static const EFI_GUID g2 = { 0xeb9d2d31, 0x2d88, 0x11d3, { 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d } };
    const UINT8* tab = NULL;
    UINTN maxlen = 0x10000;
    const UINT8* ep = tabelle_suchen(&g3);
    if (ep && ep[0] == '_' && ep[1] == 'S' && ep[2] == 'M' && ep[3] == '3') {
        UINT64 a = 0;
        for (int i = 7; i >= 0; i--) a = (a << 8) | ep[0x10 + i];
        tab = (const UINT8*)(UINTN)a;
        maxlen = (UINTN)(ep[0x0C] | (ep[0x0D] << 8) | (ep[0x0E] << 16) | ((UINTN)ep[0x0F] << 24));
    } else if ((ep = tabelle_suchen(&g2)) && ep[0] == '_' && ep[1] == 'S' && ep[2] == 'M' && ep[3] == '_') {
        UINT32 a = ep[0x18] | (ep[0x19] << 8) | (ep[0x1A] << 16) | ((UINT32)ep[0x1B] << 24);
        tab = (const UINT8*)(UINTN)a;
        maxlen = ep[0x16] | (ep[0x17] << 8);
    }
    if (!tab || maxlen == 0 || maxlen > 0x40000) {
        ip(T(L"SMBIOS: nicht vorhanden"));
        return;
    }
    CHAR16 a[80], b[80], c[80];
    int cpu_gezeigt = 0, ram_slots = 0;
    const UINT8* p = tab;
    const UINT8* ende = tab + maxlen;
    while (p + 4 <= ende && p[0] != 127) {
        UINT8 typ = p[0], len = p[1];
        if (len < 4 || p + len > ende) break;
        if (typ == 0 && len >= 9) {
            smb_text(p, p[4], a, 80); smb_text(p, p[5], b, 80); smb_text(p, p[8], c, 80);
            ip(L"BIOS: %s, Version %s, %s", a, b, c);
        } else if (typ == 1 && len >= 8) {
            smb_text(p, p[4], a, 80); smb_text(p, p[5], b, 80);
            ip(L"System: %s %s", a, b);
        } else if (typ == 2 && len >= 8) {
            smb_text(p, p[4], a, 80); smb_text(p, p[5], b, 80);
            ip(L"Mainboard: %s %s", a, b);
        } else if (typ == 4 && len >= 0x11 && !cpu_gezeigt) {
            smb_text(p, p[0x10], a, 80);
            ip(T(L"Prozessor (SMBIOS): %s"), a);
            cpu_gezeigt = 1;
        } else if (typ == 17 && len >= 0x15 && ram_slots < 8) {
            UINT32 groesse = p[0x0C] | (p[0x0D] << 8);
            if (groesse == 0xFFFF) groesse = 0;
            else if (groesse == 0x7FFF && len >= 0x20) groesse = p[0x1C] | (p[0x1D] << 8) | (p[0x1E] << 16) | ((UINT32)p[0x1F] << 24);
            else if (groesse & 0x8000) groesse = (groesse & 0x7FFF) / 1024;   /* war in KB */
            if (groesse != 0 && groesse != 0xFFFF) {
                const CHAR16* art = L"";
                switch (p[0x12]) { case 0x18: art = L"DDR3"; break; case 0x1A: art = L"DDR4"; break;
                                   case 0x1B: art = L"LPDDR"; break; case 0x1E: art = L"LPDDR4"; break;
                                   case 0x22: art = L"DDR5"; break; case 0x23: art = L"LPDDR5"; break;
                                   case 0x14: art = L"DDR"; break; case 0x13: art = L"DDR2"; break; }
                UINT32 speed = p[0x15] | (p[0x16] << 8);
                smb_text(p, len >= 0x18 ? p[0x17] : 0, a, 80);
                if (speed > 0 && speed != 0xFFFF) ip(T(L"RAM-Modul: %d MB %s %d MT/s %s"), (int)groesse, art, (int)speed, a);
                else ip(T(L"RAM-Modul: %d MB %s %s"), (int)groesse, art, a);
                ram_slots++;
            }
        }
        p += len;
        while (p + 1 < ende && !(p[0] == 0 && p[1] == 0)) p++;
        p += 2;
    }
}

static void cpu_marke(CHAR16* aus, UINTN max) {
    UINT32 r[12], m, d0, d1, d2;
    aus[0] = 0;
    __asm__ volatile("cpuid" : "=a"(m), "=b"(d0), "=c"(d1), "=d"(d2) : "a"(0x80000000u));
    if (m < 0x80000004u) return;
    for (UINT32 i = 0; i < 3; i++)
        __asm__ volatile("cpuid" : "=a"(r[i * 4]), "=b"(r[i * 4 + 1]), "=c"(r[i * 4 + 2]), "=d"(r[i * 4 + 3])
                         : "a"(0x80000002u + i));
    UINTN l = 0;
    int vorn = 1;
    for (UINTN i = 0; i < 48 && l + 1 < max; i++) {
        CHAR8 c = (CHAR8)((r[i / 4] >> ((i % 4) * 8)) & 0xFF);
        if (c == 0) break;
        if (vorn && c == ' ') continue;
        vorn = 0;
        aus[l++] = (c >= 32 && c < 127) ? (CHAR16)c : L'?';
    }
    aus[l] = 0;
}

static UINTN handles_zaehlen(const EFI_GUID* g) {
    UINTN n = 0; EFI_HANDLE* h = NULL;
    if (EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol, (EFI_GUID*)g, NULL, &n, &h))) return 0;
    if (h) uefi_call_wrapper(BS->FreePool, 1, h);
    return n;
}

static void zahl_gb(UINT64 bytes, CHAR16* aus, UINTN max) {
    UINT64 mb = bytes / (1024 * 1024);
    if (mb >= 1024) SPrint(aus, max * 2, L"%d.%d GB", (int)(mb / 1024), (int)((mb % 1024) * 10 / 1024));
    else SPrint(aus, max * 2, L"%d MB", (int)mb);
}

static void systeminfo(void) {
    info_len = 0;
    CHAR16 a[100];

    ip(T(L"=== Systeminfo ==="));
    ip(L"%s", BOOTMGR_VERSION);
    ip(L"");
    ip(T(L"-- Firmware --"));
    ip(T(L"Hersteller: %s, Revision 0x%x"), ST->FirmwareVendor ? ST->FirmwareVendor : L"?", (unsigned)ST->FirmwareRevision);
    ip(T(L"UEFI-Version: %d.%d"), (int)(ST->Hdr.Revision >> 16), (int)(ST->Hdr.Revision & 0xFFFF));
    {
        static const EFI_GUID acpi2 = { 0x8868e871, 0xe4f1, 0x11d3, { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 } };
        ip(L"ACPI 2.0 (RSDP): %s", tabelle_suchen(&acpi2) ? T(L"vorhanden") : T(L"nicht gefunden"));
        static const EFI_GUID gv = { 0x8BE4DF61, 0x93CA, 0x11d2, { 0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C } };
        UINT8 sb = 0, sm = 0; UINTN l = 1; UINT32 at;
        EFI_STATUS s1 = uefi_call_wrapper(RT->GetVariable, 5, L"SecureBoot", (EFI_GUID*)&gv, &at, &l, &sb);
        l = 1;
        EFI_STATUS s2 = uefi_call_wrapper(RT->GetVariable, 5, L"SetupMode", (EFI_GUID*)&gv, &at, &l, &sm);
        if (EFI_ERROR(s1)) ip(T(L"Secure Boot: nicht verfuegbar"));
        else ip(L"Secure Boot: %s%s", sb ? L"an" : T(L"aus"), (!EFI_ERROR(s2) && sm) ? T(L" (Setup-Modus, kein Schluessel hinterlegt)") : L"");
    }
    smbios_info();

    ip(L"");
    ip(T(L"-- Prozessor und Speicher --"));
    cpu_marke(a, 100);
    ip(T(L"Prozessor (CPUID): %s"), a[0] ? a : T(L"unbekannt"));
    {
        UINTN anz, key, dsz; UINT32 dver;
        EFI_MEMORY_DESCRIPTOR* map = LibMemoryMap(&anz, &key, &dsz, &dver);
        if (map) {
            UINT64 frei = 0, nutzbar = 0, reserviert = 0, hoch = 0;
            EFI_MEMORY_DESCRIPTOR* d = map;
            for (UINTN i = 0; i < anz; i++, d = (EFI_MEMORY_DESCRIPTOR*)((UINT8*)d + dsz)) {
                UINT64 bytes = d->NumberOfPages * 4096ULL;
                UINT64 ende = d->PhysicalStart + bytes;
                switch (d->Type) {
                case EfiConventionalMemory: frei += bytes; nutzbar += bytes; if (ende > hoch) hoch = ende; break;
                case EfiLoaderCode: case EfiLoaderData: case EfiBootServicesCode: case EfiBootServicesData:
                case EfiACPIReclaimMemory: nutzbar += bytes; if (ende > hoch) hoch = ende; break;
                case EfiRuntimeServicesCode: case EfiRuntimeServicesData: case EfiACPIMemoryNVS:
                    reserviert += bytes; if (ende > hoch) hoch = ende; break;
                default: break;   /* MMIO u.a. zaehlt nicht als Arbeitsspeicher */
                }
            }
            FreePool(map);
            zahl_gb(nutzbar, a, 100);  ip(T(L"Arbeitsspeicher (nutzbar laut Firmware): %s"), a);
            zahl_gb(frei, a, 100);     ip(T(L"  davon jetzt frei: %s"), a);
            zahl_gb(reserviert, a, 100); ip(T(L"  von der Firmware reserviert: %s"), a);
            zahl_gb(hoch, a, 100);     ip(T(L"  hoechste Adresse des Arbeitsspeichers: %s"), a);
        }
    }

    ip(L"");
    ip(T(L"-- Laufwerke --"));
    {
        EFI_GUID bg = EFI_BLOCK_IO_PROTOCOL_GUID;
        UINTN n = 0; EFI_HANDLE* h = NULL;
        int platten = 0, teile = 0;
        if (!EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol, &bg, NULL, &n, &h))) {
            for (UINTN i = 0; i < n; i++) {
                EFI_BLOCK_IO* bio;
                if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h[i], &bg, (void**)&bio)) || !bio->Media) continue;
                if (bio->Media->LogicalPartition) { teile++; continue; }
                platten++;
                if (!bio->Media->MediaPresent) { ip(T(L"Laufwerk %d: kein Medium"), platten); continue; }
                zahl_gb((UINT64)(bio->Media->LastBlock + 1) * bio->Media->BlockSize, a, 100);
                ip(T(L"Laufwerk %d: %s, %s%s"), platten, a,
                   bio->Media->RemovableMedia ? T(L"wechselbar") : T(L"fest"),
                   bio->Media->ReadOnly ? T(L", schreibgeschuetzt") : L"");
                EFI_DEVICE_PATH* dp = DevicePathFromHandle(h[i]);
                CHAR16* s = dp ? DevicePathToStr(dp) : NULL;
                if (s) {
                    CHAR16 kurz[90]; UINTN l = 0;
                    while (s[l] && l < 86) { kurz[l] = s[l]; l++; }
                    kurz[l] = 0;
                    ip(L"    %s", kurz);
                    FreePool(s);
                }
            }
            uefi_call_wrapper(BS->FreePool, 1, h);
        }
        ip(T(L"Partitionen insgesamt: %d"), teile);
    }

    ip(L"");
    ip(T(L"-- Anzeige --"));
    {
        EFI_GUID gg = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
        EFI_GRAPHICS_OUTPUT_PROTOCOL* gop;
        if (!EFI_ERROR(uefi_call_wrapper(BS->LocateProtocol, 3, &gg, NULL, (void**)&gop)) && gop && gop->Mode && gop->Mode->Info) {
            ip(T(L"Aktuell: %dx%d, %d Modi verfuegbar"), (int)gop->Mode->Info->HorizontalResolution,
               (int)gop->Mode->Info->VerticalResolution, (int)gop->Mode->MaxMode);
            CHAR16 zeile[100]; UINTN zl = 0; int gez = 0;
            zeile[0] = 0;
            for (UINT32 m = 0; m < gop->Mode->MaxMode && gez < 24; m++) {
                EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* mi; UINTN sz;
                if (EFI_ERROR(uefi_call_wrapper(gop->QueryMode, 4, gop, m, &sz, &mi)) || !mi) continue;
                CHAR16 t[24];
                SPrint(t, sizeof(t), L"%dx%d ", (int)mi->HorizontalResolution, (int)mi->VerticalResolution);
                uefi_call_wrapper(BS->FreePool, 1, mi);
                UINTN tl = StrLen(t);
                if (zl + tl >= 76) { ip(L"  %s", zeile); zl = 0; zeile[0] = 0; }
                StrCat(zeile, t); zl += tl; gez++;
            }
            if (zl) ip(L"  %s", zeile);
        } else ip(T(L"Grafikausgabe (GOP): nicht gefunden"));
    }

    ip(L"");
    ip(T(L"-- Eingabe und USB (was die Firmware anbietet) --"));
    {
        static const EFI_GUID sp = { 0x31878c87, 0x0b75, 0x11d5, { 0x9a, 0x4f, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d } };
        static const EFI_GUID ap = { 0x8D59D32B, 0xC655, 0x4AE9, { 0x9B, 0x15, 0xF2, 0x59, 0x04, 0x99, 0x2A, 0x43 } };
        static const EFI_GUID uh = { 0x3e745226, 0x9818, 0x45b6, { 0xa2, 0xac, 0xd7, 0xcd, 0x0e, 0x8b, 0xa2, 0xbc } };
        ip(T(L"Zeiger-Protokolle der Firmware: %d relativ, %d absolut (Sammel-Eintraege moeglich, ohne Garantie fuer ein echtes Geraet)"), (int)handles_zaehlen(&sp), (int)handles_zaehlen(&ap));
        ip(T(L"USB-Host-Controller mit Firmware-Treiber: %d"), (int)handles_zaehlen(&uh));
    }

    ip(L"");
    ip(T(L"-- Bootmanager und Win95OS --"));
    {
        int sicht = 0;
        for (UINTN i = 0; i < eintraege_anzahl; i++) if (!eintraege[i].versteckt) sicht++;
        if (bootmgr_timeout_sekunden == 255)
            ip(T(L"Eintraege: %d (davon sichtbar: %d), Timeout: aus"), (int)eintraege_anzahl, sicht);
        else
            ip(T(L"Eintraege: %d (davon sichtbar: %d), Timeout: %d s"), (int)eintraege_anzahl, sicht, (int)bootmgr_timeout_sekunden);
        CHAR8 w = wh_cfg_lesen();
        ip(T(L"Auto-Sicherung: %s, Auto-Wiederherstellung: %s, Fehlstart-Zaehler: %d"),
           (w & WH_AUTO_SICHERN) ? L"an" : T(L"aus"), (w & WH_AUTO_REPARATUR) ? L"an" : T(L"aus"), startzaehler_lesen());
        ip(T(L"Sicherung (letzte funktionierende Version): %s"), sicherung_des_systems_da() ? T(L"vorhanden") : T(L"keine"));
        {
            se_ein_t* sl = AllocatePool(sizeof(se_ein_t) * SE_MAXLISTE);
            UINTN sn = sl ? se_liste(sl, SE_MAXLISTE) : 0;
            if (sl) FreePool(sl);
            ip(T(L"Erweiterte Sicherungen: %d"), (int)sn);
        }
        void* d; UINTN n;
        if (datei_lesen_ganz(PFAD_SPEICHERTEST, &d, &n)) {
            CHAR16 z[100]; UINTN l = 0; CHAR8* t = (CHAR8*)d;
            while (l < n && t[l] != '\n' && t[l] != '\r' && l < 98) { z[l] = (t[l] >= 32 && t[l] < 127) ? (CHAR16)t[l] : L'?'; l++; }
            z[l] = 0;
            ip(T(L"Letzter Speichertest: %s"), z);
            FreePool(d);
        } else ip(T(L"Letzter Speichertest: noch keiner (Taste M im Menue)"));
    }

    text_seitenweise(info_puf, info_len);
    if (bestaetigen(T(L"Diese Info als C:\\SYSINFO.TXT speichern?"))) {
        if (datei_schreiben_ganz(L"\\SYSINFO.TXT", info_puf, info_len)) Print(T(L"\nGespeichert als C:\\SYSINFO.TXT. Beliebige Taste...\n"));
        else Print(T(L"\nNICHT gespeichert (Laufwerk nicht beschreibbar). Beliebige Taste...\n"));
        warte_taste();
    }
}

/* ═══════════════════════════════════════════
 * Menue
 * ═══════════════════════════════════════════ */

/* ═══ Infozeile der GUI: Version und letzte Sicherung bzw. Startdatei ═══ */
#define PFAD_VERSION_MERK L"\\EFI\\WIN95OS\\VERSION.CFG"
static CHAR16 info_eigen[120];
static int info_eigen_da = 0;
static void gm_info_neu(void) { info_eigen_da = 0; }

/* Die Version steht im Kernel (Marke W95VERSION:). Damit der grosse Kernel nicht bei jedem Start
 * gelesen wird, merkt sich VERSION.CFG sie zur Pruefsummendatei KERNEL.SUM: erste Zeilen = Inhalt
 * der KERNEL.SUM, letzte Zeile = Version. */
static void info_version(CHAR16* out) {
    void* sd = NULL; void* md = NULL; UINTN sn = 0, mn = 0;
    int hat_summe = datei_lesen_ganz(L"\\KERNEL.SUM", &sd, &sn) && sn > 0 && sn < 200;
    if (hat_summe && datei_lesen_ganz(PFAD_VERSION_MERK, &md, &mn) && mn > sn + 1 && mn < sn + 20 &&
        CompareMem(md, sd, sn) == 0 && ((CHAR8*)md)[sn] == '\n') {
        UINTN i = 0;
        for (; sn + 1 + i < mn && i < 18; i++) out[i] = (CHAR16)((CHAR8*)md)[sn + 1 + i];
        out[i] = 0;
    } else {
        kernel_version(L"\\kernel.bin", out);
        if (hat_summe && out[0] == L'v') {
            CHAR8 neu[232]; UINTN n = 0;
            CopyMem(neu, sd, sn); n = sn; neu[n++] = '\n';
            for (int i = 0; out[i] && n < sizeof(neu); i++) neu[n++] = (CHAR8)out[i];
            datei_schreiben_ganz(PFAD_VERSION_MERK, neu, n);
        }
    }
    if (md) FreePool(md);
    if (sd) FreePool(sd);
}

static void gm_info_text(UINTN i, CHAR16* z, UINTN max) {
    const struct bootmgr_eintrag* e = &eintraege[i];
    if (e->typ == EINTRAG_WIN95OS_NORMAL || e->typ == EINTRAG_WIN95OS_ABGESICHERT || e->typ == EINTRAG_WIN95OS_OFFLINE) {
        if (!info_eigen_da) {
            CHAR16 version[20], stand[80];
            /* Bei "EFI + exFAT" liegen Kernel und Sicherungen nicht auf der ESP, sondern auf dem Systemlaufwerk. */
            system_vol_suchen();
            EFI_HANDLE vorher = aktives_vol;
            aktives_vol = system_vol;
            info_version(version);
            static struct sg_efi g[SG_EFI_MAX];
            EFI_FILE* root = wurzel_oeffnen();
            int n = root ? sg_efi_liste(root, g, SG_EFI_MAX) : 0;
            if (root) uefi_call_wrapper(root->Close, 1, root);
            if (n) stand_zeile(&g[0], stand, sizeof(stand));
            else StrCpy(stand, T(L"keine"));
            aktives_vol = vorher;
            SPrint(info_eigen, sizeof(info_eigen), T(L"Version %s  |  Letzte Sicherung: %s"), version, stand);
            info_eigen_da = 1;
        }
        SPrint(z, max, L"%s", info_eigen);
    } else if (e->typ == EINTRAG_ERWEITERT) {
        SPrint(z, max, T(L"Weitere Startarten"));
    } else if (e->typ == EINTRAG_RETTUNG) {
        SPrint(z, max, T(L"Sicherungen, ScanDisk, Reparatur"));
    } else {
        CHAR16* p = e->pfad ? DevicePathToStr(e->pfad) : NULL;
        const CHAR16* datei = p;
        while (datei && *datei && *datei != L'\\') datei++;
        if (datei && *datei) SPrint(z, max, T(L"Startdatei: %s"), datei);
        else z[0] = 0;
        if (p) FreePool(p);
    }
}

#include "bootgui.h"

static void menu_zeichnen(UINTN ausgewaehlt, int timeout_rest) {
    bm_cls();
    Print(T(L"=== Win95OS Bootmanager ===\n\n"));
    for (UINTN i = 0; i < eintraege_anzahl; i++) {
        if (eintraege[i].versteckt) continue;
        const CHAR16* stern = (i == bootmgr_standard_index) ? T(L" (Standard)") : L"";
        Print(i == ausgewaehlt ? L"  > %s%s\n" : L"    %s%s\n",
              bm_t(eintraege[i].beschriftung), stern);
    }
    Print(T(L"\nPfeiltasten: waehlen, Enter: starten, F8 oder E: Erweiterter Start, R: Wiederherstellung\n"));
    Print(T(L"S: als Standard merken, T: Timeout (aktuell "));
    if (bootmgr_timeout_sekunden == 255) Print(T(L"aus")); else Print(L"%d s", (int)bootmgr_timeout_sekunden);
    Print(T(L"), V: Eintraege verwalten\n"));
    Print(T(L"I: Systeminfo, M: Speichertest\n"));
    Print(T(L"G: grafische Oberflaeche (GUI), D: Standardmodus (aktuell %s)\n"), gui_standard ? L"GUI" : L"Text");
    Print(T(L"L: Sprache (aktuell %s)\n"), bm_sprache_de ? L"Deutsch" : L"English (International)");
    maus_init();   /* USB-Maeuse erscheinen oft erst spaeter */
    if (maus_rel_n + maus_abs_n > 0)
        Print(T(L"Maus: bewegen = markieren, Linksklick = Enter, Rechtsklick = Esc\n"));
    if (bootmgr_status[0]) Print(L"\n%s\n", bootmgr_status);
    if (timeout_rest >= 0) {
        Print(T(L"Automatischer Start des markierten Eintrags in %d s "
              L"(Taste druecken zum Abbrechen)...\n"), timeout_rest);
    }
}

/*
 * Zeigt das Menue, wartet auf Pfeiltasten/Enter ODER auf Ablauf des
 * Timeouts (Standardeintrag 0 = "Win95OS normal starten"). Jeder
 * Tastendruck bricht den Timeout sofort ab (Standardverhalten, wie
 * bei GRUB & Co) statt die Auswahl weiter zu erzwingen.
 */
static UINTN menu_auswahl_einholen(void) {
    UINTN ausgewaehlt = bootmgr_standard_index;
    if (eintraege[ausgewaehlt].versteckt) ausgewaehlt = sichtbar_weiter(ausgewaehlt, 1);
    int timeout_rest = (bootmgr_timeout_sekunden == 255) ? -1 : bootmgr_timeout_sekunden;

    EFI_EVENT timer_event;
    uefi_call_wrapper(BS->CreateEvent, 5, EVT_TIMER, TPL_CALLBACK,
                      NULL, NULL, &timer_event);
    uefi_call_wrapper(BS->SetTimer, 3, timer_event, TimerPeriodic,
                      BOOTMGR_TIMER_PERIODE_100NS);

    /* Standardmodus GUI: gleich dorthin. Eine beim Start gehaltene Taste T erzwingt den
     * Textmodus (Notausgang, falls die GUI auf einem Rechner Probleme macht); jede andere
     * schon gedrueckte Taste wird ganz normal verarbeitet. */
    int gui_starten = gui_standard;
    if (gui_starten && !EFI_ERROR(uefi_call_wrapper(BS->CheckEvent, 1, ST->ConIn->WaitForKey))) {
        EFI_INPUT_KEY vk;
        if (!EFI_ERROR(uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, &vk))) {
            if (vk.UnicodeChar == L'T' || vk.UnicodeChar == L't') {
                gui_starten = 0;
                SPrint(bootmgr_status, sizeof(bootmgr_status), T(L"Textmodus erzwungen (T beim Start gedrueckt)."));
                gui_t_verwerfen();
            } else { gui_vorab_taste = vk; gui_vorab_da = 1; }
        }
    }

    for (;;) {
        if (gui_starten) {
            gui_starten = 0;
            if (gui_menue_lauf(&ausgewaehlt, timer_event, &timeout_rest)) break;
            if (gui_vorab_da) gui_vorab_da = 0;
            continue;
        }
        menu_zeichnen(ausgewaehlt, timeout_rest);

        EFI_INPUT_KEY taste;
        int idx = warte_eingabe(&taste, timer_event, 1);   /* 0 = Taste/Maus, 1 = Timer */

        if (idx == 0) {

            if (timeout_rest >= 0) {
                /* Erster Tastendruck bricht den Countdown endgueltig ab. */
                uefi_call_wrapper(BS->SetTimer, 3, timer_event, TimerCancel, 0);
                timeout_rest = -1;
            }

            if (taste.ScanCode == SCAN_UP) {
                ausgewaehlt = sichtbar_weiter(ausgewaehlt, -1);
            } else if (taste.ScanCode == SCAN_DOWN) {
                ausgewaehlt = sichtbar_weiter(ausgewaehlt, 1);
            } else if (taste.ScanCode == 0x12 /* F8 */ ||
                       taste.UnicodeChar == L'E' || taste.UnicodeChar == L'e') {
                if (erweiterter_start_menue()) { ausgewaehlt = normal_index(); break; }
            } else if (taste.UnicodeChar == L'R' || taste.UnicodeChar == L'r') {
                if (rettungsmenue()) { ausgewaehlt = normal_index(); break; }
            } else if (taste.UnicodeChar == CHAR_CARRIAGE_RETURN) {
                if (eintraege[ausgewaehlt].typ == EINTRAG_ERWEITERT) {
                    if (erweiterter_start_menue()) { ausgewaehlt = normal_index(); break; }
                    continue;
                }
                if (eintraege[ausgewaehlt].typ == EINTRAG_RETTUNG) {
                    if (rettungsmenue()) { ausgewaehlt = normal_index(); break; }
                    continue;
                }
                break;
            } else if (taste.UnicodeChar == L'L' || taste.UnicodeChar == L'l') {
                bm_sprache_umschalten();
            } else if (taste.UnicodeChar == L'S' || taste.UnicodeChar == L's') {
                /* Schritt 7: markierten Eintrag als neuen Standard merken
                 * und sofort dauerhaft speichern (Timeout bleibt, wie er
                 * gerade ist). */
                if (!ist_untermenue(ausgewaehlt))   /* Untermenues taugen nicht als Auto-Start */
                    bootmgr_cfg_schreiben(bootmgr_timeout_sekunden, (CHAR8)ausgewaehlt);
            } else if (taste.UnicodeChar == L'V' || taste.UnicodeChar == L'v') {
                eintraege_verwalten();
                if (eintraege[ausgewaehlt].versteckt) ausgewaehlt = sichtbar_weiter(ausgewaehlt, 1);
            } else if (taste.UnicodeChar == L'I' || taste.UnicodeChar == L'i') {
                systeminfo();
            } else if (taste.UnicodeChar == L'G' || taste.UnicodeChar == L'g') {
                if (gui_menue_lauf(&ausgewaehlt, timer_event, &timeout_rest)) break;
            } else if (taste.UnicodeChar == L'D' || taste.UnicodeChar == L'd') {
                gui_standard_schreiben(!gui_standard);
            } else if (taste.UnicodeChar == L'M' || taste.UnicodeChar == L'm') {
                speichertest();
            } else if (taste.UnicodeChar == L'T' || taste.UnicodeChar == L't') {
                /* Schritt 7: Timeout durch eine feste Werteliste
                 * schalten und sofort dauerhaft speichern (Standard
                 * bleibt, wie er gerade ist) — kein Texteingabefeld
                 * noetig, siehe Kopfkommentar zu BOOTMGR.CFG. */
                CHAR8 naechster = timeout_weiter(bootmgr_timeout_sekunden);
                bootmgr_cfg_schreiben(naechster, (CHAR8)bootmgr_standard_index);
            }
        } else {
            /* Timer-Tick */
            if (timeout_rest > 0) {
                timeout_rest--;
                if (timeout_rest == 0) break;  /* automatischer Start */
            }
        }
    }

    uefi_call_wrapper(BS->CloseEvent, 1, timer_event);
    return ausgewaehlt;
}

/* ═══════════════════════════════════════════
 * EFI Main
 * ═══════════════════════════════════════════ */

EFI_STATUS
EFIAPI
efi_main(EFI_HANDLE image_handle, EFI_SYSTEM_TABLE* system_table) {
    InitializeLib(image_handle, system_table);
    bm_image_handle = image_handle;
    /* exFAT-Partitionen (Installationsart "EFI + exFAT") als Laufwerke anbieten - les- und schreibbar, siehe exfat_efi.h */
    exf_einbinden(NULL, 1);

    eigenes_device_handle = eigene_eintraege_hinzufuegen(image_handle);
    fremde_systeme_suchen(eigenes_device_handle);
    maus_init();   /* nach dem Verbinden aller Geraete (USB-Maus) */

    if (eintraege_anzahl == 0) {
        Print(T(L"FEHLER: keine startbaren Eintraege gefunden.\n"));
        return EFI_NOT_FOUND;
    }

    /* Untermenue "Erweiterter Start..." als LETZTER Eintrag (damit sich die
     * Indizes der uebrigen Eintraege und ein gespeicherter Standard nicht
     * verschieben). Nur sinnvoll, wenn die eigene Win95OS-Option existiert. */
    if (eintraege[0].typ == EINTRAG_WIN95OS_NORMAL && eintraege_anzahl < BOOTMGR_MAX_EINTRAEGE) {
        struct bootmgr_eintrag* e = &eintraege[eintraege_anzahl++];
        StrCpy(e->beschriftung, L"Erweiterter Start...");
        e->typ = EINTRAG_ERWEITERT;
        e->pfad = eintraege[0].pfad;
        e->modus_ziffer = '0';
    }
    if (eintraege[0].typ == EINTRAG_WIN95OS_NORMAL && eintraege_anzahl < BOOTMGR_MAX_EINTRAEGE) {
        struct bootmgr_eintrag* e = &eintraege[eintraege_anzahl++];
        StrCpy(e->beschriftung, L"Wiederherstellung...");
        e->typ = EINTRAG_RETTUNG;
        e->pfad = eintraege[0].pfad;
        e->modus_ziffer = '0';
    }

    /* Schritt 7: gespeicherte Werte laden, erst DANACH den
     * Standardindex gegen die tatsaechliche Eintragsliste absichern —
     * ein BOOTMGR.CFG von einem System mit mehr/anderen Eintraegen
     * (z.B. weniger fremde Bootloader gefunden) darf nicht auf einen
     * nicht mehr existierenden Index zeigen. */
    eintraege_basis_setzen();
    eintraege_cfg_anwenden();
    bootmgr_cfg_lesen();
    gui_standard_lesen();
    bootmgr_standard_aufloesen();

    /* Einmalige Auftraege aus der Systemsteuerung (ERWSTART.REQ: 'E' =
     * Erweiterter Start, 'R' = Wiederherstellung) — vom Nutzer dort selbst
     * ausgeloest, gilt nur fuer diesen Start. */
    int direkt = 0;
    CHAR8 wh_cfg = wh_cfg_lesen();
    {
        void* d; UINTN n;
        if (datei_lesen_ganz(PFAD_ERWSTART, &d, &n)) {
            CHAR8 art = (n >= 1) ? ((CHAR8*)d)[0] : 0;
            FreePool(d);
            datei_loeschen(PFAD_ERWSTART);
            if (art == 'E') direkt = erweiterter_start_menue();
            else if (art == 'R') direkt = rettungsmenue();
        }
    }
    /* Automatische Reparatur: NUR wenn der Nutzer sie in der Systemsteuerung
     * eingeschaltet hat. Es wird nur das Wiederherstellungsmenue ANGEBOTEN. */
    if (!direkt && (wh_cfg & WH_AUTO_REPARATUR) && startzaehler_lesen() >= 3) {
        bm_cls();
        Print(T(L"Win95OS ist 3 Mal hintereinander nicht vollstaendig gestartet.\n"
              L"Das Wiederherstellungsmenue wird angeboten (Esc = normal weiter zum Menue).\n\n"
              L"Beliebige Taste...\n"));
        warte_taste();
        startzaehler_schreiben(0);
        direkt = rettungsmenue();
    }

    for (;;) {
        UINTN gewaehlter_index = direkt ? normal_index() : menu_auswahl_einholen();
        direkt = 0;
        struct bootmgr_eintrag* gewaehlt = &eintraege[gewaehlter_index];

        if (gewaehlt->pfad == NULL) {
            /* Aktuell kein Fall mehr (alle Eintraege haben einen
             * Pfad) — bleibt als Absicherung fuer kuenftige, noch
             * nicht fertige Eintragstypen stehen. */
            bm_cls();
            Print(T(L"'%s'\nist noch nicht implementiert.\n\n"
                  L"Beliebige Taste druecken, um zum Menue zurueckzukehren...\n"),
                  bm_t(gewaehlt->beschriftung));
            EFI_INPUT_KEY dummy;
            warte_eingabe(&dummy, NULL, 0);
            continue;
        }

        EFI_DEVICE_PATH* start_pfad = gewaehlt->pfad;
        if (gewaehlt->typ != EINTRAG_FREMD) {
            /* Pruefsumme des Loaders (und damit indirekt Hinweis auf den Kernel, den der
             * Loader selbst prueft). Falsche Summe: Dialog, der Nutzer entscheidet. */
            /* Gewaehlter Sicherungsstand (nur bei "Letzte funktionierende Version"). Der gesicherte Bootloader wird
             * nur von der eigenen ESP gestartet und nur, wenn er die Sicherungsordner kennt; sonst der jetzige. */
            struct sg_efi bstand;
            int bstand_da = 0;
            static CHAR16 bstand_loader[96];
            int loader_aus_sicherung = 0;
            {
                int abbruch = 0;
                vol_setzen(0);
                system_vol_suchen();
                for (;;) {
                    if (rettung_sicherung_starten && !bstand_da) {
                        aktives_vol = system_vol;
                        if (staende_lesen() > 0) {
                            bstand = staende[start_stand < staende_n ? start_stand : 0];
                            bstand_da = 1;
                        }
                        vol_setzen(0);
                        if (bstand_da && !system_vol) {
                            sg_efi_pfad(&bstand, L"BOOTX64.EFI", bstand_loader);
                            loader_aus_sicherung = loader_kennt_staende(bstand_loader);
                        }
                    }
                    const CHAR16* lp = loader_aus_sicherung ? bstand_loader : L"\\EFI\\WIN95OS\\BOOTX64.EFI";
                    int sicher_ok = !rettung_sicherung_starten && sicherung_des_systems_da();
                    vol_setzen(0);
                    int r = loader_summe_pruefen(lp, sicher_ok);
                    if (r == PSD_SICHERUNG) { rettung_sicherung_starten = 1; start_stand = 0; continue; }
                    if (r == PSD_ABBRECHEN) abbruch = 1;
                    break;
                }
                if (abbruch) continue;
            }
            /* Marker IMMER schreiben (auch bei "normal"): so erkennt der Kernel,
             * dass er ueber den Bootmanager gestartet wurde (Systemsteuerung >
             * Wiederherstellung). Format: Modusziffer + Optionsbuchstaben. */
            CHAR8 mk[26];
            UINTN mn = 0;
            if (erw_marker_len) { for (UINTN q = 0; q < erw_marker_len && mn < 24; q++) mk[mn++] = erw_marker[q]; }
            else mk[mn++] = gewaehlt->modus_ziffer;
            if (rettung_sicherung_starten) {
                mk[mn++] = 'B';
                if (bstand_da) {   /* dem Loader den gewaehlten Stand nennen */
                    aktives_vol = system_vol;
                    datei_schreiben_ganz(L"\\WIN95OS\\SICHERUNG\\WAHL.TXT", bstand.name, strlena((CHAR8*)bstand.name));
                    vol_setzen(0);
                }
                if (loader_aus_sicherung) {
                    EFI_LOADED_IMAGE* li;
                    EFI_GUID lg = EFI_LOADED_IMAGE_PROTOCOL_GUID;
                    if (!EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, image_handle, &lg, (void**)&li))) {
                        EFI_DEVICE_PATH* sp = FileDevicePath(li->DeviceHandle, bstand_loader);
                        if (sp) start_pfad = sp;
                    }
                }
            }
            bootmodus_marker_text_schreiben(mk, mn);
            erw_marker_len = 0;
            rettung_sicherung_starten = 0;
            rettung_boot_eintrag_neu = 0;
            if (wh_cfg & WH_AUTO_REPARATUR) startzaehler_schreiben(startzaehler_lesen() + 1);
        }

        bm_cls();
        Print(T(L"Starte '%s'...\n"), bm_t(gewaehlt->beschriftung));

        EFI_HANDLE geladenes_abbild;
        EFI_STATUS status = uefi_call_wrapper(BS->LoadImage, 6,
                                              FALSE, image_handle, start_pfad,
                                              NULL, 0, &geladenes_abbild);
        if (EFI_ERROR(status)) {
            loadimage_fehler_zeigen(status, 1);
            continue;
        }

        uefi_call_wrapper(BS->StartImage, 3, geladenes_abbild, NULL, NULL);

        /* Kommt hierhin nur zurueck, wenn sich das gestartete Programm
         * selbst beendet hat, statt den Kernel zu starten/
         * ExitBootServices aufzurufen (z.B. ein fremder Bootmanager,
         * der seinerseits nur ein Menue zeigt und "Zurueck" erlaubt).
         * Zurueck zum eigenen Menue statt stumm zu beenden. */
        Print(T(L"'%s' wurde beendet - zurueck zum Bootmanager-Menue.\n"),
              bm_t(gewaehlt->beschriftung));
        uefi_call_wrapper(BS->Stall, 1, 2000000);  /* 2s, damit die Meldung lesbar ist */
    }
}
