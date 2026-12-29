/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ausfuehren.h"
#include "richtlinien.h"
#include "diskpart.h"
#include "cursor.h"
#include "widgets.h"
#include "keyboard.h"
#include "shell.h"
#include "schutz.h"
#include "batch.h"
int qjs_selbsttest(const char* src, char* out, int max);
#include "wm.h"
#include "vfs.h"
#include "sprache.h"
#include "display.h"
#include "timer.h"
#include "elf.h"
#include "programme.h"
#include "framebuffer.h"
#include "font.h"
#include "string.h"
#include "console.h"
#include "config.h"
#include "konten.h"
#include "fat32.h"
#include "version.h"
#include "netdev.h"
#include "ip.h"
#include "icmp.h"
#include "dns.h"
#include "ip6.h"
#include "tcp.h"
#include "http.h"
#include "vorlader.h"
#include "netzwerkordner.h"
#include "netzlw.h"
#include "tls.h"
#include "netbench.h"
#include "heap.h"
#include "dhcp.h"
#include "eth.h"
#include "wlan80211.h"
#include "blockdev.h"
#include "mkfs_fat32.h"
#include "installer.h"
#include "installer_copy.h"
#include "installer_boot.h"
#include "serial.h"
#include "update.h"
#include "crc32.h"
#include "hardwarebericht.h"
#include "ssd_zustand.h"
#include "usb.h"
#include "update_signatur.h"
#include "audio.h"
#include "wav.h"

/*
 * Eingabeaufforderung — Win95 CMD.EXE Style
 *
 * Schwarzer Hintergrund, weiße Schrift.
 * Prompt: "C:\PFAD>"
 */

#define SHELL_COLS    200   /* Zeilenlaenge im Speicher = groesste Fensterbreite in Zeichen */
#define SHELL_START_COLS 80 /* Fenstergroesse beim Oeffnen */
#define SHELL_START_ROWS 25
/* Dez 2026: Sichtbare Breite/Hoehe folgen dem Fenster (Maximieren, Ziehen) - vorher fest 80x25, maximiert blieb der Rest leer.
 * Umgebrochen wird an der aktuellen Breite; bereits geschriebene Zeilen werden nicht neu umgebrochen. */
static int shell_breite = SHELL_START_COLS;
static int shell_hoehe = SHELL_START_ROWS;
#define SHELL_ROWS shell_hoehe
#define SHELL_HISTORY_ROWS 500   /* echter Ruecklauf-Speicher — vorher
    * gab es GAR KEINE Historie: sobald eine Zeile ueber den
    * sichtbaren Bereich hinausging, wurde sie in shell_scroll() fest
    * verworfen. Jetzt bleibt alles bis zu dieser Grenze erhalten,
    * ansehbar per Bild-Auf/-Ab (siehe shell_event()). */
#define SHELL_BUF_SIZE (SHELL_COLS * SHELL_ROWS)
#define CMD_MAX_LEN   256

static int shell_win_id = -1;
WM_ID_REG(shell_win_id)

/* Textbuffer (Zeichen + Farbe wäre besser, aber für Phase 3 reicht ASCII) */
static char screen[SHELL_HISTORY_ROWS][SHELL_COLS];
static int  cursor_col = 0;
static int  cursor_row = 0;
/* Oberste SICHTBARE Zeile — normalerweise folgt sie automatisch dem
 * Ende (auto_folgen=1); sobald der Nutzer per Bild-Auf zurueckblaettert,
 * bleibt sie stehen, bis er wieder ganz unten ankommt. */
static int  view_top = 0;
static int  auto_folgen = 1;

/* Markierung in der Ausgabe (Zellen als Zeile*SHELL_COLS+Spalte; nur fuer das Fenster sel_win) */
static int sel_win = -1, sel_anker = 0, sel_ende = 0, sel_da = 0;
static int ko_x0, ko_y0;   /* Ursprung des Textbereichs beim letzten Zeichnen */

/* Kommandozeile */
static char cmd_buf[CMD_MAX_LEN];
static int  cmd_len = 0;

/* Aktuelles Verzeichnis */
static char current_path[260] = "C:\\";
static char lw_pfad[26][260];   /* zuletzt benutzter Ordner je Laufwerk (A..Z) */

/* Vorwaertsdeklaration — Definition weiter unten, aber cmd_type
 * (die es frueher braucht) hatte vorher eine eigene, doppelte und
 * verkettungs-kaputte Kopie derselben Logik statt diese Funktion zu
 * benutzen. Jetzt einheitlich. */
static void pfad_bauen(const char* name, char* out);
static void text_kopie(char* d, int max, const char* s);
int shell_befehle2(const char* cmd, const char* arg);

/* ─── Textausgabe im Shell-Fenster ─── */

static void shell_scroll(void) {
    if (cursor_row >= SHELL_HISTORY_ROWS) {
        int verschieben = SHELL_HISTORY_ROWS / 3;
        for (int r = 0; r < SHELL_HISTORY_ROWS - verschieben; r++) {
            memcpy(screen[r], screen[r + verschieben], SHELL_COLS);
        }
        for (int r = SHELL_HISTORY_ROWS - verschieben; r < SHELL_HISTORY_ROWS; r++) {
            memset(screen[r], 0, SHELL_COLS);
        }
        cursor_row -= verschieben;
        sel_anker -= verschieben * SHELL_COLS; sel_ende -= verschieben * SHELL_COLS;
        if (sel_anker < 0 || sel_ende < 0) sel_da = 0;
        view_top -= verschieben;
        if (view_top < 0) view_top = 0;
    }
    memset(screen[cursor_row], 0, SHELL_COLS);

    if (auto_folgen) {
        view_top = cursor_row - SHELL_ROWS + 1;
        if (view_top < 0) view_top = 0;
    }
}

static void shell_putchar(char c) {
    if (c == '\n') {
        cursor_col = 0;
        cursor_row++;
        shell_scroll();
    } else if (c == '\r') {
        cursor_col = 0;
    } else if (c == '\b') {
        if (cursor_col > 0) {
            cursor_col--;
            screen[cursor_row][cursor_col] = ' ';
        }
    } else {
        if (cursor_col < shell_breite) {
            screen[cursor_row][cursor_col] = c;
            cursor_col++;
        }
        if (cursor_col >= shell_breite) {
            cursor_col = 0;
            cursor_row++;
            shell_scroll();
        }
    }
}

/* Haengt t an buf[pos..] an, mit Grenzpruefung — fuer die
 * Warnstufen-Dialogtexte in cmd_echo(). Gibt die neue Position
 * zurueck (fuer weitere Aufrufe hintereinander). */
static int text_an(char* buf, int pos, const char* t, int max) {
    while (*t && pos < max - 1) buf[pos++] = *t++;
    buf[pos] = 0;
    return pos;
}

/* Fehlerlevel fuer Batchdateien: es gibt keine Rueckgabewerte der
 * eingebauten Befehle, daher erkennt shell_print() typische Fehlertexte.
 * Ehrlich: das ist eine Naeherung, kein echter Exitcode. */
int shell_errorlevel = 0;
static const char* const fehler_phrasen[] = {
    "nicht gefunden", "Fehler", "fehlgeschlagen", "konnte nicht", "Konnte nicht",
    "existiert bereits", "kein bekannter", "Syntax:", "Abgebrochen", "nicht genug", 0
};
static int sh_enthaelt(const char* h, const char* n) {
    for (; *h; h++) {
        int i = 0;
        while (n[i] && h[i] == n[i]) i++;
        if (!n[i]) return 1;
    }
    return 0;
}

static void shell_print(const char* str) {
    for (int i = 0; fehler_phrasen[i]; i++)
        if (sh_enthaelt(str, fehler_phrasen[i])) { shell_errorlevel = 1; break; }
    while (*str) shell_putchar(*str++);
}

static void shell_print_line(const char* str) {
    shell_print(str);
    shell_putchar('\n');
}

static int diskpart_aktiv = 0;

/* Mehrere Eingabeaufforderungen (bis SHELL_MAX_FENSTER): Die Globalen oben
 * gehoeren immer zum AKTIVEN Fenster (shell_win_id). Beim Wechsel (Ereignis
 * oder Zeichnen eines anderen Fensters) wird der Zustand in den Slot des
 * bisher aktiven Fensters gesichert und der des neuen geladen. */
#define SHELL_MAX_FENSTER 4
struct shell_slot {
    int  win;                      /* -1 = frei */
    char screen[SHELL_HISTORY_ROWS][SHELL_COLS];
    int  cursor_col, cursor_row, view_top, auto_folgen, cmd_len, diskpart_aktiv, breite, hoehe;
    char cmd_buf[CMD_MAX_LEN];
    char current_path[260];
    char lw_pfad[26][260];
};
static struct shell_slot shell_slots[SHELL_MAX_FENSTER];
static int shell_slots_init = 0;
static int shell_aktiv_slot = -1;

static void shell_slots_pruefen(void) {
    if (shell_slots_init) return;
    for (int i = 0; i < SHELL_MAX_FENSTER; i++) shell_slots[i].win = -1;
    shell_slots_init = 1;
}
static void shell_slot_sichern(int i) {
    struct shell_slot* o = &shell_slots[i];
    memcpy(o->screen, screen, sizeof screen);
    o->cursor_col = cursor_col; o->cursor_row = cursor_row;
    o->view_top = view_top; o->auto_folgen = auto_folgen;
    o->cmd_len = cmd_len; o->diskpart_aktiv = diskpart_aktiv; o->breite = shell_breite; o->hoehe = shell_hoehe;
    memcpy(o->cmd_buf, cmd_buf, sizeof cmd_buf);
    memcpy(o->current_path, current_path, sizeof current_path);
    memcpy(o->lw_pfad, lw_pfad, sizeof lw_pfad);
}
static void shell_slot_laden(int i) {
    struct shell_slot* o = &shell_slots[i];
    memcpy(screen, o->screen, sizeof screen);
    cursor_col = o->cursor_col; cursor_row = o->cursor_row;
    view_top = o->view_top; auto_folgen = o->auto_folgen;
    cmd_len = o->cmd_len; diskpart_aktiv = o->diskpart_aktiv;
    shell_breite = o->breite ? o->breite : SHELL_START_COLS; shell_hoehe = o->hoehe ? o->hoehe : SHELL_START_ROWS;
    memcpy(cmd_buf, o->cmd_buf, sizeof cmd_buf);
    memcpy(current_path, o->current_path, sizeof current_path);
    memcpy(lw_pfad, o->lw_pfad, sizeof lw_pfad);
}
/* Fenster id zum aktiven machen (Zustand umladen). Liefert den Slot oder -1. */
static int shell_umschalten(int id) {
    shell_slots_pruefen();
    int ziel = -1;
    for (int i = 0; i < SHELL_MAX_FENSTER; i++) if (shell_slots[i].win == id) ziel = i;
    if (ziel < 0) return -1;
    if (ziel != shell_aktiv_slot) {
        if (shell_aktiv_slot >= 0 && shell_slots[shell_aktiv_slot].win >= 0)
            shell_slot_sichern(shell_aktiv_slot);
        shell_slot_laden(ziel);
        shell_aktiv_slot = ziel;
    }
    shell_win_id = id;
    return ziel;
}
/* Fenster wurde geschlossen: Slot frei; ein anderes offenes Fenster wird aktiv. */
static void shell_fenster_weg(int id) {
    shell_slots_pruefen();
    for (int i = 0; i < SHELL_MAX_FENSTER; i++) if (shell_slots[i].win == id) {
        shell_slots[i].win = -1;
        if (shell_aktiv_slot == i) shell_aktiv_slot = -1;
    }
    shell_win_id = -1;
    for (int i = 0; i < SHELL_MAX_FENSTER; i++) if (shell_slots[i].win >= 0) {
        shell_umschalten(shell_slots[i].win);
        break;
    }
}

/* Ausgabe fuer das Partitionswerkzeug (diskpart_backend.h) */
void dpb_puts(const char* t) { shell_print(t); }

static void shell_print_prompt(void) {
    if (diskpart_aktiv) { shell_print(dp_prompt()); return; }
    shell_print(current_path);
    shell_putchar('>');
}

/* ─── Befehle ─── */

static void warntest_ende(int ok) {
    shell_print_line(ok ? "Warntest: bestaetigt (oder Stufe abgeschaltet)." : "Warntest: abgebrochen.");
}

static void cmd_help(void) {
    shell_print_line("Befehle (Gross/klein egal, Bild hoch/runter blaettert):");
    shell_print_line("Dateien und Ordner");
    shell_print_line("  dir [pfad\\*.txt] [/a]  cd <pfad>  cd ..  cd \\   Inhalt zeigen ([H]/[S] = Attribut), Ordner wechseln");
    shell_print_line("  <laufwerk>:             Laufwerk wechseln, z.B. D:");
    shell_print_line("  tree [pfad]             Ordnerbaum");
    shell_print_line("  type <datei>            Datei anzeigen");
    shell_print_line("  find \"text\" <datei>     Zeilen mit dem Text (auch: findstr)");
    shell_print_line("  copy <a> <b>  ren <a> <b>  del <datei>   kopieren, umbenennen, loeschen");
    shell_print_line("  move <a> <b>  attrib [+r|-r +h|-h +s|-s +a|-a] <datei>   verschieben, Attribute");
    shell_print_line("  mkdir <ordner>  rmdir [/s] <ordner>     Ordner anlegen/entfernen (md, rd)");
    shell_print_line("  echo <text> > <datei>   Text in Datei schreiben");
    shell_print_line("  trim <laufwerk>         SSD: freie Bereiche melden (TRIM), wie Festplattenverwaltung > Optimieren");
    shell_print_line("Programme und System");
    shell_print_line("  run <name>  start <name>   Programm, Datei oder Ordner oeffnen (Win+R)");
    shell_print_line("  name.bat | name.cmd     Batchdatei ausfuehren (Hilfe: Batchdateien)");
    shell_print_line("  pkg <datei.pkg>         Programmpaket installieren");
    shell_print_line("  linux <programm>        Linux-Programm starten (Wurzel: \\LINUX)");
    shell_print_line("  tasklist  taskkill <nr|name>   Tasks zeigen / beenden");
    shell_print_line("  taskmgr | tasks         Task-Manager");
    shell_print_line("  shutdown /s /r /l /h [/t sek]  aus, neu, abmelden, Standby");
    shell_print_line("  shutdown /a             geplantes Herunterfahren abbrechen");
    shell_print_line("  systeminfo  mem  uptime  whoami  ver   Systemangaben");
    shell_print_line("  date [JJJJ-MM-TT]  time [HH:MM[:SS]]   Datum/Uhrzeit zeigen oder setzen");
    shell_print_line("  time /sync              Uhr ueber das Internet stellen");
    shell_print_line("  update pruefen|einspielen <ordner|url>   Updates mit Signaturpruefung");
    shell_print_line("  95get suche|install|entfernen|liste|aktualisieren   Programme holen (95get hilfe)");
    shell_print_line("  diskpart                Partitionswerkzeug");
    shell_print_line("  mode [nr]               Aufloesung anzeigen/waehlen");
    shell_print_line("Hardware");
    shell_print_line("  hardwarebericht         C:\\WIN95OS\\Hardware.log neu schreiben");
    shell_print_line("  ssdzustand              NVMe-Gesundheit (Temperatur, Abnutzung)");
    shell_print_line("  usbzustand              USB-Ports, Geraete, Hot-Plug (auch in WIN95OS\\USB.log)");
    shell_print_line("  cpubench                Rechenleistung messen");
    shell_print_line("Netzwerk");
    shell_print_line("  ipconfig [ip maske gw] | ipconfig dhcp | dhcp   IP-Konfiguration");
    shell_print_line("  ping <ip>  nslookup <name>   Erreichbarkeit, Namensaufloesung");
    shell_print_line("  wget <url> [datei]      per HTTP/HTTPS laden (speichern bis 32 MB)");
    shell_print_line("  netzzustand             TCP-Verbindungen und Zaehler (bei Netzproblemen)");
    shell_print_line("  wlan scan | connect <ssid> | connect-wpa2 <ssid> <kennwort>");
    shell_print_line("  netuse                  Netzlaufwerk verbinden / trennen");
    shell_print_line("  netzfreigabe  tlsserver   Netzwerkfreigabe, TLS-Testserver");
    shell_print_line("  tcptest  netbench  httpbench  httppar   Messungen");
    shell_print_line("Fuer Entwickler");
    shell_print_line("  js <ausdruck>           JavaScript auswerten");
    shell_print_line("  preempt on|off  progkern auto|bsp  gfxpuffer on|off");
    shell_print_line("  cfgtest kontentest tontest kopietest boottest rawdir warntest <1-6>");
    shell_print_line("Eingabeaufforderung");
    shell_print_line("  cls  help  ?  exit      loeschen, Hilfe, Fenster schliessen");
}

static void cmd_ver(void) {
    shell_print_line("");
    shell_print("Win95OS [Version ");
    shell_print(WIN95OS_VERSION);
    shell_print_line("]");
    shell_print_line(WIN95OS_PHASE);
    shell_print_line("Browser, JavaScript, Video, WLAN, Bluetooth, PDF, E-Mail, Batchdateien");
    shell_print_line("(C) 2026 Win95OS Project");
    shell_print_line("");
}

static void cmd_cls(void) {
    memset(screen, 0, sizeof(screen));
    cursor_col = 0;
    cursor_row = 0;
    view_top = 0;
    auto_folgen = 1;
}

/* Platzhalter * und ? (ohne Gross-/Kleinschreibung), wie bei dir *.TXT */
static int sh_muster(const char* m, const char* n) {
    while (*m) {
        if (*m == '*') {
            while (*m == '*') m++;
            if (!*m) return 1;
            for (; *n; n++) if (sh_muster(m, n)) return 1;
            return 0;
        }
        char x = *m, y = *n;
        if (!y) return 0;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != '?' && x != y) return 0;
        m++; n++;
    }
    return *n == 0;
}

static void sh_zahl_punkte(uint64_t v, char* out) {   /* 1.234.567 (englisch 1,234,567) */
    char t[32]; int n = 0, g = 0; char trenner = sprache_englisch() ? ',' : '.';
    do { if (g == 3) { t[n++] = trenner; g = 0; } t[n++] = (char)('0' + v % 10); v /= 10; g++; } while (v);
    for (int i = 0; i < n; i++) out[i] = t[n - 1 - i];
    out[n] = 0;
}

static void cmd_dir(const char* pfad_arg) {
    /* Ohne Argument: aktuelles Verzeichnis. Mit Argument: darin auflisten, ohne current_path zu aendern.
     * Nov 2026: Platzhalter im letzten Teil (dir D:\Fotos\*.JPG), Groessen mit 64 Bit (exFAT-Dateien ueber 4 GB),
     * Datum/Uhrzeit, Summe der Bytes und freier Platz. */
    char zielpfad[260], muster[260] = "", arg_kopie[260];
    int alle = 0;   /* "/a" wird angenommen (Windows-Gewohnheit), aendert aber nichts: Win95OS zeigt immer alles */
    if (pfad_arg) {
        int k = 0;
        for (int i = 0; pfad_arg[i] && k < 259; i++) {
            if (pfad_arg[i] == '/' && (pfad_arg[i + 1] == 'a' || pfad_arg[i + 1] == 'A') && (pfad_arg[i + 2] == 0 || pfad_arg[i + 2] == ' ')) { alle = 1; i++; continue; }
            arg_kopie[k++] = pfad_arg[i];
        }
        while (k > 0 && arg_kopie[k - 1] == ' ') k--;
        arg_kopie[k] = 0;
        { int a = 0; while (arg_kopie[a] == ' ') a++; if (a) memmove(arg_kopie, arg_kopie + a, (size_t)(k - a + 1)); }
        pfad_arg = arg_kopie;
    }
    if (pfad_arg && pfad_arg[0]) {
        pfad_bauen(pfad_arg, zielpfad);
    } else {
        int len = strlen(current_path);
        if (len >= (int)sizeof(zielpfad)) len = sizeof(zielpfad) - 1;
        memcpy(zielpfad, current_path, len);
        zielpfad[len] = 0;
    }
    {   int schnitt = -1, platzh = 0;
        for (int i = 0; zielpfad[i]; i++) { if (zielpfad[i] == '\\') { schnitt = i; platzh = 0; } else if (zielpfad[i] == '*' || zielpfad[i] == '?') platzh = 1; }
        if (platzh && schnitt >= 0) {
            text_kopie(muster, sizeof muster, zielpfad + schnitt + 1);
            zielpfad[schnitt + 1] = 0;
            if (schnitt > 2) zielpfad[schnitt] = 0;   /* "C:\" bleibt, "C:\A\" -> "C:\A" */
        }
    }

    int dh = vfs_opendir(zielpfad);
    if (dh < 0 && !muster[0]) {   /* "dir D:\A\DATEI.TXT": die eine Datei zeigen (wie Windows) */
        struct vfs_dirent st; int schnitt = -1;
        for (int i = 0; zielpfad[i]; i++) if (zielpfad[i] == '\\') schnitt = i;
        if (schnitt >= 0 && vfs_stat(zielpfad, &st) == 0 && !(st.attributes & VFS_ATTR_DIRECTORY)) {
            text_kopie(muster, sizeof muster, zielpfad + schnitt + 1);
            zielpfad[schnitt + 1] = 0;
            if (schnitt > 2) zielpfad[schnitt] = 0;
            alle = 1;
            dh = vfs_opendir(zielpfad);
        }
    }

    if (dh < 0) {
        shell_print_line(tr("Verzeichnis von "));
        shell_print_line(zielpfad);
        shell_print_line("");
        shell_print_line(tr("  (Verzeichnis nicht gefunden oder kein Dateisystem)"));
        shell_print_line("");
        return;
    }

    shell_print(tr(" Verzeichnis von "));
    shell_print(zielpfad);
    if (muster[0]) { if (zielpfad[strlen(zielpfad) - 1] != '\\') shell_print("\\"); shell_print(muster); }
    shell_print_line("");
    shell_print_line("");

    struct vfs_dirent entry;
    int dateien = 0, ordner = 0;
    uint64_t summe = 0;

    while (vfs_readdir(dh, &entry) == 0) {
        if (muster[0] && !sh_muster(muster, entry.name)) continue;
        char z[48]; int k = 0;
        /* Datum TT.MM.JJJJ  HH:MM */
        if (entry.date) {
            int t = entry.date & 31, m = (entry.date >> 5) & 15, j = 1980 + (entry.date >> 9);
            int h = entry.time >> 11, mi = (entry.time >> 5) & 63;
            z[k++] = (char)('0' + t / 10); z[k++] = (char)('0' + t % 10); z[k++] = '.';
            z[k++] = (char)('0' + m / 10); z[k++] = (char)('0' + m % 10); z[k++] = '.';
            z[k++] = (char)('0' + j / 1000); z[k++] = (char)('0' + j / 100 % 10); z[k++] = (char)('0' + j / 10 % 10); z[k++] = (char)('0' + j % 10);
            z[k++] = ' '; z[k++] = ' ';
            z[k++] = (char)('0' + h / 10); z[k++] = (char)('0' + h % 10); z[k++] = ':';
            z[k++] = (char)('0' + mi / 10); z[k++] = (char)('0' + mi % 10);
        } else { for (int i = 0; i < 17; i++) z[k++] = ' '; }
        z[k++] = ' '; z[k++] = ' ';
        if (entry.attributes & VFS_ATTR_DIRECTORY) {
            const char* d = "<DIR>          ";
            for (int i = 0; d[i]; i++) z[k++] = d[i];
            ordner++;
        } else {
            uint64_t g = entry.groesse ? entry.groesse : entry.size;
            char zs[32]; sh_zahl_punkte(g, zs);
            int l = (int)strlen(zs);
            for (int i = 0; i < 14 - l; i++) z[k++] = ' ';
            for (int i = 0; zs[i]; i++) z[k++] = zs[i];
            z[k++] = ' ';
            summe += g;
            dateien++;
        }
        z[k] = 0;
        shell_print(z);
        if (entry.attributes & 0x06) {   /* versteckt/System: angezeigt wie alles andere, nur gekennzeichnet */
            shell_print(entry.name);
            shell_print_line((entry.attributes & 0x06) == 0x06 ? "  [H S]" : (entry.attributes & 0x02) ? "  [H]" : "  [S]");
        } else shell_print_line(entry.name);
    }
    (void)alle;

    vfs_closedir(dh);

    char num[32], zs[32], zeile[96];
    sh_zahl_punkte((uint64_t)dateien, num); sh_zahl_punkte(summe, zs);
    text_kopie(zeile, sizeof zeile, "          ");
    {   int k = (int)strlen(zeile);
        for (int i = 0; num[i] && k < 90; i++) zeile[k++] = num[i];
        const char* t = tr(" Datei(en)  "); for (int i = 0; t[i] && k < 90; i++) zeile[k++] = t[i];
        for (int i = 0; zs[i] && k < 90; i++) zeile[k++] = zs[i];
        t = tr(" Bytes"); for (int i = 0; t[i] && k < 90; i++) zeile[k++] = t[i];
        zeile[k] = 0; }
    shell_print_line("");
    shell_print_line(zeile);
    uint64_t frei = 0;
    sh_zahl_punkte((uint64_t)ordner, num);
    text_kopie(zeile, sizeof zeile, "          ");
    {   int k = (int)strlen(zeile);
        for (int i = 0; num[i] && k < 90; i++) zeile[k++] = num[i];
        const char* t = tr(" Verzeichnis(se)"); for (int i = 0; t[i] && k < 90; i++) zeile[k++] = t[i];
        if (vfs_platz_fuer_pfad(zielpfad, &frei) == 0) {
            sh_zahl_punkte(frei, zs);
            zeile[k++] = ' '; zeile[k++] = ' ';
            for (int i = 0; zs[i] && k < 90; i++) zeile[k++] = zs[i];
            t = tr(" Bytes frei"); for (int i = 0; t[i] && k < 90; i++) zeile[k++] = t[i];
        }
        zeile[k] = 0; }
    shell_print_line(zeile);
}

/* Testbefehl fuer das Einstellungsdatei-Format (Phase 6, Schritt 5).
 * Schreibt eine Testdatei, laedt sie in einer FRISCHEN Struktur neu
 * ein (nicht dieselbe, mit der geschrieben wurde — sonst wuerde ein
 * Bug beim Schreiben unbemerkt bleiben, weil man nur den Speicher
 * zurueckliest statt wirklich von der Platte), und gibt alle
 * Eintraege aus. Kein Fenster noetig — bewusst ueber die Shell
 * testbar gehalten, siehe WIN95OS_KONTEXT-6.md. */
static void cmd_cfgtest(void) {
    const char* pfad = "C:\\CFGTEST.DAT";

    struct config_datei schreiben;
    schreiben.anzahl = 0;
    config_setzen(&schreiben, "NAME", "Quadrat");
    config_setzen(&schreiben, "KONTOART", "Administrator");
    config_setzen_zahl(&schreiben, "WARNSTUFE_1", 1);
    config_setzen_zahl(&schreiben, "WARNSTUFE_6", 0);
    config_setzen_zahl(&schreiben, "FENSTER_X", -5);

    shell_print_line("Schreibe Testdatei...");
    if (config_speichern(pfad, &schreiben) != 0) {
        shell_print_line("FEHLER: config_speichern() fehlgeschlagen.");
        return;
    }
    shell_print_line("OK - jetzt neu einlesen (\"type C:\\CFGTEST.DAT\"");
    shell_print_line("zeigt den Rohinhalt, falls du ihn sehen willst):");
    shell_putchar('\n');

    struct config_datei lesen;   /* absichtlich eine ANDERE Struktur */
    if (config_laden(pfad, &lesen) != 0) {
        shell_print_line("FEHLER: config_laden() fehlgeschlagen.");
        return;
    }

    for (int i = 0; i < lesen.anzahl; i++) {
        shell_print("  ");
        shell_print(lesen.eintraege[i].schluessel);
        shell_print(" = ");
        shell_print_line(lesen.eintraege[i].wert);
    }

    /* Stichprobe ueber die Ganzzahl-Funktionen, inkl. Vorzeichen */
    int64_t fx = config_wert_zahl(&lesen, "FENSTER_X", 999);
    char buf[24];
    int pos = 0;
    if (fx < 0) { buf[pos++] = '-'; fx = -fx; }
    /* einfache Ausgabe ohne eigene itoa-Funktion hier — die Zahl
     * ist klein, das reicht fuer den Test */
    if (fx >= 10) { buf[pos++] = '0' + (char)((fx / 10) % 10); }
    buf[pos++] = '0' + (char)(fx % 10);
    buf[pos] = 0;
    shell_print("  FENSTER_X als Zahl gelesen: ");
    shell_print_line(buf);

    const char* unbekannt = config_wert(&lesen, "GIBT_ES_NICHT");
    shell_print_line(unbekannt ? "FEHLER: unbekannter Schluessel lieferte etwas!"
                               : "OK: unbekannter Schluessel liefert NULL, wie erwartet.");
}

/* Testbefehl fuer Konten und Kennwort-Hash (Phase 6, Schritt 6).
 * Legt zwei Testkonten an, speichert sie unter einem eigenen
 * Testpfad (NICHT SYSTEM.DAT — siehe Begruendung in konten.h, das
 * wuerde spaeter die Ersteinrichtungs-Erkennung verfaelschen), laedt
 * sie in einer FRISCHEN Struktur neu ein und prueft Kennwoerter. */
static void cmd_kontentest(void) {
    const char* pfad = "C:\\KONTENTEST.DAT";

    struct systemdaten schreiben;
    /* Erst laden (existiert noch nicht -> Vorgaben + Rueckgabe -1,
     * genau das Verhalten, das die spaetere Ersteinrichtung
     * auswerten wird). */
    int ergebnis = konten_laden(pfad, &schreiben);
    shell_print(ergebnis == -1 ? "OK: Testdatei existiert noch nicht (-1), " :
                                 "FEHLER: Testdatei sollte noch nicht existieren! ");
    shell_print("Vorgabe Anmeldung erforderlich = ");
    shell_print_line(schreiben.anmeldung_erforderlich ? "1" : "0");

    schreiben.anmeldung_erforderlich = 1;
    const char* fd = "AUTO";
    int i = 0; while (fd[i]) { schreiben.farbdarstellung[i] = fd[i]; i++; }
    schreiben.farbdarstellung[i] = 0;
    schreiben.zeitzone[0] = 0;

    konten_hinzufuegen(&schreiben, "Quadrat", KONTOART_ADMINISTRATOR, "geheim123");
    konten_hinzufuegen(&schreiben, "Gast", KONTOART_GAST, 0);   /* kein Kennwort */

    shell_print_line("Schreibe Testkonten...");
    if (konten_speichern(pfad, &schreiben) != 0) {
        shell_print_line("FEHLER: konten_speichern() fehlgeschlagen.");
        return;
    }

    struct systemdaten lesen;   /* absichtlich eine ANDERE Struktur */
    if (konten_laden(pfad, &lesen) != 0) {
        shell_print_line("FEHLER: konten_laden() fehlgeschlagen (Datei sollte jetzt existieren).");
        return;
    }

    shell_print("Konten geladen: ");
    char zbuf[4];
    zbuf[0] = '0' + (char)lesen.konten_anzahl;
    zbuf[1] = 0;
    shell_print_line(zbuf);

    for (int k = 0; k < lesen.konten_anzahl; k++) {
        struct konto* konto = &lesen.konten[k];
        shell_print("  ");
        shell_print(konto->name);
        shell_print(" (");
        shell_print(konten_art_text(konto->art));
        shell_print(konto->hat_kennwort ? ", Kennwort gesetzt)" : ", kein Kennwort)");
        shell_putchar('\n');
    }

    struct konto* quadrat = konten_finden(&lesen, "Quadrat");
    if (!quadrat) {
        shell_print_line("FEHLER: Konto 'Quadrat' nicht gefunden!");
        return;
    }

    shell_print(konten_kennwort_pruefen(quadrat, "geheim123")
                ? "OK: richtiges Kennwort akzeptiert.\n"
                : "FEHLER: richtiges Kennwort abgelehnt!\n");
    shell_print(konten_kennwort_pruefen(quadrat, "falsch")
                ? "FEHLER: falsches Kennwort akzeptiert!\n"
                : "OK: falsches Kennwort abgelehnt.\n");

    struct konto* gast = konten_finden(&lesen, "Gast");
    if (gast) {
        shell_print(konten_kennwort_pruefen(gast, "irgendwas")
                    ? "OK: Gast ohne Kennwort kommt immer durch.\n"
                    : "FEHLER: Gast ohne Kennwort wurde abgelehnt!\n");
    }

    /* Zwei Konten mit demselben Kennwort muessen wegen Salt
     * unterschiedliche Hashes bekommen. */
    struct systemdaten salz_test;
    salz_test.konten_anzahl = 0;
    konten_hinzufuegen(&salz_test, "A", KONTOART_BENUTZER, "gleichesKennwort");
    konten_hinzufuegen(&salz_test, "B", KONTOART_BENUTZER, "gleichesKennwort");
    shell_print((memcmp(salz_test.konten[0].hash2, salz_test.konten[1].hash2, 32) != 0)
                ? "OK: gleiches Kennwort ergibt dank Salt unterschiedliche Hashes.\n"
                : "FEHLER: gleiches Kennwort ergab denselben Hash!\n");

    shell_print(konten_pbkdf2_selbsttest()
                ? "OK: PBKDF2-HMAC-SHA256 stimmt mit den Referenzwerten (RFC 7914 / 6070) ueberein.\n"
                : "FEHLER: PBKDF2-HMAC-SHA256 weicht von den Referenzwerten ab!\n");

    /* Altes FNV-Konto bleibt gueltig; neues Kennwort stellt auf Version 2 um. */
    struct konto alt;
    memset(&alt, 0, sizeof alt);
    alt.version = 1; alt.hat_kennwort = 1; alt.salt = 12345;
    alt.hash = konten_hash_berechnen(alt.salt, "altes");
    shell_print(konten_kennwort_pruefen(&alt, "altes") && !konten_kennwort_pruefen(&alt, "neues")
                ? "OK: altes FNV-Konto wird weiter akzeptiert.\n"
                : "FEHLER: altes FNV-Konto wird falsch geprueft!\n");
    konten_kennwort_setzen(&alt, "neues");
    shell_print(alt.version == 2 && konten_kennwort_pruefen(&alt, "neues") && !konten_kennwort_pruefen(&alt, "altes")
                ? "OK: Umstellung auf Version 2 funktioniert.\n"
                : "FEHLER: Umstellung auf Version 2 fehlgeschlagen!\n");

    /* Version 2 samt Hinweis muss Speichern/Laden ueberleben. */
    struct konto* q2 = konten_finden(&lesen, "Quadrat");
    shell_print(q2 && q2->version == 2 ? "OK: Version 2 nach Speichern/Laden erhalten.\n"
                                        : "FEHLER: Version 2 ging beim Speichern/Laden verloren!\n");
    shell_print(konten_name_gueltig("Anna") && !konten_name_gueltig("a/b") && !konten_name_gueltig("")
                ? "OK: Namenspruefung.\n" : "FEHLER: Namenspruefung!\n");
}

/* Ein Byte als zweistellige Hex-Zahl ausgeben */
static void shell_print_hex_byte(uint8_t b) {
    const char* ziffern = "0123456789ABCDEF";
    shell_putchar(ziffern[(b >> 4) & 0xF]);
    shell_putchar(ziffern[b & 0xF]);
}

/* Debug-Befehl: rohe FAT32-Verzeichniseintraege im Wurzelverzeichnis
 * anzeigen — ganz ohne die VFS-/LFN-Anzeigeschicht dazwischen.
 * Gebraucht, um dem "win95os erscheint in dir, aber cd/del finden
 * es nicht"-Bug auf den Grund zu gehen: zeigt die 11 rohen
 * Namensbytes (so wie sie wirklich auf der Platte stehen) und das
 * Attribut-Byte in Hex, statt der interpretierten/kleingeschriebenen
 * Anzeige aus fat32_8_3_to_name(). */
static void cmd_rawdir(void) {
    if (vfs_laufwerk_fat32_aktivieren('C') != 0) {   /* sonst zeigte es den Stammordner irgendeines FAT32-Laufwerks */
        shell_print_line("rawdir zeigt rohe FAT32-Eintraege von C:. C: ist nicht FAT32 (exFAT) - nichts anzuzeigen.");
        return;
    }
    struct fat32_fs* fs = fat32_get_fs();
    if (!fs) {
        shell_print_line("Kein Dateisystem gemountet.");
        return;
    }

    shell_print_line("Rohe Eintraege im Wurzelverzeichnis:");
    shell_print_line("");

    /* Dieselbe Sperre wie vfs.c — rawdir geht absichtlich an vfs.c
     * vorbei direkt an fat32.c, muss die Absicherung also manuell
     * mitnehmen, sonst waere ausgerechnet der Debug-Befehl selbst
     * wieder ungeschuetzt. */
    vfs_lock();

    int index = 0;
    struct fat32_dir_entry entry;
    while (fat32_list_dir(fs->root_cluster, index, &entry) == 0) {
        shell_print("  Name(11)=[");
        for (int i = 0; i < 11; i++) {
            char c[2] = { entry.name[i], 0 };
            /* Nicht druckbare Zeichen als Punkt anzeigen, damit die
             * Ausgabe nicht das Terminal durcheinanderbringt. */
            if (entry.name[i] < 32 || entry.name[i] > 126) c[0] = '.';
            shell_print(c);
        }
        shell_print("] Attr=0x");
        shell_print_hex_byte(entry.attributes);
        shell_print(" Cluster=");

        uint32_t cluster = ((uint32_t)entry.first_cluster_high << 16) |
                           entry.first_cluster_low;
        char zbuf[12];
        int zpos = 0;
        if (cluster == 0) { zbuf[zpos++] = '0'; }
        else {
            char tmp[12]; int tn = 0; uint32_t c2 = cluster;
            while (c2 > 0) { tmp[tn++] = '0' + (c2 % 10); c2 /= 10; }
            while (tn > 0) zbuf[zpos++] = tmp[--tn];
        }
        zbuf[zpos] = 0;
        shell_print(zbuf);

        shell_print(" Groesse=");
        char gbuf[12]; int gpos = 0; uint32_t g = entry.file_size;
        if (g == 0) { gbuf[gpos++] = '0'; }
        else {
            char tmp[12]; int tn = 0;
            while (g > 0) { tmp[tn++] = '0' + (g % 10); g /= 10; }
            while (tn > 0) gbuf[gpos++] = tmp[--tn];
        }
        gbuf[gpos] = 0;
        shell_print(gbuf);

        shell_putchar('\n');
        index++;
    }

    vfs_unlock();

    shell_print("Insgesamt: ");
    char ibuf[12]; int ipos = 0;
    if (index == 0) { ibuf[ipos++] = '0'; }
    else {
        char tmp[12]; int tn = 0;
        while (index > 0) { tmp[tn++] = '0' + (index % 10); index /= 10; }
        while (tn > 0) ibuf[ipos++] = tmp[--tn];
    }
    ibuf[ipos] = 0;
    shell_print(ibuf);
    shell_print_line(" Eintraege (LFN- und geloeschte Eintraege ausgeblendet)");
}

/* Debug-/Testbefehl fuer Phase 10a (Sound) — NUR zum Verifizieren in
 * QEMU gedacht, kein Teil einer echten Windows-95-Funktion (das ist
 * spaeter die Aufgabe von Systemklaengen/Medienwiedergabe, siehe
 * PHASE10_PLAN.md). Erzeugt eine kleine, gueltige WAV-Datei (1 Sekunde,
 * 440 Hz Rechteckton — bewusst kein Sinus: kein libm/keine
 * Fliesskommabibliothek im Kernel noetig, ein Rechteckton reicht, um
 * zu pruefen, ob ueberhaupt echte, sich aendernde Sample-Daten durch
 * die gesamte Kette (wav.c -> audio.c -> ac97.c/hda.c -> Hardware)
 * ankommen), schreibt sie nach C:\TONTEST.WAV und spielt sie ueber
 * wav_abspielen() ab — testet damit genau den Pfad, den die spaetere
 * Medienwiedergabe auch benutzen wird. */
#define TONTEST_ABTASTRATE 48000u
#define TONTEST_DAUER_S    1u
#define TONTEST_FREQUENZ   440u
#define TONTEST_PFAD       "C:\\TONTEST.WAV"

static void cmd_tontest(void) {
    if (!audio_verfuegbar()) {
        shell_print_line("Keine Audio-Hardware gefunden (siehe [ac97]/[hda]-Meldungen beim Boot).");
        return;
    }

    uint32_t anzahl_samples = TONTEST_ABTASTRATE * TONTEST_DAUER_S;
    uint32_t daten_bytes = anzahl_samples * 2u;   /* 16 Bit mono */
    uint8_t* puffer = (uint8_t*)kmalloc(44 + daten_bytes);
    if (!puffer) {
        shell_print_line("Kein Speicher fuer die Testdatei.");
        return;
    }

    /* Minimaler 44-Byte-WAV-Header (RIFF/WAVE/fmt/data), siehe wav.c
     * fuer das genaue Chunk-Format, das dort wieder eingelesen wird. */
    uint32_t abtastrate = TONTEST_ABTASTRATE;
    uint32_t byte_rate = TONTEST_ABTASTRATE * 2u;
    uint32_t riff_groesse = 36u + daten_bytes;
    uint32_t fmt_groesse = 16;   /* 4-Byte-Feld im Header: MUSS uint32_t sein (memcpy kopiert 4 Byte) */
    uint16_t audio_format = 1, kanaele = 1, block_align = 2, bits = 16;
    memcpy(puffer + 0, "RIFF", 4);
    memcpy(puffer + 4, &riff_groesse, 4);
    memcpy(puffer + 8, "WAVE", 4);
    memcpy(puffer + 12, "fmt ", 4);
    memcpy(puffer + 16, &fmt_groesse, 4);
    memcpy(puffer + 20, &audio_format, 2);
    memcpy(puffer + 22, &kanaele, 2);
    memcpy(puffer + 24, &abtastrate, 4);
    memcpy(puffer + 28, &byte_rate, 4);
    memcpy(puffer + 32, &block_align, 2);
    memcpy(puffer + 34, &bits, 2);
    memcpy(puffer + 36, "data", 4);
    memcpy(puffer + 40, &daten_bytes, 4);

    /* Rechteckton: Halbwelle alle (Abtastrate / Frequenz / 2) Samples
     * zwischen +/- 16000 umschalten (nicht randvoll +/-32767, etwas
     * Kopfraum wie bei einem echten Mixer). */
    int16_t* samples = (int16_t*)(puffer + 44);
    uint32_t halbwelle = TONTEST_ABTASTRATE / TONTEST_FREQUENZ / 2u;
    if (halbwelle == 0) halbwelle = 1;
    for (uint32_t i = 0; i < anzahl_samples; i++) {
        samples[i] = ((i / halbwelle) % 2 == 0) ? 16000 : -16000;
    }

    if (vfs_exists(TONTEST_PFAD)) vfs_delete(TONTEST_PFAD);
    if (vfs_create(TONTEST_PFAD) != 0) {
        shell_print_line("Konnte " TONTEST_PFAD " nicht anlegen.");
        kfree(puffer);
        return;
    }
    int fd = vfs_open(TONTEST_PFAD);
    if (fd < 0 || vfs_write(fd, puffer, 44 + daten_bytes) != (int)(44 + daten_bytes)) {
        shell_print_line("Konnte " TONTEST_PFAD " nicht schreiben.");
        if (fd >= 0) vfs_close(fd);
        kfree(puffer);
        return;
    }
    vfs_close(fd);
    kfree(puffer);

    shell_print("Spiele "); shell_print(TONTEST_PFAD);
    shell_print(" ueber "); shell_print(audio_backend_name());
    shell_print_line(" ab ...");

    enum wav_fehler f = wav_abspielen(TONTEST_PFAD);
    switch (f) {
        case WAV_OK:               shell_print_line("Fertig - Wiedergabe ohne Fehler."); break;
        case WAV_FEHLER_DATEI:     shell_print_line("Fehler: Datei nicht lesbar."); break;
        case WAV_FEHLER_FORMAT:    shell_print_line("Fehler: kein gueltiges WAV-Format."); break;
        case WAV_FEHLER_NICHT_PCM: shell_print_line("Fehler: keine PCM-Daten."); break;
        case WAV_FEHLER_BITTIEFE:  shell_print_line("Fehler: nicht 16 Bit."); break;
        case WAV_FEHLER_HARDWARE:  shell_print_line("Fehler: Audio-Hardware lehnte das Format ab."); break;
        default:                   shell_print_line("Unbekannter Fehler."); break;
    }
}

/* Kleiner uint64->Dezimaltext-Helfer, nur fuer cmd_kopietest gebraucht
 * (kein passender existiert projektweit in string.h/string.c, siehe
 * installer_copy.c fuer dieselbe Ueberlegung bei strcasecmp). */
static void shell_uint64_zu_text(uint64_t w, char* out) {
    char tmp[24]; int n = 0;
    if (w == 0) { out[0] = '0'; out[1] = 0; return; }
    while (w > 0 && n < 24) { tmp[n++] = (char)('0' + (int)(w % 10)); w /= 10; }
    int i = 0;
    while (n > 0) out[i++] = tmp[--n];
    out[i] = 0;
}

/* Fortschritts-Callback fuer cmd_kopietest — gibt jede Aenderung auf
 * die serielle Konsole aus (nicht auf den Bildschirm: bei tausenden
 * kleinen Bloecken waere das Redraw pro Callback viel zu langsam,
 * genau das Problem, das die eigentliche Setup-UI in Schritt 7/8
 * durch selteneres Neuzeichnen loesen muss — hier fuer den reinen
 * Testbefehl reicht die serielle Ausgabe). */
static void kopietest_fortschritt(const struct installer_kopier_status* s) {
    char proz_text[8];
    uint64_t proz = s->bytes_gesamt ? (s->bytes_kopiert * 100ULL) / s->bytes_gesamt : 100;
    shell_uint64_zu_text(proz, proz_text);
    serial_debug_print("[kopietest] ");
    serial_debug_print(proz_text);
    serial_debug_print("% - ");
    serial_debug_print(s->datei);
    serial_debug_print("\n");
}

/* Debug-/Testbefehl fuer Schritt 6 (Dateikopie mit Fortschritt) —
 * NUR zum Testen in QEMU mit einer zweiten, leeren Testplatte gedacht
 * (siehe PHASE9_STATUS.md), kein Teil des eigentlichen Installer-
 * Ablaufs (der haengt Schritt 4/5/6 in Schritt 8 zusammen). Syntax:
 * "kopietest <ata_drive>" — <ata_drive> ist die Nummer der leeren
 * Testplatte (siehe "geraete"/blockdev-Registrierung), NICHT die
 * Boot-Platte. Formatiert sie komplett (ab Sektor 0, keine GPT noetig
 * fuer diesen reinen Kopiertest) und kopiert die Standardliste aus
 * PHASE9_PLAN.md Abschnitt 8 (ohne EFI\WIN95OS\BOOTX64.EFI, siehe
 * installer_copy.h) von C: dorthin. */
static void cmd_kopietest(const char* arg) {
    if (!arg || !arg[0]) {
        shell_print_line("Syntax: kopietest <ata_drive>  (Nummer der LEEREN Testplatte, nicht C:!)");
        return;
    }
    int drive = 0;
    for (int i = 0; arg[i] >= '0' && arg[i] <= '9'; i++) drive = drive * 10 + (arg[i] - '0');

    if (drive == vfs_laufwerk_ata_drive('C')) {
        shell_print_line("Abgebrochen: das ist die Boot-Platte (C:), nicht die Testplatte.");
        return;
    }

    /* Groesse der Testplatte ueber die blockdev-Registry finden. */
    uint64_t sektoren = 0;
    int gefunden = 0;
    for (int i = 0; i < blockdev_anzahl(); i++) {
        const struct blockdev* bd = blockdev_get(i);
        if (bd && bd->ata_drive == drive) { sektoren = bd->sectors; gefunden = 1; break; }
    }
    if (!gefunden) {
        shell_print_line("Keine Platte mit dieser ata_drive-Nummer gefunden.");
        return;
    }
    if (sektoren > 0xFFFFFFFFULL) sektoren = 0xFFFFFFFFULL;  /* mkfs_fat32_formatieren nimmt uint32_t */

    shell_print_line("Formatiere Testplatte...");
    if (mkfs_fat32_formatieren(drive, 0, (uint32_t)sektoren, "ZIEL") != 0) {
        shell_print_line("FEHLER: Formatieren fehlgeschlagen (siehe serielle Konsole).");
        return;
    }

    if (vfs_laufwerk_mounten('Z', drive, 0) != 0) {
        shell_print_line("FEHLER: Mounten der frisch formatierten Testplatte fehlgeschlagen.");
        return;
    }
    shell_print_line("Testplatte als Z: gemountet.");

    const char* quellen[] = { "C:\\KERNEL.BIN", "C:\\WIN95OS", "C:\\Programme" };
    int anzahl = 3;

    struct installer_kopier_status status;
    uint64_t bytes_gesamt = 0;
    int dateien_gesamt = 0;
    if (installer_kopie_groesse_ermitteln(quellen, anzahl, &bytes_gesamt, &dateien_gesamt) != 0) {
        shell_print_line("FEHLER: Groessenermittlung fehlgeschlagen (Quellpfad fehlt?).");
        vfs_laufwerk_aushaengen('Z');
        return;
    }
    status.bytes_gesamt = bytes_gesamt;
    status.dateien_gesamt = dateien_gesamt;

    char zbuf[24];
    shell_uint64_zu_text(bytes_gesamt, zbuf);
    shell_print("Gesamtgroesse: "); shell_print(zbuf); shell_print(" Byte, ");
    shell_uint64_zu_text((uint64_t)dateien_gesamt, zbuf);
    shell_print(zbuf); shell_print_line(" Dateien.");

    serial_debug_print("[kopietest] Start\n");
    int rc = installer_kopie_ausfuehren(quellen, anzahl, 'Z', &status, kopietest_fortschritt);

    if (rc == 0) {
        if (installer_leere_ordner_anlegen('Z') == 0) {
            shell_print_line("Fertig - alle Dateien kopiert, BENUTZER\\/TEMP\\ leer angelegt.");
        } else {
            shell_print_line("Dateien kopiert, aber BENUTZER\\/TEMP\\ anlegen fehlgeschlagen.");
        }
    } else {
        shell_print("FEHLER bei Datei: ");
        shell_print_line(status.fehler_datei);
    }

    char kbuf[24];
    shell_uint64_zu_text((uint64_t)status.dateien_kopiert, kbuf);
    shell_print(kbuf); shell_print_line(" Dateien kopiert.");

    vfs_laufwerk_aushaengen('Z');
}

/* "boottest <ata_drive>" — wie kopietest, aber vollstaendig eigenstaendig
 * (haengt nicht davon ab, dass vorher kopietest gelaufen ist, wie schon
 * kopietest selbst nicht von einem vorherigen Format-Test abhaengt):
 * formatiert, mountet, kopiert die Standarddateien, legt BENUTZER\/TEMP\
 * an — und macht die Testplatte anschliessend zusaetzlich bootfaehig
 * (Phase 9 Schritt 7, installer_boot.h — seit Bootmanager-Schritt 6
 * inklusive BOOTMGR.EFI). Zum Pruefen des NVRAM-Eintrags danach: QEMU
 * mit dieser Platte als EINZIGER Platte (nicht als
 * satadisk/zieldisk-Zweitplatte wie beim Kopiertest!) neu starten und
 * beobachten, ob der Bootloader "SETBOOT.REQ gefunden..." meldet, ob
 * OVMF_VARS.fd danach einen neuen Boot####-Eintrag enthaelt UND ob
 * dieser Eintrag (laut bootx64.c) auf BOOTMGR.EFI statt BOOTX64.EFI
 * zeigt. */
static void cmd_boottest(const char* arg) {
    if (!arg || !arg[0]) {
        shell_print_line("Syntax: boottest <ata_drive>  (Nummer der LEEREN Testplatte, nicht C:!)");
        return;
    }
    int drive = 0;
    for (int i = 0; arg[i] >= '0' && arg[i] <= '9'; i++) drive = drive * 10 + (arg[i] - '0');

    if (drive == vfs_laufwerk_ata_drive('C')) {
        shell_print_line("Abgebrochen: das ist die Boot-Platte (C:), nicht die Testplatte.");
        return;
    }

    uint64_t sektoren = 0;
    int gefunden = 0;
    for (int i = 0; i < blockdev_anzahl(); i++) {
        const struct blockdev* bd = blockdev_get(i);
        if (bd && bd->ata_drive == drive) { sektoren = bd->sectors; gefunden = 1; break; }
    }
    if (!gefunden) {
        shell_print_line("Keine Platte mit dieser ata_drive-Nummer gefunden.");
        return;
    }
    if (sektoren > 0xFFFFFFFFULL) sektoren = 0xFFFFFFFFULL;

    shell_print_line("Formatiere Testplatte...");
    if (mkfs_fat32_formatieren(drive, 0, (uint32_t)sektoren, "ZIEL") != 0) {
        shell_print_line("FEHLER: Formatieren fehlgeschlagen (siehe serielle Konsole).");
        return;
    }

    if (vfs_laufwerk_mounten('Z', drive, 0) != 0) {
        shell_print_line("FEHLER: Mounten der frisch formatierten Testplatte fehlgeschlagen.");
        return;
    }
    shell_print_line("Testplatte als Z: gemountet.");

    const char* quellen[] = { "C:\\KERNEL.BIN", "C:\\WIN95OS", "C:\\Programme", 0 };
    int anzahl = 3;
    if (vfs_exists("C:\\KERNEL.SUM")) quellen[anzahl++] = "C:\\KERNEL.SUM";   /* wie der echte Installer (setup.c) */

    struct installer_kopier_status status;
    uint64_t bytes_gesamt = 0;
    int dateien_gesamt = 0;
    if (installer_kopie_groesse_ermitteln(quellen, anzahl, &bytes_gesamt, &dateien_gesamt) != 0) {
        shell_print_line("FEHLER: Groessenermittlung fehlgeschlagen (Quellpfad fehlt?).");
        vfs_laufwerk_aushaengen('Z');
        return;
    }
    status.bytes_gesamt = bytes_gesamt;
    status.dateien_gesamt = dateien_gesamt;

    serial_debug_print("[boottest] Kopiere...\n");
    if (installer_kopie_ausfuehren(quellen, anzahl, 'Z', &status, kopietest_fortschritt) != 0) {
        shell_print("FEHLER bei Datei: ");
        shell_print_line(status.fehler_datei);
        vfs_laufwerk_aushaengen('Z');
        return;
    }
    if (installer_leere_ordner_anlegen('Z') != 0) {
        shell_print_line("FEHLER: BENUTZER\\/TEMP\\ anlegen fehlgeschlagen.");
        vfs_laufwerk_aushaengen('Z');
        return;
    }
    shell_print_line("Dateien kopiert.");

    serial_debug_print("[boottest] Mache bootfaehig...\n");
    int fallback_kopiert = 0, fallback_konflikt = 0;
    if (installer_bootfaehig_machen('Z', &fallback_kopiert, &fallback_konflikt) == 0) {
        shell_print_line("Bootfaehig: EFI\\WIN95OS\\BOOTX64.EFI + BOOTMGR.EFI + SETBOOT.REQ angelegt.");
        if (fallback_kopiert) {
            shell_print_line("Rueckfall: EFI\\BOOT\\BOOTX64.EFI zusaetzlich kopiert (Inhalt: Loader).");
        } else if (fallback_konflikt) {
            shell_print_line("Rueckfall: EFI\\BOOT\\BOOTX64.EFI existiert bereits, nicht ueberschrieben.");
        }
    } else {
        shell_print_line("FEHLER: Bootfaehig-Machen fehlgeschlagen (siehe serielle Konsole).");
    }

    struct installer_pruefung pr;
    installer_kopie_pruefen('Z', &pr);
    if (pr.abweichung) {
        shell_print("PRUEFSUMME STIMMT NICHT: ");
        shell_print_line(pr.datei);
    } else if (pr.geprueft > 0) {
        shell_print_line("Pruefsummen von Kernel und Loader auf der Testplatte: in Ordnung.");
    } else {
        shell_print_line("Keine Pruefsummen auf dem Live-Medium - nichts zu pruefen.");
    }

    vfs_laufwerk_aushaengen('Z');
    shell_print_line("Fertig. Testplatte ausgehaengt - jetzt als einzige Platte neu booten.");
}

static void cmd_type(const char* filename) {
    if (!filename || !filename[0]) {
        shell_print_line("Syntax: type <dateiname>");
        return;
    }

    /* Vollständigen Pfad bauen — ueber pfad_bauen(), das seit Phase
     * 6 auch absolute Pfade korrekt erkennt (vorher hatte cmd_type
     * hier eine eigene Kopie derselben Verkettungslogik samt
     * demselben Bug: "C:\WIN95OS\SYSTEM.DAT" wurde zu
     * "C:\C:\WIN95OS\SYSTEM.DAT"). */
    char full_path[260];
    pfad_bauen(filename, full_path);

    int fd = vfs_open(full_path);
    if (fd < 0) {
        shell_print("Datei nicht gefunden: ");
        shell_print_line(filename);
        return;
    }

    char buf[512];
    int bytes;
    while ((bytes = vfs_read(fd, buf, 511)) > 0) {
        buf[bytes] = 0;
        shell_print(buf);
    }
    shell_putchar('\n');

    vfs_close(fd);
}

/* trim <laufwerk>: SSD-TRIM auf Befehl (Gegenstueck: Festplattenverwaltung > Optimieren) */
static void cmd_trim(const char* arg) {
    char lw = arg[0];
    if (!lw || (arg[1] && arg[1] != ':')) { shell_print_line(tr("Aufruf: trim <laufwerk>   z.B. trim D:")); return; }
    uint64_t sek = 0; int r = vfs_trim(lw, &sek);
    if (r == 0) { char zs[32]; sh_zahl_punkte(sek * 512u, zs); shell_print(tr("Freie Bereiche gemeldet: ")); shell_print(zs); shell_print_line(tr(" Bytes")); }
    else if (r == -2) shell_print_line(tr("Dieses Laufwerk meldet kein TRIM (nur SATA- und NVMe-SSDs; nicht USB, Karten, Netz, NTFS/ext)."));
    else if (r == -3) shell_print_line(tr("Das Laufwerk ist verschluesselt - TRIM wird dort nicht gesendet."));
    else if (r == -4) shell_print_line(tr("Schreiben ist auf diesem Laufwerk gesperrt."));
    else shell_print_line(tr("Fehler: TRIM wurde nicht angenommen oder das Laufwerk ist nicht eingehaengt."));
}

/* Laufwerke wie unter Windows: "D:" wechselt, je Laufwerk bleibt der zuletzt benutzte Ordner gemerkt.
 * lw_merken() vor jedem Wechsel; lw_wechseln() liefert 0, wenn es das Laufwerk nicht gibt. */
static void lw_merken(void) {
    char b = current_path[0]; if (b >= 'a' && b <= 'z') b = (char)(b - 32);
    if (b >= 'A' && b <= 'Z' && current_path[1] == ':') text_kopie(lw_pfad[b - 'A'], 260, current_path);
}
static int lw_wechseln(char b) {
    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
    if (!vfs_laufwerk_gemountet(b)) {
        char da[27], z[96]; int n = vfs_laufwerke_auflisten(da, 26), p = 0;
        shell_print_line(tr("Das angegebene Laufwerk wurde nicht gefunden."));
        for (int i = 0; i < n && p < 80; i++) { z[p++] = da[i]; z[p++] = ':'; z[p++] = ' '; }
        z[p] = 0;
        shell_print(tr("Vorhandene Laufwerke: ")); shell_print_line(z);
        return 0;
    }
    lw_merken();
    const char* alt = lw_pfad[b - 'A'];
    char ohne[260]; text_kopie(ohne, sizeof ohne, alt);        /* vfs_exists ohne den Schlussstrich pruefen */
    { int n = (int)strlen(ohne); if (n > 3 && ohne[n - 1] == '\\') ohne[n - 1] = 0; }
    if (ohne[0] && vfs_exists(ohne)) text_kopie(current_path, sizeof current_path, alt);
    else { current_path[0] = b; current_path[1] = ':'; current_path[2] = '\\'; current_path[3] = 0; }
    return 1;
}

static void cmd_cd(const char* dirname) {
    if (!dirname || !dirname[0]) {
        shell_print_line(current_path);
        return;
    }

    if (strcmp(dirname, "..") == 0) {
        /* Eine Ebene hoch */
        int len = strlen(current_path);
        if (len <= 3) return;  /* C:\ — kann nicht höher */

        /* Letzten Backslash finden */
        for (int i = len - 2; i >= 2; i--) {
            if (current_path[i] == '\\') {
                current_path[i + 1] = 0;
                return;
            }
        }
        current_path[3] = 0;  /* Zurück zu C:\ */
        return;
    }

    if (strcmp(dirname, "\\") == 0 || strcmp(dirname, "/") == 0) {
        current_path[2] = '\\';                     /* Stammordner des aktuellen Laufwerks */
        current_path[3] = 0;
        return;
    }

    /* Prüfen ob Verzeichnis existiert.
     *
     * BUG (gefunden bei Phase 6): hier wurde "dirname" bisher immer
     * an current_path angehaengt, auch wenn dirname selbst schon
     * ein absoluter Pfad war ("C:\..." oder "\..."). Aus "cd
     * C:\WIN95OS", waehrend current_path bereits "C:\" ist, wurde
     * dann "C:\C:\WIN95OS" — ein Kauderwelsch-Pfad, der nie
     * existiert. "cd NAME" (relativ) hat davon nichts gemerkt und
     * funktionierte immer schon richtig. */
    char test_path[260];
    int ist_absolut = (dirname[0] && dirname[1] == ':') ||
                       dirname[0] == '\\' || dirname[0] == '/';

    int plen, dlen;
    if (ist_absolut) {
        dlen = strlen(dirname);
        if (dlen >= (int)sizeof(test_path)) dlen = sizeof(test_path) - 1;
        memcpy(test_path, dirname, dlen);
        test_path[dlen] = 0;
        if (dirname[1] != ':' && dirname[1] != '\\' && dlen + 3 < (int)sizeof(test_path)) {   /* "\Ordner": auf dem aktuellen Laufwerk */
            memmove(test_path + 2, test_path, (size_t)dlen + 1);
            test_path[0] = current_path[0]; test_path[1] = ':'; dlen += 2;
        }
        if (test_path[1] == ':' && test_path[0] >= 'a' && test_path[0] <= 'z') test_path[0] = (char)(test_path[0] - 32);
        while (dlen > 3 && test_path[dlen - 1] == '\\') test_path[--dlen] = 0;
        /* "cd D:" = Laufwerk wechseln (gemerkter Ordner), "cd D:\" = dessen Stammordner */
        if (test_path[1] == ':' && (dlen == 2 || (dlen == 3 && test_path[2] == '\\'))) {
            int stamm = dlen == 3;
            if (lw_wechseln(test_path[0]) && stamm) { current_path[2] = '\\'; current_path[3] = 0; }
            return;
        }
        plen = 0;   /* siehe Zusammenbau von current_path weiter unten */
    } else {
        plen = strlen(current_path);
        memcpy(test_path, current_path, plen);
        if (test_path[plen - 1] != '\\') test_path[plen++] = '\\';
        dlen = strlen(dirname);
        memcpy(test_path + plen, dirname, dlen);
        test_path[plen + dlen] = 0;
    }

    /* Gibt es das Verzeichnis ueberhaupt?
     * Frueher wurde der Pfad ungeprueft gesetzt — "cd QUATSCH"
     * ging klaglos durch, und danach schlug alles fehl, ohne dass
     * klar war warum. */
    if (!vfs_exists(test_path)) {
        shell_print_line("Verzeichnis nicht gefunden.");
        return;
    }

    struct vfs_dirent eintrag;
    if (vfs_stat(test_path, &eintrag) == 0) {
        if (!(eintrag.attributes & 0x10)) {
            shell_print_line("Das ist eine Datei, kein Verzeichnis.");
            return;
        }
    }

    lw_merken();
    memcpy(current_path, test_path, plen + dlen);
    current_path[plen + dlen] = '\\';
    current_path[plen + dlen + 1] = 0;
}

static void cmd_mkdir(const char* dirname) {
    if (!dirname || !dirname[0]) {
        shell_print_line("Syntax: mkdir <verzeichnisname>");
        return;
    }

    char full_path[260];
    pfad_bauen(dirname, full_path);

    if (vfs_mkdir(full_path) == 0) {
        shell_print_line("Verzeichnis erstellt.");
    } else {
        shell_print_line("Fehler beim Erstellen des Verzeichnisses.");
    }
}

/* ═══════════════════════════════════════════
 * Dateibefehle (seit Phase 5.12 möglich)
 * ═══════════════════════════════════════════ */

/* Relativen Namen an den aktuellen Pfad hängen */
static void pfad_bauen(const char* name, char* out) {
    /* BUG (gefunden bei Phase 6, siehe cmd_cd): "name" wurde bisher
     * immer an current_path angehaengt, auch wenn es selbst schon
     * ein absoluter Pfad war. "C:\WIN95OS\SYSTEM.DAT" wurde damit
     * aus "C:\" zu "C:\C:\WIN95OS\SYSTEM.DAT" — nie auffindbar. */
    /* Anfuehrungszeichen um den ganzen Namen ("Mein Text.txt") entfernen - vorher fanden type/del solche Namen nicht */
    char ohne[260];
    { int l = (int)strlen(name);
      if (l >= 2 && name[0] == '"' && name[l - 1] == '"' && l - 2 < (int)sizeof ohne) { memcpy(ohne, name + 1, (size_t)(l - 2)); ohne[l - 2] = 0; name = ohne; } }
    int ist_absolut = (name[0] && name[1] == ':') ||
                       name[0] == '\\' || name[0] == '/';
    if (ist_absolut) {
        int nlen = strlen(name);
        if (name[1] != ':' && name[1] != '\\') {          /* "\Ordner\datei": auf dem aktuellen Laufwerk, nicht auf C: */
            *out++ = current_path[0]; *out++ = ':';
        }
        memcpy(out, name, nlen);
        out[nlen] = 0;
        return;
    }

    int plen = strlen(current_path);
    memcpy(out, current_path, plen);
    if (plen > 0 && out[plen - 1] != '\\') out[plen++] = '\\';
    int nlen = strlen(name);
    memcpy(out + plen, name, nlen);
    out[plen + nlen] = 0;
}

/* Argument an der ersten Leerstelle teilen.
 * Rückgabe: Zeiger auf den zweiten Teil, oder 0. */
static char* arg_teilen(char* arg) {
    if (!arg) return 0;
    char* p = arg;
    /* Nov 2026: Leerstellen innerhalb von Anfuehrungszeichen gehoeren zum Namen ("D:\Mein Ordner\a b.txt") */
    int in_q = 0;
    while (*p && (in_q || *p != ' ')) { if (*p == '"') in_q = !in_q; p++; }
    if (!*p) return 0;
    *p = 0;
    p++;
    while (*p == ' ') p++;
    return (*p) ? p : 0;
}

/* Kontext fuer verzoegerte Befehle (del/ren/copy/rmdir): die Rueckfrage der
 * Warnstufen ist asynchron, der Befehlspuffer kann sich bis dahin aendern. */
static char sh_ctx_a[260], sh_ctx_b[260];
static void text_kopie(char* d, int max, const char* s) {
    int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0;
}

/* Offene Rueckfragen (Warnstufen/Rechte) — Batchdateien warten darauf. */
static int sh_offen = 0;
static void (*sh_cb)(int) = 0;
static void sh_cb_wrap(int ok) {
    void (*cb)(int) = sh_cb;
    if (sh_offen > 0) sh_offen--;
    if (cb) cb(ok);
}
static void sh_schutz(int aktion, const char* pfad, int existiert, void (*cb)(int)) {
    sh_cb = cb;
    sh_offen++;
    schutz_pruefen(aktion, pfad, existiert, sh_cb_wrap);
}
int shell_async_offen(void) { return sh_offen > 0; }

static void del_tat(int ok) {
    if (!ok) { shell_print_line("Abgebrochen."); return; }
    if (vfs_delete(sh_ctx_a) == 0) shell_print_line("Datei geloescht.");
    else shell_print_line("Fehler beim Loeschen.");
}

static void cmd_del(const char* name) {
    if (!name || !name[0]) {
        shell_print_line("Syntax: del <dateiname>");
        return;
    }

    char pfad[260];
    pfad_bauen(name, pfad);

    if (!vfs_exists(pfad)) {
        shell_print_line("Datei nicht gefunden.");
        return;
    }

    text_kopie(sh_ctx_a, sizeof sh_ctx_a, pfad);
    sh_schutz(SCHUTZ_LOESCHEN, pfad, 1, del_tat);
}

static void copy_tat(int ok) {
    if (!ok) { shell_print_line("Abgebrochen."); return; }
    int qfd = vfs_open(sh_ctx_a);
    if (qfd < 0) {
        shell_print_line("Quelldatei nicht gefunden.");
        return;
    }

    if (vfs_exists(sh_ctx_b)) {
        vfs_close(qfd);
        shell_print_line("Zieldatei existiert bereits.");
        return;
    }

    if (vfs_create(sh_ctx_b) != 0) {
        vfs_close(qfd);
        shell_print_line("Zieldatei konnte nicht angelegt werden.");
        return;
    }

    int zfd = vfs_open(sh_ctx_b);
    if (zfd < 0) {
        vfs_close(qfd);
        shell_print_line("Zieldatei konnte nicht geoeffnet werden.");
        return;
    }

    /* In 16-KB-Stuecken (statischer Puffer, Stack ist knapp): jeder vfs_write kostet Verzeichnis-/FSInfo-Updates,
     * 512-Byte-Stuecke machten grosse Dateien extrem langsam. */
    static uint8_t puffer[262144];   /* Nov 2026: 256 KB, siehe vfs_datei_kopieren */
    int gesamt = 0, gelesen;

    while ((gelesen = vfs_read(qfd, puffer, sizeof(puffer))) > 0) {
        int geschrieben = vfs_write(zfd, puffer, gelesen);
        if (geschrieben != gelesen) {
            shell_print_line("Fehler beim Schreiben.");
            break;
        }
        gesamt += geschrieben;
        timer_lebenszeichen();
    }

    vfs_close(qfd);
    vfs_close(zfd);

    shell_print("Kopiert: ");
    char zahl[12];
    int pos = 0, v = gesamt;
    if (v == 0) zahl[pos++] = '0';
    else {
        char t[12]; int tp = 0;
        while (v > 0) { t[tp++] = '0' + v % 10; v /= 10; }
        for (int j = tp - 1; j >= 0; j--) zahl[pos++] = t[j];
    }
    zahl[pos] = 0;
    shell_print(zahl);
    shell_print_line(" Bytes.");
}

static void cmd_copy(char* arg) {
    char* ziel = arg_teilen(arg);
    if (!arg || !arg[0] || !ziel) {
        shell_print_line("Syntax: copy <quelle> <ziel>");
        return;
    }

    char qpfad[260], zpfad[260];
    pfad_bauen(arg, qpfad);
    pfad_bauen(ziel, zpfad);
    {   /* Ziel ein vorhandener Ordner: die Datei kommt mit ihrem Namen hinein (wie bei Windows) */
        struct vfs_dirent zi;
        if (vfs_stat(zpfad, &zi) == 0 && (zi.attributes & VFS_ATTR_DIRECTORY)) {
            const char* n = qpfad; for (const char* q = qpfad; *q; q++) if (*q == '\\') n = q + 1;
            int l = (int)strlen(zpfad);
            if (l > 0 && zpfad[l - 1] != '\\' && l < 258) zpfad[l++] = '\\';
            for (int i = 0; n[i] && l < 259; i++) zpfad[l++] = n[i];
            zpfad[l] = 0;
        }
    }

    int qfd = vfs_open(qpfad);
    if (qfd < 0) {
        shell_print_line("Quelldatei nicht gefunden.");
        return;
    }
    if ((uint64_t)vfs_groesse(qfd) > vfs_max_dateigroesse(zpfad)) {
        vfs_close(qfd);
        shell_print_line("Die Datei ist groesser als 4 GB - das Ziel (FAT32) kann sie nicht speichern.");
        return;
    }
    vfs_close(qfd);
    if (vfs_exists(zpfad)) {
        shell_print_line("Zieldatei existiert bereits.");
        return;
    }
    text_kopie(sh_ctx_a, sizeof sh_ctx_a, qpfad);
    text_kopie(sh_ctx_b, sizeof sh_ctx_b, zpfad);
    sh_schutz(SCHUTZ_AENDERN, zpfad, 0, copy_tat);
}

static void ren_tat(int ok) {
    if (!ok) { shell_print_line("Abgebrochen."); return; }
    /*
     * Echtes Umbenennen — es wird nur der Verzeichniseintrag
     * geaendert. Frueher wurde hier kopiert und geloescht; das
     * ging bei Ordnern gar nicht und scheiterte bei grossen
     * Dateien, wenn der Platz knapp war.
     */
    if (vfs_rename(sh_ctx_a, sh_ctx_b) == 0) {
        shell_print_line("Umbenannt.");
    } else {
        shell_print_line("Umbenennen fehlgeschlagen.");
    }
}

static void cmd_ren(char* arg) {
    char* neu = arg_teilen(arg);
    if (!arg || !arg[0] || !neu) {
        shell_print_line("Syntax: ren <alt> <neu>");
        return;
    }

    char apfad[260];
    pfad_bauen(arg, apfad);

    if (!vfs_exists(apfad)) {
        shell_print_line("Datei nicht gefunden.");
        return;
    }

    /* Der neue Name ist nur ein Name (wie bei Windows): Anfuehrungszeichen weg, ein mitgegebener Pfad zaehlt nicht;
     * der Zielname liegt im Ordner der Quelle (vorher wurde er im aktuellen Ordner geprueft). */
    {   int l = (int)strlen(neu);
        if (l >= 2 && neu[0] == '"' && neu[l - 1] == '"') { neu[l - 1] = 0; neu++; }
        for (char* q = neu; *q; q++) if (*q == '\\' || *q == '/' || (*q == ':' && q == neu + 1)) neu = q + 1;
        if (!neu[0]) { shell_print_line("Syntax: ren <alt> <neu>"); return; }
    }
    char npfad[260];
    {   int l = 0, schnitt = 0;
        for (int i = 0; apfad[i]; i++) if (apfad[i] == '\\') schnitt = i + 1;
        for (; l < schnitt && l < 258; l++) npfad[l] = apfad[l];
        for (int i = 0; neu[i] && l < 259; i++) npfad[l++] = neu[i];
        npfad[l] = 0;
    }
    {   /* nur andere Gross-/Kleinschreibung desselben Namens ist erlaubt */
        int gleich = 1, i = 0;
        for (; apfad[i] && npfad[i]; i++) { char x = apfad[i], y = npfad[i]; if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; if (x != y) { gleich = 0; break; } }
        if (apfad[i] || npfad[i]) gleich = 0;
        if (!gleich && vfs_exists(npfad)) {
            shell_print_line("Zielname existiert bereits.");
            return;
        }
    }

    text_kopie(sh_ctx_a, sizeof sh_ctx_a, apfad);
    text_kopie(sh_ctx_b, sizeof sh_ctx_b, neu);
    sh_schutz(SCHUTZ_AENDERN,
                   schutz_stufe_pfad(apfad) >= schutz_stufe_pfad(npfad) ? apfad : npfad,
                   0, ren_tat);
}


/* move <alt> <neu>: auf demselben Laufwerk nur der Verzeichniseintrag (schnell, auch Ordner), sonst kopieren und
 * danach loeschen. Ziel ein vorhandener Ordner: hinein (mit dem alten Namen). */
static void move_tat(int ok) {
    if (!ok) { shell_print_line(tr("Abgebrochen.")); return; }
    if (vfs_verschieben(sh_ctx_a, sh_ctx_b) == 0) { shell_print_line(tr("Verschoben.")); return; }
    vfs_zu_gross_fuer_ziel = 0;
    if (vfs_kopieren_baum(sh_ctx_a, sh_ctx_b) == 0 && vfs_loeschen_baum(sh_ctx_a) == 0) { shell_print_line(tr("Verschoben (kopiert und Quelle geloescht).")); return; }
    shell_print_line(tr(vfs_zu_gross_fuer_ziel ? "Die Datei ist groesser als 4 GB - das Ziel (FAT32) kann sie nicht speichern." : "Verschieben fehlgeschlagen."));
}
static void cmd_move(char* arg) {
    char* neu = arg_teilen(arg);
    if (!arg || !arg[0] || !neu) { shell_print_line(tr("Syntax: move <alt> <neu>")); return; }
    char apfad[260], npfad[260];
    pfad_bauen(arg, apfad); pfad_bauen(neu, npfad);
    if (!vfs_exists(apfad)) { shell_print_line(tr("Datei nicht gefunden.")); return; }
    struct vfs_dirent zi;
    if (vfs_stat(npfad, &zi) == 0 && (zi.attributes & VFS_ATTR_DIRECTORY)) {   /* in einen Ordner hinein */
        const char* n = apfad; for (const char* q = apfad; *q; q++) if (*q == '\\') n = q + 1;
        int l = (int)strlen(npfad);
        if (l > 0 && npfad[l - 1] != '\\' && l < 258) npfad[l++] = '\\';
        for (int i = 0; n[i] && l < 259; i++) npfad[l++] = n[i];
        npfad[l] = 0;
    }
    if (vfs_exists(npfad)) { shell_print_line(tr("Zielname existiert bereits.")); return; }
    text_kopie(sh_ctx_a, sizeof sh_ctx_a, apfad);
    text_kopie(sh_ctx_b, sizeof sh_ctx_b, npfad);
    sh_schutz(SCHUTZ_AENDERN, schutz_stufe_pfad(apfad) >= schutz_stufe_pfad(npfad) ? apfad : npfad, 0, move_tat);
}

/* attrib [+r|-r] [+h|-h] [+s|-s] [+a|-a] <datei>: ohne Schalter Anzeige (R H S A) */
static uint8_t attrib_neu;
static void attrib_tat(int ok) {
    if (!ok) { shell_print_line(tr("Abgebrochen.")); return; }
    shell_print_line(tr(vfs_attribute_setzen(sh_ctx_a, attrib_neu) == 0 ? "Attribute gesetzt." : "Attribute setzen fehlgeschlagen."));
}
static void cmd_attrib(char* arg) {
    uint8_t setzen = 0, loeschen = 0; char* p = arg;
    while (p && (*p == '+' || *p == '-')) {
        uint8_t bit = 0; char c = p[1]; if (c >= 'A' && c <= 'Z') c += 32;
        if (c == 'r') bit = 0x01; else if (c == 'h') bit = 0x02; else if (c == 's') bit = 0x04; else if (c == 'a') bit = 0x20;
        if (!bit) { shell_print_line(tr("Syntax: attrib [+r|-r +h|-h +s|-s +a|-a] <datei>")); return; }
        if (*p == '+') setzen |= bit; else loeschen |= bit;
        p += 2; while (*p == ' ') p++;
    }
    if (!p || !*p) { shell_print_line(tr("Syntax: attrib [+r|-r +h|-h +s|-s +a|-a] <datei>")); return; }
    char pfad[260]; pfad_bauen(p, pfad);
    struct vfs_dirent e;
    if (vfs_stat(pfad, &e) != 0) { shell_print_line(tr("Datei nicht gefunden.")); return; }
    if (!setzen && !loeschen) {
        char z[300]; int k = 0;
        z[k++] = (e.attributes & 0x20) ? 'A' : ' '; z[k++] = ' ';
        z[k++] = (e.attributes & 0x04) ? 'S' : ' '; z[k++] = (e.attributes & 0x02) ? 'H' : ' ';
        z[k++] = (e.attributes & 0x01) ? 'R' : ' '; z[k++] = ' '; z[k++] = ' ';
        for (int i = 0; pfad[i] && k < 298; i++) z[k++] = pfad[i];
        z[k] = 0; shell_print_line(z); return;
    }
    attrib_neu = (uint8_t)(((e.attributes & 0x27) | setzen) & ~loeschen);
    text_kopie(sh_ctx_a, sizeof sh_ctx_a, pfad);
    sh_schutz(SCHUTZ_AENDERN, pfad, 1, attrib_tat);
}

/* Kleinbuchstaben-unabhaengiger Vergleich — string.h hat kein
 * strcasecmp()/strstr() in diesem Freestanding-Kernel. */



/* Kontext fuer den verzoegerten Schreibvorgang — warnung_pruefen()
 * ist asynchron (oeffnet ggf. ein Fenster, der Callback kommt erst
 * spaeter). "arg" in cmd_echo() zeigt in den Shell-Befehlspuffer,
 * der sich waehrend der Wartezeit auf eine Nutzerentscheidung
 * schon wieder aendern koennte (naechste Eingabe) — deshalb hier
 * eine eigene, stabile Kopie. */
static char echo_ctx_pfad[260];
static char echo_ctx_text[128];
static int  echo_ctx_tlen;

static void echo_schreiben_bestaetigt(int bestaetigt) {
    if (!bestaetigt) {
        shell_print_line("Abgebrochen.");
        return;
    }

    if (!vfs_exists(echo_ctx_pfad)) {
        if (vfs_create(echo_ctx_pfad) != 0) {
            shell_print_line("Datei konnte nicht angelegt werden.");
            return;
        }
    }

    int fd = vfs_open(echo_ctx_pfad);
    if (fd < 0) {
        shell_print_line("Datei konnte nicht geoeffnet werden.");
        return;
    }

    vfs_write(fd, echo_ctx_text, echo_ctx_tlen);
    vfs_write(fd, "\r\n", 2);
    vfs_close(fd);

    shell_print_line("Geschrieben.");
}

static void cmd_echo(char* arg) {
    if (!arg || !arg[0]) {
        shell_print_line("");
        return;
    }

    /* Nach ">" suchen — dann in eine Datei schreiben */
    char* pfeil = 0;
    for (char* p = arg; *p; p++) {
        if (*p == '>') { pfeil = p; break; }
    }

    if (!pfeil) {
        shell_print_line(arg);
        return;
    }

    /* Text vor dem Pfeil, Dateiname dahinter */
    *pfeil = 0;
    char* datei = pfeil + 1;
    while (*datei == ' ') datei++;

    /* Nachlaufende Leerzeichen im Text entfernen */
    int tlen = strlen(arg);
    while (tlen > 0 && arg[tlen - 1] == ' ') arg[--tlen] = 0;

    if (!datei[0]) {
        shell_print_line("Syntax: echo <text> > <datei>");
        return;
    }

    pfad_bauen(datei, echo_ctx_pfad);

    /* Text VOR der moeglichen Rueckfrage sichern (siehe Kommentar
     * bei echo_ctx_pfad). */
    int i = 0;
    while (arg[i] && i < (int)sizeof(echo_ctx_text) - 1) { echo_ctx_text[i] = arg[i]; i++; }
    echo_ctx_text[i] = 0;
    echo_ctx_tlen = i;

    /* Welche Rueckfrage kommt (Warnstufe / Rechteanfrage), entscheidet schutz.c anhand des Ziels. */
    {
        int da = vfs_exists(echo_ctx_pfad);
        sh_schutz(da ? SCHUTZ_UEBERSCHREIBEN : SCHUTZ_AENDERN, echo_ctx_pfad, da,
                       echo_schreiben_bestaetigt);
    }
}

static void rmdir_tat(int ok);
static int sh_rd_rekursiv = 0;      /* 1 = "rd /s": Ordner samt Inhalt (fuer die verzoegerte Rueckfrage) */
static int sh_rd_leise = 0;         /* 1 = "/q": keine Aufzaehlung */

/* Ordner samt Inhalt loeschen. Das Verzeichnis wird in Durchgaengen gelesen (Loeschen waehrend des Lesens verschiebt die Eintraege). */
static void rd_rek(const char* pfad, int tiefe, int* nf, int* nd, int* fehler) {
    if (tiefe > 16) { (*fehler)++; return; }
    enum { RD_BLOCK = 64 };
    struct vfs_dirent* e = (struct vfs_dirent*)kmalloc(sizeof(struct vfs_dirent) * RD_BLOCK);
    if (!e) { (*fehler)++; return; }
    for (int durchgang = 0; durchgang < 400; durchgang++) {
        int n = 0;
        int dh = vfs_opendir(pfad);
        if (dh < 0) break;
        while (n < RD_BLOCK && vfs_readdir(dh, &e[n]) == 0) {
            const char* nm = e[n].name;
            if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;
            if (e[n].attributes & VFS_ATTR_VOLUME) continue;
            n++;
        }
        vfs_closedir(dh);
        if (n == 0) break;
        int fortschritt = 0;
        for (int i = 0; i < n; i++) {
            char p2[260]; int l = 0;
            for (; pfad[l] && l < 255; l++) p2[l] = pfad[l];
            if (l > 0 && p2[l - 1] != '\\' && l < 255) p2[l++] = '\\';
            for (int k = 0; e[i].name[k] && l < 259; k++) p2[l++] = e[i].name[k];
            p2[l] = 0;
            if (e[i].attributes & VFS_ATTR_DIRECTORY) {
                rd_rek(p2, tiefe + 1, nf, nd, fehler);
                if (vfs_delete(p2) == 0) { (*nd)++; fortschritt++; } else (*fehler)++;
            } else {
                if (vfs_delete(p2) == 0) { (*nf)++; fortschritt++; } else (*fehler)++;
            }
        }
        if (!fortschritt) break;                      /* nichts loeschbar (Schreibschutz ...): nicht endlos wiederholen */
    }
    kfree(e);
}

/* rmdir/rd [/s] [/q] <ordner> -- wie unter Windows: /s = samt Inhalt, /q = ohne Aufzaehlung. Die Rueckfrage der Warnstufen bleibt. */
static void cmd_rmdir(const char* arg) {
    char buf[300]; int bl = 0;
    int rek = 0, leise = 0;
    const char* p = arg ? arg : "";
    char name[260]; int nl = 0;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char* t = p; while (*p && *p != ' ') p++;
        int len = (int)(p - t);
        if (len == 2 && t[0] == '/' && (t[1] == 's' || t[1] == 'S')) { rek = 1; continue; }
        if (len == 2 && t[0] == '/' && (t[1] == 'q' || t[1] == 'Q')) { leise = 1; continue; }
        if (nl > 0 && nl < 258) name[nl++] = ' ';      /* Namen mit Leerzeichen: Teile wieder zusammensetzen */
        for (int k = 0; k < len && nl < 259; k++) name[nl++] = t[k];
    }
    name[nl] = 0; (void)buf; (void)bl;
    if (!name[0]) {
        shell_print_line("Syntax: rmdir [/s] [/q] <verzeichnis>");
        return;
    }
    /* Anfuehrungszeichen um den Namen entfernen ("Mein Ordner") */
    if (nl >= 2 && name[0] == '"' && name[nl - 1] == '"') { for (int k = 0; k < nl - 2; k++) name[k] = name[k + 1]; name[nl - 2] = 0; }
    /* abschliessender Backslash ("ordner\") gehoert nicht zum Namen */
    { int l = (int)strlen(name); while (l > 1 && (name[l - 1] == '\\' || name[l - 1] == '/') && !(l == 3 && name[1] == ':')) name[--l] = 0; }

    char pfad[260];
    pfad_bauen(name, pfad);

    if (!vfs_exists(pfad)) {
        shell_print_line("Verzeichnis nicht gefunden.");
        return;
    }

    /* Ist es leer? Nur "." und ".." duerfen drin sein. */
    int inhalt = 0;
    int dh = vfs_opendir(pfad);
    if (dh >= 0) {
        struct vfs_dirent e;
        while (vfs_readdir(dh, &e) == 0) {
            if (e.name[0] == '.' && (e.name[1] == 0 ||
                (e.name[1] == '.' && e.name[2] == 0))) continue;
            inhalt = 1;
            break;
        }
        vfs_closedir(dh);
    }
    if (inhalt && !rek) {
        shell_print_line("Verzeichnis ist nicht leer. Mit 'rd /s <verzeichnis>' wird es samt Inhalt entfernt.");
        return;
    }

    text_kopie(sh_ctx_a, sizeof sh_ctx_a, pfad);
    sh_rd_rekursiv = rek && inhalt; sh_rd_leise = leise;
    if (sh_rd_rekursiv) sh_schutz(SCHUTZ_LOESCHEN, pfad, 1, rmdir_tat);   /* endgueltig, mit Inhalt: immer Rueckfrage nach Warnstufe */
    else if (schutz_betroffen(pfad)) sh_schutz(SCHUTZ_AENDERN, pfad, 0, rmdir_tat);
    else rmdir_tat(1);
}

static void zahl_zeile(char* z, int* q, int v) {
    char t[12]; int n = 0; if (v <= 0) t[n++] = '0'; while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) z[(*q)++] = t[--n];
    z[*q] = 0;
}

static void rmdir_tat(int ok) {
    if (!ok) { shell_print_line("Abgebrochen."); return; }
    if (sh_rd_rekursiv) {
        int nf = 0, nd = 0, fehler = 0;
        rd_rek(sh_ctx_a, 0, &nf, &nd, &fehler);
        int r = vfs_delete(sh_ctx_a);
        char z[120]; int q = 0; z[0] = 0;
        if (r == 0) {
            const char* a = "Verzeichnis samt Inhalt entfernt: "; for (int i = 0; a[i]; i++) z[q++] = a[i];
            zahl_zeile(z, &q, nf); const char* b = " Datei(en), "; for (int i = 0; b[i]; i++) z[q++] = b[i];
            zahl_zeile(z, &q, nd + 1); const char* c = " Ordner."; for (int i = 0; c[i]; i++) z[q++] = c[i];
            z[q] = 0; shell_print_line(z);
        } else {
            const char* a = "Nicht alles konnte entfernt werden ("; for (int i = 0; a[i]; i++) z[q++] = a[i];
            zahl_zeile(z, &q, fehler); const char* b = " Fehler, Schreibschutz oder zu lange Namen?)."; for (int i = 0; b[i]; i++) z[q++] = b[i];
            z[q] = 0; shell_print_line(z);
        }
        sh_rd_rekursiv = 0;
        return;
    }
    int r = vfs_delete(sh_ctx_a);
    if (r == 0) {
        shell_print_line("Verzeichnis entfernt.");
    } else if (r == -2) {
        shell_print_line("Verzeichnis ist nicht leer.");
    } else {
        shell_print_line("Fehler beim Entfernen.");
    }
}

/*
 * mode — Aufloesungen anzeigen und waehlen
 *
 * Ein Wechsel wirkt erst nach einem Neustart: UEFI GOP ist nach
 * ExitBootServices nicht mehr erreichbar. Der Wunsch landet in
 * EFI\WIN95OS\ANZEIGE.CFG, der Bootloader liest ihn beim naechsten
 * Start.
 */
/* Kleine Ziffernausgabe fuer eine uint64 (Rundlaufzeit in ms) —
 * dasselbe simple Umkehr-Schema wie in cmd_mode() weiter unten, nur
 * hier als eigenstaendige Funktion, weil ping sie ausserhalb der
 * Zeilen-Zusammensetzung braucht. */
static void zahl_anhaengen(char* zeile, int* pos, uint64_t wert) {
    char t[20];
    int n = 0;
    if (wert == 0) {
        t[n++] = '0';
    } else {
        while (wert > 0) { t[n++] = (char)('0' + (wert % 10)); wert /= 10; }
    }
    for (int j = n - 1; j >= 0; j--) zeile[(*pos)++] = t[j];
}

/* Interimskommando, bis das Netzwerk-Systemsteuerung-Applet steht
 * (Plan Abschnitt 13/14, Punkt 7 — "feste IP-Konfiguration" wird dort
 * ausdruecklich als Zwischenschritt vor DHCP genannt). Syntax:
 *   ipconfig                              -> aktuelle Konfiguration anzeigen
 *   ipconfig <ip> <maske> <gateway>       -> setzen (DNS vorerst = Gateway) */
static void cmd_dhcp(const char* arg);
static void cmd_ipconfig(const char* arg) {
    if (arg && strcmp(arg, "dhcp") == 0) {
        /* Ausdruecklicher Nutzerwunsch: gespeicherte feste Konfiguration verwerfen und DHCP verwenden (auch beim naechsten Start). */
        if (ip_konfig_gespeichert()) {
            if (ip_konfig_gespeicherte_loeschen() == 0) shell_print_line("Gespeicherte feste Konfiguration geloescht (beim naechsten Start gilt DHCP).");
            else shell_print_line("Gespeicherte feste Konfiguration konnte NICHT geloescht werden (Schreibzugriff?).");
        } else {
            shell_print_line("Es war keine feste Konfiguration gespeichert.");
        }
        cmd_dhcp(0);
        return;
    }
    if (!arg || !arg[0]) {
        const struct ip_konfig* k = ip_konfig_get();
        if (!k->konfiguriert) {
            shell_print_line("Keine IP-Konfiguration gesetzt.");
            shell_print_line("Syntax: ipconfig <ip> <netzmaske> <gateway>");
            return;
        }
        char text[16];
        ip_zu_string(k->ip, text);
        shell_print("IP-Adresse:  "); shell_print_line(text);
        ip_zu_string(k->netzmaske, text);
        shell_print("Netzmaske:   "); shell_print_line(text);
        ip_zu_string(k->gateway, text);
        shell_print("Gateway:     "); shell_print_line(text);
        ip_zu_string(k->dns, text);
        shell_print("DNS-Server:   "); shell_print_line(text);
        if (ip_dns2_get()) { ip_zu_string(ip_dns2_get(), text); shell_print("DNS 2:       "); shell_print_line(text); }
        if (ip_quelle_get() == IP_QUELLE_DHCP) {
            const struct dhcp_lease* l = dhcp_lease_get();
            if (l->domain[0]) { shell_print("Domain:      "); shell_print_line(l->domain); }
            if (l->lease_s) {
                char z[24]; int n = 0; uint32_t v = l->lease_s;
                if (v == 0xFFFFFFFFu) { shell_print_line("Lease:       unbegrenzt"); }
                else {
                    char t[12]; int tp = 0; if (v == 0) t[tp++] = '0';
                    while (v > 0) { t[tp++] = (char)('0' + v % 10); v /= 10; }
                    while (tp > 0) z[n++] = t[--tp];
                    z[n] = 0;
                    shell_print("Lease:       "); shell_print(z); shell_print_line(" Sekunden");
                }
            }
        }
        shell_print("Quelle:      "); shell_print_line(ip_quelle_get() == IP_QUELLE_DHCP ? "DHCP (nur diese Sitzung)" :
                                                       ip_quelle_get() == IP_QUELLE_FEST ? "fest, gespeichert (C:\\WIN95OS\\SYSTEM\\NETWORK.CFG)" :
                                                       ip_quelle_get() == IP_QUELLE_FEST_OHNE_DATEI ? "fest, nur diese Sitzung (NETWORK.CFG geloescht)" : "unbekannt");
        return;
    }

    /* Drei durch Leerzeichen getrennte Teile aus arg herausschneiden —
     * derselbe simple Trennstil wie beim cmd/arg-Split in
     * execute_command() weiter unten. */
    char puffer[64];
    int i = 0;
    while (arg[i] && i < (int)sizeof(puffer) - 1) { puffer[i] = arg[i]; i++; }
    puffer[i] = 0;

    char* teil_ip = puffer;
    char* teil_maske = 0;
    char* teil_gw = 0;
    for (char* p = puffer; *p; p++) {
        if (*p == ' ') {
            *p = 0;
            if (!teil_maske) teil_maske = p + 1;
            else if (!teil_gw) { teil_gw = p + 1; break; }
        }
    }
    if (!teil_maske || !teil_gw) {
        shell_print_line("Syntax: ipconfig <ip> <netzmaske> <gateway>");
        return;
    }

    uint8_t ip[4], maske[4], gw[4];
    if (!ip_aus_string(teil_ip, ip) || !ip_aus_string(teil_maske, maske) || !ip_aus_string(teil_gw, gw)) {
        shell_print_line("Ungueltige Adresse in der Eingabe.");
        return;
    }

    ip_konfig_setzen(ip, maske, gw, gw);   /* DNS vorerst = Gateway, bis DNS-Server-Feld noetig wird */
    if (ip_konfig_speichern() == 0) {
        shell_print_line("IP-Konfiguration gesetzt und gespeichert.");
    } else {
        shell_print_line("IP-Konfiguration gesetzt (nur fuer diese Sitzung - Speichern fehlgeschlagen).");
    }
    /* Adresspruefung (ARP): sagt nur, was gemessen wurde. Die Konfiguration bleibt wie eingegeben. */
    struct netdev* dev = netdev_default();
    if (dev) {
        shell_print_line("Pruefe per ARP, ob die Adresse schon benutzt wird (ca. 1 s)...");
        uint8_t mac[6] = {0,0,0,0,0,0};
        int r = arp_adresse_pruefen(dev, ip, mac, 0);
        if (r == ARP_PRUEFUNG_BELEGT) {
            static const char hx[] = "0123456789ABCDEF";
            char m[18]; int n = 0;
            for (int i = 0; i < 6; i++) { m[n++] = hx[mac[i] >> 4]; m[n++] = hx[mac[i] & 15]; if (i < 5) m[n++] = ':'; }
            m[n] = 0;
            shell_print("Ein anderes Geraet antwortet auf diese Adresse, MAC: "); shell_print_line(m);
        } else if (r == ARP_PRUEFUNG_KEINE_ANTWORT) {
            arp_ankuendigen(dev, ip);
            shell_print_line("Keine Antwort auf die Pruefung (das beweist nicht, dass die Adresse frei ist).");
        } else if (r == ARP_PRUEFUNG_KEIN_SENDEN) {
            shell_print_line("Adresspruefung nicht moeglich: die Karte hat nichts gesendet.");
        }
    }
}

/* Roher TCP-Smoke-Test, solange es noch keinen HTTP-Client gibt
 * (der kommt als naechstes laut Plan). Syntax:
 *   tcptest <ip> <port> [text]
 * Verbindet, sendet optional den Text (ohne automatisches \r\n —
 * bei HTTP-Tests selbst mitgeben), liest 2s lang jede Antwort und
 * gibt sie roh aus, trennt danach ordentlich. */
static void cmd_tcptest(const char* arg) {
    if (!arg || !arg[0]) {
        shell_print_line("Syntax: tcptest <ip> <port> [text]");
        return;
    }

    char puffer[200];
    int i = 0;
    while (arg[i] && i < (int)sizeof(puffer) - 1) { puffer[i] = arg[i]; i++; }
    puffer[i] = 0;

    char* teil_ip = puffer;
    char* teil_port = 0;
    char* teil_text = 0;
    for (char* p = puffer; *p; p++) {
        if (*p == ' ') {
            *p = 0;
            if (!teil_port) { teil_port = p + 1; }
            else if (!teil_text) { teil_text = p + 1; break; }
        }
    }
    if (!teil_port || !teil_port[0]) {
        shell_print_line("Syntax: tcptest <ip> <port> [text]");
        return;
    }

    uint8_t ziel_ip[4];
    if (!ip_aus_string(teil_ip, ziel_ip)) {
        shell_print_line("Ungueltige IP-Adresse.");
        return;
    }

    uint32_t port_wert = 0;
    for (int j = 0; teil_port[j]; j++) {
        if (teil_port[j] < '0' || teil_port[j] > '9') {
            shell_print_line("Ungueltiger Port.");
            return;
        }
        port_wert = port_wert * 10 + (uint32_t)(teil_port[j] - '0');
    }

    struct netdev* dev = netdev_default();
    if (!dev) {
        shell_print_line("Keine Netzwerkkarte gefunden.");
        return;
    }

    shell_print_line("Verbinde...");
    tcp_handle h = tcp_verbinden(dev, ziel_ip, (uint16_t)port_wert, 300);   /* 3s */
    if (h < 0) {
        shell_print_line("Verbindungsaufbau fehlgeschlagen.");
        return;
    }
    shell_print_line("Verbunden.");

    if (teil_text && teil_text[0]) {
        int gesendet = tcp_senden(h, teil_text, (uint16_t)strlen(teil_text), 300);
        char zeile[48];
        int p = text_an(zeile, 0, "Gesendet: ", sizeof(zeile));
        char zahl[8]; int zi = 0;
        {
            int w2 = gesendet; char rev[8]; int ri = 0;
            if (w2 == 0) rev[ri++] = '0';
            while (w2 > 0) { rev[ri++] = (char)('0' + w2 % 10); w2 /= 10; }
            while (ri > 0) zahl[zi++] = rev[--ri];
            zahl[zi] = 0;
        }
        p = text_an(zeile, p, zahl, sizeof(zeile));
        text_an(zeile, p, " Byte", sizeof(zeile));
        shell_print_line(zeile);
    }

    /* 2s lang alles ausgeben, was ankommt. netdev_poll_alle() MUSS
     * hier explizit aufgerufen werden — ohne das laeuft (anders als
     * in der echten Hauptschleife) niemand die Karte ab, solange
     * dieses Shell-Kommando blockiert (Shell laeuft synchron
     * innerhalb desselben Hauptschleifendurchlaufs, siehe kernel.c). */
    uint64_t start = timer_get_ticks();
    while (timer_get_ticks() - start < 200) {
        netdev_poll_alle();
        timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */
        char antwortpuffer[200];
        int n = tcp_lesen(h, antwortpuffer, sizeof(antwortpuffer) - 1);
        if (n > 0) {
            antwortpuffer[n] = 0;
            shell_print(antwortpuffer);
        } else if (n == -2) {
            shell_print_line("");
            shell_print_line("(Gegenseite hat die Verbindung beendet)");
            break;
        }
    }

    tcp_schliessen(h, 100);
    shell_print_line("");
    shell_print_line("Verbindung geschlossen.");
}

/* netuse - Netzlaufwerke wie "net use" unter Windows:
 *   netuse                                   Liste der Netzlaufwerke
 *   netuse Z: \\server\freigabe [kennwort] [/user:name]   SMB-Freigabe verbinden (ohne /user: als Gast)
 *   netuse Z: 192.168.1.5[:8095]             Win95OS-Ordnerfreigabe verbinden
 *   netuse Z: /delete                        trennen */
static void cmd_netuse(const char* arg) {
    char t[160]; int n = 0;
    while (arg && arg[n] && n < (int)sizeof(t) - 1) { t[n] = arg[n]; n++; }
    t[n] = 0;
    char* w[6]; int wn = 0;
    for (char* p = t; *p && wn < 6; ) {
        while (*p == ' ') p++;
        if (!*p) break;
        w[wn++] = p;
        while (*p && *p != ' ') p++;
        if (*p) *p++ = 0;
    }
    char fehler[160];
    if (wn == 0) {
        char l[26]; int m = netzlw_liste(l, 26);
        if (!m) { shell_print_line("Keine Netzlaufwerke verbunden."); return; }
        for (int i = 0; i < m; i++) {
            char z[120]; int p = 0; z[p++] = l[i]; z[p++] = ':'; z[p++] = ' '; z[p] = 0;
            netzlw_beschreibung(l[i], z + p, (int)sizeof(z) - p);
            shell_print_line(z);
        }
        return;
    }
    if (w[0][0] == 0 || w[0][1] != ':' || w[0][2] != 0) { shell_print_line("Syntax: netuse [X: \\server\freigabe [kennwort] [/user:name] | X: /delete]"); return; }
    char b = w[0][0];
    if (wn == 2 && (strcmp(w[1], "/delete") == 0 || strcmp(w[1], "/d") == 0)) {
        if (netzlw_trennen(b, fehler, (int)sizeof fehler) != 0) shell_print_line(fehler);
        else shell_print_line("Netzlaufwerk getrennt.");
        return;
    }
    if (wn < 2) { shell_print_line("Syntax: netuse X: \\server\freigabe [kennwort] [/user:name]"); return; }
    const char* benutzer = ""; const char* kennwort = "";
    for (int i = 2; i < wn; i++) {
        if (w[i][0] == '/' && w[i][1] == 'u' && w[i][2] == 's' && w[i][3] == 'e' && w[i][4] == 'r' && w[i][5] == ':') benutzer = w[i] + 6;
        else kennwort = w[i];
    }
    if (memcmp(w[1], "https://", 8) == 0) {
        /* Verschluesselte Win95OS-Freigabe: Fingerabdruck holen; unbekannt/anders -> anzeigen, Bestaetigung = die ersten
         * 16 Hexzeichen als drittes Wort (netuse X: https://IP:Port ABCD...) */
        uint8_t fp[32];
        int z = netzlw_https_pruefen(w[1], fp, fehler, (int)sizeof fehler);
        if (z < 0) { shell_print_line(fehler); return; }
        if (z != NETZLW_FP_BEKANNT) {
            char t[100]; tls_fingerabdruck_text(fp, 32, t);
            int ok = wn >= 3 && strlen(w[2]) >= 16;
            if (ok) {
                static const char hx[] = "0123456789ABCDEF";
                for (int i = 0; i < 16 && ok; i++) {
                    char c = w[2][i]; if (c >= 'a' && c <= 'f') c = (char)(c - 32);
                    if (c != hx[(fp[i / 2] >> ((i & 1) ? 0 : 4)) & 15]) ok = 0;
                }
            }
            if (!ok) {
                shell_print_line(z == NETZLW_FP_ANDERS ? "ACHTUNG: Der Fingerabdruck ist ein anderer als beim letzten Verbinden."
                                                       : "Diese Freigabe ist noch nicht bestaetigt.");
                shell_print("Fingerabdruck: "); shell_print_line(t);
                shell_print_line("Mit Systemsteuerung > Dateifreigabe > Details >> auf dem anderen Rechner vergleichen.");
                shell_print_line("Stimmt er, bestaetigen: netuse X: https://... <die ersten 16 Hexzeichen ohne Doppelpunkte>");
                return;
            }
            if (netzlw_https_bestaetigen(w[1], fp) != 0) { shell_print_line("Bestaetigung liess sich nicht speichern."); return; }
        }
    }
    shell_print_line("Verbinde...");
    if (netzlw_verbinden(b, w[1], benutzer, kennwort, fehler, (int)sizeof fehler) != 0) shell_print_line(fehler);
    else shell_print_line("Verbunden.");
}

/* Netzwerkordner-Plan Schritt B: Testbefehl fuer den neuen HTTP-
 * Server. "start"/"stop" schalten das Lauschen um, "dienen <s>"
 * bearbeitet blockierend Anfragen fuer die angegebene Anzahl
 * Sekunden (0 oder fehlend = 10s Vorgabe) — Details zu jeder
 * bearbeiteten Anfrage gehen ans serielle Debug-Log (siehe
 * netzwerkordner.c), hier nur eine kurze Zusammenfassung. */
static void cmd_netzfreigabe(const char* arg) {
    char puffer[64];
    int i = 0;
    while (arg && arg[i] && i < (int)sizeof(puffer) - 1) { puffer[i] = arg[i]; i++; }
    puffer[i] = 0;

    char* teilbefehl = puffer;
    char* rest = 0;
    for (char* p = puffer; *p; p++) {
        if (*p == ' ') { *p = 0; rest = p + 1; break; }
    }

    if (strcmp(teilbefehl, "start") == 0) {
        struct netdev* dev = netdev_default();
        if (!dev) { shell_print_line("Keine Netzwerkkarte gefunden."); return; }
        netzwerkordner_server_starten(dev, NETZWERKORDNER_PORT);
        char zeile[64];
        int p = text_an(zeile, 0, "Netzwerkordner-Server lauscht auf Port ", sizeof(zeile));
        char zahl[8]; int zi = 0;
        { int w = NETZWERKORDNER_PORT; char rev[8]; int ri = 0;
          if (w == 0) rev[ri++] = '0';
          while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
          while (ri > 0) zahl[zi++] = rev[--ri];
          zahl[zi] = 0; }
        p = text_an(zeile, p, zahl, sizeof(zeile));
        text_an(zeile, p, ".", sizeof(zeile));
        shell_print_line(zeile);
    } else if (strcmp(teilbefehl, "stop") == 0) {
        netzwerkordner_server_stoppen();
        shell_print_line("Netzwerkordner-Server beendet.");
    } else if (strcmp(teilbefehl, "dienen") == 0) {
        uint32_t sekunden = 10;
        if (rest && rest[0]) {
            sekunden = 0;
            for (int j = 0; rest[j]; j++) {
                if (rest[j] < '0' || rest[j] > '9') { shell_print_line("Ungueltige Sekundenzahl."); return; }
                sekunden = sekunden * 10 + (uint32_t)(rest[j] - '0');
            }
        }
        shell_print_line("Bediene Anfragen (siehe serielles Debug-Log fuer Details)...");
        uint32_t bearbeitet = 0;
        uint64_t start = timer_get_ticks();
        uint64_t budget_ticks = (uint64_t)sekunden * 100;   /* 100 Hz */
        while (timer_get_ticks() - start < budget_ticks) {
            uint64_t rest_ticks = budget_ticks - (timer_get_ticks() - start);
            if (netzwerkordner_server_bedienen(rest_ticks) == 1) bearbeitet++;
        }
        char zeile[48];
        int p = text_an(zeile, 0, "Fertig, ", sizeof(zeile));
        char zahl[8]; int zi = 0;
        { uint32_t w = bearbeitet; char rev[8]; int ri = 0;
          if (w == 0) rev[ri++] = '0';
          while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
          while (ri > 0) zahl[zi++] = rev[--ri];
          zahl[zi] = 0; }
        p = text_an(zeile, p, zahl, sizeof(zeile));
        text_an(zeile, p, " Anfrage(n) bearbeitet.", sizeof(zeile));
        shell_print_line(zeile);
    } else {
        shell_print_line("Syntax: netzfreigabe start | stop | dienen [sekunden]");
    }
}

/* TLS-Server-Testbefehl (Schritt G) — reiner Handshake-Test per
 * Echo: alles, was der Client sendet, kommt verschluesselt zurueck.
 * Zum Testen z.B. von einem anderen Rechner:
 *   openssl s_client -connect <win95os-ip>:8443
 * (Zertifikatspruefung schlaegt ohne -CAfile erwartungsgemaess fehl
 * — das eigene Zertifikat ist selbstsigniert, siehe
 * signing/tls_server_zertifikat_erzeugen.sh; mit -CAfile
 * signing/win95os_tls_server.crt sollte die Kette sauber durchgehen). */
#define TLS_TESTPORT 8443

/* update pruefen <ordner|http(s)://...> | update einspielen <ordner|http(s)://...> [unsigniert]
 * Wie das Update-Programm, aber fuer die Eingabeaufforderung: zeigt die Herkunft (Signatur, update_signatur.h) und
 * die neueren Komponenten; "einspielen" spielt alle ein. Ein Update ohne gueltige Signatur nur mit dem Zusatz
 * "unsigniert" (in der Shell gibt es keinen Warndialog, der Zusatz ist die Bestaetigung). */
static void cmd_update(const char* arg) {
    char a[160]; int i = 0;
    while (arg && arg[i] && i < (int)sizeof(a) - 1) { a[i] = arg[i]; i++; }
    a[i] = 0;
    char* teil = a; char* quelle_text = 0; char* zusatz = 0;
    for (char* p = a; *p; p++) if (*p == ' ') { *p = 0; quelle_text = p + 1; break; }
    if (quelle_text) for (char* p = quelle_text; *p; p++) if (*p == ' ') { *p = 0; zusatz = p + 1; break; }
    int einspielen = strcmp(teil, "einspielen") == 0;
    if (!einspielen && strcmp(teil, "pruefen") != 0) {
        shell_print_line("Syntax: update pruefen [ordner|http(s)://...] | update einspielen [ordner|http(s)://...] [unsigniert]");
        return;
    }
    if (quelle_text && strcmp(quelle_text, "unsigniert") == 0 && !zusatz) { zusatz = quelle_text; quelle_text = 0; }
    static struct update_einstellungen einst;
    if (!quelle_text || !quelle_text[0]) {   /* ohne Angabe: die eingestellte Quelle bzw. die Vorgabe */
        const char* adresse;
        update_einstellungen_laden(&einst);
        if (einst.updates_deaktiviert) { shell_print_line("Updates sind deaktiviert."); return; }
        update_quelle_wirksam(&einst, &adresse);
        quelle_text = (char*)adresse;
        shell_print("Quelle: "); shell_print_line(quelle_text);
    }
    static struct update_quelle q;
    int ok = ((memcmp(quelle_text, "http://", 7) == 0 || memcmp(quelle_text, "https://", 8) == 0)) ? update_quelle_netzwerk_einrichten(&q, quelle_text) == 0
                                                       : update_quelle_lokal_einrichten(&q, quelle_text) == 0;
    if (!ok) { shell_print_line("Quelle nicht gefunden."); return; }
    struct manifest* um = (struct manifest*)kmalloc(sizeof(struct manifest));
    struct manifest* sm = (struct manifest*)kmalloc(sizeof(struct manifest));
    struct update_signatur* sig = (struct update_signatur*)kmalloc(sizeof(struct update_signatur));
    struct update_eintrag* erg = (struct update_eintrag*)kmalloc(sizeof(struct update_eintrag) * MANIFEST_MAX_EINTRAEGE);
    char* sigtext = (char*)kmalloc(UPDATE_SIG_MAX_GROESSE);
    if (!um || !sm || !sig || !erg || !sigtext) { shell_print_line("Zu wenig Speicher."); goto ende; }
    if (q.manifest_laden(q.kontext, um) != 0) { shell_print_line("Kein gueltiges UPDATE.DAT in der Quelle."); goto ende; }
    {
        int r = manifest_laden(sm);
        if (r == -1) memset(sm, 0, sizeof(struct manifest));   /* noch keines: verglichen wird mit den Dateien */
        else if (r != 0) { shell_print_line("System-Manifest ist beschaedigt."); goto ende; }
    }
    {
        int n = q.signatur_laden ? q.signatur_laden(q.kontext, sigtext, UPDATE_SIG_MAX_GROESSE) : -1;
        update_signatur_pruefen(n > 0 ? sigtext : 0, n > 0 ? (uint32_t)n : 0, um, sig);
        shell_print_line(update_signatur_text(sig->zustand));
        char fp[32];
        if (update_schluessel_fingerabdruck(fp, sizeof(fp))) {
            shell_print("Pruefschluessel: "); shell_print(update_schluessel_name()); shell_print(" "); shell_print_line(fp);
        }
    }
    int anzahl = update_vergleichen(sm, um, erg, MANIFEST_MAX_EINTRAEGE);
    if (anzahl > MANIFEST_MAX_EINTRAEGE) anzahl = MANIFEST_MAX_EINTRAEGE;
    {
        char z[32]; shell_uint64_zu_text((uint64_t)anzahl, z);
        shell_print(z); shell_print_line(" neuere Komponente(n):");
    }
    for (int k = 0; k < anzahl; k++) {
        shell_print("  "); shell_print_line(erg[k].pfad);
        if (erg[k].update_version == 0 && erg[k].installierte_version)
            shell_print_line("    (Loader statt Bootmanager; beim naechsten Start steht Win95OS an erster Stelle der Firmware)");
    }
    if (update_nur_im_release()) { shell_print("Neueres Linux-Abbild: nur im Release, nicht ueber das Update: "); shell_print_line(UPDATE_RELEASE_URL); }
    if (!einspielen || anzahl == 0) goto ende;
    if (sig->zustand != USIG_OK && !(zusatz && strcmp(zusatz, "unsigniert") == 0)) {
        shell_print_line("Nicht eingespielt: Herkunft nicht bestaetigt. Mit dem Zusatz \"unsigniert\" trotzdem einspielen.");
        goto ende;
    }
    {
        static const char* pfade[MANIFEST_MAX_EINTRAEGE];
        for (int k = 0; k < anzahl; k++) pfade[k] = erg[k].pfad;
        int gut = update_anwenden(&q, um, pfade, anzahl, sm, sig);
        manifest_speichern(sm);
        char z1[32], z2[32]; shell_uint64_zu_text((uint64_t)gut, z1); shell_uint64_zu_text((uint64_t)anzahl, z2);
        shell_print(z1); shell_print(" von "); shell_print(z2); shell_print_line(" eingespielt.");
    }
ende:
    if (um) kfree(um);
    if (sm) kfree(sm);
    if (sig) kfree(sig);
    if (erg) kfree(erg);
    if (sigtext) kfree(sigtext);
}

/* cpubench: misst rechenlastige Teile, die nicht vom Netz oder der Platte begrenzt sind (Vergleich -O0/-O2, alte/neue CPU).
 * Je Messung ~1 s, Ergebnis in MB/s bzw. Bildern/s. */
static void bench_zeile(const char* name, uint64_t einheiten, uint64_t ticks, const char* einheit) {
    char z[32]; shell_print("  "); shell_print(name); shell_print(": ");
    uint64_t pro_s = ticks ? einheiten * 100 / ticks : 0;
    shell_uint64_zu_text(pro_s, z); shell_print(z); shell_print(" "); shell_print_line(einheit);
}
static void cmd_cpubench(void) {
    extern uint16_t ip_pruefsumme(const void* data, uint32_t len);
    extern void sha256(const void* daten, size_t len, uint8_t aus[32]);
    extern void wm_redraw_all(void);
    const uint32_t N = 1024 * 1024;
    uint8_t* b = (uint8_t*)kmalloc(N);
    if (!b) { shell_print_line("Zu wenig Speicher."); return; }
    for (uint32_t i = 0; i < N; i++) b[i] = (uint8_t)(i * 2654435761u >> 24);
    shell_print_line("Messe (je ca. 1 s) ...");
    volatile uint32_t senke = 0;
    uint64_t t0, n;
    t0 = timer_get_ticks(); n = 0; while (timer_get_ticks() - t0 < 100) { senke += crc32_berechnen(b, N); n++; }
    bench_zeile("CRC32", n, timer_get_ticks() - t0, "MB/s");
    t0 = timer_get_ticks(); n = 0; while (timer_get_ticks() - t0 < 100) { senke += ip_pruefsumme(b, N); n++; }
    bench_zeile("IP-Pruefsumme", n, timer_get_ticks() - t0, "MB/s");
    { uint8_t h[32]; t0 = timer_get_ticks(); n = 0; while (timer_get_ticks() - t0 < 100) { sha256(b, N, h); senke += h[0]; n++; }
      bench_zeile("SHA-256", n, timer_get_ticks() - t0, "MB/s"); }
    {   /* Datei lesen: groesste Datei unter C:\ (meist KERNEL.BIN), aus dem Zwischenspeicher des Dateisystems */
        int fd = vfs_open("C:\\KERNEL.BIN");
        if (fd >= 0) {
            uint64_t bytes = 0; t0 = timer_get_ticks();
            while (timer_get_ticks() - t0 < 100) { int r = vfs_read(fd, b, N); if (r <= 0) { vfs_close(fd); fd = vfs_open("C:\\KERNEL.BIN"); if (fd < 0) break; continue; } bytes += (uint64_t)r; }
            if (fd >= 0) vfs_close(fd);
            bench_zeile("Datei lesen (C:\\KERNEL.BIN)", bytes / N, timer_get_ticks() - t0, "MB/s");
        }
    }
    {   /* Ganzer Desktop neu zeichnen, ohne gemerkte Fensterinhalte */
        int fp = wm_fensterpuffer_lesen();
        t0 = timer_get_ticks(); n = 0;
        while (timer_get_ticks() - t0 < 100) { wm_mark_dirty(); wm_redraw_all(); n++; }
        bench_zeile("Desktop zeichnen", n, timer_get_ticks() - t0, "Bilder/s");
        (void)fp; wm_mark_dirty();
    }
    (void)senke;
    kfree(b);
}

static void cmd_tlsserver(const char* arg) {
    char puffer[64];
    int i = 0;
    while (arg && arg[i] && i < (int)sizeof(puffer) - 1) { puffer[i] = arg[i]; i++; }
    puffer[i] = 0;

    char* teilbefehl = puffer;
    char* rest = 0;
    for (char* p = puffer; *p; p++) {
        if (*p == ' ') { *p = 0; rest = p + 1; break; }
    }

    if (strcmp(teilbefehl, "start") == 0) {
        struct netdev* dev = netdev_default();
        if (!dev) { shell_print_line("Keine Netzwerkkarte gefunden."); return; }
        tls_horchen(dev, TLS_TESTPORT);
        char zeile[48];
        int p = text_an(zeile, 0, "TLS-Testserver lauscht auf Port ", sizeof(zeile));
        char zahl[8]; int zi = 0;
        { int w = TLS_TESTPORT; char rev[8]; int ri = 0;
          if (w == 0) rev[ri++] = '0';
          while (w > 0) { rev[ri++] = (char)('0' + w % 10); w /= 10; }
          while (ri > 0) zahl[zi++] = rev[--ri];
          zahl[zi] = 0; }
        p = text_an(zeile, p, zahl, sizeof(zeile));
        text_an(zeile, p, ".", sizeof(zeile));
        shell_print_line(zeile);
    } else if (strcmp(teilbefehl, "stop") == 0) {
        tls_horchen_beenden();
        shell_print_line("TLS-Testserver beendet.");
    } else if (strcmp(teilbefehl, "dienen") == 0) {
        uint32_t sekunden = 20;
        if (rest && rest[0]) {
            sekunden = 0;
            for (int j = 0; rest[j]; j++) {
                if (rest[j] < '0' || rest[j] > '9') { shell_print_line("Ungueltige Sekundenzahl."); return; }
                sekunden = sekunden * 10 + (uint32_t)(rest[j] - '0');
            }
        }
        shell_print_line("Warte auf eingehende TLS-Verbindung (Echo)...");
        { extern void tls_init(void); }
        uint64_t start = timer_get_ticks();
        uint64_t budget_ticks = (uint64_t)sekunden * 100;
        tls_handle h = -1;
        while (timer_get_ticks() - start < budget_ticks) {
            uint64_t rest_ticks = budget_ticks - (timer_get_ticks() - start);
            h = tls_annehmen(rest_ticks);
            if (h >= 0) break;
        }
        { char z[160]; const char* a = "Server-Identitaet: "; int k = 0; while (*a) z[k++] = *a++; a = tls_server_identitaet_text(); while (*a && k < 158) z[k++] = *a++; z[k] = 0; shell_print_line(z); }
        if (h < 0) {
            shell_print_line("Kein Client verbunden (Timeout) oder Handshake fehlgeschlagen - siehe serielles Debug-Log.");
            return;
        }
        shell_print_line("TLS-Handshake erfolgreich. Echo laeuft (10s)...");
        uint64_t echo_start = timer_get_ticks();
        while (timer_get_ticks() - echo_start < 1000) {
            netdev_poll_alle();
            timer_lebenszeichen();
            uint8_t puf[200];
            int n = tls_lesen(h, puf, sizeof(puf));
            if (n > 0) {
                tls_senden(h, puf, (uint16_t)n, 300);
            } else if (n == -2 || n == -1) {
                break;
            }
        }
        tls_schliessen(h, 100);
        shell_print_line("Verbindung geschlossen.");
    } else {
        shell_print_line("Syntax: tlsserver start | stop | dienen [sekunden]");
    }
}

/* Plan Abschnitt 13: "Wget-artiges Kommando zum Testen: Datei per
 * HTTP laden und speichern." Ohne Dateinamen wird der Koerper
 * stattdessen direkt ausgegeben (praktisch fuer schnelle Tests, ohne
 * jedes Mal eine Datei anzulegen). Syntax:
 *   wget <url>              -> Koerper in der Shell ausgeben
 *   wget <url> <dateiname>  -> Koerper in eine Datei speichern */
#define WGET_PUFFER_GROESSE 16384

/* WLAN-Testkommando (Etappe 2). Syntax:
 *   wlan scan              -> gefundene Netze auflisten
 *   wlan connect <ssid>    -> mit einem offenen Netz verbinden */
static void cmd_wlan(const char* arg) {
    struct wlan80211_karte* karte = wlan80211_karte_get(0);
    if (!karte) {
        shell_print_line("Keine WLAN-Karte gefunden.");
        return;
    }

    if (!arg || !arg[0]) {
        shell_print_line("Syntax: wlan scan | wlan connect <ssid> | wlan connect-wpa2 <ssid> <passphrase> | wlan connect-wpa3 <ssid> <passwort>");
        return;
    }

    if (strcmp(arg, "scan") == 0) {
        shell_print_line("Suche Netzwerke...");
        int anzahl = wlan80211_scannen(karte, 20);   /* 200ms pro Kanal */
        if (anzahl == 0) {
            shell_print_line("Keine Netzwerke gefunden.");
            return;
        }
        for (int i = 0; i < anzahl; i++) {
            struct wlan80211_netzwerk* n = &karte->gefundene_netze[i];
            char zeile[64];
            int p = text_an(zeile, 0, n->ssid, sizeof(zeile));
            if (n->rsn_sae) p = text_an(zeile, p, n->rsn_psk ? " [WPA2/WPA3]" : " [WPA3-SAE]", sizeof(zeile));
            else if (n->rsn_psk) p = text_an(zeile, p, " [WPA2-PSK]", sizeof(zeile));
            else if (n->verschluesselt) p = text_an(zeile, p, " [verschluesselt, nicht unterstuetzt]", sizeof(zeile));
            else p = text_an(zeile, p, " [offen]", sizeof(zeile));
            shell_print_line(zeile);
        }
        return;
    }

    if (strcmp(arg, "connect") == 0 || (strlen(arg) > 8 && memcmp(arg, "connect ", 8) == 0)) {
        const char* ssid = arg + 8;
        if (strcmp(arg, "connect") == 0 || !ssid[0]) {
            shell_print_line("Syntax: wlan connect <ssid>");
            return;
        }
        shell_print_line("Verbinde...");
        if (wlan80211_verbinden(karte, ssid, 300)) {
            shell_print_line("Verbunden.");
        } else {
            shell_print_line("Verbindung fehlgeschlagen (siehe Diagnose-Log).");
        }
        return;
    }

    if (strcmp(arg, "connect-wpa2") == 0 || (strlen(arg) > 13 && memcmp(arg, "connect-wpa2 ", 13) == 0)) {
        /* Vereinfachtes Aufteilen: erstes Leerzeichen trennt SSID von
         * Passphrase — bricht bei einer SSID MIT Leerzeichen, siehe
         * WLAN_STATUS.md (reiner Testbefehl, kein Anspruch auf
         * Vollstaendigkeit). */
        char puffer[96];
        int i = 0;
        const char* rest = arg + 13;
        while (rest[i] && i < (int)sizeof(puffer) - 1) { puffer[i] = rest[i]; i++; }
        puffer[i] = 0;

        char* ssid = puffer;
        char* passphrase = 0;
        for (char* p = puffer; *p; p++) {
            if (*p == ' ') { *p = 0; passphrase = p + 1; break; }
        }
        if (strcmp(arg, "connect-wpa2") == 0 || !ssid[0] || !passphrase || !passphrase[0]) {
            shell_print_line("Syntax: wlan connect-wpa2 <ssid> <passphrase>");
            return;
        }

        shell_print_line("Verbinde (WPA2)...");
        if (wlan80211_verbinden_wpa2(karte, ssid, passphrase, 300)) {
            shell_print_line("Verbunden.");
        } else {
            shell_print_line("Verbindung fehlgeschlagen (siehe Diagnose-Log - z.B. falsche Passphrase, nicht unterstuetzte Verschluesselung, oder Timeout).");
        }
        return;
    }

    if (strcmp(arg, "connect-wpa3") == 0 || (strlen(arg) > 13 && memcmp(arg, "connect-wpa3 ", 13) == 0)) {
        char puffer[96];
        int i = 0;
        const char* rest = arg + 13;
        while (rest[i] && i < (int)sizeof(puffer) - 1) { puffer[i] = rest[i]; i++; }
        puffer[i] = 0;
        char* ssid = puffer;
        char* passwort = 0;
        for (char* p = puffer; *p; p++) {
            if (*p == ' ') { *p = 0; passwort = p + 1; break; }
        }
        if (strcmp(arg, "connect-wpa3") == 0 || !ssid[0] || !passwort || !passwort[0]) {
            shell_print_line("Syntax: wlan connect-wpa3 <ssid> <passwort>");
            return;
        }
        shell_print_line("Verbinde (WPA3)...");
        if (wlan80211_verbinden_wpa3(karte, ssid, passwort, 300)) {
            shell_print_line("Verbunden.");
        } else {
            shell_print_line("Verbindung fehlgeschlagen:");
            shell_print_line(wlan80211_letzter_fehler()[0] ? wlan80211_letzter_fehler() : "(siehe Diagnose-Log)");
        }
        return;
    }

    shell_print_line("Syntax: wlan scan | wlan connect <ssid> | wlan connect-wpa2 <ssid> <passphrase> | wlan connect-wpa3 <ssid> <passwort>");
}

static void cmd_dhcp(const char* arg) {
    (void)arg;
    struct netdev* dev = netdev_default();
    if (!dev) {
        shell_print_line("Keine Netzwerkkarte gefunden.");
        return;
    }

    shell_print_line("Suche DHCP-Server...");
    if (dhcp_konfigurieren(dev, 1400)) {   /* 6s Gesamtbudget fuer Discover+Request */
        const struct ip_konfig* k = ip_konfig_get();
        char text[16];
        char zeile[48];
        ip_zu_string(k->ip, text);
        int p = text_an(zeile, 0, "IP: ", sizeof(zeile));
        text_an(zeile, p, text, sizeof(zeile));
        shell_print_line(zeile);
        shell_print_line("(nur fuer diese Sitzung - nicht gespeichert, siehe 'ipconfig' fuer feste Adressen)");
    } else {
        shell_print_line("Kein DHCP-Server gefunden oder Anfrage abgelehnt.");
    }
}

/* httpbench <url> <anzahl> [neu] : Messung (Entwicklung) -- <anzahl> GET-Anfragen nacheinander, mit "neu" wird vor jeder Anfrage keine
 * Verbindung wiederverwendet. Ausgabe: Dauer in Ticks (100 = 1 s) und Pool-Statistik. */
static void cmd_httpbench(const char* arg) {
    if (!arg || !arg[0]) { shell_print_line("Syntax: httpbench <url> <anzahl> [neu]"); return; }
    char puffer[300]; int i = 0;
    while (arg[i] && i < (int)sizeof(puffer) - 1) { puffer[i] = arg[i]; i++; }
    puffer[i] = 0;
    char* url = puffer; int n = 10, neu = 0;
    char* p = puffer; while (*p && *p != ' ') p++;
    if (*p == ' ') { *p++ = 0; n = 0; while (*p >= '0' && *p <= '9') { n = n * 10 + (*p - '0'); p++; } while (*p == ' ') p++; if (*p == 'n') neu = 1; }
    struct netdev* dev = netdev_default();
    if (!dev) { shell_print_line("Keine Netzwerkkarte gefunden."); return; }
    uint8_t* koerper = (uint8_t*)kmalloc(WGET_PUFFER_GROESSE);
    if (!koerper) { shell_print_line("Nicht genug Speicher."); return; }
    int ok = 0; uint64_t t0 = timer_get_ticks();
    for (int k = 0; k < n; k++) {
        if (neu) http_pool_leeren();
        struct http_antwort a;
        if (http_get(dev, url, koerper, WGET_PUFFER_GROESSE, &a) && a.status_code == 200) ok++;
    }
    uint64_t dt = timer_get_ticks() - t0;
    int tr, nw, st; http_pool_statistik(&tr, &nw, &st);
    char z[120]; int q = text_an(z, 0, "httpbench: ok ", sizeof z);
    char t[16]; int ti = 0; int v = ok; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, " von ", sizeof z); v = n; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, ", Ticks ", sizeof z); v = (int)dt; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, ", wiederverwendet ", sizeof z); v = tr; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, ", neu ", sizeof z); v = nw; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, ", veraltet ", sizeof z); v = st; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    shell_print_line(z);
    kfree(koerper);
}

/* httppar <url> <anzahl> : Messung (Entwicklung) -- <anzahl> Adressen (<url>?n=0, ?n=1 ...) gleichzeitig ueber den Vorlader holen.
 * Ausgabe: Treffer, geladen, fehlgeschlagen, hoechste gleichzeitige Anzahl, Dauer in Ticks (100 = 1 s). */
static void cmd_httppar(const char* arg) {
    if (!arg || !arg[0]) { shell_print_line("Syntax: httppar <url> <anzahl>"); return; }
    char url[300]; int i = 0;
    while (arg[i] && arg[i] != ' ' && i < (int)sizeof(url) - 24) { url[i] = arg[i]; i++; }
    url[i] = 0;
    const char* p = arg + i; while (*p == ' ') p++;
    int n = 0; while (*p >= '0' && *p <= '9') { n = n * 10 + (*p - '0'); p++; }
    if (n < 1) n = 8; if (n > 90) n = 90;
    vorlader_abbrechen();
    uint8_t* koerper = (uint8_t*)kmalloc(WGET_PUFFER_GROESSE);
    if (!koerper) { shell_print_line("Nicht genug Speicher."); return; }
    uint64_t t0 = timer_get_ticks();
    char u[330];
    for (int k = 0; k < n; k++) {
        int q = text_an(u, 0, url, sizeof u); q = text_an(u, q, "?n=", sizeof u);
        char t[12]; int ti = 0; int v = k; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) u[q++] = t[--ti]; u[q] = 0;
        vorlader_hinzu(u);
    }
    int ok = 0;
    for (int k = 0; k < n; k++) {
        int q = text_an(u, 0, url, sizeof u); q = text_an(u, q, "?n=", sizeof u);
        char t[12]; int ti = 0; int v = k; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) u[q++] = t[--ti]; u[q] = 0;
        struct http_antwort a;
        if (vorlader_holen(u, koerper, WGET_PUFFER_GROESSE, &a) && a.status_code == 200) ok++;
    }
    uint64_t dt = timer_get_ticks() - t0;
    int tr, ge, fe, pm; uint32_t by; vorlader_statistik(&tr, &ge, &fe, &pm, &by);
    char z[160]; char t[16]; int ti = 0; int v;
    int q = text_an(z, 0, "httppar: ok ", sizeof z);
    v = ok; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, " von ", sizeof z); v = n; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, ", Ticks ", sizeof z); v = (int)dt; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, ", gleichzeitig hoechstens ", sizeof z); v = pm; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, ", Treffer ", sizeof z); v = tr; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    q = text_an(z, q, ", fehlgeschlagen ", sizeof z); v = fe; if (!v) t[ti++] = '0'; while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; } while (ti) z[q++] = t[--ti]; z[q] = 0;
    shell_print_line(z);
    kfree(koerper);
    vorlader_abbrechen();
}

static void cmd_wget(const char* arg) {
    if (!arg || !arg[0]) {
        shell_print_line("Syntax: wget <url> [dateiname]");
        return;
    }

    char puffer[300];
    int i = 0;
    while (arg[i] && i < (int)sizeof(puffer) - 1) { puffer[i] = arg[i]; i++; }
    puffer[i] = 0;

    char* url = puffer;
    char* dateiname = 0;
    for (char* p = puffer; *p; p++) {
        if (*p == ' ') { *p = 0; dateiname = p + 1; break; }
    }

    struct netdev* dev = netdev_default();
    if (!dev) {
        shell_print_line("Keine Netzwerkkarte gefunden.");
        return;
    }

    shell_print_line("Lade...");

    /* Beim Speichern in eine Datei: grosser Puffer (32 MB, sonst 8 MB / 1 MB, je nach freiem Speicher); bei Ausgabe auf den
       Bildschirm reichen 16 KB. Vorher galten immer 16 KB, groessere Dateien wurden abgeschnitten. */
    uint32_t gr = WGET_PUFFER_GROESSE;
    uint8_t* koerper = 0;
    if (dateiname && dateiname[0]) {
        static const uint32_t groessen[] = { 32u << 20, 8u << 20, 1u << 20 };
        for (int k = 0; k < 3 && !koerper; k++) { koerper = (uint8_t*)kmalloc(groessen[k]); if (koerper) gr = groessen[k]; }
    }
    if (!koerper) { gr = WGET_PUFFER_GROESSE; koerper = (uint8_t*)kmalloc(gr); }
    if (!koerper) {
        shell_print_line("Nicht genug Speicher.");
        return;
    }

    struct http_antwort antwort;
    uint32_t tcp_vorher = tcp_fehlschlaege();
    if (!http_get(dev, url, koerper, gr, &antwort)) {
        shell_print_line("Anfrage fehlgeschlagen (Netzwerk, DNS oder ungueltige URL).");
        if (tcp_fehlschlaege() != tcp_vorher) shell_print_line(tcp_letzter_grund_text());
        kfree(koerper);
        return;
    }

    char zeile[64];
    int p = text_an(zeile, 0, "Status: ", sizeof(zeile));
    char zahl[8]; int zi = 0;
    {
        int w2 = antwort.status_code; char rev[8]; int ri = 0;
        if (w2 == 0) rev[ri++] = '0';
        while (w2 > 0) { rev[ri++] = (char)('0' + w2 % 10); w2 /= 10; }
        while (ri > 0) zahl[zi++] = rev[--ri];
        zahl[zi] = 0;
    }
    p = text_an(zeile, p, zahl, sizeof(zeile));
    text_an(zeile, p, antwort.body_abgeschnitten ? " (Antwort abgeschnitten)" : "", sizeof(zeile));
    shell_print_line(zeile);

    if (dateiname && dateiname[0]) {
        vfs_create(dateiname);
        int fd = vfs_open(dateiname);
        if (fd < 0) {
            shell_print_line("Datei konnte nicht angelegt werden.");
        } else {
            vfs_write(fd, koerper, (int)antwort.body_len);
            vfs_close(fd);
            char zeile2[64];
            int p2 = text_an(zeile2, 0, "Gespeichert: ", sizeof(zeile2));
            text_an(zeile2, p2, dateiname, sizeof(zeile2));
            shell_print_line(zeile2);
        }
    } else {
        /* Direktausgabe — Nullterminierung fuer shell_print() sicherstellen. */
        if (antwort.body_len < gr) {
            koerper[antwort.body_len] = 0;
        } else {
            koerper[gr - 1] = 0;
        }
        shell_print((const char*)koerper);
        shell_print_line("");
    }

    kfree(koerper);
}

static void cmd_nslookup(const char* arg) {
    if (!arg || !arg[0]) {
        shell_print_line("Syntax: nslookup <hostname>");
        return;
    }

    struct netdev* dev = netdev_default();
    if (!dev) {
        shell_print_line("Keine Netzwerkkarte gefunden.");
        return;
    }

    uint8_t ip[4];
    if (dns_aufloesen(dev, arg, ip)) {
        char text[16];
        ip_zu_string(ip, text);
        char zeile[64];
        int p = text_an(zeile, 0, arg, sizeof(zeile));
        p = text_an(zeile, p, " -> ", sizeof(zeile));
        text_an(zeile, p, text, sizeof(zeile));
        shell_print_line(zeile);
    } else {
        shell_print_line("Aufloesung fehlgeschlagen (Timeout, NXDOMAIN oder kein DNS-Server konfiguriert).");
    }
}

static void cmd_ping6(const char* arg) {
    uint8_t ziel[16];
    if (!ip6_aus_text(arg, ziel)) { shell_print_line("Ungueltige IPv6-Adresse."); return; }
    struct netdev* dev = netdev_default();
    if (!dev) { shell_print_line("Keine Netzwerkkarte gefunden."); return; }
    ip6_bereit_machen(dev);
    char t[48], zeile[96]; ip6_zu_text(ziel, t, sizeof t);
    int p = 0; const char* a = "Ping an "; while (*a) zeile[p++] = *a++; for (int i = 0; t[i]; i++) zeile[p++] = t[i]; zeile[p++] = ':'; zeile[p] = 0;
    shell_print_line(zeile);
    for (int v = 0; v < 4; v++) shell_print_line(ip6_ping(dev, ziel, 200) ? "  Antwort erhalten" : "  Zeitueberschreitung");
}

static void cmd_ip6(void) {
    struct netdev* dev = netdev_default();
    if (!dev) { shell_print_line("Keine Netzwerkkarte gefunden."); return; }
    ip6_bereit_machen(dev);
    uint8_t a[16]; char t[48], z[96];
    if (ip6_eigene_adresse(0, a)) { ip6_zu_text(a, t, sizeof t); int p = 0; const char* m = "Link-lokal:  "; while (*m) z[p++] = *m++; for (int i = 0; t[i]; i++) z[p++] = t[i]; z[p] = 0; shell_print_line(z); }
    if (ip6_eigene_adresse(1, a)) { ip6_zu_text(a, t, sizeof t); int p = 0; const char* m = "Global/ULA:  "; while (*m) z[p++] = *m++; for (int i = 0; t[i]; i++) z[p++] = t[i]; z[p] = 0; shell_print_line(z); }
    else shell_print_line("Global/ULA:  keine (kein Router-Advertisement empfangen)");
    if (ip6_router(a)) { ip6_zu_text(a, t, sizeof t); int p = 0; const char* m = "Router:      "; while (*m) z[p++] = *m++; for (int i = 0; t[i]; i++) z[p++] = t[i]; z[p] = 0; shell_print_line(z); }
}

static void cmd_ping(const char* arg) {
    if (!arg || !arg[0]) {
        shell_print_line("Syntax: ping <IP-Adresse>");
        return;
    }
    { int d6 = 0; for (const char* q = arg; *q; q++) if (*q == ':') d6 = 1; if (d6) { cmd_ping6(arg); return; } }

    uint8_t ziel_ip[4];
    if (!ip_aus_string(arg, ziel_ip)) {
        shell_print_line("Ungueltige IP-Adresse.");
        return;
    }

    struct netdev* dev = netdev_default();
    if (!dev) {
        shell_print_line("Keine Netzwerkkarte gefunden.");
        return;
    }

    char zeile[80];
    int pos = 0;
    const char* praefix = "Ping an ";
    for (int i = 0; praefix[i]; i++) zeile[pos++] = praefix[i];
    char ip_text[16];
    ip_zu_string(ziel_ip, ip_text);
    for (int i = 0; ip_text[i]; i++) zeile[pos++] = ip_text[i];
    zeile[pos++] = ':'; zeile[pos++] = ' '; zeile[pos] = 0;
    shell_print_line(zeile);

    /* Vier Versuche, wie klassisches ping — jeweils 2s Timeout
     * (200 Ticks bei 100 Hz). */
    for (int versuch = 0; versuch < 4; versuch++) {
        uint64_t rtt_ticks = 0;
        int erfolg = icmp_ping(dev, ziel_ip, 200, &rtt_ticks);

        pos = 0;
        if (erfolg) {
            const char* txt = "Antwort von ";
            for (int i = 0; txt[i]; i++) zeile[pos++] = txt[i];
            for (int i = 0; ip_text[i]; i++) zeile[pos++] = ip_text[i];
            const char* txt2 = ": Zeit=";
            for (int i = 0; txt2[i]; i++) zeile[pos++] = txt2[i];
            zahl_anhaengen(zeile, &pos, rtt_ticks * 10);   /* Ticks (10ms bei 100 Hz) -> ms */
            zeile[pos++] = 'm'; zeile[pos++] = 's';
        } else {
            const char* txt = "Zeitueberschreitung der Anfrage.";
            for (int i = 0; txt[i]; i++) zeile[pos++] = txt[i];
        }
        zeile[pos] = 0;
        shell_print_line(zeile);
    }
}

static void cmd_mode(const char* arg) {
    uint32_t anzahl = display_mode_count();

    if (anzahl == 0) {
        shell_print_line("Keine Aufloesungen gemeldet.");
        return;
    }

    /* Ohne Argument: Liste zeigen */
    if (!arg || !arg[0]) {
        shell_print_line("Verfuegbare Aufloesungen:");

        for (uint32_t i = 0; i < anzahl; i++) {
            uint32_t w, h;
            if (!display_get_mode(i, &w, &h)) continue;

            char zeile[48];
            int pos = 0;

            zeile[pos++] = ' ';
            zeile[pos++] = (i == display_active_mode()) ? '*' : ' ';
            zeile[pos++] = ' ';

            /* Nummer */
            if (i < 10) {
                zeile[pos++] = (char)('0' + i);
            } else {
                zeile[pos++] = (char)('0' + i / 10);
                zeile[pos++] = (char)('0' + i % 10);
            }
            zeile[pos++] = ':';
            zeile[pos++] = ' ';

            /* Breite x Hoehe */
            char t[8]; int n = 0; uint32_t v = w;
            while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; }
            for (int j = n - 1; j >= 0; j--) zeile[pos++] = t[j];
            zeile[pos++] = 'x';
            n = 0; v = h;
            while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; }
            for (int j = n - 1; j >= 0; j--) zeile[pos++] = t[j];

            zeile[pos] = 0;
            shell_print_line(zeile);
        }

        shell_print_line("");
        shell_print_line("Waehlen mit: mode <nummer>");
        shell_print_line("(wirkt nach einem Neustart)");
        return;
    }

    /* Mit Argument: Modus waehlen */
    uint32_t nummer = 0;
    for (int i = 0; arg[i]; i++) {
        if (arg[i] < '0' || arg[i] > '9') {
            shell_print_line("Syntax: mode <nummer>");
            return;
        }
        nummer = nummer * 10 + (uint32_t)(arg[i] - '0');
    }

    if (nummer >= anzahl) {
        shell_print_line("Diese Nummer gibt es nicht.");
        return;
    }

    if (display_set_mode(nummer) == 0) {
        shell_print_line("Gespeichert. Wirkt nach einem Neustart.");
    } else {
        shell_print_line("Konnte nicht gespeichert werden.");
    }
}

/* ─── Kommando parsen und ausführen ─── */

/* Batchdatei zu einem Befehlsnamen suchen: Name, Name.BAT, Name.CMD */
static char sh_skript[260];
static int ende_ist(const char* n, const char* e) {
    int a = (int)strlen(n), b = (int)strlen(e);
    if (b > a) return 0;
    for (int i = 0; i < b; i++) {
        char c = n[a - b + i]; if (c >= 'a' && c <= 'z') c -= 32;
        if (c != e[i]) return 0;
    }
    return 1;
}
int shell_skript_finden(const char* name, char* out) {
    if (strlen(name) > 240) return 0;
    pfad_bauen(name, out);
    if ((ende_ist(name, ".BAT") || ende_ist(name, ".CMD")) && vfs_exists(out)) return 1;
    int l = (int)strlen(out);
    static const char* const ext[] = { ".BAT", ".CMD", 0 };
    for (int i = 0; ext[i]; i++) {
        for (int k = 0; k < 5; k++) out[l + k] = ext[i][k];
        if (vfs_exists(out)) return 1;
    }
    out[l] = 0;
    return 0;
}

/* ─── Schnittstelle fuer batch.c ─── */
const char* shell_aktueller_pfad(void) { return current_path; }
void shell_pfad_aufloesen(const char* name, char* out) { pfad_bauen(name, out); }
void shell_verzeichnis_setzen(const char* p) {
    int n = 0;
    while (p[n] && n < 259) { current_path[n] = p[n]; n++; }
    current_path[n] = 0;
}
void shell_ausgabe(const char* t) { shell_print(t); }
void shell_ausgabe_zeile(const char* t) { shell_print_line(t); }
void shell_prompt_zeigen(void) { shell_print_prompt(); }
void shell_ausgabe_prompt_zeile(const char* t) { shell_print(current_path); shell_putchar('>'); shell_print_line(t); }
static void execute_command(void);
void shell_zeile_ausfuehren(const char* zeile) {
    int n = 0;
    while (zeile[n] && n < CMD_MAX_LEN - 1) { cmd_buf[n] = zeile[n]; n++; }
    cmd_buf[n] = 0;
    shell_errorlevel = 0;
    execute_command();
    cmd_len = 0;
}

/* Name oder Pfad eines vorhandenen Programms (.EXE/.ELF oder ELF ohne Endung) im aktuellen Ordner bzw. am
 * angegebenen Ort? Dann voller Pfad in out. Gesucht wird nur dort (wie cmd.exe ohne PATH), nicht auf allen Laufwerken. */
static int sh_programm_pfad(const char* name, char* out, int max) {
    static const char* const endung[] = { "", ".exe", ".elf" };
    if (!name || !name[0] || name[0] == '"') return 0;
    char basis[260]; pfad_bauen(name, basis);
    for (int e = 0; e < 3; e++) {
        char p[260]; int k = 0;
        for (int i = 0; basis[i] && k < 250; i++) p[k++] = basis[i];
        for (int i = 0; endung[e][i] && k < 259; i++) p[k++] = endung[e][i];
        p[k] = 0;
        struct vfs_dirent st;
        if (vfs_stat(p, &st) != 0 || (st.attributes & VFS_ATTR_DIRECTORY)) continue;
        int l = (int)strlen(p), ok = 0;
        if (l > 4 && p[l - 4] == '.') {
            char a = p[l - 3] | 32, b = p[l - 2] | 32, c = p[l - 1] | 32;
            ok = (a == 'e' && b == 'x' && c == 'e') || (a == 'e' && b == 'l' && c == 'f');
        } else {
            int hat_punkt = 0; for (int i = l - 1; i >= 0 && p[i] != '\\'; i--) if (p[i] == '.') hat_punkt = 1;
            if (!hat_punkt) {
                int fd = vfs_open(p); uint8_t m[4] = { 0 };
                if (fd >= 0) { ok = vfs_read(fd, m, 4) == 4 && m[0] == 0x7F && m[1] == 'E' && m[2] == 'L' && m[3] == 'F'; vfs_close(fd); }
            }
        }
        if (ok) { text_kopie(out, max, p); return 1; }
    }
    return 0;
}

static void execute_command(void) {
    /* Führende Leerzeichen überspringen */
    char* cmd = cmd_buf;
    while (*cmd == ' ') cmd++;

    if (diskpart_aktiv) {
        if (!dp_zeile(cmd)) diskpart_aktiv = 0;
        return;
    }
    if (strcmp(cmd, "diskpart") == 0) { diskpart_aktiv = 1; dp_start(); return; }

    if (*cmd == 0) return;

    /* "D:" allein wechselt das Laufwerk */
    if (((cmd[0] >= 'a' && cmd[0] <= 'z') || (cmd[0] >= 'A' && cmd[0] <= 'Z')) && cmd[1] == ':') {
        int i = 2; while (cmd[i] == ' ') i++;
        if (cmd[i] == 0) { lw_wechseln(cmd[0]); return; }
    }

    /* Programm in Anfuehrungszeichen ("C:\Program Files\dotnet\dotnet.exe" Datei.dll): wie unter Windows; gleicher Weg wie "run" */
    if (*cmd == '"') {
        char zeile[CMD_MAX_LEN]; int k = 0;
        const char* r = "run "; while (*r && k < CMD_MAX_LEN - 1) zeile[k++] = *r++;
        for (int i = 0; cmd[i] && k < CMD_MAX_LEN - 1; i++) zeile[k++] = cmd[i];
        zeile[k] = 0;
        shell_zeile_ausfuehren(zeile);
        return;
    }

    /* Kommando und Argument trennen */
    char* arg = cmd;
    while (*arg && *arg != ' ') arg++;
    if (*arg == ' ') {
        *arg = 0;
        arg++;
        while (*arg == ' ') arg++;
    }

    /* Befehlsnamen ohne Gross-/Kleinschreibung (wie bei Windows: DIR = dir) */
    for (char* c = cmd; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);

    /* Kommando ausführen */
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
        cmd_help();
    } else if (strcmp(cmd, "ver") == 0) {
        cmd_ver();
    } else if (strcmp(cmd, "cls") == 0) {
        cmd_cls();
    } else if (strcmp(cmd, "dir") == 0) {
        cmd_dir(arg);
    } else if (strcmp(cmd, "type") == 0) {
        cmd_type(arg);
    } else if (strcmp(cmd, "cfgtest") == 0) {
        cmd_cfgtest();
    } else if (strcmp(cmd, "kontentest") == 0) {
        cmd_kontentest();
    } else if (strcmp(cmd, "rawdir") == 0) {
        cmd_rawdir();
    } else if (strcmp(cmd, "tontest") == 0) {
        cmd_tontest();
    } else if (strcmp(cmd, "kopietest") == 0) {
        cmd_kopietest(arg);
    } else if (strcmp(cmd, "boottest") == 0) {
        cmd_boottest(arg);
    } else if (strcmp(cmd, "trim") == 0) {
        cmd_trim(arg);
    } else if (strcmp(cmd, "cd..") == 0) {
        /* Ohne Leerzeichen geschrieben — unter DOS gaengig,
         * weil "cd" und ".." dort nicht getrennt werden mussten. */
        cmd_cd("..");
    } else if (strcmp(cmd, "cd\\") == 0 || strcmp(cmd, "cd/") == 0) {
        cmd_cd("\\");
    } else if (strcmp(cmd, "cd") == 0) {
        cmd_cd(arg);
    } else if (strcmp(cmd, "mkdir") == 0 || strcmp(cmd, "md") == 0) {
        cmd_mkdir(arg);
    } else if (strcmp(cmd, "ping") == 0) {
        cmd_ping(arg);
    } else if (strcmp(cmd, "ip6") == 0) {
        cmd_ip6();
    } else if (strcmp(cmd, "nslookup") == 0) {
        cmd_nslookup(arg);
    } else if (strcmp(cmd, "netbench") == 0) {
        netbench_ausfuehren(arg, shell_print_line);
    } else if (strcmp(cmd, "tcptest") == 0) {
        cmd_tcptest(arg);
    } else if (strcmp(cmd, "netzfreigabe") == 0) {
        cmd_netzfreigabe(arg);
    } else if (strcmp(cmd, "netuse") == 0) {
        cmd_netuse(arg);
    } else if (strcmp(cmd, "tlsserver") == 0) {
        cmd_tlsserver(arg);
    } else if (strcmp(cmd, "95get") == 0) {
        extern void get95_befehl(const char* arg);
        get95_befehl(arg);   /* Paketverwaltung, get95.c */
    } else if (strcmp(cmd, "update") == 0) {
        cmd_update(arg);
    } else if (strcmp(cmd, "cpubench") == 0) {
        cmd_cpubench();
    } else if (strcmp(cmd, "usbzustand") == 0) {
        usb_zustand_zeilen(shell_print_line);
    } else if (strcmp(cmd, "netzzustand") == 0) {
        static char nz[900];
        tcp_zustand_text(nz, sizeof nz);
        char* a = nz;
        for (char* c = nz; ; c++) { if (*c == '\n' || !*c) { int ende = !*c; *c = 0; shell_print_line(a); if (ende) break; a = c + 1; } }
    } else if (strcmp(cmd, "ssdzustand") == 0) {
        int da = 0;
        for (int nr = 0; nr < 4; nr++) {
            const struct nvme_gesundheit* g;
            if (!ssd_zustand_get(nr, &g)) continue;
            da = 1;
            ssd_zustand_zeilen(nr, shell_print_line);
        }
        if (!da) shell_print_line("Keine NVMe-SSD mit lesbarem Gesundheitsprotokoll gefunden.");
    } else if (strcmp(cmd, "hardwarebericht") == 0) {
        shell_print_line(hardwarebericht_schreiben() == 0 ? "Geschrieben: C:\\WIN95OS\\Hardware.log" : "Konnte C:\\WIN95OS\\Hardware.log nicht schreiben (Laufwerk schreibgeschuetzt?).");
    } else if (strcmp(cmd, "wget") == 0) {
        cmd_wget(arg);
    } else if (strcmp(cmd, "httpbench") == 0) {
        cmd_httpbench(arg);
    } else if (strcmp(cmd, "httppar") == 0) {
        cmd_httppar(arg);
    } else if (strcmp(cmd, "js") == 0) {
        static char js_aus[400];
        if (!arg || !arg[0]) shell_print_line("Syntax: js <JavaScript-Ausdruck>");
        else { qjs_selbsttest(arg, js_aus, sizeof js_aus); shell_print_line(js_aus); }
    } else if (strcmp(cmd, "warntest") == 0) {
        int n = (arg && arg[0] >= '1' && arg[0] <= '6' && !arg[1]) ? arg[0] - '0' : 0;
        if (!n) shell_print_line("Syntax: warntest <1-6>  (zeigt die Warnung der Stufe)");
        else schutz_test(n, warntest_ende);
    } else if (strcmp(cmd, "dhcp") == 0) {
        cmd_dhcp(arg);
    } else if (strcmp(cmd, "wlan") == 0) {
        cmd_wlan(arg);
    } else if (strcmp(cmd, "ipconfig") == 0) {
        cmd_ipconfig(arg);
    } else if (strcmp(cmd, "pkg") == 0) {
        if (!arg || !arg[0]) shell_print_line("Syntax: pkg <datei.pkg>   (Installationsfenster fuer ein Programmpaket)");
        else { char pfad[260]; pfad_bauen(arg, pfad); if (!vfs_exists(pfad)) shell_print_line("Datei nicht gefunden."); else { extern void paket_dialog_oeffnen(const char*); paket_dialog_oeffnen(pfad); } }
    } else if (strcmp(cmd, "linux") == 0) {
        if (!arg || !arg[0]) {
            shell_print_line("Syntax: linux <programm> [argumente]   (statisch gelinktes Linux-x86-64-ELF)");
            shell_print_line("Das Wurzelverzeichnis des Programms ist \\LINUX. Liegt daneben ein Linux-Dateisystem (\\LINUX.000), startet 'linux /bin/sh' daraus.");
        } else {
            char pf[260], rest[480]; int n = 0;
            while (arg[n] && arg[n] != ' ' && n < 250) { pf[n] = arg[n]; n++; }
            pf[n] = 0;
            while (arg[n] == ' ') n++;
            int k = 0; while (arg[n] && k < 479) rest[k++] = arg[n++]; rest[k] = 0;
            char pfad[260];
            if (pf[0] == '/') { int q = 0; while (pf[q] && q < 259) { pfad[q] = pf[q]; q++; } pfad[q] = 0; }   /* Programm im ext2-Image (\\LINUX.000) */
            else pfad_bauen(pf, pfad);
            if (pf[0] != '/' && !vfs_exists(pfad)) { shell_print_line("Datei nicht gefunden."); }
            else {
                extern int linux_starten(const char*, const char*, const char*);
                int r = linux_starten(pfad, rest, 0);
                if (r < 0 && pf[0] == '/') {
                    /* Skripte (#!), Verknuepfungen und Programme unter /host laedt der Starter nicht selbst: ueber /usr/bin/env
                     * aus dem Linux-Abbild, dessen execve sie aufloest (z. B. "linux /usr/bin/steam") */
                    char r2[590]; int q = 0;
                    for (int i = 0; pfad[i] && q < 580; i++) r2[q++] = pfad[i];
                    if (rest[0] && q < 580) r2[q++] = ' ';
                    for (int i = 0; rest[i] && q < 588; i++) r2[q++] = rest[i];
                    r2[q] = 0;
                    r = linux_starten("/usr/bin/env", r2, 0);
                }
                if (r < 0) shell_print_line("Linux-Programm konnte nicht gestartet werden.");
            }
        }
    } else if (strcmp(cmd, "run") == 0 || strcmp(cmd, "start") == 0) {
        if (!arg || !arg[0]) {
            shell_print_line("Syntax: run <name> [Argumente]   (Namen mit Leerzeichen in \"...\")");
            shell_print_line("Gesucht wird im aktuellen Ordner, in \\Programme, bei den installierten Programmen und auf allen Laufwerken.");
        } else {
            /* Gemeinsamer Weg mit dem Ausfuehren-Dialog (ausfuehren.c): aktueller Ordner, bekannte Orte, eingebaute
               Programme, dann ueberall auf allen Laufwerken; Argumente hinter dem Namen ("run RG.EXE --version"),
               Namen mit Leerzeichen in Anfuehrungszeichen. */
            extern const char* w_cmd_roh;
            char gefunden[260]; int art = 0;
            int ergebnis = ausfuehren_befehl(arg, current_path, &art, gefunden, sizeof gefunden);
            if (ergebnis == AUSF_NICHT_GEFUNDEN) {
                shell_print_line("Datei nicht gefunden.");
                shell_print_line("Gesucht im aktuellen Ordner, in \\Programme, bei den installierten Programmen und auf allen Laufwerken.");
                goto run_fertig;
            }
            if (ergebnis >= 0 && art == 2) {
                if (gefunden[0]) { shell_print("Geoeffnet: "); shell_print_line(gefunden); }
                else shell_print_line("Geoeffnet.");
                goto run_fertig;
            }
            if (gefunden[0] && ergebnis >= 0) { shell_print("Gefunden: "); shell_print_line(gefunden); }
            w_cmd_roh = 0;
            if (ergebnis >= 0) {
                shell_print("Gestartet als Task ");
                char id_str[8];
                int pos = 0, v = ergebnis;
                if (v == 0) id_str[pos++] = '0';
                else {
                    char t[8]; int tp = 0;
                    while (v > 0) { t[tp++] = (char)('0' + v % 10); v /= 10; }
                    for (int j = tp - 1; j >= 0; j--) id_str[pos++] = t[j];
                }
                id_str[pos] = 0;
                shell_print_line(id_str);
            } else {
                /* Sagen, WAS schiefging — nicht nur dass etwas
                 * schiefging. */
                switch (ergebnis) {
                    case ELF_ERR_NOT_FOUND:
                        shell_print_line("Datei nicht gefunden.");
                        break;
                    case ELF_ERR_TOO_SHORT:
                        shell_print_line("Datei ist zu klein - kein gueltiges Programm.");
                        break;
                    case ELF_ERR_INVALID:
                        shell_print_line("Kein gueltiges ELF64-Programm.");
                        break;
                    case ELF_ERR_PE32:
                    case ELF_ERR_PE_ANDERS:
                    case ELF_ERR_WINDOWS:
                    case ELF_ERR_DOTNET:
                        shell_print_line(elf_fehlertext(ergebnis));
                        break;
                    case ELF_ERR_NO_MEMORY:
                        shell_print_line("Nicht genug Speicher.");
                        break;
                    case ELF_ERR_LOAD:
                        shell_print_line("Programm liess sich nicht laden.");
                        break;
                    case ELF_ERR_TASK:
                        shell_print_line("Keine freie Task (zu viele Programme?).");
                        break;
                    case ELF_ERR_RICHTLINIE:
                        shell_print_line("Durch eine Richtlinie gesperrt.");
                        break;
                    case ELF_ERR_ABGESICHERT:
                        shell_print_line("Nicht verfuegbar: Abgesicherter/Offline-Modus");
                        shell_print_line("erlaubt keine Benutzerprogramme.");
                        break;
                    default:
                        shell_print_line("Start fehlgeschlagen.");
                        break;
                }
            }
        }
        run_fertig: ;
    } else if (strcmp(cmd, "del") == 0 || strcmp(cmd, "erase") == 0) {
        cmd_del(arg);
    } else if (strcmp(cmd, "copy") == 0) {
        cmd_copy(arg);
    } else if (strcmp(cmd, "ren") == 0 || strcmp(cmd, "rename") == 0) {
        cmd_ren(arg);
    } else if (strcmp(cmd, "move") == 0) {
        cmd_move(arg);
    } else if (strcmp(cmd, "attrib") == 0) {
        cmd_attrib(arg);
    } else if (strcmp(cmd, "echo") == 0) {
        cmd_echo(arg);
    } else if (strcmp(cmd, "rmdir") == 0 || strcmp(cmd, "rd") == 0) {
        cmd_rmdir(arg);
    } else if (strcmp(cmd, "preempt") == 0) {
        /* Verdraengendes Umschalten ein-/ausschalten.
         * Programme mit eigener Ereignisschleife brauchen es —
         * ohne bekommen sie nach dem ersten task_yield() nie
         * wieder Rechenzeit. */
        if (arg && (arg[0] == 'o' || arg[0] == 'O')) {
            if (arg[1] == 'n' || arg[1] == 'N') {
                timer_set_preemption(1);
                shell_print_line("Verdraengung EIN.");
            } else {
                timer_set_preemption(0);
                shell_print_line("Verdraengung AUS.");
            }
        } else {
            shell_print(timer_get_preemption()
                        ? "Verdraengung ist EIN"
                        : "Verdraengung ist AUS");
            shell_print_line("  (preempt on / preempt off)");
        }
    } else if (strcmp(cmd, "progkern") == 0) {
        /* Wo laufen Programme? auto = Zusatzkerne (SMP), bsp = nur Hauptkern. */
        extern int elf_kern_modus;
        if (arg && arg[0] == 'b') { elf_kern_modus = 1; shell_print_line("Programme laufen nur auf dem Hauptkern (bsp)."); }
        else if (arg && arg[0] == 'a') { elf_kern_modus = 0; shell_print_line("Programme verteilen sich auf alle Kerne (auto)."); }
        else { shell_print(elf_kern_modus ? "Modus: bsp" : "Modus: auto"); shell_print_line("  (progkern auto / progkern bsp)"); }
    } else if (strcmp(cmd, "gfxpuffer") == 0) {
        /* Fensterpuffer (flimmerfrei) ein/aus; aus = direktes Zeichnen wie frueher. */
        extern int g_gfx_puffer;
        if (arg && strcmp(arg, "off") == 0) { g_gfx_puffer = 0; shell_print_line("Fensterpuffer AUS (direktes Zeichnen, kann flimmern)."); }
        else if (arg && strcmp(arg, "on") == 0) { g_gfx_puffer = 1; shell_print_line("Fensterpuffer EIN."); }
        else { shell_print(g_gfx_puffer ? "Fensterpuffer ist EIN" : "Fensterpuffer ist AUS"); shell_print_line("  (gfxpuffer on / gfxpuffer off)"); }
    } else if (strcmp(cmd, "mode") == 0) {
        cmd_mode(arg);
    } else if (strcmp(cmd, "taskmgr") == 0 || strcmp(cmd, "tasks") == 0) {
        extern void programm_taskmgr_open(void);
        programm_taskmgr_open();
    } else if (strcmp(cmd, "exit") == 0) {
        { int w = shell_win_id; wm_destroy_window(w); shell_fenster_weg(w); }
        return;
    } else if (shell_befehle2(cmd, arg)) {
        /* shutdown, date, time, whoami, uptime, mem, systeminfo, tasklist, taskkill, tree, find (shell_befehle2.c) */
    } else if (shell_skript_finden(cmd, sh_skript)) {
        batch_starten(sh_skript, arg);
    } else if (sh_programm_pfad(cmd, sh_skript, sizeof sh_skript)) {
        /* Nov 2026: Programm direkt per Name oder Pfad starten (wie bei Windows: "C:\Spiele\SPIEL.EXE",
         * "SPIEL" im aktuellen Ordner) - gleicher Weg wie "run". */
        char zeile[CMD_MAX_LEN]; int k = 0;
        const char* r = "run "; while (*r && k < CMD_MAX_LEN - 1) zeile[k++] = *r++;
        for (int i = 0; sh_skript[i] && k < CMD_MAX_LEN - 1; i++) zeile[k++] = sh_skript[i];
        if (arg && *arg) { if (k < CMD_MAX_LEN - 1) zeile[k++] = ' '; for (int i = 0; arg[i] && k < CMD_MAX_LEN - 1; i++) zeile[k++] = arg[i]; }
        zeile[k] = 0;
        shell_zeile_ausfuehren(zeile);
    } else {
        shell_print("'");
        shell_print(cmd);
        shell_print_line("' ist kein bekannter Befehl.");
        shell_print_line("Tippe 'help' fuer eine Liste der Befehle.");
    }
}

/* ─── Window Manager Callbacks ─── */

static int konsole_sel(int* a, int* b) {
    if (!sel_da || sel_win != shell_win_id || sel_anker == sel_ende) return 0;
    *a = sel_anker < sel_ende ? sel_anker : sel_ende; *b = sel_anker < sel_ende ? sel_ende : sel_anker;
    return 1;
}
/* Maus in der Ausgabe: art 0 Druck, 1 Ziehen, 2 Loslassen */
static void konsole_maus(int ctx, int art, int32_t mx, int32_t my) {
    (void)ctx;
    if (art == 2) return;
    int col = (mx - ko_x0) / FONT_WIDTH, row = view_top + (my - ko_y0) / FONT_HEIGHT;
    if (my < ko_y0) row = view_top - 1;
    if (col < 0) col = 0; if (col > SHELL_COLS) col = SHELL_COLS;
    if (row < 0) row = 0; if (row >= SHELL_HISTORY_ROWS) row = SHELL_HISTORY_ROWS - 1;
    int z = row * SHELL_COLS + col;
    if (art == 0) {
        if (keyboard_shift_gehalten() && sel_da && sel_win == shell_win_id) sel_ende = z;
        else { sel_win = shell_win_id; sel_anker = sel_ende = z; sel_da = 1; }
    } else if (sel_da && sel_win == shell_win_id) sel_ende = z;
    wm_mark_dirty();
}
/* Markierten Text als Klartext (Zeilenenden ohne Leerraum, Zeilen mit \n) in die Ablage */
static int konsole_kopieren(void) {
    int a, b; if (!konsole_sel(&a, &b)) return 0;
    static char t[SHELL_HISTORY_ROWS * (SHELL_COLS + 1) < 65000 ? SHELL_HISTORY_ROWS * (SHELL_COLS + 1) : 65000];
    int n = 0, max = (int)sizeof t - 2;
    for (int r = a / SHELL_COLS; r <= (b - 1) / SHELL_COLS && n < max; r++) {
        int c0 = r == a / SHELL_COLS ? a % SHELL_COLS : 0, c1 = r == (b - 1) / SHELL_COLS ? (b - 1) % SHELL_COLS + 1 : SHELL_COLS;
        int ende = c1; while (ende > c0 && (screen[r][ende - 1] == 0 || screen[r][ende - 1] == ' ')) ende--;
        for (int c = c0; c < ende && n < max; c++) t[n++] = screen[r][c] ? screen[r][c] : ' ';
        if (r < (b - 1) / SHELL_COLS && n < max) t[n++] = '\n';
    }
    t[n] = 0; wg_hook_zw_setzen(t); return 1;
}

static void shell_paint(int id, uint32_t x, uint32_t y,
                        uint32_t w, uint32_t h) {
    shell_umschalten(id);
    wg_zeiger_bereich((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, CURSOR_TEXT);
    /* Schwarzer Hintergrund */
    fb_fill_rect(x, y, w, h, 0x00000000);

    /* Text aus dem Screen-Buffer zeichnen */
    uint32_t max_cols = w / FONT_WIDTH;
    uint32_t max_rows = h / FONT_HEIGHT;
    ko_x0 = (int)x; ko_y0 = (int)y;
    wg_maus_flaeche((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, konsole_maus, id);
    int sa = 0, sb = 0, hs = konsole_sel(&sa, &sb);
    if (max_cols > SHELL_COLS) max_cols = SHELL_COLS;
    if (max_cols < 20) max_cols = 20;
    if (max_rows > SHELL_HISTORY_ROWS / 2) max_rows = SHELL_HISTORY_ROWS / 2;
    if (max_rows < 1) max_rows = 1;
    if ((int)max_cols != shell_breite || (int)max_rows != shell_hoehe) {   /* Fenstergroesse geaendert */
        shell_breite = (int)max_cols; shell_hoehe = (int)max_rows;
        if (cursor_col >= shell_breite) cursor_col = shell_breite - 1;
        if (auto_folgen) { view_top = cursor_row - shell_hoehe + 1; if (view_top < 0) view_top = 0; }
    }

    for (uint32_t row = 0; row < max_rows; row++) {
        for (uint32_t col = 0; col < max_cols; col++) {
            if (view_top + (int)row >= SHELL_HISTORY_ROWS) break;
            char c = screen[view_top + (int)row][col];
            int zi = (view_top + (int)row) * SHELL_COLS + (int)col;
            int mk = hs && zi >= sa && zi < sb;
            if (mk) fb_fill_rect(x + col * FONT_WIDTH, y + row * FONT_HEIGHT, FONT_WIDTH, FONT_HEIGHT, 0x00000080);
            if (c == 0 || c == ' ') continue;

            const uint8_t* glyph = font_get_glyph(c);
            uint32_t px = x + col * FONT_WIDTH;
            uint32_t py = y + row * FONT_HEIGHT;

            for (int gy = 0; gy < FONT_HEIGHT; gy++) {
                uint8_t line = glyph[gy];
                for (int gx = 0; gx < FONT_WIDTH; gx++) {
                    if (line & (0x80 >> gx)) {
                        fb_put_pixel(px + gx, py + gy, mk ? 0x00FFFFFF : 0x00C0C0C0);
                    }
                }
            }
        }
    }

    /* Blinkender Block-Cursor */
    __asm__ volatile("" ::: "memory");  /* Compiler-Barrier */
    /* Vereinfacht: immer sichtbar — aber nur, wenn die Eingabezeile
     * gerade ueberhaupt im sichtbaren Ausschnitt liegt (view_top).
     * Beim Zurueckblaettern in die Historie (Bild-Auf) ist das
     * normal NICHT der Fall, genau wie bei einem echten Terminal. */
    uint32_t cx = x + cursor_col * FONT_WIDTH;
    int sichtbare_cursor_zeile = cursor_row - view_top;
    uint32_t cy = y + (uint32_t)sichtbare_cursor_zeile * FONT_HEIGHT;
    if (cursor_col < (int)max_cols &&
        sichtbare_cursor_zeile >= 0 && sichtbare_cursor_zeile < (int)max_rows) {
        fb_fill_rect(cx, cy, FONT_WIDTH, FONT_HEIGHT, 0x00C0C0C0);
    }
}

static void shell_event(int id, int type, int p1, int p2) {
    shell_umschalten(id);
    switch (type) {
        case WM_EVENT_SCROLL: {
            /* Mausrad: 3 Zeilen je Raste durch die Historie (wie Bild-Auf/Ab, nur feiner).
             * Ganz unten angekommen folgt die Ansicht wieder der Eingabe. */
            int max_top = cursor_row - SHELL_ROWS + 1;
            if (max_top < 0) max_top = 0;
            if (auto_folgen) view_top = max_top;
            view_top += p1 * 3;
            if (view_top < 0) view_top = 0;
            if (view_top >= max_top) { view_top = max_top; auto_folgen = 1; }
            else auto_folgen = 0;
            wm_mark_dirty();
            break;
        }
        case WM_EVENT_KEY: {
            char c = (char)p1;

            /* Bild-Auf/Bild-Ab (siehe keyboard.c — 0x0B/0x0C sind
             * dort bewusst als sonst ungenutzte Steuerzeichen fuer
             * genau diese beiden Tasten gewaehlt) blaettern nur in
             * der Historie, ohne die Eingabezeile zu beeinflussen —
             * fuer alle anderen Tasten weiter unten wird zuerst
             * wieder ganz nach unten gesprungen (wie bei einem
             * echten Terminal: sobald man weiterschreibt, will man
             * auch sehen, was man schreibt). */
            if (c == 0x0B) {   /* Bild-Auf */
                auto_folgen = 0;
                view_top -= (SHELL_ROWS - 2);
                if (view_top < 0) view_top = 0;
                wm_mark_dirty();
                break;
            }
            if (c == 0x0C) {   /* Bild-Ab */
                int max_top = cursor_row - SHELL_ROWS + 1;
                if (max_top < 0) max_top = 0;
                view_top += (SHELL_ROWS - 2);
                if (view_top >= max_top) {
                    view_top = max_top;
                    auto_folgen = 1;
                }
                wm_mark_dirty();
                break;
            }

            if (!auto_folgen) {
                auto_folgen = 1;
                view_top = cursor_row - SHELL_ROWS + 1;
                if (view_top < 0) view_top = 0;
            }

            if (batch_aktiv()) { batch_taste(c); break; }
            { extern int linux_tty_taste(int win, char c, int strg); if (linux_tty_taste(id, c, keyboard_ctrl_gehalten())) { wm_mark_dirty(); break; } }

            if (keyboard_ctrl_gehalten() && (c == 'c' || c == 'C' || c == 0x03) && konsole_kopieren()) break;   /* Strg+C mit Markierung: Ausgabe kopieren */
            sel_da = 0;
            if (keyboard_ctrl_gehalten() && (c == 'v' || c == 'V' || c == 0x16)) {   /* Strg+V: Zwischenablage in die Eingabezeile (erste Zeile) */
                const char* zt = wg_hook_zw_lesen();
                if (zt) for (; *zt && *zt != '\n' && *zt != '\r' && cmd_len < CMD_MAX_LEN - 1; zt++) {
                    if ((unsigned char)*zt < 32) continue;
                    cmd_buf[cmd_len++] = *zt; shell_putchar(*zt);
                }
                wm_mark_dirty();
                break;
            }
            if (keyboard_ctrl_gehalten() && (c == 'c' || c == 'C' || c == 0x03) && cmd_len > 0) {   /* Strg+C: Eingabezeile in die Ablage */
                cmd_buf[cmd_len] = 0; wg_hook_zw_setzen(cmd_buf);
                break;
            }

            if (c == '\n') {
                /* Eingabe abschließen */
                shell_putchar('\n');
                cmd_buf[cmd_len] = 0;
                shell_errorlevel = 0;
                execute_command();
                cmd_len = 0;
                { extern int linux_tty_laeuft(int win); if (!batch_aktiv() && !linux_tty_laeuft(id)) shell_print_prompt(); }
            } else if (c == '\b') {
                /* Backspace */
                if (cmd_len > 0) {
                    cmd_len--;
                    shell_putchar('\b');
                }
            } else if (cmd_len < CMD_MAX_LEN - 1) {
                cmd_buf[cmd_len++] = c;
                shell_putchar(c);
            }
            break;
        }

        case WM_EVENT_CLOSE:
            { extern void linux_tty_fenster_zu(int win); linux_tty_fenster_zu(id); }
            batch_abbrechen_still();
            wm_destroy_window(id);
            shell_fenster_weg(id);
            break;
    }
}

int shell_fenster_id(void) { return shell_win_id; }

/* Terminal-Anbindung der Linux-Laufzeit (linux_abi.c): Ausgabe eines Linux-Programms ins Shell-Fenster 'win'.
 * ESC-Sequenzen (Farben, Cursor) werden vorerst verschluckt. */
void shell_linux_ausgabe(int win, const char* s, int n) {
    static int esc = 0;   /* 0 normal, 1 nach ESC, 2 in CSI */
    static int npar, par[2], priv;
    if (shell_umschalten(win) < 0) return;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (esc == 1) { esc = (c == '[') ? 2 : 0; npar = 0; par[0] = par[1] = 0; priv = 0; continue; }
        if (esc == 2) {
            if (c >= '0' && c <= '9') { par[npar < 2 ? npar : 1] = par[npar < 2 ? npar : 1] * 10 + (c - '0'); continue; }
            if (c == ';') { if (npar < 1) npar++; continue; }
            if (c == '?' || c == '>') { priv = 1; continue; }
            if (c < 0x40 || c > 0x7E) continue;
            esc = 0;
            if (priv) continue;
            if (c == 'n' && par[0] == 6) { extern void linux_tty_antwort(int, const char*); char b[24]; int r = cursor_row - view_top + 1, k = cursor_col + 1, l = 0; b[l++] = 27; b[l++] = '['; char t[8]; int m = 0; while (r > 0) { t[m++] = (char)('0' + r % 10); r /= 10; } if (!m) t[m++] = '1'; while (m) b[l++] = t[--m]; b[l++] = ';'; while (k > 0) { t[m++] = (char)('0' + k % 10); k /= 10; } while (m) b[l++] = t[--m]; b[l++] = 'R'; b[l] = 0; linux_tty_antwort(win, b); continue; }
            int n1 = par[0] > 0 ? par[0] : 1;
            switch (c) {
                case 'A': cursor_row -= n1; if (cursor_row < 0) cursor_row = 0; break;
                case 'B': cursor_row += n1; if (cursor_row >= SHELL_HISTORY_ROWS) cursor_row = SHELL_HISTORY_ROWS - 1; break;
                case 'C': cursor_col += n1; if (cursor_col > shell_breite - 1) cursor_col = shell_breite - 1; break;
                case 'D': cursor_col -= n1; if (cursor_col < 0) cursor_col = 0; break;
                case 'G': cursor_col = n1 - 1; if (cursor_col > shell_breite - 1) cursor_col = shell_breite - 1; break;
                case 'H': case 'f': { int r = par[0] > 0 ? par[0] : 1, k = par[1] > 0 ? par[1] : 1; cursor_row = view_top + r - 1; if (cursor_row < 0) cursor_row = 0; cursor_col = k - 1; if (cursor_col > shell_breite - 1) cursor_col = shell_breite - 1; break; }
                case 'K': { int m = par[0]; int a0 = m == 1 || m == 2 ? 0 : cursor_col, a1 = m == 1 ? cursor_col + 1 : SHELL_COLS; for (int q = a0; q < a1 && q < SHELL_COLS; q++) screen[cursor_row][q] = 0; break; }
                case 'J': if (par[0] == 2 || par[0] == 3) { for (int r = view_top; r <= cursor_row && r < SHELL_HISTORY_ROWS; r++) memset(screen[r], 0, SHELL_COLS); cursor_row = view_top; cursor_col = 0; } else if (par[0] == 0) { for (int q = cursor_col; q < SHELL_COLS; q++) screen[cursor_row][q] = 0; } break;
                case 'P': { int k = n1; if (k > SHELL_COLS - cursor_col) k = SHELL_COLS - cursor_col; memmove(&screen[cursor_row][cursor_col], &screen[cursor_row][cursor_col + k], (size_t)(SHELL_COLS - cursor_col - k)); memset(&screen[cursor_row][SHELL_COLS - k], 0, (size_t)k); break; }
                case '@': { int k = n1; if (k > SHELL_COLS - cursor_col) k = SHELL_COLS - cursor_col; memmove(&screen[cursor_row][cursor_col + k], &screen[cursor_row][cursor_col], (size_t)(SHELL_COLS - cursor_col - k)); memset(&screen[cursor_row][cursor_col], 0, (size_t)k); break; }
                case 'X': { for (int q = cursor_col; q < cursor_col + n1 && q < SHELL_COLS; q++) screen[cursor_row][q] = 0; break; }
                default: break;   /* m (Farben), r, h, l ... werden ignoriert */
            }
            continue;
        }
        if (c == 0x1B) { esc = 1; continue; }
        if (c == '\t') { do shell_putchar(' '); while (cursor_col % 8); continue; }
        if (c == 7) continue;
        if (c == '\b') { if (cursor_col > 0) cursor_col--; continue; }
        if (c < 32 && c != '\n' && c != '\r' && c != '\b') continue;
        if (c >= 0x80) c = '?';
        shell_putchar((char)c);
    }
    if (!auto_folgen) { auto_folgen = 1; view_top = cursor_row - SHELL_ROWS + 1; if (view_top < 0) view_top = 0; }
    wm_mark_dirty();
}
void shell_linux_prompt(int win) {
    if (shell_umschalten(win) < 0) return;
    if (cursor_col != 0) shell_putchar('\n');
    shell_print_prompt();
    wm_mark_dirty();
}

static void shell_neues_fenster(void);

/* Vorhandenes Fenster nach vorn, sonst eines oeffnen (fuer Batch/Kernel). */
void shell_open(void) {
    if (!richtlinie_erlaubt(RL_KEIN_CMD)) return;
    shell_slots_pruefen();
    if (shell_win_id >= 0) { wm_focus_window(shell_win_id); return; }
    shell_neues_fenster();
}

/* Vom Benutzer gewollt (Startmenue/Icon): jedes Mal ein neues Fenster, bis
 * SHELL_MAX_FENSTER erreicht sind — dann wird das aktive nach vorn geholt. */
void shell_open_neu(void) {
    if (!richtlinie_erlaubt(RL_KEIN_CMD)) return;
    shell_slots_pruefen();
    int frei = 0;
    for (int i = 0; i < SHELL_MAX_FENSTER; i++) if (shell_slots[i].win < 0) frei = 1;
    if (!frei) { if (shell_win_id >= 0) wm_focus_window(shell_win_id); return; }
    shell_neues_fenster();
}

/* ───────── Menueleiste der Eingabeaufforderung ───────── */
#define CMM_NEU 1
#define CMM_SCHLIESSEN 2
#define CMM_KOPIEREN 3
#define CMM_EINFUEGEN 4
#define CMM_CLS 5
#define CMM_DIR 6
#define CMM_SYSTEM 7
#define CMM_TASKS 8
#define CMM_HILFE 9
#define CMM_VER 10
static struct wm_menubar shell_menu = {
    .menu_count = 4,
    .menus = {
        { .title = "Datei", .item_count = 3, .items = {
            { "Neues Fenster", CMM_NEU, 1, 0 }, { "-", 0, 0, 0 }, { "Schliessen", CMM_SCHLIESSEN, 1, 0 } }},
        { .title = "Bearbeiten", .item_count = 4, .items = {
            { "Kopieren", CMM_KOPIEREN, 1, 0 }, { "Einfuegen", CMM_EINFUEGEN, 1, 0 }, { "-", 0, 0, 0 }, { "Bildschirm loeschen (cls)", CMM_CLS, 1, 0 } }},
        { .title = "Befehle", .item_count = 3, .items = {
            { "Ordnerinhalt (dir)", CMM_DIR, 1, 0 }, { "Systemangaben (systeminfo)", CMM_SYSTEM, 1, 0 }, { "Tasks (tasklist)", CMM_TASKS, 1, 0 } }},
        { .title = "?", .item_count = 2, .items = {
            { "Alle Befehle (help)", CMM_HILFE, 1, 0 }, { "Version (ver)", CMM_VER, 1, 0 } }},
    }
};
static void shell_event(int id, int type, int p1, int p2);
/* Befehl aus dem Menue: die Eingabezeile ersetzen und wie getippt ausfuehren */
static void shell_menue_befehl(int id, const char* befehl) {
    extern int linux_tty_laeuft(int win);
    if (batch_aktiv() || linux_tty_laeuft(id)) return;          /* ein laufendes Programm bekommt die Eingabe */
    while (cmd_len > 0) shell_event(id, WM_EVENT_KEY, '\b', 0);
    for (; *befehl; befehl++) shell_event(id, WM_EVENT_KEY, (unsigned char)*befehl, 0);
    shell_event(id, WM_EVENT_KEY, '\n', 0);
}
static void shell_menue_klick(int id, int punkt) {
    shell_umschalten(id);
    switch (punkt) {
        case CMM_NEU: shell_open_neu(); return;
        case CMM_SCHLIESSEN: shell_event(id, WM_EVENT_CLOSE, 0, 0); return;
        case CMM_KOPIEREN:
            if (!konsole_kopieren() && cmd_len > 0) { cmd_buf[cmd_len] = 0; wg_hook_zw_setzen(cmd_buf); }
            break;
        case CMM_EINFUEGEN: {
            const char* zt = wg_hook_zw_lesen();
            sel_da = 0;
            if (zt) for (; *zt && *zt != '\n' && *zt != '\r' && cmd_len < CMD_MAX_LEN - 1; zt++) {
                if ((unsigned char)*zt < 32) continue;
                cmd_buf[cmd_len++] = *zt; shell_putchar(*zt);
            }
            break;
        }
        case CMM_CLS: shell_menue_befehl(id, "cls"); break;
        case CMM_DIR: shell_menue_befehl(id, "dir"); break;
        case CMM_SYSTEM: shell_menue_befehl(id, "systeminfo"); break;
        case CMM_TASKS: shell_menue_befehl(id, "tasklist"); break;
        case CMM_HILFE: shell_menue_befehl(id, "help"); break;
        case CMM_VER: shell_menue_befehl(id, "ver"); break;
    }
    wm_mark_dirty();
}

static void shell_neues_fenster(void) {
    int slot = -1;
    for (int i = 0; i < SHELL_MAX_FENSTER; i++) if (shell_slots[i].win < 0) { slot = i; break; }
    if (slot < 0) return;
    int neu = wm_create_window("Eingabeaufforderung", 40 + slot * 24, 60 + slot * 24,
                               SHELL_START_COLS * FONT_WIDTH + 10,
                               SHELL_START_ROWS * FONT_HEIGHT + 30 + WM_MENUBAR_H, 0);
    if (neu < 0) return;
    /* Zustand des bisher aktiven Fensters sichern, dann leeren Zustand aufbauen */
    if (shell_aktiv_slot >= 0 && shell_slots[shell_aktiv_slot].win >= 0)
        shell_slot_sichern(shell_aktiv_slot);
    shell_slots[slot].win = neu;
    shell_aktiv_slot = slot;
    shell_win_id = neu;
    memset(screen, 0, sizeof(screen));
    cursor_col = 0; cursor_row = 0; view_top = 0; auto_folgen = 1; cmd_len = 0;
    shell_breite = SHELL_START_COLS; shell_hoehe = SHELL_START_ROWS;
    diskpart_aktiv = 0;
    strcpy(current_path, "C:\\");
    memset(lw_pfad, 0, sizeof lw_pfad);
    shell_print_line("Win95OS Eingabeaufforderung");
    shell_print_line("Tippe 'help' fuer Hilfe.");
    shell_print_line("");
    shell_print_prompt();
    wm_set_paint_callback(neu, shell_paint);
    wm_set_event_callback(neu, shell_event);
    wm_set_menubar(neu, &shell_menu, shell_menue_klick);
}
