#ifndef VP9_H
#define VP9_H

#include <stdint.h>

/*
 * Win95OS - VP9-Decoder (eigene Umsetzung nach dem VP9-Bitstrom, Verhalten bitgenau wie libvpx).
 *
 * Umfang: Profil 0 (8 Bit, 4:2:0), Key-, Inter- und Intra-only-Bilder, alle Blockgroessen, Transformationen
 * 4x4..32x32 (DCT/ADST, verlustfrei WHT), Segmentierung, Kacheln, zusammengesetzte Vorhersage, Schleifenfilter,
 * Wahrscheinlichkeitsanpassung, Superframes, show_existing_frame.
 * Nicht enthalten (wird ehrlich als Fehler gemeldet): Referenzbilder mit anderer Groesse (skalierte Vorhersage),
 * Profile 1..3 (4:4:4, 4:2:2, 10/12 Bit).
 *
 * Keine Gleitkommazahlen, kein SSE (der Kernel baut mit -mno-sse).
 */

struct vp9_ctx;

struct vp9_bild {
    const uint8_t* y; const uint8_t* u; const uint8_t* v;
    int breite, hoehe;          /* sichtbare Groesse */
    int stride_y, stride_c;
    uint32_t serial;            /* laufende Nummer des gezeigten Bildes */
};

enum vp9_fehler {
    VP9_OK = 0,
    VP9_F_SYNTAX = 1,           /* kaputter Datenstrom */
    VP9_F_NICHT_UNTERSTUETZT,   /* siehe vp9_fehlertext() */
    VP9_F_SPEICHER,
};

struct vp9_ctx* vp9_neu(void);
void vp9_frei(struct vp9_ctx* c);
void vp9_zuruecksetzen(struct vp9_ctx* c);      /* z.B. nach einem Sprung: auf das naechste Schluesselbild warten */

/* Ein WebM-Block: ein Bild oder ein Superframe (mehrere Bilder). Gezeigte Bilder landen in der Ausgabe-Warteschlange. */
int vp9_sample(struct vp9_ctx* c, const uint8_t* d, int n);
/* Naechstes gezeigtes Bild (1 = ja). Der Zeiger bleibt bis zum naechsten vp9_sample()/vp9_ausgabe() gueltig. */
int vp9_ausgabe(struct vp9_ctx* c, struct vp9_bild* out);

int vp9_breite(const struct vp9_ctx* c);
int vp9_hoehe(const struct vp9_ctx* c);
int vp9_letzter_fehler(const struct vp9_ctx* c);
const char* vp9_fehlertext(const struct vp9_ctx* c);

#endif
