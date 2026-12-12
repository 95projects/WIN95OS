#ifndef RTL8125_H
#define RTL8125_H

/*
 * Realtek RTL8125 (2.5GbE, "Dragon 2.5G LAN") — dritte unterstuetzte
 * Netzwerkkarte, gezielt fuer Quadrats eigenes ASRock-B850-Pro-A-
 * Board (bestaetigt per Hersteller-Spec: RTL8125BG).
 *
 * WICHTIGE EINSCHRAENKUNG (siehe RTL8125_REAL_HARDWARE.md fuer die
 * volle Begruendung): Realtek veroeffentlicht fuer diese Chipfamilie
 * KEIN oeffentliches Datenblatt (nur unter NDA). Dieser Treiber ist
 * aus dem quelloffenen Linux-Treiber (r8169_main.c, GPL) und
 * allgemeinem Wissen ueber die RTL8168/8169-Deskriptor-Architektur
 * abgeleitet, NICHT aus einer echten Spezifikation. Bewusst NUR die
 * "generische", ueber die gesamte Chip-Familie seit RTL8169 geteilte
 * Basis-Registermenge verwendet (kein 8125-spezifisches erweitertes
 * Register, kein OCP/EPHY/ERI/CSI-Tuning, kein Firmware-Upload) —
 * das ist der Teil, der ohne echte Spezifikation am ehesten stimmt.
 * Real-Hardware-Verifikation steht noch aus.
 */

int rtl8125_init(void);
void rtl8125_s3_wecken(void);
int rtl8125_diagnose_zeile(int n, char* buf, int max);   /* Netzwerk-Dialog > Details */
const char* rtl8125_chip_name(void);     /* "RTL8125B", "RTL8126A", ... (erste Karte) */
const char* rtl8125_treiber_text(void);  /* Beschreibung fuer die Treiberliste */

#endif /* RTL8125_H */
