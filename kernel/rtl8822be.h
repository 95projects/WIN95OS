#ifndef RTL8822BE_H
#define RTL8822BE_H

#include <stdint.h>

/*
 * RTL8822BE (Realtek 802.11ac PCIe, WiFi 5) — Schritt 1: PCI-Grundgeruest.
 * Siehe WLAN_STATUS.md/Chat-Verlauf fuer den Gesamtplan (7 Schritte).
 *
 * QUELLENLAGE (siehe Chat-Verlauf zur Projektphilosophie: Realtek
 * veroeffentlicht KEINE oeffentliche Registerdokumentation fuer diesen
 * Chip — die einzige reale Referenz ist der quelloffene Linux-Treiber
 * `rtw88` selbst (GPL-2.0 OR BSD-3-Clause, torvalds/linux,
 * drivers/net/wireless/realtek/rtw88/). Registeradressen und
 * Bit-Definitionen sind FAKTEN (keine schuetzbare Ausdrucksform, siehe
 * ath5k.c fuer dieselbe Haltung dieses Projekts) — direkt aus reg.h
 * uebernommen, mit Zeilenverweis-Kommentaren wo hilfreich. Die
 * Protokolllogik selbst (diese Datei) ist komplett eigener Code, kein
 * Vendoring des Treibers.
 *
 * SCHRITT 1 bewusst eng gefasst: Chip finden, BAR-Mapping,
 * MMIO-Register-Lesen/Schreiben, und die ERSTEN, unbedingt chip-
 * generischen Power-On-Schritte (Register-Freigabe + PCIe-Option) —
 * NICHT die volle, chip-spezifische Power-On-Sequenztabelle
 * (`rtw8822b_power_on_seq` im echten Treiber, mit Dutzenden WRITE/
 * POLLING/DELAY-Eintraegen) — die gehoert zu Schritt 4 (MAC/Baseband/
 * RF-Init), wo sowieso die naechste grosse Portierungsarbeit ansteht.
 * Als Erfolgskriterium fuer Schritt 1 gilt: das Vendor/Chip-Kennungs-
 * register (REG_SYS_CFG1) laesst sich lesen und ergibt einen
 * plausiblen Wert — ein echter "spricht die Hardware ueberhaupt mit
 * uns"-Test, ohne den Chip schon vollstaendig aufzuwecken.
 */

/* Nur zu Diagnosezwecken exportiert (Boot-Log/Treiberliste), noch
 * keine echte WLAN-Funktion (siehe oben — das kommt in Schritt 2-7). */
int rtl8822be_init(void);
int rtl8822be_vorhanden(void);

/* Rohwert von REG_SYS_CFG1 beim letzten erfolgreichen Init — fuer
 * Diagnose (zeigt Vendor-ID/Chip-Version-Bits, siehe rtl8822be.c). */
uint32_t rtl8822be_sys_cfg1(void);

/* ─── Firmware (Schritt 2, siehe firmware/WHENCE.md) ───
 * Liefert Zeiger+Laenge auf die per incbin eingebundene Firmware
 * (kernel/rtl8822be_firmware_blob.asm). Laenge 0 bedeutet: nur der
 * Platzhalter liegt vor, die echte Firmware wurde noch nicht gemaess
 * firmware/WHENCE.md installiert — das ist ein GUELTIGER, erwarteter
 * Zustand (kein Fehler), Aufrufer sollten das entsprechend melden statt
 * mit den (leeren) Daten weiterzumachen. */
const uint8_t* rtl8822be_firmware_daten(void);
uint32_t rtl8822be_firmware_laenge(void);
int rtl8822be_firmware_vorhanden(void);

/* ─── Schritt 3: Firmware-Download ───
 * Fuehrt alles rund um den eigentlichen Datentransfer korrekt aus
 * (Groessenpruefung gegen den echten Firmware-Header, CPU anhalten,
 * Register sichern, Plattform zuruecksetzen, MCUFWDL_EN setzen) --
 * der eigentliche Bytetransfer braucht aber den TX-Descriptor-Ring
 * (Schritt 5, noch nicht gebaut) und bricht deshalb an der Stelle
 * bewusst ab, siehe WLAN_STATUS.md. Gibt aktuell IMMER 0 zurueck
 * (noch kein vollstaendiger Download moeglich) -- das ist erwartet,
 * kein Fehler in dieser Funktion selbst. */
int rtl8822be_firmware_herunterladen(void);

/* ─── Schritt 4: Power-On-Sequenz + MAC-Init ───
 * 1:1 aus card_enable_flow_8822b/rtw8822b_mac_init() (rtw8822b.c),
 * NUR die PCIe-relevanten Eintraege. NICHT enthalten: die eigentliche
 * BB/RF-PHY-Initialisierung (rtw8822b_phy_set_param()), die an der
 * riesigen, bewusst nicht vendorten Kalibrierungstabelle haengt
 * (rtw8822b_table.c, ~495KB) -- siehe WLAN_STATUS.md. Danach ist die
 * MAC-Schicht vollstaendig konfiguriert, aber noch kein echtes
 * HF-Signal moeglich. */
void rtl8822be_mac_baseband_init(void);

/* ─── Schritt 5: TX/RX-DMA-Ringe ───
 * Ring-INFRASTRUKTUR (Anlegen, Register programmieren, Doorbell) --
 * KEIN vollstaendiger 802.11-Sende-/Empfangspfad, siehe
 * WLAN_STATUS.md. Register-Adressen/Deskriptor-Layouts 1:1 aus
 * pci.c/pci.h (rtw88). */
enum rtl8822be_tx_warteschlange {
    TXQ_BK = 0, TXQ_BE, TXQ_VI, TXQ_VO, TXQ_MGMT, TXQ_HI0, TXQ_H2C, TXQ_BCN,
    TXQ_ANZAHL
};

struct rtl8822be_ring {
    uint8_t* kopf;
    uint32_t kopf_phys;
    uint32_t laenge;
    uint32_t deskriptor_groesse;
    uint32_t wp, rp;
};

int  rtl8822be_ringe_anlegen(void);
void rtl8822be_ringe_programmieren(void);
void rtl8822be_dma_zuruecksetzen(void);
void rtl8822be_tx_kick_off(enum rtl8822be_tx_warteschlange q);
struct rtl8822be_ring* rtl8822be_tx_ring(enum rtl8822be_tx_warteschlange q);
struct rtl8822be_ring* rtl8822be_rx_ring(void);

/* ─── tx.c/tx.h: Reservierte Seite schreiben (Firmware/H2C-Daten) ───
 * qsel: TX_DESC_QSEL_BEACON(16) fuer Firmware-Download-Nutzdaten,
 * TX_DESC_QSEL_H2C(19) fuer spaetere H2C-Kommandos an die laufende
 * Firmware (Schritt 6) -- beide nutzen denselben Mechanismus, siehe
 * rtl8822be.c fuer die genaue Herkunft und die noch offene DDMA-
 * Anschlussstelle (OCP-Basisadressen fehlen noch). */
#define RTL8822BE_QSEL_BEACON 16
#define RTL8822BE_QSEL_H2C    19
int rtl8822be_reservierte_seite_schreiben(const uint8_t* daten, uint32_t groesse, uint8_t qsel);

/* ─── fw.c: rtw_fw_write_data_rsvd_page() -- vollstaendige Umrahmung ───
 * Nimmt die Beacon-Queue kurz unter eigene Kontrolle (Beacon-Funktion
 * abschalten, BCN-Queue-Download sperren), ruft
 * rtl8822be_reservierte_seite_schreiben() auf, wartet auf die
 * "Beacon gueltig"-Bestaetigung der Hardware, stellt die Register
 * wieder her. Genau das fehlende Bindeglied, um Schritt 3 (Firmware-
 * Download) an Schritt 5 (TX-Ring) anzuschliessen -- siehe
 * WLAN_STATUS.md fuer die verbleibende DDMA-Lücke (Kopie vom TX-Puffer
 * ins Chip-eigene DMEM/IMEM, braucht OCP-Basisadressen, die wir trotz
 * fuenf durchsuchter Dateien nicht gefunden haben). */
int rtl8822be_daten_reservierte_seite_schreiben(const uint8_t* daten, uint32_t groesse, uint16_t pg_addr);

/* ─── Schritt 6: H2C (Host-to-Chip) Kommandoprotokoll ───
 * Zwei Sendewege, siehe rtl8822be.c fuer die genaue Herkunft
 * (fw.c/pci.c/tx.c) und den Unterschied zwischen beiden:
 * - Register-Weg: kurze Kommandos ueber HMEBOX0-3
 * - Paket-Weg: bis zu 32 Byte ueber den TXQ_H2C-Ring (Schritt 5) */
int rtl8822be_h2c_register_senden(uint32_t w0, uint32_t w1);
int rtl8822be_h2c_paket_senden(const uint8_t* daten, uint32_t groesse);

/* ─── Schritt 7: Anbindung an wlan80211.c ───
 * Registriert einen netdev und verdrahtet ihn mit der chip-
 * unabhaengigen 802.11-Schicht (wlan80211.c), genau wie ath5k_init()/
 * ath9k_init() es tun. WICHTIG: kanal_setzen bleibt unimplementiert
 * (NULL) -- ohne die in Schritt 4 ausgelassene BB/RF-PHY-Init sendet/
 * empfaengt der Chip noch kein echtes Funksignal, siehe rtl8822be.c
 * und WLAN_STATUS.md. */
int rtl8822be_wlan_einrichten(void);

/* rtw8822b_table.c -- MAC-Tabelle (Teil der ausgelassenen BB/RF-Init,
 * siehe rtl8822be.c und WLAN_STATUS.md fuer die genaue Abgrenzung:
 * agc/bb/rf_a/rf_b bleiben blockiert, brauchen phy.c). */
void rtl8822be_mac_tabelle_anwenden(void);

/* rtw8822b_table.c -- txpwr_lmt-Tabellen (585 Eintraege je Variante,
 * mechanisch aus der hochgeladenen Datei extrahiert). Noch nicht
 * verdrahtet, siehe rtl8822be.c und WLAN_STATUS.md. */
struct rtl8822be_txpwr_lmt_eintrag { int8_t regd, band, bw, rs; int16_t ch; int8_t limit; };
extern const struct rtl8822be_txpwr_lmt_eintrag rtw8822b_txpwr_lmt_type0_tabelle[585];
extern const struct rtl8822be_txpwr_lmt_eintrag rtw8822b_txpwr_lmt_type2_tabelle[585];
extern const struct rtl8822be_txpwr_lmt_eintrag rtw8822b_txpwr_lmt_type5_tabelle[585];

/* phy.c -- Bytecode-Interpreter fuer agc/bb/rf_a/rf_b. unsere_pkg und
 * unsere_rfe_option kommen im echten Treiber aus dem Efuse-Speicher
 * (efuse.c, haben wir nicht) -- Aufrufer muss ehrliche Werte liefern,
 * siehe rtl8822be.c und WLAN_STATUS.md fuer den genauen Stand (agc/bb
 * vollstaendig anwendbar, rf_a/rf_b Interpreter-Logik fertig, aber der
 * eigentliche RF-Registerschreibvorgang fehlt noch). */
void rtl8822be_bytecode_tabellen_anwenden(uint32_t unsere_cut, uint32_t unsere_pkg,
                                          uint32_t unsere_rfe_option);

/* efuse.c -- echtes physisches+logisches Efuse-Auslesen. Fuellt eine
 * 768-Byte logische Karte, exakt wie im echten Treiber. Der letzte
 * Rest (genaue Byte-Position von rfe_option/pkg darin) braucht noch
 * rtw8822b.h, siehe rtl8822be.c und WLAN_STATUS.md. */
int rtl8822be_efuse_lesen(void);
const uint8_t* rtl8822be_efuse_logische_karte(void);

/* phy.c -- Bytecode-Interpreter jetzt MIT echten RF-Registerschreib-
 * vorgaengen (rf_base_addr aus rtw8822b.c bestaetigt: A=0x2800,
 * B=0x2C00). Ersetzt die fruehere Version ohne echte RF-Schreibvorgaenge. */
void rtl8822be_bytecode_tabellen_anwenden_v2(uint32_t unsere_cut, uint32_t unsere_pkg,
                                             uint32_t unsere_rfe_option);

/* rtw8822b.c -- echte Kanalumschaltung (BB/RF/CCA/RFE vollstaendig,
 * MAC-Teil fehlt noch -- rtw_set_channel_mac() aus mac.c, siehe
 * WLAN_STATUS.md). Signatur passend zu wlan80211.h's kanal_setzen-
 * Funktionszeiger. */
int rtl8822be_kanal_setzen(void* chip_kontext, uint8_t kanal);

/* rtw8822b.h -- die letzte Verbindungsstelle: rfe_option-Byteposition
 * (0xCA in der logischen Efuse-Karte) bestaetigt. */
int rtl8822be_efuse_rfe_option(void);

/* Liest REG_SYS_CFG1 frisch aus, liefert den Chip-Cut-Wert (0=A,1=B,
 * 2=C,3=D...) -- dieselbe Extraktion wie in Schritt 4. */
uint32_t rtl8822be_chip_cut_version(void);

/* Oeffentlicher Gesamt-Einstiegspunkt fuer die komplette BB/RF-
 * Kalibrierung -- Efuse lesen, rfe_option extrahieren, alle vier
 * Bytecode-Tabellen mit echten Werten anwenden. unsere_cut_version
 * kommt aus Schritt 4 (REG_SYS_CFG1). Siehe rtl8822be.c und
 * WLAN_STATUS.md fuer die Herleitung von pkg=0. */
int rtl8822be_bb_rf_kalibrierung_anwenden(uint32_t unsere_cut_version);

#endif /* RTL8822BE_H */
