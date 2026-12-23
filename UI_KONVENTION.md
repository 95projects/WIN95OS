# Convention for Win95OS programs / Konvention für Win95OS-Programme

Applies to all new programs (first introduced with Hex Editor, image viewer, Paint
with layers and word processor). Programs built with the Program SDK follow the same
rules, see [programm-sdk/README.md](programm-sdk/README.md).

Gilt für alle neuen Programme (eingeführt mit Hex-Editor, Bildbetrachter, Paint mit
Ebenen und Textverarbeitung). Programme aus dem Programm-SDK halten sich an dieselben
Regeln, siehe [programm-sdk/README.md](programm-sdk/README.md).

## Rules / Regeln

1. **Every key is also a button.** The keyboard stays complete; in addition there is a
   toolbar at the top made of the existing widgets (`wg_knopf`), built with
   `userlib/leiste.h`.
2. **One button = one key** (`{text, character, modifiers, an(), aktiv()}`) and calls
   the same `taste()` function as the keyboard → button and key are guaranteed to
   behave the same. `an()` = button shown pressed (toggles such as Info/Insert),
   `aktiv()` = greyed out when it would do nothing.
3. The toolbar wraps automatically; its height is `LK_H(rows)`; all Y coordinates of
   the program are offset by `LH`, mouse clicks with `y < LH` go to `leiste_klick()`.
   Compute `LH` at start with `leiste_hoehe()` – how many rows the toolbar needs depends
   on the font and the button texts.
4. New file extensions are added to the chain in `explorer_datei_oeffnen()`
   (`kernel/explorer.c`) and to the "Bekannt:" hint.

1. **Jede Taste gibt es auch als Knopf.** Die Tastatur bleibt vollständig; zusätzlich
   gibt es oben eine Werkzeugleiste aus den vorhandenen Widgets (`wg_knopf`), gebaut mit
   `userlib/leiste.h`.
2. **Ein Knopf = eine Taste** (`{Text, Zeichen, Modifikatoren, an(), aktiv()}`) und ruft
   dieselbe `taste()`-Funktion auf wie die Tastatur → Knopf und Taste verhalten sich
   garantiert gleich. `an()` = Knopf eingerastet (Umschalter wie Info/Einfg),
   `aktiv()` = ausgegraut, wenn er nichts bewirkt.
3. Die Leiste bricht automatisch um; die Höhe ist `LK_H(zeilen)`; alle Y-Koordinaten des
   Programms werden um `LH` versetzt, Mausklicks mit `y < LH` gehen an `leiste_klick()`.
   `LH` beim Start mit `leiste_hoehe()` ausrechnen – wie viele Zeilen die Leiste braucht,
   hängt von Schrift und Knopftexten ab.
4. Neue Dateiendungen kommen in die Kette in `explorer_datei_oeffnen()`
   (`kernel/explorer.c`) und in den „Bekannt:“-Hinweis.

## State / Stand

Hex Editor, image viewer, Paint with layers, word processor, Sudoku and 3D CAD have
the toolbar, as do all newer programs. The CAD switches its toolbar with the mode:
normal / file menu / number input (keypad) / file name (letters) / sketch / extrusion.

Hex-Editor, Bildbetrachter, Paint mit Ebenen, Textverarbeitung, Sudoku und 3D-CAD haben
die Leiste, ebenso alle neueren Programme. Das CAD wechselt die Leiste mit dem Modus:
normal / Datei-Menü / Zahleneingabe (Ziffernblock) / Dateiname (Buchstaben) / Skizze /
Extrusion.

## Mouse wheel / Mausrad

The wheel arrives as `EVT_SCROLL` (`param1` = notches, **positive = down**, `param2` =
modifiers) at the window **under the pointer** (not necessarily the focused one).
Kernel windows get `WM_EVENT_SCROLL` with the same parameters. Whoever has no use for
it ignores it.

Das Rad kommt als `EVT_SCROLL` (`param1` = Rasten, **positiv = nach unten**, `param2` =
Modifier) an das Fenster **unter dem Zeiger** (nicht zwingend das fokussierte).
Kernel-Fenster bekommen `WM_EVENT_SCROLL` mit denselben Parametern. Wer nichts damit
anfängt, ignoriert es.

Sources: PS/2 IntelliMouse (4-byte packets, detected via the sample-rate sequence
200/100/80), USB HID mouse (4th byte of the boot report), touchpad edge scrolling.
One notch = 3 lines. New programs with scrollable content handle `EVT_SCROLL` in their
event loop.

Quellen: PS/2-IntelliMouse (4-Byte-Pakete, Erkennung über die Abtastraten-Folge
200/100/80), USB-HID-Maus (4. Byte des Boot-Berichts), Touchpad-Kantenscroll. Eine
Raste = 3 Zeilen. Neue Programme mit scrollbarem Inhalt behandeln `EVT_SCROLL` in ihrer
Ereignisschleife.

Implemented: Explorer (new scroll bar with arrows/track/draggable thumb), CMD
(history), Browser, all `wg_liste` lists (file search, the kernel's file dialog,
accounts, …: automatically via the registry in `widgets.c`), word processor, Hex
Editor, spreadsheet (Shift = sideways), the programs' file dialog (wheel + click into
the bar = page by page). Wheel = zoom (up = closer): CAD, image viewer, Paint with
layers. Reusable: `wg_rollbalken_*` (`kernel/widgets.h`) = vertical scroll bar for
kernel windows.

Umgesetzt: Explorer (neue Bildlaufleiste mit Pfeilen/Spur/ziehbarem Schieber), CMD
(Historie), Browser, alle `wg_liste`-Listen (Dateisuche, Datei-Dialog des Kernels,
Konten, …: automatisch über die Registry in `widgets.c`), Textverarbeitung, Hex-Editor,
Tabellenkalkulation (Shift = seitlich), Datei-Dialog der Programme (Rad + Klick in die
Leiste = seitenweise). Rad = Zoom (hoch = näher): CAD, Bildbetrachter, Paint mit
Ebenen. Wiederverwendbar: `wg_rollbalken_*` (`kernel/widgets.h`) = vertikale
Bildlaufleiste für Kernel-Fenster.

## Window size of programs (.ELF) – scaling the canvas / Fenstergröße bei Programmen (.ELF) – Skalierung der Leinwand

Every program draws into a fixed **canvas** (size = drawing area at the first draw,
i.e. the size it called `win_create()` with). If the window is enlarged, shrunk or
maximized, **the window manager scales the canvas to the window**
(`kernel/syscall_gui.c`, `user_window_paint()`):

- The aspect ratio is kept, the picture is centered; the rest gets the colour of the
  canvas's top-left corner.
- Integer enlargement (2×, 3× …) = sharp (pixels doubled), otherwise bilinear (text
  gets a little soft, also when shrinking).
- Mouse clicks and movements (`EVT_CLICK`, `EVT_RKLICK`, `EVT_MOVE`) are converted
  back to canvas coordinates; the program notices nothing. Clicks into the border
  strips land outside the canvas.
- The scaled picture is only recomputed when the program has drawn or the window size
  changes.

Jedes Programm zeichnet in eine feste **Leinwand** (Größe = Zeichenfläche beim ersten
Zeichnen, also die Größe, mit der es `win_create()` aufgerufen hat). Wird das Fenster
vergrößert, verkleinert oder maximiert, **skaliert der Fenstermanager die Leinwand aufs
Fenster** (`kernel/syscall_gui.c`, `user_window_paint()`):

- Das Seitenverhältnis bleibt erhalten, das Bild wird zentriert; der Rest bekommt die
  Farbe der linken oberen Leinwandecke.
- Ganzzahlige Vergrößerung (2×, 3× …) = scharf (Pixel verdoppelt), sonst bilinear (Text
  wird dabei etwas weich, beim Verkleinern ebenfalls).
- Mausklicks und -bewegungen (`EVT_CLICK`, `EVT_RKLICK`, `EVT_MOVE`) werden auf
  Leinwandkoordinaten zurückgerechnet; das Programm merkt nichts davon. Klicks in die
  Randstreifen landen außerhalb der Leinwand.
- Das skalierte Bild wird nur neu berechnet, wenn das Programm gezeichnet hat oder sich
  die Fenstergröße ändert.

**Opt-in for real re-layout:** call `win_nativ(win)` once → no more scaling, the drawing
area is as large as the window, `win_groesse(win, &w, &h)` returns it, and every change
brings `EVT_REDRAW`. The program then has to adapt its layout to w/h itself. So far no
program uses it (all run scaled).

**Opt-in für echtes Neu-Anordnen:** `win_nativ(win)` einmal aufrufen → keine Skalierung
mehr, die Zeichenfläche ist so groß wie das Fenster, `win_groesse(win, &w, &h)` liefert
sie, bei jeder Änderung kommt `EVT_REDRAW`. Das Programm muss sein Layout dann selbst an
w/h anpassen. Bisher nutzt es noch kein Programm (alle laufen skaliert).

## Partial redraw (UI speed at high resolutions) / Teil-Neuzeichnen (UI-Tempo bei hohen Auflösungen)

Formerly EVERY change (a program draws, a window is dragged or resized) caused a
rebuild of the WHOLE screen plus a comparison of all lines; at 1920×1200 that is about
2.3 million pixels per frame. Now:

Früher löste JEDE Änderung (Programm zeichnet, Fenster ziehen, Größe ändern) einen
Neuaufbau des GANZEN Bildschirms plus Vergleich aller Zeilen aus; bei 1920×1200 sind
das etwa 2,3 Mio. Pixel pro Bild. Jetzt:

- `fb_clip_setzen(x,y,w,h)` / `fb_clip_aufheben()` (`framebuffer.c`): while set, all
  `fb_*` primitives write only inside the rectangle. Does not apply to programs' window
  buffers (redirection) or to the mouse pointer (`fb_get_pixel` / `fb_put_pixel_raw`).
- `wm_mark_dirty_rect(x,y,w,h)` reports a partial area, `wm_mark_dirty()` still means
  "everything". Several partial areas are merged into one rectangle.
  `wm_take_dirty_bereich()` returns 0 = nothing, 1 = partial, 2 = everything.
- Dragging and resizing windows reports the old and new position; a program
  (`gfx_ende`) reports only its drawing area.
- `kernel.c` rebuilds a partial damage with clipping and presents only that region
  (`fb_present_area`, also limited horizontally) plus the lines of the mouse pointer
  (old/new position).
- Rule for new kernel windows: `wm_mark_dirty()` is always correct (full rebuild). For
  more speed, call `wm_mark_dirty_rect()` with the window rectangle (plus a few pixels
  of margin). While dragging/clicking (button state changes) the screen is still
  redrawn completely.

- `fb_clip_setzen(x,y,w,h)` / `fb_clip_aufheben()` (`framebuffer.c`): Solange gesetzt,
  schreiben alle `fb_*`-Primitive nur innerhalb des Rechtecks. Gilt nicht für
  Fensterpuffer von Programmen (Umleitung) und nicht für den Mauszeiger
  (`fb_get_pixel` / `fb_put_pixel_raw`).
- `wm_mark_dirty_rect(x,y,w,h)` meldet einen Teilbereich, `wm_mark_dirty()` weiterhin
  „alles“. Mehrere Teilbereiche werden zu einem Rechteck vereint.
  `wm_take_dirty_bereich()` liefert 0 = nichts, 1 = Teil, 2 = alles.
- Das Ziehen und Größenändern von Fenstern meldet alte und neue Lage; ein Programm
  (`gfx_ende`) meldet nur seine Zeichenfläche.
- `kernel.c` baut bei Teil-Schaden mit Schnittbereich neu auf und präsentiert nur diesen
  Ausschnitt (`fb_present_area`, auch waagerecht begrenzt) plus die Zeilen des
  Mauszeigers (alte/neue Position).
- Regel für neue Kernel-Fenster: `wm_mark_dirty()` bleibt immer korrekt (voller
  Neuaufbau). Wer es schneller will, ruft `wm_mark_dirty_rect()` mit dem Fensterrechteck
  (plus ein paar Pixel Rand) auf. Beim Ziehen/Klicken (Tastenzustand ändert sich) wird
  weiterhin voll neu gezeichnet.
