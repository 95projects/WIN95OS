#ifndef RTL8168_H
#define RTL8168_H

/*
 * Realtek RTL8168/8111 (Gigabit-Ethernet) — vierte unterstuetzte
 * Netzwerkkarte. Vermutlich die verbreitetste Onboard-Gigabit-NIC
 * der letzten 15 Jahre auf Consumer-Mainboards (ohne 2.5GbE).
 *
 * Fast vollstaendig von rtl8125.c abgeleitet: gleiche Chip-Familie
 * (RTL8125 IST technisch eine Weiterentwicklung von RTL8168/8111),
 * identisches Deskriptor-Format und identische Basis-Registermenge —
 * siehe rtl8125.h/RTL8125_REAL_HARDWARE.md fuer die volle Begruendung
 * der getroffenen Annahmen, die hier eins zu eins gelten.
 *
 * Einziger nennenswerter Unterschied: RTL8168/8111 deckt mehrere
 * PCI-Geraete-IDs ab (0x8168 fuer die Hauptfamilie, 0x8169 fuer den
 * aelteren, eigenstaendigen RTL8169 — beide teilen sich dieselbe
 * Basis-Architektur, siehe rtl8168.c).
 *
 * Gleiche Einschraenkung wie bei RTL8125: kein oeffentliches
 * Datenblatt, aus dem GPL-Linux-Treiber und OSDev-Wiki-Wissen
 * abgeleitet, noch nicht auf echter Hardware verifiziert.
 */

int rtl8168_init(void);
void rtl8168_s3_wecken(void);

#endif /* RTL8168_H */
