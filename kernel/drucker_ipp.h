/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DRUCKER_IPP_H
#define DRUCKER_IPP_H

#include <stdint.h>
#include "netdev.h"

/*
 * Netzwerk-Druckertreiber ueber IPP (Internet Printing Protocol,
 * RFC 8010/8011) — Phase 9.5, Drucker-Abschnitt.
 *
 * Warum IPP statt eines klassischen "USB-Kabel-Treibers": praktisch
 * jeder Drucker der letzten ~10-15 Jahre unterstuetzt "IPP
 * Everywhere"/AirPrint — einen offenen, treiberlosen Standard genau
 * fuer diesen Zweck. Das ist der Weg, der auf den MEISTEN echten
 * Druckern tatsaechlich funktioniert (der direkte USB-Weg
 * funktioniert nur bei Druckern, die PCL/PostScript sprechen — siehe
 * drucker_usb.h fuer den zweiten, ergaenzenden Weg).
 *
 * Nutzt den vorhandenen HTTP-Client (http.h) — IPP ist schlicht eine
 * HTTP-POST-Anfrage mit Content-Type "application/ipp" und einem
 * binaer kodierten Anfragekoerper (siehe drucker_ipp.c). Die
 * Ziel-URL ist "http://<drucker-ip>:<port><ressourcen-pfad>",
 * ueblicherweise Port 631 und Pfad "/ipp/print" (IPP-Everywhere-
 * Standardpfad).
 *
 * Bewusste, dokumentierte Einschraenkungen (siehe PHASE9_5_STATUS.md
 * fuer die volle Liste):
 *   - Kein automatisches Auffinden des Druckers (kein mDNS/Bonjour)
 *     — die IP wird im Systemsteuerung-Applet von Hand eingetragen.
 *   - Kein TLS/IPPS — nur "http://", nicht "https://" (die meisten
 *     Heim-/Buero-IPP-Everywhere-Drucker bieten ohnehin nur Klartext
 *     auf Port 631 an).
 *   - Es wird nur "Print-Job" (den Auftrag direkt mit dem Dokument
 *     zusammen senden) unterstuetzt, kein "Validate-Job"/mehrteiliger
 *     Ablauf, keine Job-Attribute wie Duplex/Papierformat/Kopienzahl.
 *   - Die Antwort wird nur auf den IPP-Status-Code geprueft, nicht
 *     inhaltlich weiter ausgewertet.
 */

/* Sendet 'text' (Notepad-/WordPad-Klartext, PDF wird intern per
 * pdf_schreiben.h erzeugt) als IPP-Print-Job an den unter
 * drucker_ip:port erreichbaren Drucker. ressourcen_pfad muss mit '/'
 * beginnen (z.B. "/ipp/print"). Rueckgabe: 0 = Drucker hat den
 * Auftrag angenommen (IPP-Erfolgs-Statusklasse), -1 = Fehler
 * (Netzwerk, PDF zu gross, oder Drucker hat abgelehnt) —
 * fehler_out bekommt in jedem Fall eine kurze, fuer den Nutzer
 * verstaendliche Meldung (Design-Regel 5: nie still nichts tun). */
int ipp_drucken(struct netdev* dev, const char* drucker_ip, uint16_t port,
                const char* ressourcen_pfad, const char* text, int text_len,
                char* fehler_out, int fehler_max);

/* Wie ipp_drucken, aber mit einem fertigen PDF (beliebige Groesse, Puffer im Heap). */
int ipp_drucken_pdf(struct netdev* dev, const char* drucker_ip, uint16_t port,
                    const char* ressourcen_pfad, const uint8_t* pdf, uint32_t pdf_n,
                    char* fehler_out, int fehler_max);

/* Nov 2026: beliebiges Dokumentformat als Druckauftrag (mime z. B. "image/pwg-raster"). IPP-Status der Antwort: ipp_letzter_status(). */
int ipp_drucken_daten(struct netdev* dev, const char* drucker_ip, uint16_t port,
                      const char* ressourcen_pfad, const char* mime, const uint8_t* daten, uint32_t n,
                      char* fehler_out, int fehler_max);
int ipp_letzter_status(void);   /* 0 = keine Antwort, sonst IPP-Statuscode (z. B. 0x040A = Dokumentformat nicht unterstuetzt) */

/* Nov 2026: was der Drucker annimmt (IPP Get-Printer-Attributes). Manche Drucker (viele Tintenstrahler) nehmen kein PDF,
 * sondern nur PWG-Raster/Apple-URF/JPEG -- dann meldet das Geraet "Format nicht unterstuetzt". */
struct ipp_formate {
    int ok;                 /* 1 = Abfrage gelungen (sonst sind alle Felder 0) */
    int pdf, pwg, urf, jpeg;/* application/pdf, image/pwg-raster, image/urf, image/jpeg */
    int srgb8, sgray8;      /* pwg-raster-document-type-supported */
    int dpi;                /* gewaehlte PWG-Aufloesung (300, falls angeboten) */
    char liste[160];        /* angebotene Formate als Text, fuer Meldungen */
};
int ipp_formate_lesen(struct netdev* dev, const char* drucker_ip, uint16_t port,
                      const char* ressourcen_pfad, struct ipp_formate* f);

/* ─── Nov 2026: Druckoptionen, Druckerstatus, Auftragsliste, IPPS ─── */
struct druck_opt {
    int kopien;      /* 1..99 */
    int duplex;      /* 0 einseitig, 1 beidseitig (lange Kante), 2 beidseitig (kurze Kante) */
    int farbe;       /* 1 Farbe, 0 Graustufen */
    int papier;      /* 0 A4, 1 A5, 2 Letter, 3 Legal */
    int quer;        /* 0 Hochformat, 1 Querformat */
    int qualitaet;   /* 0 Standard des Druckers, 3 Entwurf, 4 normal, 5 hoch */
    int von, bis;    /* Seitenbereich (ab 1), 0 = alle; wird nicht an den Drucker geschickt, sondern vor dem Senden angewendet */
};
void ipp_seitenbereich_setzen(int von, int bis);
void druck_opt_vorgabe(struct druck_opt* o);
/* Papiergroesse in 1/100 mm (hoch) und IPP-Name */
void druck_papier_mass(int papier, int* breite_100mm, int* hoehe_100mm, const char** ipp_name);
/* Auftragsattribute fuer die naechsten Druckauftraege (0 = keine, Drucker nimmt seine Vorgaben). Gilt bis zum naechsten Aufruf. */
void ipp_optionen_setzen(const struct druck_opt* o);
/* 1 = die naechsten Anfragen laufen als ipps:// (TLS, Fingerabdruck per http_pin_setzen), 0 = ipp:// */
void ipp_tls_setzen(int tls);
int  ipp_letzte_job_id(void);   /* Job-Nummer aus der letzten Print-Job-Antwort (0 = unbekannt) */

struct ipp_info {
    int ok;                    /* 1 = Abfrage gelungen */
    char name[64], modell[64];
    int zustand;               /* 3 bereit, 4 druckt, 5 angehalten, 0 unbekannt */
    char gruende[96];          /* printer-state-reasons, kommagetrennt */
    int nimmt_auf;             /* printer-is-accepting-jobs (1 = ja, auch wenn nicht gemeldet) */
    int duplex_ok;             /* sides-supported nennt two-sided-* */
    int farbe_ok, mono_ok;     /* print-color-mode-supported */
    int marker_n;              /* Tinten-/Tonerstaende */
    char marker_name[4][24];
    int marker_pct[4];         /* 0..100, -1 = unbekannt */
    struct ipp_formate f;
};
int ipp_info_lesen(struct netdev* dev, const char* ip, uint16_t port, const char* pfad, struct ipp_info* in);

struct ipp_job { int id; int zustand; char name[48]; char benutzer[24]; };   /* zustand: 3 wartet, 4 angehalten, 5 wird gedruckt, 6 gestoppt, 7 abgebrochen, 8 abgebrochen, 9 fertig */
int ipp_jobs_lesen(struct netdev* dev, const char* ip, uint16_t port, const char* pfad, struct ipp_job* a, int max);   /* Anzahl, -1 = Fehler */
int ipp_job_abbrechen(struct netdev* dev, const char* ip, uint16_t port, const char* pfad, int id, char* fehler, int fehler_max);

#endif /* DRUCKER_IPP_H */
