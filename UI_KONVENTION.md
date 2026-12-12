# Konvention fuer neue Win95OS-Programme (Hex-Editor, Bildbetrachter, Paint mit Ebenen, Textverarbeitung)

1. **Jede Taste gibt es auch als Knopf.** Die Tastatur bleibt vollstaendig; zusaetzlich gibt es oben eine
   Werkzeugleiste aus den vorhandenen Widgets (`wg_knopf`), gebaut mit `userlib/leiste.h`.
2. **Ein Knopf = eine Taste** (`{Text, Zeichen, Modifikatoren, an(), aktiv()}`) und ruft dieselbe `taste()`-Funktion
   auf wie die Tastatur -> Knopf und Taste verhalten sich garantiert gleich.
   `an()` = Knopf eingerastet (Umschalter wie Info/Einfg), `aktiv()` = ausgegraut, wenn nichts bewirkt wird.
3. Die Leiste bricht automatisch um; die Hoehe ist `LK_H(zeilen)`; alle Y-Koordinaten des Programms werden um `LH` versetzt,
   Mausklicks mit `y < LH` gehen an `leiste_klick()`.
4. Neue Dateiendungen kommen in die Kette in `explorer_datei_oeffnen()` (kernel/explorer.c) und in den "Bekannt:"-Hinweis.

## Stand
Hex-Editor, Bildbetrachter, Paint mit Ebenen, Textverarbeitung, Sudoku und 3D-CAD haben die Leiste. Das CAD wechselt die Leiste mit dem Modus:
normal / Datei-Menue / Zahleneingabe (Ziffernblock) / Dateiname (Buchstaben) / Skizze / Extrusion.
Paint mit Ebenen und Textverarbeitung bekommen sie von Anfang an.

## Mausrad
Das Rad kommt als `EVT_SCROLL` (`param1` = Rasten, **positiv = nach unten**, `param2` = Modifier) an das Fenster **unter dem Zeiger**
(nicht zwingend das fokussierte). Kernel-Fenster bekommen `WM_EVENT_SCROLL` mit denselben Parametern. Wer nichts damit anfaengt, ignoriert es.
Quellen: PS/2-IntelliMouse (4-Byte-Pakete, Erkennung ueber die Abtastraten-Folge 200/100/80), USB-HID-Maus (4. Byte des Boot-Berichts),
Touchpad-Kantenscroll. Eine Raste = 3 Zeilen. Neue Programme mit scrollbarem Inhalt behandeln `EVT_SCROLL` in ihrer Ereignisschleife.
Umgesetzt: Explorer (neue Bildlaufleiste mit Pfeilen/Spur/ziehbarem Schieber), CMD (Historie), Browser, alle `wg_liste`-Listen
(Dateisuche, Datei-Dialog des Kernels, Konten, ...: automatisch ueber die Registry in widgets.c), Textverarbeitung, Hex-Editor,
Tabellenkalkulation (Shift = seitlich), Datei-Dialog der Programme (Rad + Klick in die Leiste = seitenweise).
Rad = Zoom (hoch = naeher): CAD, Bildbetrachter, Paint mit Ebenen.
Wiederverwendbar: `wg_rollbalken_*` (kernel/widgets.h) = vertikale Bildlaufleiste fuer Kernel-Fenster.

## Fenstergroesse bei Programmen (.ELF) — Skalierung der Leinwand
Jedes Programm zeichnet in eine feste **Leinwand** (Groesse = Zeichenflaeche beim ersten Zeichnen, also die Groesse, mit der es `win_create()` aufgerufen hat). Wird das Fenster vergroessert, verkleinert oder maximiert, **skaliert der Fenstermanager die Leinwand aufs Fenster** (`kernel/syscall_gui.c`, `user_window_paint()`):
- Seitenverhaeltnis bleibt erhalten, das Bild wird zentriert; der Rest bekommt die Farbe der linken oberen Leinwandecke.
- Ganzzahlige Vergroesserung (2x, 3x ...) = scharf (Pixel verdoppelt), sonst bilinear (Text wird dabei etwas weich, beim Verkleinern ebenfalls).
- Mausklicks/-bewegungen (EVT_CLICK, EVT_RKLICK, EVT_MOVE) werden auf Leinwandkoordinaten zurueckgerechnet; das Programm merkt nichts davon. Klicks in den Randstreifen landen ausserhalb der Leinwand.
- Das skalierte Bild wird nur neu berechnet, wenn das Programm gezeichnet hat oder sich die Fenstergroesse aendert.

**Opt-in fuer echtes Neu-Anordnen:** `win_nativ(win)` einmal aufrufen -> keine Skalierung mehr, die Zeichenflaeche ist so gross wie das Fenster, `win_groesse(win,&w,&h)` liefert sie, bei jeder Aenderung kommt `EVT_REDRAW`. Das Programm muss sein Layout dann selbst an w/h anpassen. Bisher nutzt es noch kein Programm (alle laufen skaliert).

## Teil-Neuzeichnen (UI-Performance bei hohen Aufloesungen)

Frueher loeste JEDE Aenderung (Programm zeichnet, Fenster ziehen, Groesse
aendern) einen Neuaufbau des GANZEN Bildschirms plus Vergleich aller Zeilen
aus; bei 1920x1200 sind das ~2,3 Mio. Pixel pro Bild. Jetzt:

* `fb_clip_setzen(x,y,w,h)` / `fb_clip_aufheben()` (framebuffer.c): solange
  gesetzt, schreiben alle fb_*-Primitive nur innerhalb des Rechtecks. Gilt
  nicht fuer Fensterpuffer von Programmen (Umleitung) und nicht fuer den
  Mauszeiger (fb_get_pixel / fb_put_pixel_raw).
* `wm_mark_dirty_rect(x,y,w,h)` meldet einen Teilbereich, `wm_mark_dirty()`
  weiterhin "alles". Mehrere Teilbereiche werden zu einem Rechteck vereint.
  `wm_take_dirty_bereich()` liefert 0 = nichts, 1 = Teil, 2 = alles.
* Das Ziehen und Groessenaendern von Fenstern meldet alte + neue Lage; ein
  Programm (`gfx_ende`) meldet nur seine Zeichenflaeche.
* kernel.c baut bei Teil-Schaden mit Schnittbereich neu auf und praesentiert
  nur diesen Ausschnitt (`fb_present_area`, auch waagerecht begrenzt) plus
  die Zeilen des Mauszeigers (alte/neue Position).
* Regel fuer neue Kernel-Fenster: `wm_mark_dirty()` bleibt immer korrekt
  (voller Neuaufbau). Wer es schneller will, ruft `wm_mark_dirty_rect()` mit
  dem Fensterrechteck (+ ein paar Pixel Rand) auf. Beim Ziehen/Klicken
  (Tastenzustand aendert sich) wird weiterhin voll neu gezeichnet.
