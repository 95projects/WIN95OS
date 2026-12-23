/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Programme: Ton (Dez 2026).
 *
 * Die Hilfs-DLL (userlib/windows_helfer/ton.c) setzt WASAPI, waveOut, PlaySound, DirectSound und XAudio2 um und
 * spielt ueber w95k_Ton(op, a, b, c). Jeder Kanal ist ein Tonkanal des Programms (tonkanal.c): er gehoert dem
 * Windows-Prozess, andere Programme koennen ihn nicht beschreiben, beim Programmende wird er frei.
 *
 * Alle Aufrufe kehren sofort zurueck (der Aufruf haelt die Kernel-Sperre). Schreiben nimmt nur so viel an, wie ohne
 * Warten in den Ring passt; das Warten erledigt die DLL in ihrem eigenen Thread.
 *
 *  op 0  verfuegbar            -> 1 = Tonhardware da
 *  op 1  oeffnen(rate, kanaele) -> Handle > 0, sonst Fehler < 0 (TK_E_*)
 *  op 2  schreiben(h, zeiger, bytes) -> angenommene Bytes (ganze Frames, 16 Bit), < 0 Fehler
 *  op 3  wartend(h)            -> Frames, die noch im Ring auf das Abspielen warten
 *  op 4  lautstaerke(h, prozent)
 *  op 5  schliessen(h, sofort)
 *  op 6  systemlautstaerke(prozent oder -1 = nur lesen) -> aktuelle Systemlautstaerke 0-100
 *  op 7  name(puffer, max)     -> Name der Tonhardware (ANSI), Laenge
 *  op 8  systemklang(nr)       -> 0 Start, 1 Herunterfahren, 2 Fehler, 3 Warnung, 4 Papierkorb, 5 Menue (Klangschema)
 */
#include "windows_abi.h"
#include "tonkanal.h"
#include "audio.h"
#include "audio_mix.h"
#include "systemklaenge.h"
#include "string.h"

uint64_t f_w95k_Ton(struct w_proz* w, struct interrupt_frame* f) {
    int op = (int)P1;
    int64_t a = (int64_t)P2, b = (int64_t)P3, c = (int64_t)P4;
    if (w->pe32) { a = (int32_t)a; c = (uint32_t)c; }
    switch (op) {
        case 0: return audio_verfuegbar() ? 1 : 0;
        case 1: {
            if (a < 4000 || a > 96000 || (b != 1 && b != 2)) return (uint64_t)(int64_t)TK_E_KEINE_HW;
            return (uint64_t)(int64_t)tonkanal_oeffnen((uint32_t)a, (int)b);
        }
        case 2: {
            uint32_t rate; int kan;
            if (tonkanal_format((int)a, &rate, &kan) != 0) return (uint64_t)(int64_t)TK_E_HANDLE;
            int frei = tonkanal_frei((int)a);
            if (frei < 0) return (uint64_t)(int64_t)frei;
            uint64_t fb = (uint64_t)kan * 2;
            uint64_t n = (uint64_t)c; if (n > (uint64_t)frei) n = (uint64_t)frei;
            n -= n % fb;
            if (!n) return 0;
            if (!w_uok(w, (uint64_t)b, n)) return (uint64_t)(int64_t)TK_E_KEINE_HW;
            uint8_t zw[1024];   /* Kernel-Zwischenpuffer: tonkanal_schreiben erwartet Kernel-Speicher */
            uint64_t fertig = 0;
            while (fertig < n) {
                uint64_t k = n - fertig; if (k > sizeof zw) k = sizeof zw;
                k -= k % fb;
                memcpy(zw, (const void*)((uint64_t)b + fertig), k);
                if (tonkanal_schreiben((int)a, zw, (uint32_t)k) != 0) break;
                fertig += k;
            }
            return fertig;
        }
        case 3: {
            uint32_t rate; int kan;
            if (tonkanal_format((int)a, &rate, &kan) != 0) return 0;
            int frei = tonkanal_frei((int)a);
            if (frei < 0) return 0;
            int frames = AMX_RING - frei / (kan * 2);
            return frames > 0 ? (uint64_t)frames : 0;
        }
        case 4: return (uint64_t)(int64_t)tonkanal_lautstaerke((int)a, (int)b);
        case 5: return (uint64_t)(int64_t)tonkanal_schliessen((int)a, (int)b);
        case 6:
            if (a >= 0 && a <= 100 && audio_verfuegbar()) audio_set_volume((uint8_t)a);
            return audio_get_volume();
        case 7: {
            if (!b) return 0;
            int max = (int)b; if (max > 128) max = 128;
            if (!w_uok(w, (uint64_t)a, (uint64_t)max)) return 0;
            const char* n = audio_verfuegbar() ? audio_backend_name() : "";
            int i = 0; while (n[i] && i < max - 1) { ((char*)a)[i] = n[i]; i++; }
            ((char*)a)[i] = 0;
            return (uint64_t)i;
        }
        case 8:
            if (a >= 0 && a < SYSTEMKLANG_ANZAHL && audio_verfuegbar()) systemklang_abspielen_async((enum systemklang_ereignis)a);
            return 0;
    }
    return (uint64_t)(int64_t)TK_E_KEINE_HW;
}
