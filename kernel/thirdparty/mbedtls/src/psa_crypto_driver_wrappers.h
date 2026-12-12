/*
 * psa_crypto_driver_wrappers.h — von Hand geschrieben, siehe VENDOR.md
 *
 * Bei mbedTLS/TF-PSA-Crypto ist diese Datei eigentlich GENERIERT
 * (aus einer Jinja2-Vorlage + JSON-Treiberbeschreibung), fuer den
 * allgemeinen Fall mehrerer gleichzeitig registrierter, austausch-
 * barer Krypto-Treiber (z.B. echte Hardware-Sicherheitsmodule neben
 * der Software-Umsetzung). Der Generator braucht ein Python-Paket
 * und das (bei uns leere) "framework"-Submodul, die in unserer
 * Umgebung nicht verfuegbar sind.
 *
 * Win95OS hat nur EINEN Treiber: die eingebaute Software-Umsetzung
 * (mbedtls_psa_xxx-Funktionen in psa_crypto_hash.c/cipher.c/aead.c/
 * mac.c/ecp.c/rsa.c). Deshalb ist hier kein echter Dispatch zwischen
 * mehreren Treibern noetig, nur eine direkte Weiterleitung — bei
 * asymmetrischen Operationen (Signieren/Verifizieren/Schluessel-
 * erzeugung/-export) eine einfache Verzweigung RSA vs. ECC anhand
 * des Schluesseltyps, weil beide Algorithmusfamilien eigene, gleich
 * benannte Funktionspaare mitbringen (mbedtls_psa_rsa_xxx vs.
 * mbedtls_psa_ecdsa_xxx / mbedtls_psa_ecp_xxx).
 *
 * Bewusst als Fehler behandelt (PSA_ERROR_NOT_SUPPORTED), nicht
 * implementiert — fuer einen TLS-1.2/1.3-CLIENT mit lokalen
 * (transparenten) Schluesseln nie tatsaechlich aufgerufen, siehe
 * jeweiliger Kommentar:
 *   - export_key, copy_key, get_key_buffer_size(_from_key_data):
 *     nur fuer "opaque" (extern/hardwaregestuetzte) Schluessel
 *     relevant, siehe psa_crypto.c: diese Pfade greifen nur, wenn
 *     psa_key_lifetime_is_external(...) wahr ist — bei uns nie,
 *     da wir keine externen Schluessel-Treiber haben.
 *   - asymmetric_encrypt/decrypt: RSA-OAEP/PKCS1-VERSCHLUESSELUNG,
 *     nicht gebraucht — TLS braucht nur Signaturen, keine
 *     RSA-Verschluesselung.
 *   - pake_*, xof_*: PAKE-Protokolle und Extendable-Output-
 *     Functions, nicht Teil unserer TLS-Cipher-Suite-Auswahl.
 *   - Die "_iop_*"-Varianten (unterbrechbare/asynchrone Operationen,
 *     fuer Hardware, die eine Signatur nicht in einem Rutsch
 *     berechnen kann): wir haben nur synchrone Software-Krypto,
 *     brauchen also keine echte Unterbrechbarkeit — die "_start"-
 *     Funktion erledigt die ganze Arbeit sofort, "_complete" liefert
 *     nur das Ergebnis, "_get_num_ops"/"_abort" sind Attrappen.
 */

#ifndef PSA_CRYPTO_DRIVER_WRAPPERS_H
#define PSA_CRYPTO_DRIVER_WRAPPERS_H

/* Kennzeichnet eine Operation als "von unserem (einzigen) Treiber
 * uebernommen" — psa_crypto.c selbst prueft dieses Feld bei jedem
 * _update()/_finish()/_abort()-Aufruf (operation->id == 0 bedeutet
 * "nie erfolgreich aufgesetzt", unabhaengig davon, wie viele Treiber
 * es gibt). Muss deshalb auch bei uns (nur EIN Treiber) nach jedem
 * erfolgreichen _setup()/_start() gesetzt werden — bei der
 * generierten Originaldatei (siehe VENDOR.md) macht das der
 * Codegenerator automatisch, wir muessen es hier von Hand nachholen.
 * Wert exakt wie im Original-Template: PSA_CRYPTO_MBED_TLS_DRIVER_ID (1). */
#define PSA_CRYPTO_MBED_TLS_DRIVER_ID 1

#include <psa/crypto.h>
#include "mbedtls/constant_time.h"
#include "psa_crypto_core.h"
#include "psa_crypto_hash.h"
#include "psa_crypto_cipher.h"
#include "psa_crypto_aead.h"
#include "psa_crypto_mac.h"
#include "psa_crypto_ecp.h"
#include "psa_crypto_rsa.h"

/* ─── Lebenszyklus ───
 * Ein einziger, immer vorhandener Treiber (die Software-Umsetzung)
 * braucht kein echtes Anmelden/Abmelden. */
static inline psa_status_t psa_driver_wrapper_init(void) {
    return PSA_SUCCESS;
}

static inline void psa_driver_wrapper_free(void) {
    /* nichts zu tun */
}

/* ─── Hash — reine Weiterleitung ─── */
static inline psa_status_t psa_driver_wrapper_hash_compute(
    psa_algorithm_t alg, const uint8_t *input, size_t input_length,
    uint8_t *hash, size_t hash_size, size_t *hash_length) {
    return mbedtls_psa_hash_compute(alg, input, input_length,
                                    hash, hash_size, hash_length);
}

static inline psa_status_t psa_driver_wrapper_hash_setup(
    psa_hash_operation_t *operation, psa_algorithm_t alg) {
    psa_status_t status = mbedtls_psa_hash_setup(&operation->ctx.mbedtls_ctx, alg);
    if (status == PSA_SUCCESS) operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_hash_clone(
    const psa_hash_operation_t *source_operation,
    psa_hash_operation_t *target_operation) {
    psa_status_t status = mbedtls_psa_hash_clone(&source_operation->ctx.mbedtls_ctx,
                                                 &target_operation->ctx.mbedtls_ctx);
    if (status == PSA_SUCCESS) target_operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_hash_update(
    psa_hash_operation_t *operation, const uint8_t *input, size_t input_length) {
    return mbedtls_psa_hash_update(&operation->ctx.mbedtls_ctx, input, input_length);
}

static inline psa_status_t psa_driver_wrapper_hash_finish(
    psa_hash_operation_t *operation, uint8_t *hash, size_t hash_size,
    size_t *hash_length) {
    return mbedtls_psa_hash_finish(&operation->ctx.mbedtls_ctx,
                                   hash, hash_size, hash_length);
}

static inline psa_status_t psa_driver_wrapper_hash_abort(
    psa_hash_operation_t *operation) {
    return mbedtls_psa_hash_abort(&operation->ctx.mbedtls_ctx);
}

/* ─── MAC — reine Weiterleitung ─── */
static inline psa_status_t psa_driver_wrapper_mac_compute(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *input, size_t input_length,
    uint8_t *mac, size_t mac_size, size_t *mac_length) {
    return mbedtls_psa_mac_compute(attributes, key_buffer, key_buffer_size,
                                   alg, input, input_length,
                                   mac, mac_size, mac_length);
}

static inline psa_status_t psa_driver_wrapper_mac_sign_setup(
    psa_mac_operation_t *operation, const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg) {
    psa_status_t status = mbedtls_psa_mac_sign_setup(&operation->ctx.mbedtls_ctx, attributes,
                                                     key_buffer, key_buffer_size, alg);
    if (status == PSA_SUCCESS) operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_mac_verify_setup(
    psa_mac_operation_t *operation, const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg) {
    psa_status_t status = mbedtls_psa_mac_verify_setup(&operation->ctx.mbedtls_ctx, attributes,
                                                       key_buffer, key_buffer_size, alg);
    if (status == PSA_SUCCESS) operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_mac_update(
    psa_mac_operation_t *operation, const uint8_t *input, size_t input_length) {
    return mbedtls_psa_mac_update(&operation->ctx.mbedtls_ctx, input, input_length);
}

static inline psa_status_t psa_driver_wrapper_mac_sign_finish(
    psa_mac_operation_t *operation, uint8_t *mac, size_t mac_size,
    size_t *mac_length) {
    return mbedtls_psa_mac_sign_finish(&operation->ctx.mbedtls_ctx,
                                       mac, mac_size, mac_length);
}

static inline psa_status_t psa_driver_wrapper_mac_verify_finish(
    psa_mac_operation_t *operation, const uint8_t *mac, size_t mac_length) {
    return mbedtls_psa_mac_verify_finish(&operation->ctx.mbedtls_ctx, mac, mac_length);
}

static inline psa_status_t psa_driver_wrapper_mac_abort(
    psa_mac_operation_t *operation) {
    return mbedtls_psa_mac_abort(&operation->ctx.mbedtls_ctx);
}

/* ─── Cipher — reine Weiterleitung ─── */
static inline psa_status_t psa_driver_wrapper_cipher_encrypt_setup(
    psa_cipher_operation_t *operation, const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg) {
    psa_status_t status = mbedtls_psa_cipher_encrypt_setup(&operation->ctx.mbedtls_ctx,
                                                           attributes, key_buffer, key_buffer_size, alg);
    if (status == PSA_SUCCESS) operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_cipher_decrypt_setup(
    psa_cipher_operation_t *operation, const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg) {
    psa_status_t status = mbedtls_psa_cipher_decrypt_setup(&operation->ctx.mbedtls_ctx,
                                                           attributes, key_buffer, key_buffer_size, alg);
    if (status == PSA_SUCCESS) operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_cipher_set_iv(
    psa_cipher_operation_t *operation, const uint8_t *iv, size_t iv_length) {
    return mbedtls_psa_cipher_set_iv(&operation->ctx.mbedtls_ctx, iv, iv_length);
}

static inline psa_status_t psa_driver_wrapper_cipher_update(
    psa_cipher_operation_t *operation, const uint8_t *input, size_t input_length,
    uint8_t *output, size_t output_size, size_t *output_length) {
    return mbedtls_psa_cipher_update(&operation->ctx.mbedtls_ctx, input, input_length,
                                     output, output_size, output_length);
}

static inline psa_status_t psa_driver_wrapper_cipher_finish(
    psa_cipher_operation_t *operation, uint8_t *output, size_t output_size,
    size_t *output_length) {
    return mbedtls_psa_cipher_finish(&operation->ctx.mbedtls_ctx,
                                     output, output_size, output_length);
}

static inline psa_status_t psa_driver_wrapper_cipher_abort(
    psa_cipher_operation_t *operation) {
    return mbedtls_psa_cipher_abort(&operation->ctx.mbedtls_ctx);
}

static inline psa_status_t psa_driver_wrapper_cipher_encrypt(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *iv, size_t iv_length,
    const uint8_t *input, size_t input_length,
    uint8_t *output, size_t output_size, size_t *output_length) {
    return mbedtls_psa_cipher_encrypt(attributes, key_buffer, key_buffer_size, alg,
                                      iv, iv_length, input, input_length,
                                      output, output_size, output_length);
}

static inline psa_status_t psa_driver_wrapper_cipher_decrypt(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *input, size_t input_length,
    uint8_t *output, size_t output_size, size_t *output_length) {
    return mbedtls_psa_cipher_decrypt(attributes, key_buffer, key_buffer_size, alg,
                                      input, input_length,
                                      output, output_size, output_length);
}

/* ─── AEAD — reine Weiterleitung, ausser "verify" (siehe unten) ─── */
static inline psa_status_t psa_driver_wrapper_aead_encrypt(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *nonce, size_t nonce_length,
    const uint8_t *additional_data, size_t additional_data_length,
    const uint8_t *plaintext, size_t plaintext_length,
    uint8_t *ciphertext, size_t ciphertext_size, size_t *ciphertext_length) {
    return mbedtls_psa_aead_encrypt(attributes, key_buffer, key_buffer_size, alg,
                                    nonce, nonce_length,
                                    additional_data, additional_data_length,
                                    plaintext, plaintext_length,
                                    ciphertext, ciphertext_size, ciphertext_length);
}

static inline psa_status_t psa_driver_wrapper_aead_decrypt(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *nonce, size_t nonce_length,
    const uint8_t *additional_data, size_t additional_data_length,
    const uint8_t *ciphertext, size_t ciphertext_length,
    uint8_t *plaintext, size_t plaintext_size, size_t *plaintext_length) {
    return mbedtls_psa_aead_decrypt(attributes, key_buffer, key_buffer_size, alg,
                                    nonce, nonce_length,
                                    additional_data, additional_data_length,
                                    ciphertext, ciphertext_length,
                                    plaintext, plaintext_size, plaintext_length);
}

static inline psa_status_t psa_driver_wrapper_aead_encrypt_setup(
    psa_aead_operation_t *operation, const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg) {
    psa_status_t status = mbedtls_psa_aead_encrypt_setup(&operation->ctx.mbedtls_ctx,
                                                         attributes, key_buffer, key_buffer_size, alg);
    if (status == PSA_SUCCESS) operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_aead_decrypt_setup(
    psa_aead_operation_t *operation, const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg) {
    psa_status_t status = mbedtls_psa_aead_decrypt_setup(&operation->ctx.mbedtls_ctx,
                                                         attributes, key_buffer, key_buffer_size, alg);
    if (status == PSA_SUCCESS) operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_aead_set_nonce(
    psa_aead_operation_t *operation, const uint8_t *nonce, size_t nonce_length) {
    return mbedtls_psa_aead_set_nonce(&operation->ctx.mbedtls_ctx, nonce, nonce_length);
}

static inline psa_status_t psa_driver_wrapper_aead_set_lengths(
    psa_aead_operation_t *operation, size_t ad_length, size_t plaintext_length) {
    return mbedtls_psa_aead_set_lengths(&operation->ctx.mbedtls_ctx, ad_length, plaintext_length);
}

static inline psa_status_t psa_driver_wrapper_aead_update_ad(
    psa_aead_operation_t *operation, const uint8_t *input, size_t input_length) {
    return mbedtls_psa_aead_update_ad(&operation->ctx.mbedtls_ctx, input, input_length);
}

static inline psa_status_t psa_driver_wrapper_aead_update(
    psa_aead_operation_t *operation, const uint8_t *input, size_t input_length,
    uint8_t *output, size_t output_size, size_t *output_length) {
    return mbedtls_psa_aead_update(&operation->ctx.mbedtls_ctx, input, input_length,
                                   output, output_size, output_length);
}

static inline psa_status_t psa_driver_wrapper_aead_finish(
    psa_aead_operation_t *operation,
    uint8_t *ciphertext, size_t ciphertext_size, size_t *ciphertext_length,
    uint8_t *tag, size_t tag_size, size_t *tag_length) {
    return mbedtls_psa_aead_finish(&operation->ctx.mbedtls_ctx,
                                   ciphertext, ciphertext_size, ciphertext_length,
                                   tag, tag_size, tag_length);
}

/* Kein eigenes "verify" in der Software-Umsetzung (siehe Datei-
 * Kommentar in der Entwicklungshistorie) — mbedtls_psa_aead_finish()
 * liefert IMMER den berechneten Tag, egal ob ver- oder entschluesselt
 * wird. "Verify" ist deshalb hier: Tag berechnen, dann zeitkonstant
 * mit dem erwarteten Tag vergleichen (Standard-PSA-Muster fuer
 * Treiber ohne eigene native Verify-Operation). */
static inline psa_status_t psa_driver_wrapper_aead_verify(
    psa_aead_operation_t *operation,
    uint8_t *plaintext, size_t plaintext_size, size_t *plaintext_length,
    const uint8_t *tag, size_t tag_length) {
    uint8_t berechneter_tag[16];   /* groesster in unserer Cipher-Suite-Auswahl vorkommender Tag (16 Byte, AES-GCM/ChaCha20-Poly1305) */
    size_t berechnete_tag_laenge;

    if (tag_length > sizeof(berechneter_tag)) {
        return PSA_ERROR_INVALID_SIGNATURE;
    }

    psa_status_t status = mbedtls_psa_aead_finish(
        &operation->ctx.mbedtls_ctx,
        plaintext, plaintext_size, plaintext_length,
        berechneter_tag, sizeof(berechneter_tag), &berechnete_tag_laenge);
    if (status != PSA_SUCCESS) {
        return status;
    }

    if (berechnete_tag_laenge != tag_length ||
        mbedtls_ct_memcmp(berechneter_tag, tag, tag_length) != 0) {
        return PSA_ERROR_INVALID_SIGNATURE;
    }
    return PSA_SUCCESS;
}

static inline psa_status_t psa_driver_wrapper_aead_abort(
    psa_aead_operation_t *operation) {
    return mbedtls_psa_aead_abort(&operation->ctx.mbedtls_ctx);
}

/* ─── Asymmetrisch: Signieren/Verifizieren — Verzweigung RSA/ECC ───
 * Beide Algorithmusfamilien bringen gleich benannte Funktionspaare
 * mit (mbedtls_psa_rsa_xxx / mbedtls_psa_ecdsa_xxx) — hier nur
 * anhand des Schluesseltyps ausgewaehlt, kein echter Mehr-Treiber-
 * Dispatch. */
static inline psa_status_t psa_driver_wrapper_sign_hash(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *hash, size_t hash_length,
    uint8_t *signature, size_t signature_size, size_t *signature_length) {
    if (PSA_KEY_TYPE_IS_RSA(attributes->type)) {
        return mbedtls_psa_rsa_sign_hash(attributes, key_buffer, key_buffer_size,
                                         alg, hash, hash_length,
                                         signature, signature_size, signature_length);
    }
    if (PSA_KEY_TYPE_IS_ECC(attributes->type)) {
        return mbedtls_psa_ecdsa_sign_hash(attributes, key_buffer, key_buffer_size,
                                           alg, hash, hash_length,
                                           signature, signature_size, signature_length);
    }
    return PSA_ERROR_NOT_SUPPORTED;
}

static inline psa_status_t psa_driver_wrapper_verify_hash(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *hash, size_t hash_length,
    const uint8_t *signature, size_t signature_length) {
    if (PSA_KEY_TYPE_IS_RSA(attributes->type)) {
        return mbedtls_psa_rsa_verify_hash(attributes, key_buffer, key_buffer_size,
                                           alg, hash, hash_length,
                                           signature, signature_length);
    }
    if (PSA_KEY_TYPE_IS_ECC(attributes->type)) {
        return mbedtls_psa_ecdsa_verify_hash(attributes, key_buffer, key_buffer_size,
                                             alg, hash, hash_length,
                                             signature, signature_length);
    }
    return PSA_ERROR_NOT_SUPPORTED;
}

/* "Message"-Varianten: Nachricht erst hashen (mit dem in alg
 * codierten Hash-Algorithmus), dann wie sign_hash/verify_hash
 * weiter — Standardzusammensetzung, wenn ein Treiber (wie unserer)
 * keine eigene, kombinierte "Nachricht direkt signieren"-Operation
 * anbietet. */
static inline psa_status_t psa_driver_wrapper_sign_message(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *input, size_t input_length,
    uint8_t *signature, size_t signature_size, size_t *signature_length) {
    uint8_t hash[PSA_HASH_MAX_SIZE];
    size_t hash_length;
    psa_status_t status = mbedtls_psa_hash_compute(
        PSA_ALG_SIGN_GET_HASH(alg), input, input_length,
        hash, sizeof(hash), &hash_length);
    if (status != PSA_SUCCESS) {
        return status;
    }
    return psa_driver_wrapper_sign_hash(attributes, key_buffer, key_buffer_size,
                                        alg, hash, hash_length,
                                        signature, signature_size, signature_length);
}

static inline psa_status_t psa_driver_wrapper_verify_message(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *input, size_t input_length,
    const uint8_t *signature, size_t signature_length) {
    uint8_t hash[PSA_HASH_MAX_SIZE];
    size_t hash_length;
    psa_status_t status = mbedtls_psa_hash_compute(
        PSA_ALG_SIGN_GET_HASH(alg), input, input_length,
        hash, sizeof(hash), &hash_length);
    if (status != PSA_SUCCESS) {
        return status;
    }
    return psa_driver_wrapper_verify_hash(attributes, key_buffer, key_buffer_size,
                                          alg, hash, hash_length,
                                          signature, signature_length);
}

/* Unterbrechbare (interruptible) Signatur-/Verifikationsoperationen
 * — anders als bei den meisten anderen Gruppen hier KEINE eigene
 * Nachbildung noetig: mbedtls_psa_sign_hash_start()/_complete()/
 * _abort()/_get_num_ops() (und die verify-Entsprechungen) sind
 * bereits vollstaendig direkt in psa_crypto.c selbst implementiert
 * (nur fuer ECDSA, RSA braucht/hat keine Unterbrechbarkeit) — reine
 * Weiterleitung reicht. */
static inline psa_status_t psa_driver_wrapper_sign_hash_start(
    psa_sign_hash_interruptible_operation_t *operation,
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *hash, size_t hash_length) {
    psa_status_t status = mbedtls_psa_sign_hash_start(&operation->ctx.mbedtls_ctx,
                                                      attributes, key_buffer, key_buffer_size,
                                                      alg, hash, hash_length);
    if (status == PSA_SUCCESS) operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_sign_hash_complete(
    psa_sign_hash_interruptible_operation_t *operation,
    uint8_t *signature, size_t signature_size, size_t *signature_length) {
    return mbedtls_psa_sign_hash_complete(&operation->ctx.mbedtls_ctx,
                                          signature, signature_size, signature_length);
}

static inline psa_status_t psa_driver_wrapper_sign_hash_abort(
    psa_sign_hash_interruptible_operation_t *operation) {
    return mbedtls_psa_sign_hash_abort(&operation->ctx.mbedtls_ctx);
}

static inline uint32_t psa_driver_wrapper_sign_hash_get_num_ops(
    psa_sign_hash_interruptible_operation_t *operation) {
    return mbedtls_psa_sign_hash_get_num_ops(&operation->ctx.mbedtls_ctx);
}

static inline psa_status_t psa_driver_wrapper_verify_hash_start(
    psa_verify_hash_interruptible_operation_t *operation,
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *hash, size_t hash_length,
    const uint8_t *signature, size_t signature_length) {
    psa_status_t status = mbedtls_psa_verify_hash_start(&operation->ctx.mbedtls_ctx,
                                                        attributes, key_buffer, key_buffer_size, alg,
                                                        hash, hash_length, signature, signature_length);
    if (status == PSA_SUCCESS) operation->id = PSA_CRYPTO_MBED_TLS_DRIVER_ID;
    return status;
}

static inline psa_status_t psa_driver_wrapper_verify_hash_complete(
    psa_verify_hash_interruptible_operation_t *operation) {
    return mbedtls_psa_verify_hash_complete(&operation->ctx.mbedtls_ctx);
}

static inline psa_status_t psa_driver_wrapper_verify_hash_abort(
    psa_verify_hash_interruptible_operation_t *operation) {
    return mbedtls_psa_verify_hash_abort(&operation->ctx.mbedtls_ctx);
}

static inline uint32_t psa_driver_wrapper_verify_hash_get_num_ops(
    psa_verify_hash_interruptible_operation_t *operation) {
    return mbedtls_psa_verify_hash_get_num_ops(&operation->ctx.mbedtls_ctx);
}

/* ─── Asymmetrische Verschluesselung — nicht gebraucht (siehe Dateikopf) ─── */
static inline psa_status_t psa_driver_wrapper_asymmetric_encrypt(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *input, size_t input_length,
    const uint8_t *salt, size_t salt_length,
    uint8_t *output, size_t output_size, size_t *output_length) {
    (void) attributes; (void) key_buffer; (void) key_buffer_size; (void) alg;
    (void) input; (void) input_length; (void) salt; (void) salt_length;
    (void) output; (void) output_size; (void) output_length;
    return PSA_ERROR_NOT_SUPPORTED;
}

static inline psa_status_t psa_driver_wrapper_asymmetric_decrypt(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *input, size_t input_length,
    const uint8_t *salt, size_t salt_length,
    uint8_t *output, size_t output_size, size_t *output_length) {
    (void) attributes; (void) key_buffer; (void) key_buffer_size; (void) alg;
    (void) input; (void) input_length; (void) salt; (void) salt_length;
    (void) output; (void) output_size; (void) output_length;
    return PSA_ERROR_NOT_SUPPORTED;
}

/* ─── Schluesselverwaltung ─── */
static inline psa_status_t psa_driver_wrapper_import_key(
    const psa_key_attributes_t *attributes,
    const uint8_t *data, size_t data_length,
    uint8_t *key_buffer, size_t key_buffer_size,
    size_t *key_buffer_length, size_t *bits) {
    if (PSA_KEY_TYPE_IS_RSA(attributes->type)) {
        return mbedtls_psa_rsa_import_key(attributes, data, data_length,
                                          key_buffer, key_buffer_size,
                                          key_buffer_length, bits);
    }
    if (PSA_KEY_TYPE_IS_ECC(attributes->type)) {
        return mbedtls_psa_ecp_import_key(attributes, data, data_length,
                                          key_buffer, key_buffer_size,
                                          key_buffer_length, bits);
    }
    /* Symmetrische Schluessel (AES, ChaCha20, HMAC-Schluessel, ...)
     * werden unveraendert uebernommen — sie haben keine "Darstellung",
     * die erst geparst werden muesste, anders als RSA/ECC. */
    if (data_length > key_buffer_size) {
        return PSA_ERROR_BUFFER_TOO_SMALL;
    }
    memcpy(key_buffer, data, data_length);
    *key_buffer_length = data_length;
    *bits = PSA_BYTES_TO_BITS(data_length);
    return PSA_SUCCESS;
}

static inline psa_status_t psa_driver_wrapper_export_public_key(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size,
    uint8_t *data, size_t data_size, size_t *data_length) {
    if (PSA_KEY_TYPE_IS_RSA(attributes->type)) {
        return mbedtls_psa_rsa_export_public_key(attributes, key_buffer, key_buffer_size,
                                                 data, data_size, data_length);
    }
    if (PSA_KEY_TYPE_IS_ECC(attributes->type)) {
        return mbedtls_psa_ecp_export_public_key(attributes, key_buffer, key_buffer_size,
                                                 data, data_size, data_length);
    }
    return PSA_ERROR_NOT_SUPPORTED;
}

static inline psa_status_t psa_driver_wrapper_generate_key(
    const psa_key_attributes_t *attributes,
    const psa_custom_key_parameters_t *custom,
    const uint8_t *custom_data, size_t custom_data_length,
    uint8_t *key_buffer, size_t key_buffer_size, size_t *key_buffer_length) {
    (void) custom;
    if (PSA_KEY_TYPE_IS_RSA(attributes->type)) {
        return mbedtls_psa_rsa_generate_key(attributes, custom_data, custom_data_length,
                                            key_buffer, key_buffer_size, key_buffer_length);
    }
    if (PSA_KEY_TYPE_IS_ECC(attributes->type)) {
        return mbedtls_psa_ecp_generate_key(attributes,
                                            key_buffer, key_buffer_size, key_buffer_length);
    }
    /* Symmetrische Schluessel (z.B. ein zufaelliger AES-Schluessel) —
     * wir erzeugen bei unserer TLS-Nutzung keine symmetrischen
     * Schluessel direkt ueber psa_generate_key() (die kommen aus dem
     * TLS-Schluesselplan, nicht aus generate_key), aber der
     * Vollstaendigkeit halber: einfach Zufallsbytes. */
    if (key_buffer_size < PSA_BITS_TO_BYTES(attributes->bits)) {
        return PSA_ERROR_BUFFER_TOO_SMALL;
    }
    *key_buffer_length = PSA_BITS_TO_BYTES(attributes->bits);
    return psa_generate_random(key_buffer, *key_buffer_length);
}

/* Nur fuer "opaque" (extern/hardwaregestuetzte) Schluessel relevant —
 * siehe Dateikopf. Bei uns nie erreicht. */
static inline psa_status_t psa_driver_wrapper_export_key(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size,
    uint8_t *data, size_t data_size, size_t *data_length) {
    (void) attributes; (void) key_buffer; (void) key_buffer_size;
    (void) data; (void) data_size; (void) data_length;
    return PSA_ERROR_NOT_SUPPORTED;
}

static inline psa_status_t psa_driver_wrapper_copy_key(
    psa_key_attributes_t *attributes,
    const uint8_t *source_key, size_t source_key_length,
    uint8_t *target_key_buffer, size_t target_key_buffer_size,
    size_t *target_key_buffer_length) {
    (void) attributes; (void) source_key; (void) source_key_length;
    (void) target_key_buffer; (void) target_key_buffer_size; (void) target_key_buffer_length;
    return PSA_ERROR_NOT_SUPPORTED;
}

static inline psa_status_t psa_driver_wrapper_get_key_buffer_size(
    const psa_key_attributes_t *attributes, size_t *key_buffer_size) {
    (void) attributes; (void) key_buffer_size;
    return PSA_ERROR_NOT_SUPPORTED;
}

static inline psa_status_t psa_driver_wrapper_get_key_buffer_size_from_key_data(
    const psa_key_attributes_t *attributes,
    const uint8_t *data, size_t data_length, size_t *key_buffer_size) {
    (void) attributes; (void) data; (void) data_length; (void) key_buffer_size;
    return PSA_ERROR_NOT_SUPPORTED;
}

/* ─── Schluesselaustausch — nur ECDH (fuer X25519/ECDHE), kein FFDH ─── */
static inline psa_status_t psa_driver_wrapper_key_agreement(
    const psa_key_attributes_t *attributes,
    const uint8_t *key_buffer, size_t key_buffer_size, psa_algorithm_t alg,
    const uint8_t *peer_key, size_t peer_key_length,
    uint8_t *shared_secret, size_t shared_secret_size, size_t *shared_secret_length) {
    if (PSA_ALG_IS_ECDH(alg)) {
        return mbedtls_psa_key_agreement_ecdh(attributes, key_buffer, key_buffer_size,
                                              alg, peer_key, peer_key_length,
                                              shared_secret, shared_secret_size,
                                              shared_secret_length);
    }
    return PSA_ERROR_NOT_SUPPORTED;
}

/* ─── PAKE, XOF — nicht Teil unserer Cipher-Suite-Auswahl ─── */
static inline psa_status_t psa_driver_wrapper_pake_setup(
    psa_pake_operation_t *operation, const psa_crypto_driver_pake_inputs_t *inputs) {
    (void) operation; (void) inputs;
    return PSA_ERROR_NOT_SUPPORTED;
}
static inline psa_status_t psa_driver_wrapper_pake_output(
    psa_pake_operation_t *operation, psa_crypto_driver_pake_step_t step,
    uint8_t *output, size_t output_size, size_t *output_length) {
    (void) operation; (void) step; (void) output; (void) output_size; (void) output_length;
    return PSA_ERROR_NOT_SUPPORTED;
}
static inline psa_status_t psa_driver_wrapper_pake_input(
    psa_pake_operation_t *operation, psa_crypto_driver_pake_step_t step,
    const uint8_t *input, size_t input_length) {
    (void) operation; (void) step; (void) input; (void) input_length;
    return PSA_ERROR_NOT_SUPPORTED;
}
static inline psa_status_t psa_driver_wrapper_pake_get_shared_key(
    psa_pake_operation_t *operation,
    uint8_t *key_buffer, size_t key_buffer_size, size_t *key_buffer_length) {
    (void) operation; (void) key_buffer;
    (void) key_buffer_size; (void) key_buffer_length;
    return PSA_ERROR_NOT_SUPPORTED;
}
static inline psa_status_t psa_driver_wrapper_pake_abort(psa_pake_operation_t *operation) {
    (void) operation;
    return PSA_SUCCESS;
}

static inline psa_status_t psa_driver_wrapper_xof_setup(
    psa_xof_operation_t *operation, psa_algorithm_t alg) {
    (void) operation; (void) alg;
    return PSA_ERROR_NOT_SUPPORTED;
}
static inline psa_status_t psa_driver_wrapper_xof_set_context(
    psa_xof_operation_t *operation, const uint8_t *context, size_t context_length) {
    (void) operation; (void) context; (void) context_length;
    return PSA_ERROR_NOT_SUPPORTED;
}
static inline psa_status_t psa_driver_wrapper_xof_update(
    psa_xof_operation_t *operation, const uint8_t *input, size_t input_length) {
    (void) operation; (void) input; (void) input_length;
    return PSA_ERROR_NOT_SUPPORTED;
}
static inline psa_status_t psa_driver_wrapper_xof_output(
    psa_xof_operation_t *operation, uint8_t *output, size_t output_length) {
    (void) operation; (void) output; (void) output_length;
    return PSA_ERROR_NOT_SUPPORTED;
}
static inline psa_status_t psa_driver_wrapper_xof_abort(psa_xof_operation_t *operation) {
    (void) operation;
    return PSA_SUCCESS;
}

#endif /* PSA_CRYPTO_DRIVER_WRAPPERS_H */
