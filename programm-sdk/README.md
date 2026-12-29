# Building your own programs (Program SDK) / Eigene Programme bauen (Programm-SDK)

With this SDK you build programs for Win95OS: an `.ELF` to start directly or a
`.PKG` package to install. It sits in the source tree next to `treiber-sdk/` and
uses the same library as the programs that come with the system (Editor, Hex
Editor, word processor, games …). Nothing is copied: a program always matches the
state of the source tree it was built with.

Mit diesem SDK baust du Programme für Win95OS: eine `.ELF` zum direkten Starten
oder ein `.PKG`-Paket zum Installieren. Es liegt im Quellbaum neben `treiber-sdk/`
und benutzt dieselbe Bibliothek wie die mitgelieferten Programme (Editor,
Hex-Editor, Textverarbeitung, Spiele …). Es wird nichts kopiert: Ein Programm
passt immer zu dem Stand des Quellbaums, mit dem es gebaut wurde.

| File / Datei | Contents / Inhalt |
|---|---|
| `Makefile` | build, build a package, create a new program<br>bauen, Paket bauen, neues Programm anlegen |
| `vorlage/textanzeige.c` | template: small but complete program (window, toolbar, open dialog, mouse wheel, double-click from Explorer, data folder)<br>Vorlage: kleines, vollständiges Programm (Fenster, Werkzeugleiste, Öffnen-Dialog, Mausrad, Doppelklick aus dem Explorer, Datenordner) |
| `vorlage/textanzeige.inf` | package description for the template<br>Paketbeschreibung zur Vorlage |
| `vorlage/tonprobe.c` / `.inf` | sound template: play a file, play a sound, own stream<br>Ton-Vorlage: Datei abspielen, Klang abspielen, eigener Strom |
| `vorlage/dreidprobe.c` / `.inf` | 3D template: small scene, rotate, zoom, click on objects<br>3D-Vorlage: kleine Szene, drehen, zoomen, Dinge anklicken |
| `REFERENZ.md` | all functions for programs, generated from the headers (`make referenz`)<br>alle Funktionen für Programme, aus den Headern erzeugt (`make referenz`) |
| `referenz_erzeugen.py` | generates `REFERENZ.md`<br>erzeugt `REFERENZ.md` |

The function names and the comments in the headers are German (the whole system
is written in German). `REFERENZ.md` lists them as they are.

Funktionsnamen und Kommentare in den Headern sind deutsch (das ganze System ist auf
Deutsch geschrieben). `REFERENZ.md` führt sie so auf, wie sie sind.

## Requirements / Voraussetzung

A Linux machine or WSL on Windows with `gcc`, `make` and `readelf` (packages
`build-essential` and `binutils`). `make referenz` also needs `python3`. The SDK
expects to sit inside the source tree (`../userlib`, `../kernel`, `../tools`). If the
source tree is somewhere else: `make WIN95OS=/path/to/win95os`.

Ein Linux-Rechner oder WSL unter Windows mit `gcc`, `make` und `readelf`
(Pakete `build-essential` und `binutils`). Für `make referenz` zusätzlich `python3`.
Das SDK erwartet, dass es im Quellbaum liegt (`../userlib`, `../kernel`, `../tools`).
Liegt der Quellbaum woanders: `make WIN95OS=/pfad/zum/win95os`.

## Quick start / Schnellstart

```
cd programm-sdk
make                          # template / Vorlage        -> build/TEXTANZEIGE.ELF
make paket                    # plus package / dazu Paket -> build/TEXTANZEIGE.PKG
make neu NAME=meinprog        # eigene/meinprog.c + .inf (copy of the template / Kopie der Vorlage)
make PROG=eigene/meinprog     # -> build/MEINPROG.ELF
make paket PROG=eigene/meinprog
make PROG=vorlage/tonprobe    # sound template / Ton-Vorlage -> build/TONPROBE.ELF
make PROG=vorlage/dreidprobe  # 3D template / 3D-Vorlage     -> build/DREIDPROBE.ELF
```

## Getting it onto Win95OS / Auf Win95OS bringen

There are two ways:

- **Portable:** copy the `.ELF` to `C:\Programme`. It then appears in the Start menu
  under Programs → Portable Programs and starts with a double-click. Portable programs
  are not restricted.
- **Installed:** copy the `.PKG` anywhere (usually `C:\Pakete`) and double-click it in
  Explorer. The installer shows name, version, publisher, permissions and SHA-256.
  Afterwards the program is in `C:\PROGRAMME(Ix64)\<Name>`, appears in the Start menu
  (Installed Programs) and can be removed again in Control Panel → Software.

Es gibt zwei Wege:

- **Portabel:** Die `.ELF` nach `C:\Programme` kopieren. Sie steht dann im
  Startmenü unter Programme → Portable Programme und startet per Doppelklick.
  Portable Programme sind nicht eingeschränkt.
- **Installiert:** Die `.PKG` irgendwohin kopieren (üblich: `C:\Pakete`) und im
  Explorer doppelklicken. Der Installer zeigt Name, Version, Hersteller, Rechte
  und SHA-256 an. Danach liegt das Programm unter `C:\PROGRAMME(Ix64)\<Name>`, steht
  im Startmenü (Installierte Programme) und lässt sich über Systemsteuerung → Software
  wieder entfernen.

A package source works too: install with `95get install <name>` or in Control Panel →
Software → **Package source...**. How to set up a package source is described in
[PAKETQUELLE.md](../PAKETQUELLE.md).

Über eine Paketquelle geht es auch: installieren mit `95get install <name>` oder über
Systemsteuerung → Software → **Paketquelle...**. Wie man eine Paketquelle anlegt, steht
in [PAKETQUELLE.md](../PAKETQUELLE.md).

**Testing in QEMU:** copy the program straight into the image while QEMU is not
running (package `mtools`), then start QEMU as described in
[INSTALL.md](../INSTALL.md):

**In QEMU testen:** Das Programm direkt ins Image kopieren, solange QEMU nicht läuft
(Paket `mtools`), dann QEMU starten wie in [INSTALL.md](../INSTALL.md) beschrieben:

```
mcopy -o -i win95os.img@@1M build/MEINPROG.ELF ::/Programme/
```

## Structure of a program / Aufbau eines Programms

A program has no `main()`; it starts in `_start()` and ends with `sys_exit()`. There is
no libc. The `w95lib` library provides windows, graphics, files, events, network,
sound, camera, printing, registry and clipboard (see `REFERENZ.md`).

Ein Programm hat keine `main()`, sondern beginnt in `_start()` und endet mit `sys_exit()`.
Es gibt keine libc. Die Bibliothek `w95lib` bringt Fenster, Grafik, Dateien,
Ereignisse, Netz, Ton, Kamera, Drucken, Registrierung und Zwischenablage mit
(siehe `REFERENZ.md`).

```c
#include "w95lib.h"

void _start(void) {
    int win = win_create("Hallo", 40, 30, 300 + 6, 120 + 24);   /* drawing area + frame/title */
    struct event e;
    for (;;) {
        gfx_fill_rect(win, 0, 0, 300, 120, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Hallo Win95OS", COLOR_BLACK);
        evt_wait(&e);                       /* draws automatically first */
        if (e.type == EVT_CLOSE) break;
    }
    win_destroy(win);
    sys_exit();
}
```

Important:

- **Window size:** `win_create` takes the size of the whole window. The drawing area
  is 6 pixels narrower and 24 pixels lower (frame and title bar).
- **Canvas:** if the window is made larger, the system scales the picture and the
  program notices nothing; mouse clicks are converted as well. To adapt the layout
  yourself, call `win_nativ(win)` once; you then get `EVT_REDRAW` on every resize.
- **Events:** `EVT_KEY`, `EVT_CLICK`, `EVT_RKLICK` (after `win_capture_rightclick`),
  `EVT_MOVE`, `EVT_SCROLL` (positive = down), `EVT_REDRAW`, `EVT_CLOSE`. Best handle all
  waiting events and then draw once, as the template does.
- **Memory:** code and static data must end below address 0x600000 (the Makefile
  checks this). Get large buffers with `sys_alloc(pages)` (4 KB pages, up to 96 MB in
  total, freed when the program ends).
- **Floating point** works (SSE2). There is no libm; mathematical functions are in
  `userlib/w95math.h`.
- **More ready-made parts in `userlib/`:** `bilddec.h` (BMP, PNG, JPEG, GIF …),
  `archiv.h` (read ZIP, TAR, ISO), `zipschreib.h` (write ZIP), `ausdruck.h` (formulas),
  `spiel.h` (helpers for games), `maillib.h` (e-mail), `dateidialog.h` (open/save),
  `leiste.h` (toolbar).

Wichtig:

- **Fenstergröße:** Mit `win_create` gibst du das ganze Fenster an. Die
  Zeichenfläche ist 6 Pixel schmaler und 24 Pixel niedriger (Rahmen und Titelleiste).
- **Leinwand:** Zieht man das Fenster größer, skaliert das System das Bild, und das
  Programm merkt davon nichts, auch Mausklicks werden umgerechnet. Wer das Layout
  selbst anpassen will, ruft einmal `win_nativ(win)` auf und bekommt dann bei jeder
  Größenänderung `EVT_REDRAW`.
- **Ereignisse:** `EVT_KEY`, `EVT_CLICK`, `EVT_RKLICK` (nach `win_capture_rightclick`),
  `EVT_MOVE`, `EVT_SCROLL` (positiv = nach unten), `EVT_REDRAW`, `EVT_CLOSE`.
  Am besten alle wartenden Ereignisse abarbeiten und dann einmal zeichnen, so wie in
  der Vorlage.
- **Speicher:** Code und feste Daten müssen unter der Adresse 0x600000 enden (das
  Makefile prüft das). Große Puffer holst du dir mit `sys_alloc(seiten)` (4-KB-Seiten,
  zusammen bis 96 MB, beim Beenden wieder frei).
- **Gleitkomma** geht (SSE2). Es gibt keine libm, mathematische Funktionen stehen in
  `userlib/w95math.h`.
- **Weitere fertige Teile in `userlib/`** zum Mitbenutzen: `bilddec.h` (BMP, PNG, JPEG,
  GIF …), `archiv.h` (ZIP, TAR, ISO lesen), `zipschreib.h` (ZIP schreiben), `ausdruck.h`
  (Formeln), `spiel.h` (Hilfen für Spiele), `maillib.h` (E-Mail), `dateidialog.h`
  (Öffnen/Speichern), `leiste.h` (Werkzeugleiste).

## Sound / Ton

A program has up to **4 sound channels of its own**. The system mixes them with the
channels of all other programs, so several programs can sound at the same time. A
channel belongs to the program that opened it: no other program can write to it or
close it. When the program ends – also after a crash or via the Task Manager – the
system frees all its channels. Sound needs no permission in the `.inf`.

Ein Programm hat bis zu **4 eigene Tonkanäle**. Das System mischt sie mit den Kanälen
aller anderen Programme, mehrere Programme klingen also gleichzeitig. Ein Kanal gehört
dem Programm, das ihn geöffnet hat: Kein anderes Programm kann ihn beschreiben oder
schließen. Beim Beenden – auch bei einem Absturz oder über den Task-Manager – gibt das
System alle Kanäle frei. Ton braucht kein Recht in der `.inf`.

The template `vorlage/tonprobe.c` shows all three ways (`make PROG=vorlage/tonprobe`).

Die Vorlage `vorlage/tonprobe.c` zeigt alle drei Wege (`make PROG=vorlage/tonprobe`).

| Way / Weg | Call / Aufruf | What for / Wofür |
|---|---|---|
| File / Datei | `ton_datei_abspielen(pfad, lautstaerke, flags)` | WAV (8/16/24 bit), MP3, FLAC, OGG/Opus, M4A/AAC. Returns at once; loading and playing run in the background.<br>Kehrt sofort zurück, Laden und Abspielen laufen im Hintergrund. |
| Sound / Klang | `ton_puffer_abspielen(pcm, bytes, rate, kanaele, lautstaerke, flags)` | A finished sound (16 bit), e.g. generated by the program. The buffer is copied and free again right away.<br>Ein fertiger Klang (16 Bit), z. B. selbst erzeugt. Der Puffer wird kopiert und ist danach sofort wieder frei. |
| Stream / Strom | `ton_kanal_oeffnen(rate, kanaele)`, `ton_kanal_schreiben(h, buf, bytes)` | Sound the program computes continuously. `ton_kanal_schreiben` waits until everything is taken; `ton_kanal_frei(h)` tells how much fits without waiting.<br>Ton, den das Programm laufend selbst berechnet. `ton_kanal_schreiben` wartet, bis alles übernommen ist; `ton_kanal_frei(h)` sagt, wie viel ohne Warten passt. |

All three return a handle (> 0), otherwise one of the `TON_E_…` values;
`ton_fehlertext()` gives the reason as text. With the handle:

- `ton_kanal_lautstaerke(h, 0..100)`: only this channel, not the system volume
- `ton_kanal_pause(h, 1/0)`: pause and resume a file or sound
- `ton_kanal_laeuft(h)`: 1 = playing or loading, 0 = finished, `TON_E_DATEI` = cannot be played
- `ton_kanal_schliessen(h, sofort)`: `sofort = 0` lets the rest play out

Alle drei geben ein Handle (> 0) zurück, sonst einen der Werte `TON_E_…`. Den Grund als
Text liefert `ton_fehlertext()`. Mit dem Handle gehen:

- `ton_kanal_lautstaerke(h, 0..100)`: nur dieser Kanal, nicht die Systemlautstärke
- `ton_kanal_pause(h, 1/0)`: Datei oder Klang anhalten und weiterspielen
- `ton_kanal_laeuft(h)`: 1 = läuft oder lädt, 0 = fertig, `TON_E_DATEI` = nicht abspielbar
- `ton_kanal_schliessen(h, sofort)`: `sofort = 0` lässt den Rest noch ausklingen

`flags = TON_SCHLEIFE` repeats a file or sound endlessly until the program closes the
channel (e.g. background music). File and sound channels free themselves after
playing; an old handle is then simply invalid.

`flags = TON_SCHLEIFE` wiederholt eine Datei oder einen Klang endlos, bis das Programm
den Kanal schließt (z. B. Hintergrundmusik). Datei- und Klang-Kanäle geben sich nach
dem Abspielen selbst frei; ein altes Handle ist dann einfach ungültig.

Limits: sample rate 4000 to 96000 Hz, 1 or 2 channels. A file is decoded completely
into memory; after a little over 4 minutes (stereo, 48 kHz) it is cut off. For longer
pieces the program reads the file itself and writes a stream. Without the `Dateien`
(files) permission, `ton_datei_abspielen` may only read files in the program's own
program and data folders. Older programs using `ton_aus_oeffnen` / `ton_aus_schreiben`
keep working unchanged; they use one of the four channels.

Grenzen: Abtastrate 4000 bis 96000 Hz, 1 oder 2 Kanäle. Eine Datei wird ganz in den
Speicher dekodiert; nach gut 4 Minuten (Stereo, 48 kHz) wird sie abgeschnitten. Für
längere Stücke liest das Programm die Datei selbst und schreibt einen Strom. Ohne das
Recht `Dateien` darf `ton_datei_abspielen` nur Dateien im eigenen Programm- und
Datenordner lesen. Ältere Programme mit `ton_aus_oeffnen` / `ton_aus_schreiben` laufen
unverändert weiter; sie belegen einen der vier Kanäle.

## 3D

`userlib/dreid.h` is the 3D renderer that the system's own 3D programs use. It runs in software (no
graphics card needed): you allocate a colour and a depth buffer with `sys_alloc()`, set a camera, draw
triangles, boxes, cones or spheres and put the picture into the window with `gfx_blit()`. An optional
third buffer tells which object is under the mouse. Flat shading only, no textures. The template is
`vorlage/dreidprobe.c`.

`userlib/dreid.h` ist der 3D-Zeichner, den auch die eigenen 3D-Programme des Systems benutzen. Er
rechnet in Software (ohne Grafikkarte): Farb- und Tiefenpuffer mit `sys_alloc()` holen, Kamera setzen,
Dreiecke, Kaesten, Kegel oder Kugeln zeichnen und das Bild mit `gfx_blit()` ins Fenster bringen. Ein
dritter Puffer (wahlweise) sagt, was unter der Maus liegt. Nur Flachschattierung, keine Texturen. Die
Vorlage ist `vorlage/dreidprobe.c`.

## Rules for Win95OS programs / Regeln für Win95OS-Programme

The programs that come with the system follow these rules. If your programs follow
them too, everything feels the same:

1. **Every key is also a button.** The keyboard stays complete; a toolbar from
   `leiste.h` is added at the top. A button is just "this key with these modifiers"
   and calls the same function as the keyboard (see the template and
   [UI_KONVENTION.md](../UI_KONVENTION.md)).
2. **Texts recommend nothing.** No "recommended", no "you should …". A text says
   honestly what happens or can happen. The user decides.
3. **Technical details** (diagnostic lines, counters, logs) are not visible from the
   start but behind a "Details >>" button. Only real errors are shown right away.
4. **Wording:** "program", not "app".
5. **Look:** Windows 95 grey, the existing controls from `widgets.h`, the built-in font.
6. **Language:** texts drawn with `gfx_draw_text` or the controls are translated by the
   system itself if it finds them in its table (`kernel/sprache_tab.c`, German → English).
   New texts of your own stay as you write them.
7. **New system calls:** if your program uses a call that older kernels don't have, check at
   start whether it returns -1, and then call `braucht_version()` from `braucht.h`. It says
   which Win95OS version is needed and ends the program.

Die mitgelieferten Programme halten sich an diese Regeln. Halten sich eigene Programme
auch daran, fühlt sich alles gleich an:

1. **Jede Taste gibt es auch als Knopf.** Die Tastatur bleibt vollständig, oben kommt
   eine Werkzeugleiste aus `leiste.h` dazu. Ein Knopf ist nur „diese Taste mit diesen
   Modifikatoren“ und ruft dieselbe Funktion auf wie die Tastatur (siehe Vorlage und
   [UI_KONVENTION.md](../UI_KONVENTION.md)).
2. **Texte empfehlen nichts.** Kein „empfohlen“, kein „Sie sollten …“. Ein Text sagt
   ehrlich, was passiert oder passieren kann. Entscheiden tut der Nutzer.
3. **Technische Angaben** (Diagnosezeilen, Zähler, Protokoll) sind nicht von Anfang an
   sichtbar, sondern hinter einem Knopf „Details >>“. Nur echte Fehler stehen sofort da.
4. **Wörter:** „Programm“, nicht „App“.
5. **Aussehen:** Windows-95-Grau, die vorhandenen Bedienelemente aus `widgets.h`,
   die eingebaute Schrift.
6. **Sprache:** Texte, die mit `gfx_draw_text` oder den Bedienelementen gezeichnet
   werden, übersetzt das System selbst, wenn es sie in seiner Tabelle findet
   (`kernel/sprache_tab.c`, Deutsch → Englisch). Eigene, neue Texte bleiben so stehen,
   wie du sie schreibst.
7. **Neue Systemaufrufe:** nutzt dein Programm einen Aufruf, den ältere Kernel nicht haben,
   prüfe beim Start, ob er -1 liefert, und rufe dann `braucht_version()` aus `braucht.h` auf.
   Das meldet, welche Win95OS-Version nötig ist, und beendet das Programm.

## Package description (.inf) / Paketbeschreibung (.inf)

One line per entry; lines starting with `#` are comments. The format is described in
full in `kernel/paketfmt.h`. Keys and values are German.

Es gibt eine Zeile pro Angabe, Zeilen mit `#` sind Kommentare. Vollständig beschrieben
ist das Format in `kernel/paketfmt.h`.

| Key / Schlüssel | Meaning / Bedeutung |
|---|---|
| `Name=` | Required. Becomes the folder name (letters, digits, spaces, `- _ . ( )`, at most 31 characters)<br>Pflicht. Wird zum Ordnernamen (Buchstaben, Ziffern, Leerzeichen, `- _ . ( )`, höchstens 31 Zeichen) |
| `Version=`, `Hersteller=`, `Beschreibung=` | version, publisher, description – shown in the installer<br>werden im Installer angezeigt |
| `Programm=DATEI.ELF\|Name` | 1 to 8 times; the first is the main program<br>1 bis 8 Mal, das erste ist das Hauptprogramm |
| `Endung=.EXT\|DATEI.ELF` | 0 to 8 times. Double-clicking `*.EXT` starts the program with the file path<br>0 bis 8 Mal. Ein Doppelklick auf `*.EXT` startet das Programm mit dem Dateipfad |
| `Rechte=` | permissions: `Keine` (none), or `Dateien` (files), `Netzwerk` (network), `Mikrofon` (microphone), `Kamera` (camera), separated by commas<br>`Keine`, oder `Dateien`, `Netzwerk`, `Mikrofon`, `Kamera` (durch Komma getrennt) |
| `Symbol=DATEI.PNG` | icon inside the package (PNG, BMP, JPEG or GIF, square, at least 32×32)<br>Symbol im Paket (PNG, BMP, JPEG oder GIF, quadratisch, mindestens 32×32) |
| `Daten=` | `Ja` (yes, default): own data folder `C:\DATEN\<Name>`; `Nein` (no): none<br>`Ja` (Vorgabe): eigener Datenordner `C:\DATEN\<Name>`; `Nein`: keiner |

More files go into the package like this / Weitere Dateien kommen so ins Paket:

```
make paket DATEIEN="hilfe.txt=HILFE.TXT symbol.png=SYMBOL.PNG"
```

**Permissions** are enforced by the system for installed programs. Without `Dateien`, a
program may only read and write in its program folder, its data folder and the file it
was started with. Without `Netzwerk`, `Mikrofon` or `Kamera`, these calls fail. Windows,
sound, clipboard and system time have no permissions of their own. So this is not a
complete sandbox.

**Rechte** setzt das System bei installierten Programmen durch. Ohne `Dateien` darf ein
Programm nur in seinem Programmordner, seinem Datenordner und in der Datei lesen und
schreiben, mit der es gestartet wurde. Ohne `Netzwerk`, `Mikrofon` oder `Kamera`
schlagen diese Aufrufe fehl. Fenster, Ton, Zwischenablage und Systemzeit haben keine
eigenen Rechte. Das ist also keine vollständige Sandbox.

**Authenticity:** CRC32 and SHA-256 in the package only protect against read and
transfer errors. Whoever changes a package can recompute both. Authenticity only comes
from a signed package source (`95get`, see [PAKETQUELLE.md](../PAKETQUELLE.md)) or by
comparing with a SHA-256 that the publisher publishes elsewhere.

**Echtheit:** CRC32 und SHA-256 im Paket schützen nur vor Lese- und Übertragungsfehlern.
Wer ein Paket ändert, kann beide neu ausrechnen. Echtheit gibt es erst über eine
signierte Paketquelle (`95get`, siehe [PAKETQUELLE.md](../PAKETQUELLE.md)) oder über den
Vergleich mit einem SHA-256, den der Hersteller woanders veröffentlicht.

## Limits / Grenzen

- C only, no C++. No libc and no dynamic libraries: everything is linked statically
  into the `.ELF`.
- No threads of your own; a program is one flow of execution.
- The interface is not frozen yet. If `w95lib` changes, a program has to be rebuilt.
  Programs for a particular Win95OS version are best built with the source tree of
  exactly that version.
- Windows and Linux programs do not need this SDK. They run via the Windows or Linux
  runtime (`Laufzeit=` in the `.inf`, see `WINDOWS_STATUS.md` and `LINUX_STATUS.md`).

- Nur C, kein C++. Keine libc und keine dynamischen Bibliotheken: Alles wird statisch
  in die `.ELF` gelinkt.
- Keine eigenen Threads, ein Programm ist ein Ablauf.
- Die Schnittstelle ist noch nicht eingefroren. Wenn sich `w95lib` ändert, muss ein
  Programm neu übersetzt werden. Programme für eine bestimmte Win95OS-Version baust du
  am besten mit dem Quellbaum genau dieser Version.
- Windows- und Linux-Programme brauchen dieses SDK nicht. Sie laufen über die
  Windows- bzw. Linux-Laufzeit (`Laufzeit=` in der `.inf`, siehe `WINDOWS_STATUS.md`
  und `LINUX_STATUS.md`).

## License / Lizenz

The SDK files and the library (`userlib/`, the parts of `kernel/` that are built along)
are under the MPL-2.0. The MPL-2.0 applies file by file: whoever changes one of these
files and passes it on, passes on the changed file under the MPL-2.0. New files of your
own program may be under a license of your own (MPL-2.0 section 3.3). This is a summary,
not legal advice. The text in `LICENSE` is what counts.

Die Dateien des SDK und die Bibliothek (`userlib/`, die mitgebauten Teile aus `kernel/`)
stehen unter der MPL-2.0. Die MPL-2.0 gilt Datei für Datei: Wer eine dieser Dateien
ändert und weitergibt, gibt die geänderte Datei unter MPL-2.0 weiter. Eigene, neue
Dateien eines Programms dürfen unter einer eigenen Lizenz stehen (MPL-2.0 Abschnitt 3.3).
Das ist eine Zusammenfassung und keine Rechtsberatung. Maßgeblich ist der Text in
`LICENSE`.
