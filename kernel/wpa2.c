/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "wpa2.h"
#include "string.h"
#include "psa/crypto.h"
#include "mbedtls/nist_kw.h"
#include "mbedtls/private/cmac.h"
#include "sae.h"

/* ─── Kleine PSA-Helfer — bewusst hier lokal, kein eigenes "psa_util.c"
 * fuer nur eine Handvoll Aufrufe (siehe tls.c fuer den einzigen
 * anderen PSA-Nutzer im Projekt — dort direkt inline, gleiches
 * Prinzip). ─── */

static int psa_hmac_sha1_schluessel_importieren(const uint8_t* schluessel, size_t laenge,
                                                mbedtls_svc_key_id_t* key_id_out) {
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_1));
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    return (psa_import_key(&attr, schluessel, laenge, key_id_out) == PSA_SUCCESS);
}

static int hmac_sha1(mbedtls_svc_key_id_t key_id, const uint8_t* msg, size_t msg_len,
                     uint8_t out[20]) {
    size_t mac_len;
    return (psa_mac_compute(key_id, PSA_ALG_HMAC(PSA_ALG_SHA_1), msg, msg_len,
                            out, 20, &mac_len) == PSA_SUCCESS);
}

int wpa2_pmk_ableiten(const char* passphrase, const char* ssid, uint8_t pmk_out[32]) {
    size_t plen = strlen(passphrase);
    size_t slen = strlen(ssid);
    /* 8-63 ASCII-Zeichen ist eine Vorgabe der Spezifikation selbst
     * (RFC 2898/IEEE 802.11i), keine eigene Einschraenkung. */
    if (plen < 8 || plen > 63 || slen == 0 || slen > 32) return 0;

    psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
    if (psa_key_derivation_setup(&op, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_1)) != PSA_SUCCESS) return 0;

    int ok = 1;
    if (psa_key_derivation_input_integer(&op, PSA_KEY_DERIVATION_INPUT_COST, 4096) != PSA_SUCCESS) ok = 0;
    if (ok && psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT,
                                             (const uint8_t*)ssid, slen) != PSA_SUCCESS) ok = 0;
    if (ok && psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_PASSWORD,
                                             (const uint8_t*)passphrase, plen) != PSA_SUCCESS) ok = 0;
    if (ok && psa_key_derivation_output_bytes(&op, pmk_out, 32) != PSA_SUCCESS) ok = 0;

    psa_key_derivation_abort(&op);
    return ok;
}

void wpa2_ptk_ableiten(const uint8_t pmk[32], const uint8_t b_feld[76], uint8_t ptk_out[48]) {
    static const char label[] = "Pairwise key expansion";
    const size_t label_len = sizeof(label) - 1;   /* ohne den C-String-Terminator -- der wird unten als EIGENES 0x00-Trennbyte angehaengt, siehe IEEE 802.11-PRF-Definition */

    mbedtls_svc_key_id_t key_id;
    if (!psa_hmac_sha1_schluessel_importieren(pmk, 32, &key_id)) {
        memset(ptk_out, 0, 48);
        return;
    }

    /* Nachricht = Label || 0x00 || B-Feld(76) || Zaehlerbyte (siehe
     * wpa2.h fuer B-Feld-Aufbau) -- Zaehler wird pro Runde erhoeht,
     * der Rest bleibt gleich. Puffer: 22(Label)+1(Trenner)+76(B)+1(Zaehler) = 100. */
    uint8_t msg[104];
    memcpy(msg, label, label_len);
    msg[label_len] = 0x00;
    memcpy(msg + label_len + 1, b_feld, 76);
    uint32_t basis_len = (uint32_t)(label_len + 1 + 76);

    uint32_t pos = 0;
    uint8_t zaehler = 0;
    while (pos < 48) {
        msg[basis_len] = zaehler;
        uint8_t voll_mac[20];
        hmac_sha1(key_id, msg, basis_len + 1, voll_mac);
        uint32_t kopieren = (48 - pos < 20) ? (48 - pos) : 20;
        memcpy(ptk_out + pos, voll_mac, kopieren);
        pos += kopieren;
        zaehler++;
    }

    psa_destroy_key(key_id);
}

void wpa2_eapol_mic_berechnen(const uint8_t kck[16], const uint8_t* eapol_rahmen, uint32_t laenge,
                              uint8_t mic_out[16]) {
    mbedtls_svc_key_id_t key_id;
    if (!psa_hmac_sha1_schluessel_importieren(kck, 16, &key_id)) {
        memset(mic_out, 0, 16);
        return;
    }
    uint8_t voll_mac[20];
    hmac_sha1(key_id, eapol_rahmen, laenge, voll_mac);
    /* AKM=PSK mit CCMP benutzt HMAC-SHA1, auf 128 Bit (16 Byte)
     * gekuerzt -- siehe IEEE 802.11i, Tabelle "Integrity and key-wrap
     * algorithms". Die Kuerzung selbst (nicht etwa ein anderer Hash)
     * ist die vorgeschriebene Variante fuer diese AKM/Cipher-
     * Kombination. */
    memcpy(mic_out, voll_mac, 16);
    psa_destroy_key(key_id);
}

int wpa2_gtk_aus_key_data_lesen(const uint8_t* key_data, uint32_t laenge,
                                uint8_t gtk_out[16], int* key_id_out) {
    /* KDE-Format (Key Data Encapsulation, IEEE 802.11i 8.5.2):
     * Type(1)=0xDD, Length(1), OUI(3)=00:0F:AC, Data-Type(1)=1 (GTK
     * KDE), dann KeyID+Tx(1) + Reserved(1) + GTK (16 Byte fuer
     * CCMP). Es koennen mehrere KDEs im Key-Data-Feld stehen (z.B.
     * auch eine wiederholte RSN-IE) — wir suchen gezielt die mit
     * Data-Type 1, ignorieren alles andere. */
    uint32_t pos = 0;
    while (pos + 2 <= laenge) {
        uint8_t typ = key_data[pos];
        uint8_t len = key_data[pos + 1];
        if (pos + 2 + len > laenge) break;   /* beschaedigtes Key-Data-Feld */

        if (typ == 0xDD && len >= 3 + 1 + 2 + 16 &&
            key_data[pos + 2] == 0x00 && key_data[pos + 3] == 0x0F && key_data[pos + 4] == 0xAC &&
            key_data[pos + 5] == 1) {
            uint8_t keyid_byte = key_data[pos + 6];
            memcpy(gtk_out, key_data + pos + 8, 16);
            if (key_id_out) *key_id_out = keyid_byte & 0x03;
            return 1;
        }
        pos += (uint32_t)2 + len;
    }
    return 0;   /* keine GTK-KDE gefunden — siehe wpa2.h, kein harter Fehler */
}

int wpa2_key_data_entschluesseln(const uint8_t kek[16], const uint8_t* eingabe, uint32_t eingabe_laenge,
                                 uint8_t* ausgabe) {
    if (eingabe_laenge < 16 || (eingabe_laenge % 8) != 0) return -1;

    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, PSA_ALG_ECB_NO_PADDING);
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    mbedtls_svc_key_id_t key_id;
    if (psa_import_key(&attr, kek, 16, &key_id) != PSA_SUCCESS) return -1;

    size_t out_len = 0;
    psa_status_t st = mbedtls_nist_kw_unwrap(key_id, MBEDTLS_KW_MODE_KW, eingabe, eingabe_laenge,
                                             ausgabe, eingabe_laenge, &out_len);
    psa_destroy_key(key_id);
    if (st != PSA_SUCCESS) return -1;
    return (int)out_len;
}

/* ─── CCMP ───
 * AAD/Nonce-Aufbau nach IEEE 802.11-2020, 12.5.3.3 ("Construct AAD")
 * und 12.5.3.2 ("Construct CCM nonce") — Sonderfaelle fuer QoS-
 * Rahmen (Prioritaet != 0), 4-Adress-Rahmen (WDS/Mesh) und
 * Fragmentierung sind absichtlich NICHT beruecksichtigt, weil
 * wlan80211.c keinen davon jemals erzeugt (siehe wlan80211.h). Die
 * ersten 24 Byte jedes 802.11-Rahmens (MAC-Header) haben bei uns
 * IMMER dasselbe Layout (frame_control, duration, addr1, addr2,
 * addr3, seq_ctrl), unabhaengig ob es sich um
 * wlan80211_data_header_tods oder _fromds handelt — deshalb hier
 * bewusst als rohe Bytes gelesen statt einer der beiden Strukturen,
 * um wlan80211.h nicht einbinden zu muessen (vermeidet eine
 * Kreisabhaengigkeit, da wlan80211.h bereits wpa2.h einbindet). */



static void ccmp_aad_und_nonce_bauen(const uint8_t* mac_header, uint64_t pn,
                                     uint8_t aad_out[22], uint8_t nonce_out[13], int mgmt) {
    uint16_t fc;
    memcpy(&fc, mac_header, 2);
    fc = (uint16_t)(fc & ~0x3800u);   /* Retry|PwrMgt|MoreData maskieren, siehe oben */
    memcpy(aad_out, &fc, 2);
    memcpy(aad_out + 2, mac_header + 4, 18);   /* addr1(6)+addr2(6)+addr3(6) */
    uint16_t sc_masked = 0;                    /* Sequence Number maskiert -- Fragmentnummer immer 0 (keine Fragmentierung, siehe wlan80211.h) */
    memcpy(aad_out + 20, &sc_masked, 2);

    nonce_out[0] = mgmt ? 0x10 : 0;   /* Prioritaet 0 (kein QoS); Bit 4 = "Management-Rahmen" (IEEE 802.11-2020 12.5.3.3.4) */
    memcpy(nonce_out + 1, mac_header + 10, 6);   /* Addr2 = Sender-Adresse (TA) */
    nonce_out[7]  = (uint8_t)((pn >> 40) & 0xFF);
    nonce_out[8]  = (uint8_t)((pn >> 32) & 0xFF);
    nonce_out[9]  = (uint8_t)((pn >> 24) & 0xFF);
    nonce_out[10] = (uint8_t)((pn >> 16) & 0xFF);
    nonce_out[11] = (uint8_t)((pn >> 8) & 0xFF);
    nonce_out[12] = (uint8_t)(pn & 0xFF);
}

uint16_t wpa2_ccmp_verschluesseln(struct wpa2_zustand* z, uint8_t* puffer, uint16_t header_len,
                                  uint16_t nutzlast_len, uint16_t puffer_kapazitaet) {
    if ((uint32_t)header_len + CCMP_HEADER_LEN + (uint32_t)nutzlast_len + CCMP_MIC_LEN > puffer_kapazitaet) {
        return 0;
    }

    z->tx_pn++;
    uint64_t pn = z->tx_pn;

    /* Platz fuer den CCMP-Header schaffen -- die Nutzlast liegt bis
     * hierhin direkt hinter dem MAC-Header, siehe wpa2.h. */
    memmove(puffer + header_len + CCMP_HEADER_LEN, puffer + header_len, nutzlast_len);

    uint8_t* ccmp_hdr = puffer + header_len;
    ccmp_hdr[0] = (uint8_t)(pn & 0xFF);
    ccmp_hdr[1] = (uint8_t)((pn >> 8) & 0xFF);
    ccmp_hdr[2] = 0;
    ccmp_hdr[3] = 0x20;   /* ExtIV=1 (Bit 5), KeyID=0 (Bits 6-7) -- siehe IEEE 802.11-2020, 9.4.2.35 */
    ccmp_hdr[4] = (uint8_t)((pn >> 16) & 0xFF);
    ccmp_hdr[5] = (uint8_t)((pn >> 24) & 0xFF);
    ccmp_hdr[6] = (uint8_t)((pn >> 32) & 0xFF);
    ccmp_hdr[7] = (uint8_t)((pn >> 40) & 0xFF);

    uint8_t aad[22], nonce[13];
    ccmp_aad_und_nonce_bauen(puffer, pn, aad, nonce, 0);

    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_ENCRYPT);
    psa_set_key_algorithm(&attr, PSA_ALG_AEAD_WITH_SHORTENED_TAG(PSA_ALG_CCM, 8));
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    mbedtls_svc_key_id_t key_id;
    if (psa_import_key(&attr, WPA2_TK(z), 16, &key_id) != PSA_SUCCESS) return 0;

    uint8_t* nutzlast = puffer + header_len + CCMP_HEADER_LEN;
    size_t out_len = 0;
    psa_status_t st = psa_aead_encrypt(key_id, PSA_ALG_AEAD_WITH_SHORTENED_TAG(PSA_ALG_CCM, 8),
                                       nonce, sizeof(nonce), aad, sizeof(aad),
                                       nutzlast, nutzlast_len,
                                       nutzlast, (size_t)(puffer_kapazitaet - header_len - CCMP_HEADER_LEN),
                                       &out_len);
    psa_destroy_key(key_id);
    if (st != PSA_SUCCESS) return 0;

    return (uint16_t)(header_len + CCMP_HEADER_LEN + out_len);   /* out_len enthaelt die 8-Byte-MIC schon */
}

int wpa2_ccmp_entschluesseln(const uint8_t schluessel[16], uint8_t* rahmen, uint16_t header_len,
                             uint16_t rahmen_len) {
    if ((uint32_t)header_len + CCMP_HEADER_LEN + CCMP_MIC_LEN > rahmen_len) return -1;

    const uint8_t* ccmp_hdr = rahmen + header_len;
    uint64_t pn = (uint64_t)ccmp_hdr[0] | ((uint64_t)ccmp_hdr[1] << 8) |
                 ((uint64_t)ccmp_hdr[4] << 16) | ((uint64_t)ccmp_hdr[5] << 24) |
                 ((uint64_t)ccmp_hdr[6] << 32) | ((uint64_t)ccmp_hdr[7] << 40);
    /* Kein Wiederholungsschutz (PN-Monotonie-Pruefung) in dieser
     * ersten Fassung -- siehe WLAN_STATUS.md: ein wiederholter/
     * zurueckgespielter Rahmen wuerde durchgelassen, solange die MIC
     * stimmt (was bei einer echten Wiederholung durch den AP der Fall
     * waere). Kein Sicherheitsgewinn gegen einen boesartigen AP,
     * schuetzt aber weiterhin gegen jeden externen Angreifer ohne TK. */

    uint8_t aad[22], nonce[13];
    ccmp_aad_und_nonce_bauen(rahmen, pn, aad, nonce, 0);

    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, PSA_ALG_AEAD_WITH_SHORTENED_TAG(PSA_ALG_CCM, 8));
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    mbedtls_svc_key_id_t key_id;
    if (psa_import_key(&attr, schluessel, 16, &key_id) != PSA_SUCCESS) return -1;

    uint8_t* ct = rahmen + header_len + CCMP_HEADER_LEN;
    uint16_t ct_len = (uint16_t)(rahmen_len - header_len - CCMP_HEADER_LEN);
    size_t out_len = 0;
    psa_status_t st = psa_aead_decrypt(key_id, PSA_ALG_AEAD_WITH_SHORTENED_TAG(PSA_ALG_CCM, 8),
                                       nonce, sizeof(nonce), aad, sizeof(aad),
                                       ct, ct_len, ct, ct_len, &out_len);
    psa_destroy_key(key_id);
    if (st != PSA_SUCCESS) return -1;   /* ungueltige MIC -- falscher Schluessel oder manipulierter Rahmen, siehe wpa2.h */

    /* CCMP-Header wieder rausschieben, damit rahmen[header_len..] ab
     * jetzt reine LLC/SNAP+Nutzlast ist (Aufrufer erwartet das). */
    memmove(rahmen + header_len, ct, out_len);
    return (int)out_len;
}

/* ─── WPA3-Personal (AKM 00-0F-AC:8, SAE) ─── */

void wpa2_ptk_ableiten_sha256(const uint8_t pmk[32], const uint8_t b_feld[76], uint8_t ptk_out[48]) {
    /* PTK = KDF-SHA256(PMK, "Pairwise key expansion", B-Feld, 384 Bit) -- IEEE 802.11-2020 12.7.1.7.2 (AKM mit SHA-256) */
    if (sae_kdf_sha256(pmk, 32, "Pairwise key expansion", b_feld, 76, ptk_out, 384) < 0) memset(ptk_out, 0, 48);
}

void wpa2_eapol_mic_cmac(const uint8_t kck[16], const uint8_t* eapol_rahmen, uint32_t laenge, uint8_t mic_out[16]) {
    /* AKM SAE: MIC = AES-128-CMAC(KCK, EAPOL-Rahmen mit genulltem MIC), 16 Byte; Key-Descriptor-Version 0 ("AKM-definiert").
     * mbedtls_aes_cmac_prf_128() mit 16-Byte-Schluessel ist genau AES-CMAC (RFC 4493). */
    if (mbedtls_aes_cmac_prf_128(kck, 16, eapol_rahmen, laenge, mic_out) != 0) memset(mic_out, 0, 16);
}

int wpa2_ccmp_mgmt_pruefen(const uint8_t schluessel[16], const uint8_t* rahmen, uint16_t rahmen_len) {
    /* Geschuetzter Management-Rahmen (PMF): 24-Byte-Kopf | CCMP-Kopf (8) | verschluesselter Rumpf | MIC (8). 0 = MIC gueltig. */
    const uint16_t header_len = 24;
    if ((uint32_t)header_len + CCMP_HEADER_LEN + CCMP_MIC_LEN > rahmen_len || rahmen_len > 256) return -1;
    const uint8_t* h = rahmen + header_len;
    uint64_t pn = (uint64_t)h[0] | ((uint64_t)h[1] << 8) | ((uint64_t)h[4] << 16) | ((uint64_t)h[5] << 24) |
                  ((uint64_t)h[6] << 32) | ((uint64_t)h[7] << 40);
    uint8_t aad[22], nonce[13];
    ccmp_aad_und_nonce_bauen(rahmen, pn, aad, nonce, 1);

    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, PSA_ALG_AEAD_WITH_SHORTENED_TAG(PSA_ALG_CCM, 8));
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    mbedtls_svc_key_id_t key_id;
    if (psa_import_key(&attr, schluessel, 16, &key_id) != PSA_SUCCESS) return -1;
    uint8_t ct[256], pt[256];
    uint16_t ct_len = (uint16_t)(rahmen_len - header_len - CCMP_HEADER_LEN);
    memcpy(ct, rahmen + header_len + CCMP_HEADER_LEN, ct_len);
    size_t out_len = 0;
    psa_status_t st = psa_aead_decrypt(key_id, PSA_ALG_AEAD_WITH_SHORTENED_TAG(PSA_ALG_CCM, 8), nonce, sizeof(nonce), aad, sizeof(aad),
                                       ct, ct_len, pt, sizeof(pt), &out_len);
    psa_destroy_key(key_id);
    return st == PSA_SUCCESS ? 0 : -1;
}
