/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Starter der Linux-Schicht (Paket LINUX.PKG, Wurzel=Gemeinsam).
 *   MODUS_DEB: installiert ein .deb-Paket in die Linux-Wurzel (\LINUX.000): ar + tar aus BusyBox, keine Konfigurationsskripte.
 *   MODUS_SH : startet die Linux-Shell /bin/sh im Befehlsfenster.
 * Beide laufen in der Linux-Schicht und fassen nur das Linux-Abbild an, nichts von Win95OS selbst. */
#include <unistd.h>
#include <string.h>
#include <stdio.h>

#ifdef MODUS_DEB
static const char* skript =
"f=\"$1\"\n"
"[ -n \"$f\" ] || { echo 'Aufruf: .deb-Datei oeffnen (Explorer) oder: debinst <datei.deb>'; exit 1; }\n"
"[ -f \"$f\" ] || { echo \"Datei nicht gefunden: $f\"; exit 1; }\n"
"ent() { case \"$1\" in *.gz) gunzip -c;; *.xz|*.lzma) xz -dc;; *.bz2) bunzip2 -c;; *.zst) return 9;; *) cat;; esac; }\n"
"ar t \"$f\" >/tmp/deb.mitglieder 2>/dev/null || { echo 'Keine gueltige .deb-Datei (ar-Archiv erwartet).'; exit 1; }\n"
"d=$(grep '^data\\.tar' /tmp/deb.mitglieder | head -n 1)\n"
"c=$(grep '^control\\.tar' /tmp/deb.mitglieder | head -n 1)\n"
"[ -n \"$d\" ] || { echo 'Keine gueltige .deb-Datei: data.tar fehlt.'; exit 1; }\n"
"case \"$d\" in *.zst) echo 'Dieses Paket ist mit zstd gepackt (data.tar.zst). zstd wird noch nicht unterstuetzt.'; exit 2;; esac\n"
"mkdir -p /var/lib/win95os/deb\n"
"n=$(ar p \"$f\" \"$c\" 2>/dev/null | ent \"$c\" 2>/dev/null | tar -xO ./control 2>/dev/null)\n"
"p=$(echo \"$n\" | grep -m1 '^Package:' | sed 's/^Package: *//')\n"
"[ -n \"$p\" ] || p=$(basename \"$f\" .deb)\n"
"echo \"Installiere: $p\"\n"
"echo \"$n\" | grep -E '^(Version|Architecture|Depends):' | sed 's/^/  /'\n"
"echo \"Entpacke $d ... (bei grossen Paketen dauert das mehrere Minuten)\"\n"
"ar p \"$f\" \"$d\" | ent \"$d\" | tar -xv -C / >/var/lib/win95os/deb/$p.list 2>/tmp/deb.fehler\n"
"r=$?\n"
"if [ $r -ne 0 ]; then echo \"Fehler beim Entpacken (Code $r):\"; head -n 5 /tmp/deb.fehler; exit $r; fi\n"
"echo \"$(wc -l </var/lib/win95os/deb/$p.list) Eintraege nach / entpackt. Dateiliste: /var/lib/win95os/deb/$p.list\"\n"
"echo 'Hinweis: Konfigurationsskripte (postinst) und Abhaengigkeiten werden nicht ausgefuehrt/aufgeloest.'\n";
#endif

int main(int argc, char** argv) {
#ifdef MODUS_DEB
    char* a[] = { "sh", "-c", (char*)skript, "debinst", argc > 1 ? argv[1] : "", 0 };
    execv("/bin/sh", a);
#else
    (void)argc; (void)argv;
    char* a[] = { "sh", 0 };
    execv("/bin/sh", a);
#endif
    puts("Linux-Schicht: /bin/sh nicht gefunden. Das Linux-Abbild (LINUX.000 ...) fehlt auf C:\\.");
    return 1;
}
