# Browser (Phase 10b) — Status

**Plan:** PHASE10_PLAN.md, Abschnitt 8–16
**Reihenfolge laut Plan:** lokale Dateien zuerst, HTML-Tokenizer,
Baumaufbau (Textkontrolle), Vorgabe-Stylesheet, Layout, Darstellung,
Links/Verlauf, CSS, **dann erst** HTTP.

## Fertig: Schritt 2–3 (HTML-Tokenizer + Baumaufbau)

**Dateien:** `html.h`, `html.c` (~450 Zeilen)

- Tokenizer: Start-/End-Tags, Kommentare, Doctype (übersprungen),
  Attribute mit/ohne Anführungszeichen, selbstschließende Syntax
- Void-Elemente (`br`, `img`, `hr`, `meta`, `input`, ...) — öffnen nie
  einen Block, unabhängig von der Schreibweise
- `<script>`/`<style>`-Inhalte als reiner Rohtext erfasst (kein `<`/`>`
  darin wird als Tag fehlinterpretiert)
- Entity-Auflösung: `&amp;` `&lt;` `&gt;` `&quot;` `&apos;` `&nbsp;`,
  plus numerisch (`&#65;`, `&#x42;`)
- Fehlende End-Tags toleriert (Stapel-basiert, sucht beim
  schließenden Tag nach oben nach einem Treffer)
- **Implizite Schließungen** für die häufigsten Fälle aus echtem,
  handgeschriebenem HTML: `<li>`, `<p>`, `<td>`/`<th>`, `<tr>`,
  `<dt>`/`<dd>`, `<option>` schließen sich selbst, wenn ein
  gleichartiger Tag folgt — **kein** vollständiger HTML5-Regelsatz
  (der ist deutlich umfangreicher), aber die Fälle, die in der Praxis
  am häufigsten vorkommen
- `dom_attribut_holen()` — Groß-/Kleinschreibung beim Namen spielt
  keine Rolle (HTML-Konvention)
- `html_baum_freigeben()` — rekursives Aufräumen vor dem Laden einer
  neuen Seite

## Wie getestet wurde

**Nicht nur im Kopf durchgegangen** — ein eigenständiger, nativer
Testaufbau (`gcc` direkt, mit einfachen Ersatzfunktionen für
`kmalloc`/`console_print`, ohne den ganzen Kernel), um den Parser
tatsächlich AUSZUFÜHREN und die Baumausgabe zu sehen, nicht nur zu
vermuten. Fünf Testfälle, alle wie erwartet:

1. Gemischtes HTML (verschachtelte Tags, Attribute, Entities,
   Kommentar, `<ul>`/`<li>`, unclosed `<div>`)
2. Leerer String
3. Reiner Text ohne jedes Tag
4. `<script>` mit `<`/`>` im Inhalt — korrekt als Rohtext erfasst,
   nicht als Tags fehlinterpretiert
5. Attributzugriff, inklusive Groß-/Kleinschreibungs-Testfall

Dabei wurde die `<li>`/`<p>`-Verschachtelungslücke gefunden (siehe
oben, "implizite Schließungen") und im selben Testlauf verifiziert
behoben.

**Im echten (freestanding) Kernel-Build** ebenfalls fehlerfrei
kompiliert — der native Testaufbau ersetzt das nicht, ergänzt es nur
um tatsächlich beobachtetes Verhalten statt reiner Quellcode-Analyse.

## Fertig: Schritt 4 (Vorgabe-Stylesheet) + Schritt 5 (Layout)

**Neue Dateien:** `style.h`/`style.c` (~150 Zeilen), `layout.h`/`layout.c` (~250 Zeilen)

### Schritt 4 — Vorgabe-Stylesheet
Kein CSS-Parser (kommt erst Schritt 8) — nur eine Tag-basierte
Tabelle: `h1`–`h6` groß/fett mit Abstand, `p`/`div`/Listen als Block,
`a` blau+unterstrichen, `b`/`strong` fett, `i`/`em` kursiv (gemerkt,
noch nicht visuell umgesetzt), `head`/`script`/`style`/`title` etc.
komplett unsichtbar (`display:none`). Farbe, Fett/Kursiv und
Schriftgröße vererben sich an Kindelemente, der Rest nicht — bewusst
nur diese wenigen, nicht die volle CSS-Vererbungstabelle.

**Ehrliche Vereinfachung (Plan Abschnitt 12, "das Schriftproblem"):**
`font.c` hat nur eine Bitmap-Schriftgröße. Statt echter zusätzlicher
Schriftdaten für mehrere Größen (Plan-Option 1, viel Aufwand) wird
die vorhandene Schrift ganzzahlig skaliert (Option 2) — `h1` ist
dadurch 3× so groß wie Fließtext, sieht aber grob/blockig aus statt
mit echten, für die Größe entworfenen Formen. Funktioniert, ist aber
kein Ersatz für echte Bitmap-Schriftsätze.

### Schritt 5 — Layout
Block-Fluss (Elemente untereinander) und Inline-Fluss (Wörter/
Inline-Elemente nebeneinander mit Zeilenumbruch) — beide ineinander
verschachtelbar, genau wie bei einer echten Seite. Jeder Textknoten
bekommt eine Liste von "Fragmenten" (ein Fragment pro Wortfolge auf
einer Zeile), da ein einzelner Textknoten über mehrere sichtbare
Zeilen verteilt sein kann — eine einzelne Box reicht dafür nicht.

Unterstützt: verschachtelte Inline-Elemente (`<b><i>...</i></b>`),
`<br>` als erzwungener Zeilenumbruch, `display:none` erzeugt gar
keine Box, Margin/Padding bei Block-Elementen.

**Bewusst nicht Teil dieser Stufe:** `<pre>` bekommt noch keine
Sonderbehandlung für Leerraum-Erhaltung (wird wie normaler Fließtext
umgebrochen). Kein echtes Tabellenlayout (Zellen ohne
Spaltenausrichtung). Ein einzelnes Wort, das breiter als die
gesamte verfügbare Breite ist, wird nicht innerhalb des Wortes
umgebrochen (seltener Sonderfall, z. B. eine sehr lange URL).

## Wie getestet wurde

Wieder der native Testaufbau (siehe oben) — dieses Mal 5 Layout-
Testfälle: Zeilenumbruch bei schmaler Breite (Zeile für Zeile von
Hand nachgerechnet und mit der Ausgabe verglichen), Block-Stapelung
mit Überschrift, verschachtelte Inline-Elemente mit Vererbung über
zwei Ebenen, `<br>`-Umbrüche, `display:none`.

**Dabei einen echten Bug gefunden:** Die Schriftgröße vererbte sich
nicht an Textknoten — `<h1>Titel</h1>` blieb bei Normalgröße statt
den `schriftgroesse=3` der Überschrift zu übernehmen, weil
`style_standard_anwenden()` diese eine Eigenschaft beim Kopieren der
geerbten Werte vergessen hatte. Im selben Testlauf gefunden, behoben,
und die Korrektur verifiziert (Testhöhe des `<h1>`-Absatzes stieg
korrekt von 16 auf 48 Pixel).

## Fertig: Schritt 6 (Darstellung) + Schritt 7 (Links und Verlauf)

**Neue Dateien:** `render.h`/`render.c` (~180 Zeilen), `browser.h`/`browser.c` (~280 Zeilen)

### Schritt 6 — Darstellung im Fenster
`render_baum()` geht den layouteten Baum durch und zeichnet jedes
Textfragment einzeln — mit Skalierung (ganzzahliger Pixelblock statt
einzelnem Pixel, siehe Schritt-4-Vereinfachung) und "Faux Bold"
(Glyphe zweimal gezeichnet, 1 Pixel versetzt, da keine echte
Fett-Schriftdatei existiert). Alles wird auf den sichtbaren
Fensterbereich geklemmt — `fb_put_pixel()` prüft nur gegen die
Bildschirmgrenzen, nicht gegen die Grenzen EINES bestimmten Fensters,
das musste hier selbst ergänzt werden (sonst hätte weggescrollter
Inhalt über andere Fenster/die Taskleiste hinausgemalt).

Ein eigenes Browser-Fenster (`browser.c`) zeigt das Ergebnis an —
Bildlauf über eine einfache Leiste mit Pfeil-Knöpfen rechts (kein
ziehbarer Schieberegler in dieser Fassung, nur Klick-Pfeile +
Seiten­weise-Scrollen).

### Schritt 7 — Links und Verlauf
`render_treffer_finden()` prüft einen Klickpunkt gegen alle
Textfragmente und läuft bei Treffer nach oben zum nächsten `<a>`.
`browser.c` lädt bei Linkklick die im `href` genannte Datei, merkt
sich den vorherigen Pfad in einem einfachen Verlaufs-Stapel,
"Zurück" im Menü springt eine Stufe zurück.

**Bewusste Einschränkung:** `href` wird aktuell DIREKT als VFS-Pfad
interpretiert (z. B. `C:\WWW\SEITE2.HTM`) — keine Auflösung relativer
Pfade gegen die aktuelle Seite. Für lokale Testseiten mit absoluten
Pfaden reicht das; echte relative Links (`seite2.htm`,
`../ordner/x.htm`) bräuchten eine eigene URL-Auflösung, die es noch
nicht gibt.

## Wie getestet wurde

Wieder der native Testaufbau, dieses Mal mit einem **simulierten
Framebuffer** (ein Byte-Array statt echtem Bildschirmspeicher), um
`render.c` tatsächlich Pixel zeichnen zu lassen und nachzuzählen:

- Ein einzelnes Zeichen bei Normalgröße → exakt 8×16=128 gesetzte Pixel
- Dasselbe Zeichen in `<h1>` (3-fache Skalierung + serienmäßig fett)
  → 1200 Pixel, von Hand nachgerechnet und bestätigt (die
  Faux-Bold-Überlappung bei einer voll gefüllten Test-Glyphe ergibt
  exakt 48 zusätzliche Pixel gegenüber der reinen Skalierung — passte
  exakt)
- Fett allein (`<b>`) → 144 Pixel, ebenfalls exakt nachgerechnet
  (Überlappungsformel bestätigt)
- Bildlauf weit aus dem sichtbaren Bereich hinaus → 0 gezeichnete
  Pixel UND 0 Aufrufe außerhalb des simulierten Bildschirms (die
  Klemmung greift, bevor überhaupt gezeichnet wird)
- Kleines 50×50-Fenster mit großem, skaliertem Inhalt → weniger
  Pixel als die volle Menge, UND kein einziger Pixel außerhalb der
  Fenstergrenzen — die Klemmung funktioniert wirklich, nicht nur auf
  dem Papier

**Dabei zunächst einen Fehlalarm im eigenen Test gehabt** (nicht im
Produktivcode): Die Standard-Textfarbe ist Schwarz (`0x00000000`),
der erste Testlauf prüfte "wurde gezeichnet" aber über
`Pixel != 0` — ein schwarz gezeichnetes Pixel sah dadurch aus wie
"nie angefasst". Mit einem echten Sentinel-Wert statt der Null
behoben, danach stimmten alle Zahlen exakt.

**Nicht mit echtem Rendering im Fenster getestet** — das native
Testen prüft Pixel-für-Pixel-Korrektheit der Zeichenlogik, ersetzt
aber keinen echten Blick auf den Bildschirm in QEMU/auf Hardware.

## Fertig: Schritt 8 (CSS-Parser und Kaskade)

**Neue Datei:** `css.h`/`css.c` (~450 Zeilen)

Eine pragmatische CSS-Teilmenge, keine vollständige Implementierung:

- **Selektoren:** nur einfache — Tag (`p`), Klasse (`.box`), ID
  (`#titel`), Universal (`*`), mit Komma-Gruppierung (`h1, h2 { }`).
  **Kein** Nachfahren-/Kind-/Geschwister-Kombinator, keine
  Pseudoklassen (`:hover`), keine Attribut-Selektoren (`[href]`) —
  solche Regeln werden beim Parsen sauber übersprungen statt
  abzustürzen.
- **Spezifität:** ID(100) > Klasse(10) > Tag(1) > Universal(0), bei
  Gleichstand gewinnt die spätere Regel — vier Durchläufe durch die
  Regelliste (einer je Stufe) statt echtem Sortieren, ergibt
  dieselbe Kaskaden-Reihenfolge.
- **Farben:** benannte Grundfarben + `#RRGGBB`/`#RGB`-Hex. Kein
  `rgb()`/`hsl()`.
- **Eigenschaften:** `color`, `background-color`, `font-weight`,
  `font-style`, `text-align`, `text-decoration`, `display`,
  `font-size` (grob auf unsere drei Skalierungsstufen abgebildet),
  `margin`/`padding` (+ die vier Einzelrichtungen), `border`
  (vereinfacht: Breite + irgendwo im Wert eine erkannte Farbe).
  Unbekannte Eigenschaften (`float`, `flex`, `position`, ...) werden
  stillschweigend ignoriert.
- **Einheiten:** nur nackte Zahlen und `px`, alles andere (`%`,
  `em`, `vh`, ...) wird ignoriert.
- **Kaskade komplett verdrahtet:** Vorgabe-Stil (style.c) → passende
  `<style>`-Regeln → `style="..."`-Attribut direkt am Element
  (höchste Priorität) — in genau dieser Reihenfolge in `layout.c`
  eingebaut. `browser.c` sammelt beim Laden einer Seite automatisch
  den Text aller `<style>`-Elemente ein und baut daraus EIN
  Stylesheet für die ganze Seite.

## Wie getestet wurde

Fünf gezielte CSS-Testfälle (Spezifität, alle Farbformate,
Margin-Kurzschreibweise + Border, Gruppierte Selektoren, absichtlich
kaputtes/nicht unterstütztes CSS mit einer gültigen Regel dazwischen)
— **alle bestanden beim ersten Durchlauf**, keine Korrektur nötig
diesmal.

Zusätzlich ein **Ende-zu-Ende-Test** über die komplette Kette (HTML
mit `<style>` → Layout mit Kaskade → berechneter Stil je Knoten):
ID-Regel gewinnt gegen Tag-Regel, zwei unabhängige Klassenregeln
wirken gemeinsam auf dasselbe Element, Inline-`style`-Attribut
schlägt die Tag-Regel — alle drei Zusicherungen exakt bestätigt.
Dabei einen Absturz gehabt, der sich als Fehler in der eigenen
Testnavigation herausstellte (falscher Baum-Pfad zum Body-Element),
nicht im eigentlichen Code — sofort gefunden und korrigiert.

## Fertig: Schritt 9 (HTTP)

Keine neue Datei — `browser.c` erweitert, nutzt den bestehenden
HTTP-Client aus `http.c` (Phase 8b) unverändert.

- Erkennung anhand des Vorspanns: `http://...` → Netzwerk, alles
  andere → lokaler VFS-Pfad wie bisher. Kein `https://` (siehe
  `http.h` — TLS fehlt bewusst, wird klar abgelehnt).
- **Relative Links jetzt aufgelöst** (`browser_url_aufloesen()`) —
  vorher wurde `href` direkt als Ziel benutzt, was echte Webseiten
  (die überwiegend relativ verlinken) praktisch unbenutzbar gemacht
  hätte. Funktioniert für BEIDE Basis-Arten: eine HTTP-Seite löst
  `href="andere.htm"`/`href="/root.htm"` als URL auf, eine lokale
  Seite löst denselben relativen Verweis als VFS-Pfad auf.
- Seitengröße auf 512 KB begrenzt (unser Renderer stellt ohnehin
  weder Bilder noch Skripte dar — reicht für Textseiten locker). Eine
  abgeschnittene Antwort wird als klarer Fehlschlag behandelt statt
  eine unvollständige Seite zu zeigen.

**Bewusst nicht unterstützt:** `../` (Elternverzeichnis-Aufstieg) in
relativen Links — wird einfach ans aktuelle Verzeichnis angehängt
statt korrekt aufgelöst. Für die meisten Webseiten (die überwiegend
nach unten oder host-absolut verlinken) unauffällig, aber eine echte,
bekannte Lücke.

## Wie getestet wurde

Die URL-Auflösung ist reine Zeiger-Arithmetik mit echtem
Off-by-One-Risiko — dafür extra ein isolierter nativer Test mit 9
Fällen (HTTP-Basis relativ/absolut/host-absolut/mit Port, lokaler
VFS-Pfad relativ/laufwerks-absolut/fremdes-Laufwerk, Umschalten
zwischen den Basis-Arten).

**Dabei zwei echte Bugs gefunden:** Die Kopiergrenze beim
Verzeichnis-relativen Auflösen war exklusiv statt einschließend —
der abschließende Schrägstrich vor dem eingefügten `href` fehlte,
aus `.../ordner/seite.htm` + `andere.htm` wurde
`.../ordnerandere.htm` statt `.../ordner/andere.htm`. Drei von
neun Testfällen schlugen fehl. Korrigiert (Kopiergrenze auf
"einschließlich des letzten Schrägstrichs" geändert, nur für den
Verzeichnis-relativen Fall — der host-absolute Fall brauchte die
Korrektur nicht, weil `href` dort sein eigenes führendes `/`
mitbringt) und alle neun Fälle danach bestätigt korrekt.

**Nicht getestet:** ein echter HTTP-Abruf selbst (bräuchte einen
laufenden Server und Netzwerkzugriff, den dieser native Testaufbau
nicht hat) — der `http_get()`-Aufruf selbst ist unverändert
übernommen aus dem bereits in Phase 8b getesteten Client.

## Fertig: Schritt 1 (`file://`) + Schritt 10 (Feinschliff)

Beim genaueren Nachlesen des Plans zeigte sich: Schritt 1 wollte
tatsächlich echtes `file://` ("der wichtigste Anwendungsfall"), nicht
nur nackte VFS-Pfade wie bisher gebaut. Und Schritt 10 war deutlich
umfangreicher als die erste, einfache Fassung von Schritt 6/7 abdeckte
— eine echte Werkzeugleiste mit Adressleiste, Vor-/Zurück-Navigation,
Statuszeile mit Link-Hover-Anzeige, Favoriten.

### Schritt 1 — `file://`
- `file://C:/WWW/X.HTM` und `file:///C:/WWW/X.HTM` (beide Schreib­weisen)
  werden erkannt und in einen VFS-Pfad umgewandelt (`/` → `\`).
- Bare VFS-Pfade (`C:\WWW\X.HTM`) funktionieren weiterhin zusätzlich,
  aus Bequemlichkeit.
- Relative Links lösen jetzt auch gegen eine `file://`-Basisseite
  korrekt auf (dieselbe Logik wie bei `http://` — beide Schema-Namen
  sind zufällig gleich lang, eine Indexrechnung reicht für beide).

### Schritt 10 — Feinschliff
- **Werkzeugleiste:** Zurück/Vorwärts/Neu laden/Favorit-Knöpfe,
  echte Adressleiste (`wg_textfeld`) mit "Los"-Knopf. Adresse per
  Enter-Taste oder Los-Knopf laden.
- **Echte Vorwärts-Navigation** — vorher gab's nur Zurück. Zwei
  getrennte Stapel (Zurück/Vorwärts) mit den korrekten Kaskaden-Regeln:
  eine neue Navigation (Linkklick, Adressleiste, Favorit) leert den
  Vorwärts-Stapel, genau wie bei einem echten Browser.
- **Statuszeile** mit Link-Hover-Anzeige — beim Überfahren eines
  Links (über `WM_EVENT_MOVE`, liefert fensterrelative Mausposition
  bei jeder Bewegung) erscheint dessen Ziel unten, wie bei einem
  echten Browser. Sonst "Fertig"/Fehlermeldung.
- **Favoriten** in `C:\WIN95OS\SYSTEM\FAVORIT.DAT` — einfaches Format (Anzahl
  + feste Einträge), Menüpunkt "Hinzufügen", gespeicherte Favoriten
  erscheinen direkt im Menü.
- **"Neu laden"** wurde bewusst als eigene, vierte Navigationsart
  eingeführt — läuft NICHT über den Vorwärts-Stapel (das wäre falsch
  gewesen, hätte die aktuelle Seite fälschlich doppelt in den
  Rückwärts-Verlauf gelegt).

**Bewusst nicht umgesetzt** (siehe Plan Abschnitt 16, "Offene
Punkte"): Bilder, Formulare, ein "Stopp"-Knopf (unser `http_get()`
lädt synchron/blockierend — es gibt keine laufende Anfrage, die man
abbrechen könnte, ohne die HTTP-Schicht selbst grundlegend
umzubauen).

## Wie getestet wurde

Die Koordinaten-Arithmetik zwischen `browser_paint()` (zeichnet mit
absoluten Bildschirmkoordinaten) und `browser_event()` (rechnet mit
fensterrelativen Koordinaten) ist die fehleranfälligste Stelle bei
UI-Code wie diesem — Schritt für Schritt von Hand nachgerechnet und
auf Übereinstimmung geprüft (Knopfpositionen, Adressleisten-Breite,
Inhaltsbereich-Grenzen für den Bildlauf/Link-Trefferpunkt).

Die neue `file://`-Umwandlung und die erweiterte Link-Auflösung
zusätzlich nativ getestet (6 Fälle: Umwandlung in beide Richtungen,
relative Links gegen eine `file://`-Basis, Umschalten zu `http://`)
— alle bestanden.

**Nicht mit echter Maus-Bewegung/Klicks in QEMU getestet** — das
bleibt für den nächsten echten Testlauf, ebenso wie das eigentliche
optische Erscheinungsbild der neuen Werkzeugleiste/Statuszeile.

## Damit sind alle 10 Schritte aus dem Plan vollständig umgesetzt.

## Nachtrag (04.10.): Bilder im Browser

`<img>` wird dargestellt: BMP, PNG (inkl. Transparenz auf Weiss), JPEG (Baseline), GIF (erstes Bild).
Gleicher Dekoder wie der Bildbetrachter (`userlib/bilddec.h`), im Kernel mit `BD_OHNE_FLOAT`
(Festkomma-IDCT, der Kernel ist ohne SSE gebaut; Abweichung zur Fliesskomma-Variante max. 3
Helligkeitsstufen) und `BD_TICK()` (ruft `timer_lebenszeichen()`, sonst schlaegt die Notbremse zu).

Ablauf: Seite zuerst anzeigen (Platzhalterkasten aus `width`/`height` bzw. alt-Text), dann pro Durchlauf
der Hauptschleife EIN Bild (`programm_browser_tick()`): Statuszeile "Lade Bild i/n ...", Download,
Dekodieren, Verkleinern auf Seitenbreite bzw. `width`/`height` (Mittelwertbildung), Layout neu, neu
zeichnen. Waehrend eines Downloads ist die Oberflaeche kurz blockiert; dazwischen reagiert sie normal,
eine Navigation verwirft die Warteschlange.

Grenzen (ehrlich): max. 24 Bilder pro Seite, Datei <= 2 MB, Quellbild <= 2 Megapixel, Summe der fertigen
Bitmaps <= 24 MB; 1x1/2x2-Zaehlpixel werden uebersprungen; `data:`-URIs, `srcset`, `<picture>`, CSS-Hintergrundbilder
fehlen; WebP/SVG/AVIF und progressive JPEGs zeigen den Platzhalter mit alt-Text (Meldung auf der seriellen
Konsole). Bilder sind oben ausgerichtet (keine Grundlinie), kein `float`/`align`.
Ein Bild in einem Link ist anklickbar. Relative URLs: jetzt auch `//host/pfad`, `./` und `../`.
Speicher: Bitmaps/Puffer liegen im Seitenspeicher (pmm), nicht im 16-MB-Heap; mit der Seite freigegeben.

Getestet in QEMU gegen einen lokalen Webserver (alle vier Formate, 404, WebP, progressiv, Zaehlpixel, grosses
Bild, Link-Bild, Seite > 16 KB). Nicht getestet: echte Webseiten, Klick auf ein Link-Bild (QEMU-Maus unbrauchbar).

## Nachtrag: HTTP-Empfang (Voraussetzung fuer Seiten > 16 KB und fuer Bilder)

`http_get()` sammelte Kopf UND Koerper in einem festen 16-KB-Puffer: jede groessere Antwort wurde
abgeschnitten (der Browser zeigte "Netzwerkfehler"), das Zeitlimit galt (5 s) fuer die ganze Antwort.
Jetzt: nur der Kopf geht in den kleinen Puffer, der Koerper wird direkt in den Puffer des Aufrufers
gestreamt (Content-Length, Chunked als Zustandsautomat, Lesen bis Verbindungsende). Zeitlimit: 5 s OHNE neue
Daten, 30 s absolut. `body_abgeschnitten` ist jetzt auch gesetzt, wenn die Antwort unvollstaendig blieb.
Geprueft: 300 KB per HTTP (Content-Length), HTTP chunked und HTTPS, Pruefsumme byte-genau.

## Nachtrag: Stack-Reserve im Bootloader

Der Kernel-Stack liegt am oberen Ende des auf 2 MB aufgerundeten Kernelbereichs (entry.asm). Je nach
Kernelgroesse blieben dazwischen nur wenige KB (gemessen: 20 KB), der Stack lief in die .bss. `bootx64.c`
reserviert jetzt immer mindestens 512 KB (vor dem Aufrunden). Betrifft BOOTX64.EFI, d.h. das Image muss neu
geschrieben werden.


## Nachtrag 4: Progressive JPEGs und Bilder im Hintergrund

- `userlib/bilddec.h`: JPEG SOF2 (progressiv). Alle Scans (DC/AC, erster Durchgang und Verfeinerung,
  EOB-Runs, Restart-Intervalle) sammeln unquantisierte Koeffizienten (int16) je Komponente; nach dem letzten
  Scan Dequantisierung + IDCT, dann wie bei Baseline. Speicherbedarf ca. 9-10 Byte/Pixel (Arbeitsbereich
  in `browserbild.c` entsprechend bemessen). Am Host gegen PIL geprueft (4:2:0, 4:2:2, 4:4:4, Graustufen:
  gleiche Abweichung wie Baseline); NICHT getestet: progressive JPEGs MIT Restart-Intervall.
- Bilder laden im Hintergrund: pro Bild ein Kernel-Task (`browser_bild`). Er bekommt nur URL und Masse, fasst das DOM
  nicht an und liefert die fertige Bitmap; die Hauptschleife (`programm_browser_tick()`) traegt sie ein
  (Layout neu, neu zeichnen). Waehrend Download UND Dekodierung gibt der Task die Kernel-Sperre frei und
  yieldet (`netdev_bg_schritt()`, in `netdev_poll_alle()` und `BD_TICK()`), nur fuer diese eine Task.
- Navigation bricht den Task ab (`netdev_bg_abbrechen()`: Warteschleifen in tcp/tls/dns/http beenden sich wie
  bei Timeout); ein spaeter eintreffendes Ergebnis wird per Generationszaehler verworfen.
- `http_get()`/`http_post()` serialisieren sich jetzt selbst (gemeinsamer Kopfpuffer).
- Grenzen: TLS-Handshake und die reine Rechenzeit (Kryptografie, IDCT) blockieren die Oberflaeche weiter
  fuer die Dauer des einzelnen Rechenschritts; Bilder werden nacheinander, nicht parallel geladen.


## Nachtrag 5: Seiten (http/https) im Hintergrund laden
- Ein Kernel-Task (`browser_seite`) macht DNS, Verbindung, TLS und Download in einen Puffer; Parsen, Style und
  Layout laufen danach in der Hauptschleife (`browser_seite_tick()`). Bis dahin bleibt die alte Seite stehen,
  die Statuszeile zeigt "Lade <URL> ...". Lokale Dateien bleiben synchron.
- Verlauf und Adressleiste aendern sich erst bei Erfolg (frueher: Verlaufseintrag auch bei Fehlschlag). Bei einem
  Fehlschlag von Zurueck/Vorwaerts wird das Ziel wieder auf den Stapel gelegt.
- Eine neue Navigation oder das Schliessen bricht den laufenden Ladevorgang ab (Generationszaehler + `netdev_bg_abbrechen()`,
  Abbruch wirkt wie ein Timeout in tcp/tls/dns/http). Es laeuft hoechstens EIN Hintergrund-Task (Bild ODER Seite);
  ein Seitenwunsch wartet, bis der abgebrochene Bild-Task beendet ist.
- Getestet in QEMU: normale Seite, 8 s gebremste Seite mit Navigation mittendrin, toter Port (RST), Host ohne Antwort
  (Timeout) mit Navigation mitten im Verbindungsaufbau, HTTPS-Seite mit HTTPS-Bildern (RSA-4096, Pruefung testweise aus)
  im Task. Waehrend all dem lief die Hauptschleife weiter.
- Grenzen: Die Rechenzeit einzelner Schritte (TLS-Kryptografie, Parsen, Layout) blockiert die Oberflaeche weiter
  fuer deren Dauer. Der Task laeuft auf einem 64-KB-Stack (TASK_KERNEL_STACK); der TLS-Handshake lief damit, bei
  noch tieferen Ketten/Algorithmen ist das der erste Verdaechtige.

## Nachtrag 6: Formularfelder (Eingabe-/Suchzeilen sichtbar und bedienbar)
- Vorher wurden `<input>`, `<textarea>`, `<select>`, `<button>` gar nicht gezeichnet (Suchzeilen waren unsichtbar). Neu: `kernel/formular.c/.h`.
  Die Steuerelemente sind Inline-Kaesten im Layout (`layout.c`: `steuer_in_fluss_einspeisen`), gezeichnet von `render.c` ueber `form_zeichnen`.
- Unterstuetzt: text/password/search/email/url/tel/number (Platzhalter, Wert, readonly/disabled), checkbox, radio, submit/button/reset,
  hidden, textarea (zeilenweise), select (Klick bzw. Hoch/Runter schaltet durch die Optionen), `<button>`.
- Abschicken: Enter im Feld oder Klick auf den Absende-Knopf. GET haengt die URL-kodierten Felder an die Aktion an; POST sendet den Koerper
  (`application/x-www-form-urlencoded`, bis 3 KB). Tab springt zum naechsten Feld und scrollt es ins Bild.
- Grenzen: kein JavaScript (Seiten, die ihre Felder per JS bauen oder absenden, bleiben leer bzw. wirkungslos); Pfeiltasten/Pos1/Ende erreichen
  Kernel-Fenster nicht, die Schreibmarke wird daher per Maus gesetzt; Auswahllisten schalten durch statt aufzuklappen; Weiterleitungen nach POST
  werden nicht verfolgt; CSS-Groessen von Feldern werden ignoriert; kein Hochladen von Dateien, keine Cookies, keine Anmeldesitzungen.
- Getestet in QEMU: Testseite mit allen Feldarten, Tippen, Checkbox/Radio/Select, GET-Absenden bis zum Server (Abfrage kam korrekt an).
  Nicht getestet: echte Anmeldeseiten (Google/GMail) bis zur Anmeldung - die bauen ihre Formulare mit JavaScript.

## Nachtrag 7: Minimales JavaScript (`kernel/js.c/.h`, `kernel/js_dom.c/.h`) — ABGELOEST durch Nachtrag 8
(Die Mini-Engine liegt nur noch unter `tools/jstest/alt/`. Die Schilderung unten beschreibt den damaligen Stand; die Grenzen "nur Ganzzahlen, keine regulaeren Ausdruecke, keine Klassen, keine Promises" gelten nicht mehr.)
- Eigener Baum-Interpreter fuer einen kleinen Teil von ES5 (plus let/const, Pfeilfunktionen, Vorlagen-Strings) und ein kleines DOM:
  getElementById, querySelector(All), createElement, appendChild/removeChild, textContent/innerHTML/value/checked/style/classList/dataset,
  addEventListener und on...-Attribute (click, input, change, submit, focus, blur, keydown ...) mit preventDefault und Aufsteigen,
  setTimeout/setInterval, Date.now/new Date, location, console.log, JSON.stringify, Math, String-/Array-Methoden.
- Ablauf: Inline-`<script>` laufen nach dem Parsen, vor dem Layout. Nach Ereignissen/Zeitgebern wird bei Aenderung neu gelayoutet.
- Grenzen (absichtlich): Zahlen sind Ganzzahlen (Kernel ohne Gleitkomma; "/" teilt ganzzahlig, "1.5" wird 1); keine regulaeren Ausdruecke,
  keine Klassen, kein Destructuring/Spread, keine Promises/async, kein fetch/XMLHttpRequest;
  alert/confirm/prompt zeigen kein Fenster; kein Speicher-Aufraeumer (Limit 12 MB), Limit 3 Mio. Rechenschritte pro Aufruf, Stack-Wache.
  Ein Limit-Treffer beendet nur das betroffene Skript.
- Externe Skripte (`<script src=...>`): Bei Netzwerkseiten sucht der Seiten-Hintergrund-Task im HTML nach solchen Tags und holt die Dateien
  vor dem Seitenaufbau (hoechstens 8 Skripte, je 384 KB, zusammen 1 MB; jeder Abruf ist eine eigene Verbindung, bei https also je ein TLS-Handshake -
  die Seite erscheint entsprechend spaeter). Lokale Seiten (`file://`/Dateipfad) lesen ihre Skripte aus dem Dateisystem; http-Skripte einer lokalen
  Seite werden nicht geholt. Reihenfolge wie im Dokument; `async`/`defer` werden wie normale Skripte behandelt. Nicht geladen werden: type=module,
  Skripte, die ein anderes Skript erst per createElement("script") einfuegt, und alles ueber den Grenzen - das steht dann hinter "Details >>"
  ("Externes Skript nicht geladen: ..."). Die Seite bleibt in jedem Fall sichtbar.
- Bedienung: Fehler und console.log stehen hinter "Details >>" in der Statuszeile; bei Skriptfehlern steht "Fertig (Skriptfehler auf dieser Seite)".
  Menue Ansicht > "JavaScript ausschalten/einschalten" (laedt die Seite neu; die Einstellung wird nicht gespeichert).
- Ehrlich: **Die Anmeldeseiten von Google/GMail funktionieren damit weiterhin nicht** - sie brauchen externe Skripte, fetch, regulaere Ausdruecke,
  Promises und Fliesskomma. Gleiches gilt fuer die meisten modernen Seiten.
- Getestet: Host-Tests der Engine (`tools/jstest/t_js.c`, auch unter ASAN), Fuzzer (`t_fuzz.c`), DOM-Schicht gegen den echten HTML-Parser (`t_dom.c`),
  und in QEMU mit lokalen Testseiten (inkl. externem Skript per http und einem fehlenden Skript): Rendern, Klick-Zaehler, Eingabe kopieren, Uhr per setInterval, Details-Panel, Menue-Schalter,
  Fehlerseite (ReferenceError). Nicht getestet: echte Webseiten.

## Nachtrag 8: Volles JavaScript (QuickJS, `kernel/thirdparty/quickjs`, `kernel/qjs_*.c`, `kernel/js_dom.c`, `kernel/qjs_prelude.js`)
- Engine: **QuickJS (quickjs-ng, MIT)** statt der Mini-Engine. Sprache bis ES2023: Klassen (auch private Felder), Pfeilfunktionen, Destructuring, Spread,
  Generatoren, Iteratoren, `async`/`await`, Promises (inkl. `allSettled`/`any`), Proxy/Reflect, Symbol, BigInt, Map/Set/WeakMap, typisierte Arrays,
  regulaere Ausdruecke (benannte Gruppen, Lookbehind, Unicode), JSON, Template-Strings, optionale Verkettung, `Date`, Module (`<script type="module">`,
  auch extern, mit Top-Level-`await`).
- Zahlen: echte 64-Bit-Gleitkommazahlen. Der Kernel wird weiter ohne SSE gebaut; `kernel/jsnum.c` rechnet mit dem x87-Rechenwerk (53-Bit-Einstellung)
  und wandelt Zahl<->Text exakt (kuerzeste Darstellung, wie JavaScript). Gegen die C-Bibliothek des Hosts getestet (`tools/jstest/t_num.c`, 0 Abweichungen).
  QuickJS selbst wird mit SSE2 uebersetzt; `task.c` sichert die SSE-Register bei jedem Taskwechsel.
- Einbettung: eigene Mini-libc (`kernel/qjs_libc/`, `kernel/qjs_glue.c`), alle Speicherbloecke der Engine stehen in einer Liste und werden beim Seitenwechsel
  auf einmal freigegeben. Jeder Aufruf in die Engine laeuft auf einem eigenen 4-MB-Stack; ein `abort()` der Engine wird abgefangen und beendet nur
  JavaScript auf der Seite (Meldung hinter "Details >>"). Grenzen je Seite: 28 MB Engine-Speicher, 6 s beim Laden der Skripte, 2,5 s je Ereignis/Zeitgeber
  (danach wird das Skript abgebrochen: "Zeitlimit ueberschritten"). Waehrend ein Skript rechnet, steht die Oberflaeche still.
- DOM (JavaScript-Vorspann `kernel/qjs_prelude.js` auf wenigen C-Grundfunktionen): Node/Element/Text/Document/DocumentFragment mit Klassenhierarchie
  (`instanceof HTMLInputElement` usw.), Baum bearbeiten (appendChild, insertBefore, replaceChild, remove, append/prepend/before/after, insertAdjacent*,
  cloneNode), `innerHTML`/`outerHTML`/`textContent`, Attribute, `classList`, `style` (Zeile fuer Zeile aus dem style-Attribut), `dataset`,
  Selektoren (Tag, #id, .klasse, [attr=...], Nachkommen, `>`, `+`, `~`, Kommalisten, :first-child/:last-child/:checked/:disabled/:enabled/:empty/:root),
  Formularfelder (value, checked, selectedIndex, options, form, elements, submit/reset), Fokus (focus/blur mit focus-/blur-/change-Ereignissen),
  Ereignisse nach Standard (Erfassen, Ziel, Aufsteigen, `once`, `preventDefault`, `stopPropagation`, `on...`-Eigenschaften und -Attribute,
  `dispatchEvent`, Event/CustomEvent/MouseEvent/KeyboardEvent/InputEvent ...), `window`-Ereignisse inkl. `error`, DOMContentLoaded/load/readystatechange,
  Zeitgeber (setTimeout/setInterval/requestAnimationFrame/queueMicrotask), `location` (zerlegt, Zuweisung navigiert), `history.pushState` (nur Adresse),
  `URL`/`URLSearchParams`, `localStorage`/`sessionStorage` und `document.cookie` (seit Nachtrag 9 dauerhaft bzw. ueber Seitenwechsel), `console`,
  `performance.now`, `atob`/`btoa`, `TextEncoder`/`TextDecoder`, `structuredClone`, `AbortController`, `getBoundingClientRect`/`offset*` (aus dem Layout).
- Nicht vorhanden bzw. nur Platzhalter (ehrlich): `WebSocket` (seit Nachtrag "Netzstrom" vorhanden); `fetch`/`XMLHttpRequest` gibt es seit Nachtrag 9; Web Worker, Shadow DOM, `customElements`, Canvas, Service Worker,
  `MutationObserver`/`IntersectionObserver`/`ResizeObserver` (Platzhalter, rufen nie zurueck); (Cookies/Speicher: siehe Nachtrag 9);
  kein dynamisches `import()`, `import` in Modulen nur fuer Dateien, die auf lokalen Seiten im Dateisystem liegen; `getComputedStyle` kennt nur das
  style-Attribut; `alert`/`confirm`/`prompt` zeigen kein Fenster (Eintrag in "Details >>"); `Math.random`/`crypto.getRandomValues` sind nicht kryptografisch;
  Zeitzone ist UTC (= RTC-Wert), `Date` zeigt die RTC-Uhrzeit.
- Zeichensatz: der DOM-Baum haelt Latin-1. Zeichen ausserhalb von Latin-1 gehen beim Weg Skript -> Seite verloren (statt dessen Naeherung oder weggelassen);
  Skripttexte selbst werden vor dem Laden ebenfalls auf Latin-1 reduziert (Emoji/CJK in Skript-Zeichenketten gehen dadurch verloren).
- Unbehandelte Fehler und Promise-Ablehnungen stehen hinter "Details >>" (mit Zeile aus dem Aufrufstapel); `window.onerror`/`addEventListener('error')` sehen sie ebenfalls.
  Ist der Engine-Speicher voll, endet das laufende Skript mit "out of memory" (ein `catch` faengt das bei QuickJS meist nicht - das ist Eigenschaft der Engine).
- Menue Ansicht > "JavaScript ausschalten/einschalten" wie bisher.
- **Ehrlich: Die Anmeldeseiten von Google/GMail funktionieren damit weiterhin nicht** - sie brauchen `fetch`/XHR, Cookies ueber Seitenwechsel,
  Shadow DOM/Web Components, Canvas/WebGL-Pruefungen und einen aktuellen Browser-Kennzeichner. Gleiches gilt fuer viele moderne Webanwendungen.
  Was jetzt geht: Seiten, die ihren Inhalt mit eigenem JavaScript erzeugen/aendern (Rechner, Formulare mit Pruefung, Tabs/Akkordeons, Filter, Uhren, Spiele
  ohne Canvas), auch mit Klassen, Promises und async/await; gaengige Bibliotheken (jQuery, Vue, React ...) sind nicht getestet.
- Getestet: `tools/jstest/t_num.c` (Zahlen), `tools/jstest/vorspann/lauf.sh` (Vorspann gegen ein Schein-DOM auf dem Host), Shell-Befehl `js <Ausdruck>` in QEMU,
  und im Browser in QEMU: 41 Pruefungen (Sprache/DOM/Ereignisse/async-Reihenfolge) = alle bestanden, Klick auf Schaltflaechen (`onclick`-Attribut, `async`-Handler mit
  Zeitgeber), Endlosschleife (wird nach 6 s abgebrochen, nachfolgende Skripte laufen), Stapelueberlauf (RangeError), Modul mit Top-Level-await, fehlendes Modul,
  Fehler im Zeitgeber -> `window.onerror`, externes Skript und externes Modul per http, Menue-Schalter aus/ein. Nicht getestet: echte Webseiten, dauerhaft laufende Seiten (Speicher ueber Stunden).

## Nachtrag 9: fetch/XMLHttpRequest, Cookies, dauerhafter Speicher (`kernel/cookies.c`, `kernel/webspeicher.c`, Netzdienst in `kernel/browser.c`)
- **fetch** (mit `Request`/`Response`/`Headers`, `text/json/arrayBuffer/blob/clone`, `AbortController`) und **XMLHttpRequest** (`readyState` 1-4, `load/error/abort/timeout`,
  `responseType` ``/text/json/arraybuffer/blob, Antwortkopfzeilen) laufen ueber den vorhandenen HTTP/HTTPS-Client in einem Hintergrund-Task: die Oberflaeche bleibt bedienbar.
  Zusaetzlich `FormData` (auch aus einem `<form>`), `Blob`, `File`, `FileReader`, `ProgressEvent`. Methoden: GET, POST, PUT, PATCH, DELETE.
- **Cookies**: ein gemeinsamer Speicher fuer Seitenabrufe und Skripte (`Set-Cookie` wird bei jeder Antwort ausgewertet, `Cookie` bei jeder Anfrage gesendet; auch bei
  Weiterleitungen). Domain/Path/Max-Age/Expires/Secure/HttpOnly werden beachtet; `HttpOnly` ist fuer `document.cookie` unsichtbar. Cookies mit Ablaufdatum liegen in
  `C:\WIN95OS\SYSTEM\COOKIES.DAT` und ueberleben den Neustart, Sitzungscookies nur bis zum Ausschalten. Grenzen: 96 Cookies, Name bis 47, Wert bis 399 Zeichen;
  **kein SameSite**, kein Public-Suffix-Abgleich (eine Domain braucht nur einen Punkt und muss ein Ende des Hosts sein).
- **localStorage** steht je Herkunft (Schema://Host:Port; lokale Seiten teilen sich eine Herkunft) in `C:\WIN95OS\SYSTEM\LSTORE.DAT` (ueberlebt den Neustart; Sicherung kurz nach der
  Aenderung und beim Verlassen der Seite - bricht eine Seite durch abort() ab, kann die letzte Aenderung fehlen). **sessionStorage** bleibt ueber Seitenwechsel erhalten,
  aber nur bis zum Ausschalten. Grenze je Herkunft: 160000 Zeichen (Schluessel + Werte), bis 24 Herkuenfte; danach `QuotaExceededError`.
- Menue Ansicht > "Cookies und Speicher loeschen" leert Cookies (auch die Datei), localStorage und sessionStorage aller Seiten sofort.
- **Sicherheitsregeln** (ehrlich, vereinfacht): gleiche Herkunft -> Cookies werden mitgeschickt. Andere Herkunft -> **ohne Cookies**, nur "einfache" Anfragen
  (GET/POST, Kopfzeilen nur Accept/Accept-Language/Content-Language/Content-Type mit Formular- oder Text-Typ) und die Antwort muss `Access-Control-Allow-Origin` (`*` oder die Herkunft der Seite)
  setzen, sonst Fehler `Failed to fetch` (Grund hinter "Details >>"). Eine Vorabanfrage (OPTIONS) gibt es nicht - Anfragen, die sie braeuchten, scheitern. `Cookie`, `Host`, `Origin`,
  `User-Agent`, `Accept-Encoding` u. a. kann ein Skript nicht setzen. Zusaetzliche Kopfzeilen (z. B. Authorization) gehen bei einer Weiterleitung zu einem anderen Server nicht mit.
  Eine Netzwerkseite darf keine lokalen Dateien lesen; lokale Seiten duerfen lokale Dateien (GET) und Netzadressen lesen.
- Grenzen: HEAD und synchrones XMLHttpRequest (`open(..., false)`) fehlen; Antworten bis 2 MB, Anfragekoerper bis 65000 Byte; es laeuft immer nur **eine** Netzanfrage (die anderen warten;
  Bilder bekommen zwischen zwei Skriptanfragen ihren Zug); POST/PUT folgen keiner Weiterleitung; `credentials: 'include'` ueber Herkunftsgrenzen, Streams (`response.body`), `keepalive`,
  Fortschritt waehrend des Ladens und Abbruch einer schon laufenden Anfrage auf dem Draht (das Ergebnis wird nur verworfen) gibt es nicht. Beim Seitenwechsel werden offene Skriptanfragen verworfen.
- Dazu (Teil "groesseres DOM"): `TreeWalker`/`NodeIterator`/`NodeFilter`, `Range` (nur `createContextualFragment` und Grundgeruest), `DOMParser` (vereinfacht: Fragment, kein eigenes Dokument),
  `XMLSerializer`, `isEqualNode`, eine kleine `Intl` (NumberFormat/DateTimeFormat/Collator/ListFormat, vorwiegend de/en-Format) samt `toLocaleString` fuer Zahlen und Datum.
  Weiterhin fehlen Shadow DOM, Canvas, Web Components, echte `Intl`-Daten.
- **Ehrlich: Google/GMail-Anmeldung** braucht zusaetzlich Shadow DOM/Web Components, Canvas-Pruefungen, einen aktuellen Browser-Kennzeichner und `SameSite`-/Vorabanfrage-Verhalten; sie ist
  weiterhin nicht zugesagt. Was jetzt zusaetzlich geht: Seiten, die Daten per fetch/XHR laden (JSON-Schnittstellen), Anmeldung ueber Cookies auf einfachen Seiten, gemerkte Einstellungen.
- Getestet in QEMU (`/tmp`-Testserver mit zwei Herkuenften): 15 Netzpruefungen alle bestanden (Cookie setzen/senden/HttpOnly, JSON-POST mit Umlauten, PUT, DELETE, 404, 3 parallele Anfragen,
  XHR mit Kopfzeile, CORS mit/ohne Erlaubnis, Vorabanfrage abgelehnt, Abbruch), Neuladen (Besuchszaehler/Cookies/sessionStorage) und Neustart (localStorage und Max-Age-Cookie bleiben, Sitzungsdaten weg),
  die 41 Pruefungen aus Nachtrag 8 weiterhin alle bestanden; Host-Test `tools/jstest/vorspann/lauf.sh`. Nicht getestet: HTTPS-Schnittstellen, grosse Antworten nahe 2 MB, Dauerbetrieb.

- Doppelklick auf `.HTM`/`.HTML` im Explorer oeffnet die Datei im Browser (`explorer_datei_oeffnen()` + "Bekannt:"-Hinweis ergaenzt; vorher erschien nur das Hinweisfenster). Nur uebersetzt und gebaut geprueft, der Doppelklick selbst nicht in QEMU.

## Nachtrag: moderne Seiten (Tag-Namen, Skript-Grenzen)
- html.c: Tag-Namen ab 16 Zeichen (Custom Elements) werden gekuerzt statt als Text ausgegeben; Attribute erscheinen nicht mehr als Seitentext.
- Externe Skripte: bis 24 Stueck, je 640 KB, zusammen 2,5 MB (vorher 8 / 384 KB / 1 MB).
- performance.timing/navigation/getEntries/observe ergaenzt.
- Nicht geprueft: echte Seiten (nur Build). Grosse Einzelseiten-Programme (YouTube, microsoft.com) werden vermutlich weiterhin nicht vollstaendig laufen.

## Nachtrag: neue Darstellungs-Engine (CSS, Layout, Painter)
Ersetzt die alte Engine (feste 8x16-Schrift, nur Block/Inline, Vorgabestil in style.c) vollstaendig. Aufbau:
- **css.c, cssval.c, cssprop.c, css_ua.c**: Stylesheet-Parser, Selektoren (Typ/Klasse/ID/Attribut, Kombinatoren, :not/:is/:where, :nth-child ...), Kaskade mit
  Spezifitaet und !important, @media (Breite/Hoehe/Farbschema), @supports, Variablen `var()`, `calc()/min()/max()/clamp()`, Einheiten px/em/rem/%/vw/vh/pt,
  Farben (Name, #hex, rgb, hsl, Alpha), Kurzschreibweisen, ::before/::after mit `content`. Vorgabe-Stylesheet des Browsers in css_ua.c. `:hover`/`:focus` greifen nie.
- **layout.c, layout_inline.c, layout_flex.c, layout_grid.c, layout_table.c**: Block- und Inline-Fluss, Seitenabstaende (Zusammenfassen, auch durch leere Bloecke),
  Floats und clear, relative/absolute/fixe Positionierung, Flexbox (wrap, grow/shrink, Ausrichtung, Grundlinie, order, gap), Grid (Spuren fr/auto/minmax/repeat,
  Auto-Platzierung, Bereiche, span), Tabellen (Spaltenverteilung, colspan/rowspan, Rahmen), ersetzte Elemente mit Seitenverhaeltnis, min-/max-Groessen, Zeilenumbruch
  mit Trennstellen, `overflow-wrap`, `word-break`, Blocksatz, `text-indent`, `vertical-align`. Rechnet auf einem eigenen 768-KB-Stapel (tiefe Baeume sind kein Problem).
  Mehrfaches Layout (Bild kommt an, Skript aendert die Seite) liefert dasselbe Ergebnis (geprueft).
- **render.c, render_gfx.c**: Painter in einen Pixelpuffer (dann ein Blit): Stapelkontexte (z-index, position, opacity als Gruppe), Hintergruende, **lineare und radiale
  Farbverlaeufe**, **abgerundete Ecken mit Kantenglaettung**, Rahmen (solid/dashed/dotted/double/groove/ridge/inset/outset, je Seite eigene Farbe, Gehrung),
  **box-shadow** (aussen/innen, Unschaerfe, Ausbreitung), `overflow`-Beschnitt, Textdekoration, Bilder skaliert (bilinear) mit `object-fit` und runden Ecken,
  Aufzaehlungszeichen (Punkt/Kreis/Quadrat/Zahlen/Buchstaben/roemisch, `start`/`reversed`/`value`), Aufklapp-Dreieck bei `<details>`, `position:fixed`.
  Treffertest (Links) beachtet die Stapelreihenfolge: ein Overlay ueber einem Link blockiert ihn.
- **formular.c**: Felder nutzen Schrift und Masse aus dem Stil (Rahmen/Hintergrund malt der Painter); Haken/Auswahlpunkt/Schieberegler/Farbfeld/Dateiwahl-Optik, Fokusring.
- **Externe Stylesheets** (`<link rel=stylesheet>`, bis 10 Stueck, je 384 KB) werden mit der Seite geladen; `media="print"` wird uebersprungen. `@import` (bis Tiefe 3, ohne print) wird verfolgt; `url()` in externen Stylesheets wird gegen die Adresse des Blatts aufgeloest.
- `<details>`: Klick auf `<summary>` klappt auf/zu. Tabellenzellen direkt in `<table>` bekommen eine Zeile (wie HTML5).
- **Nicht unterstuetzt (ehrlich)**: Transformationen, Filter, Animationen/Uebergaenge, Mehrspaltensatz, `position:sticky`, Webschriften
  (es gibt eine Bitmap-Schrift, auf jede Groesse umgerechnet), SVG/Canvas (leere Flaeche); Hintergrundbild/-verlauf von `<body>`/`<html>` wird nicht auf die ganze Flaeche ausgedehnt (nur die Farbe).
- Getestet: Host-Test `tools/browsertest/lauf.sh seite1.html 1000 700` (HTML -> Layout -> Painter -> PNG; vier Testseiten dabei; 3000-Element-Seite: Layout 60 ms, Zeichnen 15 ms
  auf dem Entwicklungsrechner), Kernel baut fehlerfrei und startet in QEMU. **Nicht getestet**: der Browser im Kernel mit echten Seiten (QEMU-Mausbedienung im Test unzuverlaessig).

## Nachtrag: Video im Seitenfenster
- `<video>` wird vom Painter mit dem laufenden Bild gezeichnet (Hook `render_video_quelle`/`render_video_status` in render.c, Anbindung in browser.c: `browser_video_bild/_status`); Klick = Pause/weiter. Der Videoplayer hat dafuer einen "Seitenmodus" ohne Fenster (`programm_videoplayer_seite_*`). Die Seite wird waehrend der Wiedergabe hoechstens alle 30 ms neu gezeichnet (der ganze Baum, nicht nur das Video - bei grossen Seiten kann das auf echter Hardware zu langsam sein; NICHT gemessen).
- Netzvideos laufen als Strom per HTTP-Range, siehe VIDEO_STATUS.md.

## Nachtrag: Browser-Luecken
- **CSS-Hintergrundbilder** (`background-image:url()`, `background-size/-position/-repeat`, Kurzform mit mehreren Ebenen, ueber einem Farbverlauf, mit runden Ecken), geladen wie `<img>` (bis 32 Stueck).
- **`srcset`/`<picture>`** (w- und x-Deskriptoren, `media`-Bedingungen, `type`-Auswahl); **`text-overflow:ellipsis`**; **`@import`**.
- **Waagerechter Bildlauf**: Leiste unten (nur wenn die Seite breiter ist als das Fenster), Pfeile, Seitenklick, Umschalt+Mausrad (oder Mausrad, wenn nur waagerecht scrollbar); Treffertests beruecksichtigen den Versatz. Pfeiltasten erreichen Kernel-Fenster nicht, daher keine Tastensteuerung. Host-getestet (Versatz im Painter), die Leiste selbst nur gebaut, nicht gesehen.

## Nachtrag: Canvas 2D und SVG (`kernel/vg.c/.h`, `kernel/canvas.c/.h`, `kernel/svg.c/.h`)

**Aufbau.** `vg.c` ist ein eigener Vektorkern (nur Festkomma, weil der Kernel ohne SSE gebaut wird): Pfade (Linie, Kubik, Bogen, arcTo, roundRect, SVG-Pfaddaten),
Fuellen (nonzero/evenodd, 16 Teilzeilen, exakte waagerechte Abdeckung), Striche (Breite, Enden, Ecken, Gehrung, Strichelung), Clip, Verlaeufe
(linear, radial mit zwei Kreisen, Kegel; spreadMethod), Muster/Bilder (bilinear), alle 22 `globalCompositeOperation`-Modi (ausser hue/saturation/color/luminosity) und Text
mit der eingebauten Bitmap-Schrift. `canvas.c` haelt je `<canvas>` Flaeche und Kontext; `qjs_dom.c` (`D.cv`) rechnet Zahlen in 16.16 um;
`qjs_prelude.js` stellt `CanvasRenderingContext2D`, `Path2D`, `ImageData`, `CanvasGradient`, `CanvasPattern`, `OffscreenCanvas`, `ImageBitmap`/`createImageBitmap`,
`TextMetrics`, `toDataURL`, `toBlob` bereit. Der Painter mischt die vormultiplizierte Flaeche mit Alpha auf die Seite; eine Zeichenoperation loest nur Neuzeichnen aus (kein neues Layout).

**SVG** (`svg.c`): inline `<svg>`, `<img src="...svg">`, `data:`-Bilder (Base64 und Prozentkodierung; gilt jetzt fuer ALLE Bildformate in `<img>` und `background-image`), CSS-Hintergruende,
`.SVG`-Dateien im Explorer (oeffnen im Browser). Formen (rect mit rx/ry, circle, ellipse, line, polyline, polygon, path), Gruppen, `use`/`symbol`, verschachteltes `<svg>` mit viewBox/preserveAspectRatio,
`transform` (matrix/translate/scale/rotate/skewX/skewY), Fuellung/Strich mit Deckkraft, Verlaeufe (objectBoundingBox und userSpaceOnUse, gradientTransform, href-Vererbung),
`clip-path`, `opacity` (Gruppen als Ebene), `text`/`tspan`, `currentColor` (aus `color` des Elements), Praesentationsattribute, `style`-Attribut und einfache Regeln aus `<style>` im SVG (Tag, Klasse, Id, Nachfahren, `>`).

**Pruefung.** Auf dem Host (`tools/canvastest/lauf.sh`, `vergleich.py`): echtes `qjs_dom.c` + Vorspann + `canvas.c` + `vg.c` + `svg.c` + Painter gegen Chromium (Playwright). Flaechen, Striche, Verlaeufe, Clip,
Compositing, Path2D, SVG-Seiten: Abweichungen nur an Kanten (Glaettung) und in der Schrift; die Konsolenausgaben einer API-Testseite (Zustand, Fehlerarten, getImageData/putImageData, Groessenaenderung ...)
sind mit Chromium identisch. Mit ASAN/UBSAN ohne Meldung, auch bei Grenzwerten (NaN, 1e9, Nullgroesse, 100 Verlaufsstopps ...).
**Nicht im Kernel/QEMU ausgefuehrt**; die Kernel-Uebersetzung ist sauber.

**Grenzen (ehrlich).**
- Canvas: kein `shadowBlur`/`shadow*`, kein `filter`, kein `isPointInStroke`, `strokeText` zeichnet gefuellten Text, `CanvasPattern.setTransform` ohne Wirkung,
  nur die Bitmap-Schrift (Schriftart/-gewicht aus `font` wird nur fuer Groesse und fett genutzt), `toDataURL`/`toBlob` liefern immer PNG (unkomprimiert, gross), keine Farbraeume, keine 4-fach/GPU-Beschleunigung,
  `drawImage` nur aus `<img>` (geladen), `<canvas>`, `OffscreenCanvas`, `ImageBitmap` (nicht `<video>`). Die Flaeche ist auf 4 Mio. Pixel begrenzt. Eine einzelne Zeichenoperation mit sehr vielen
  sich kreuzenden Segmenten kann lange dauern (nicht unterbrechbar; 5000 zufaellige Linien: ca. 0,7 s auf einem PC).
  `setAttribute('width', ...)` (statt `canvas.width = ...`) aendert die Flaeche nicht nachtraeglich.
  WebGL 1.0 und 2.0: siehe Abschnitt "WebGL 2.0" unten (Software-Rasterizer auf der CPU). WebGPU (Stufe A Compute, Stufe B Texturen/Rendern/Canvas): siehe Abschnitte "WebGPU Stufe A" und "WebGPU Stufe B".
- SVG: (Stand damals; Filter, Masken, Muster, Marker, `image`, `foreignObject`, SMIL und CSS-Regeln fuer `fill`/`stroke` kamen in der SVG-Runde 2026-10-31 hinzu, siehe dort)
  (nur `color` wirkt ueber `currentColor`), `clipPathUnits="objectBoundingBox"` wie userSpaceOnUse, keine Pseudoklassen/Attributselektoren in `<style>`, Text nur mit der Bitmap-Schrift (kein `textPath`, kein Zeichen-fuer-Zeichen-Versatz).
  Als Bild (`<img>`, Hintergrund) wird auf Weiss gezeichnet (das Bildformat des Browsers kennt keine Transparenz); `data:`-Adressen im CSS gelten nur, wenn der Wert im Stylesheet vollstaendig erhalten bleibt.
  Eigengroesse eines inline-`<svg>` wird im Layout nur mit ganzen Zahlen aus `viewBox` gelesen.

## YouTube-Startseite: Skriptfehler (Nachtrag)
- Behoben: UTF-8 -> Latin-1 machte aus typografischen Anfuehrungszeichen (deutsche „ “) in Skripten normale `"`; Zeichenketten endeten zu frueh (SyntaxError 'Frag'/'Alle'). In Skripten (`<script>` und externe Dateien) werden Anfuehrungszeichen aus Nicht-ASCII-Zeichen jetzt zu `?` (`html_utf8_nach_latin1_ex`). Am Rechner mit der echten deutschen YouTube-Seite nachgestellt: alle 34 Inline-Skripte parsen.
- Behoben: `document.createEvent` liefert jetzt passende Ereignisse mit `initEvent`/`initCustomEvent` (spf.js), `document.implementation.createHTMLDocument`, `CDATASection`, `ProcessingInstruction` (webcomponents).
- Weiter offen: Hauptskript (~10,9 MB) und Haupt-Stylesheet (~3,8 MB) uebersteigen die Grenzen (640 KB je Skript / 384 KB je Stylesheet) und werden nicht geladen; ohne sie bleibt YouTube bei den grauen Platzhaltern. Nicht geprueft, ob die Engine so ein Skript im Kernel ueberhaupt bewaeltigt (Speicher, Zeit). Die Korrekturen sind nur am Rechner (Schein-DOM) geprueft, nicht im Kernel/QEMU.

## YouTube: grosse Seiten (Nachtrag 2)
- Grenzen wachsen mit dem Heap: Kernel-Heap 256 MB ab 1 GB freiem RAM (sonst wie bisher 64/32/16 MB); JS-Speicherlimit = halber Heap (hoechstens 160 MB); Skripte bis 16 MB (zusammen 24 MB), Stylesheets bis 8 MB (zusammen 12 MB), Ladefrist je Skript waechst mit der Groesse (+1 ms je 128 Byte), Ereignis-Frist 10 s statt 2,5 s; Gesamtzeit eines Downloads waechst mit dem Puffer (16 MB = +82 s). Puffer werden nach dem Laden auf die echte Groesse verkleinert.
- Custom Elements und Shadow DOM gibt es nicht nativ: `customElements`/`attachShadow` sind absichtlich nicht definiert, damit das webcomponents-Polyfill der Seite (YouTube) sie selbst bereitstellt. Seiten ohne Polyfill sehen keine Custom Elements.
- Ergaenzt: `Window`, `document.createEvent` + `initEvent`/`initCustomEvent`, `document.implementation`, `template.content`, `CDATASection`, `ProcessingInstruction`, `MessageChannel`/`MessagePort`, Wheel/Pointer/Touch/Drag/Clipboard/Animation/Transition/Composition/Storage/PageTransition/Submit/PromiseRejection-Events; Zuweisung an Attribut-Eigenschaften auf Nicht-Elementen (Polymer-Prototypen) wirft nicht mehr.
- Serielle Schnittstelle: alle Skript-Meldungen (`dn_msg`) werden zusaetzlich mit `[js]` ausgegeben (nur Entwicklung).
- Geprueft in QEMU mit lokaler Kopie der YouTube-Startseite (http, ohne Internet): Hauptskript (10,9 MB) und Stylesheet (3,8 MB) laden, die App laeuft an und fordert ihre Symbole/API per fetch an (scheitert dort nur am fehlenden Internet). NICHT geprueft: mit echtem Internet/TLS, ob Videos/Startseite wirklich erscheinen, Geschwindigkeit auf echter Hardware. Bekannter Fehler: `Error: qd`InjectionToken(PAGE_TOKEN)` (YouTube-Seitenverwaltung noch nicht registriert) und ein Zeitlimit-Abbruch in QEMU.
- Heap-Stufen: ab 1 GB frei 256 MB, ab 512 MB frei 128 MB (grosse Grenzen gelten ab 128 MB Heap). Beim Vorab-Laden eines Skripts schreibt der Kernel auf die serielle Schnittstelle: `[browser] Skript <URL>: ok|fail <Status> <Bytes> B, Puffer <KB> KB[, abgeschnitten]`.
- Beobachtung auf echter Verbindung (Nutzer): das Hauptskript von YouTube (10,9 MB) kam nur bis 4177408 Byte an (`abgeschnitten`), obwohl der Puffer (16 MB) gross genug war; Ursache offen. Der Kernel schreibt jetzt bei jedem unvollstaendigen Abruf `[http] Antwort unvollstaendig: Grund=<1-5> ..., Bytes, chunked, content_length, Ticks, n` auf die serielle Schnittstelle.
- Durchsatz: Nutzer-Log zeigte ~36 KB/s bei HTTPS-Downloads (Skript 4 MB in 112 s, dann Abbruch durch die Gesamtzeit). Jetzt: HTTP-Koerper wird mit 16-KB-Puffer gelesen und alles Vorhandene am Stueck abgeholt (vorher 1 KB je Runde mit Abgabe der Zeitscheibe), TCP-Empfangspuffer 32 KB (vorher 16 KB), Gesamtzeit grosser Abrufe waechst mit dem Puffer (16 MB = +655 s; 5 s ohne Daten brechen weiter ab). Wirkung auf echter Verbindung NICHT gemessen. Unvollstaendige Stylesheets werden weiter verwendet (Skripte nicht).

## YouTube: Namen, Abrufe, Eigenschaften (Nachtrag 3)
- **Elementnamen**: `DOM_TAG_MAX` war 16, also wurden Namen auf 15 Zeichen gekuerzt (`ytd-page-manager` -> `ytd-page-manage`). Der Web-Komponenten-Polyfill erkannte solche Elemente nicht, die Seitenverwaltung (PAGE_TOKEN) meldete sich nie an. Jetzt 64 (Namen bis 63 Zeichen); Selektoren (css.c, js_dom.c) angepasst. Wer `DOM_TAG_MAX` aendert, muss `make clean` machen (Makefile kennt keine Header-Abhaengigkeiten).
- **Abrufe (fetch/XHR)**: JS-seitige Warteschlange (hoechstens 8 gleichzeitig beim Browser, Symbole/Bilder/Stile davon hoechstens 2, Datenabrufe ueberholen sie); gleiche Symbol-/Bild-/Schrift-Adressen werden nur einmal geladen (kleine Antworten bis 256 KB bleiben im Zwischenspeicher der Seite).
- **Eigenschaften**: Eigene Elemente (Name mit Bindestrich) spiegeln nur noch die Eigenschaften, die jedes HTML-Element hat (id, class, title, lang, dir, slot, hidden, tabIndex ...); `as`, `async`, `name` usw. sind dort gewoehnliche Eigenschaften (Polymer `dom-repeat.as`). `meta.content` ist schreibbar. `Audio()` gibt es.
- **Fehlerbericht**: im seriellen Protokoll folgen auf die erste Stack-Zeile bis zu 19 weitere als `Name@Zeile:Spalte`.
- Getestet nur in QEMU mit lokaler Kopie der Seite (ohne Internet): Skripte laufen ohne Skriptfehler durch. Ob Videos/Startseiteninhalt mit echtem Internet erscheinen, ist ungemessen.

## Nachtrag: Eilfix 0.20.1 (DNS und Speicher nach grossen Seiten)
- Meldung: nach einer grossen Seite (YouTube) scheitern Google/Microsoft mit "Name nicht aufgeloest (DNS)", dauernd "Seite gekuerzt (Speichergrenze)", Skripte fehlen.
- Gefunden (Quelltext, NICHT auf echter Hardware reproduziert): Die JS-Engine der alten Seite (bis halber Heap) blieb bis NACH dem Download der naechsten Seite belegt.
  Jetzt: `jsd_ende()` beim Start des Seiten-Tasks. DNS: nur eine Aufloesung gleichzeitig (globaler Antwortzustand), bis 4 Versuche
  (konfigurierter Server 2x, Gateway, 1.1.1.1), Cache 8 -> 64 Eintraege. Serielle Meldung "[browser] Seitenstart, Heap frei/belegt (KB)".

## Nachtrag 0.21.1: Netzdiagnose im Browser
- Der Fehler "DNS / Seite gekuerzt / Skripte fehlen" nach grossen Seiten ist weiter nicht sicher gefunden. Neu: Browser-Statuszeile "Details >>" zeigt die letzten Netzereignisse
  (DNS-Fehlschlag mit Grund 2=Port 3=Abbruch 4=Zeit 5=NXDOMAIN + Heap frei, unvollstaendige Downloads mit Grund, Seitenstart-Heap, Skript ohne Speicher). Quelle: `netz_diag()` in http.c.

## Nachtrag: Netzdiagnose bei ARP-Ausfall (17.10.2026)
- Foto von echter Hardware: Heap in Ordnung (254 MB frei), `DNS fehl. ... 4 0` und `Senden fehlgeschlagen 3`: kein DNS-Paket wurde gesendet, `arp_aufloesen()` zum Gateway blieb ohne Antwort. Der Heap-Verdacht (Eilfix 0.20.1) trifft fuer diesen Fall nicht zu.
- Die Meldung "Grund 4 = Zeit" war bei `gesendet = 0` irrefuehrend. Neu: Grund 6 = "Senden" (es ging nichts raus).
- Neu in "Details >>" beim ersten ARP-Ausfall (einmal je Ausfall): Senden ok/fehl und Empfangen gesamt der Protokollschicht (`struct netdev`: `tx_ok`, `tx_fehl`, `rx_rahmen`, `rx_tick`) und die Zeit seit dem letzten Empfang (-2 = nie). Das sind Tatsachen der Protokollschicht, keine Registerwerte der Karte; ob TX oder RX der Karte haengt, folgt daraus nicht von selbst.
- **Kartenneustart bei ARP-Ausfall** (`arp_aufloesen()` in eth.c, `neu_starten` in `struct netdev`): Bleibt ARP zum Gateway 5 s ohne Antwort, startet das System die Karte neu, wartet 2 s auf den Link und versucht ARP genau einmal neu. Es ist Wartung, damit das Netz benutzbar bleibt; ein Schalter dafuer ist bewusst nicht vorgesehen. Er geschieht nie still: "Karte wird neu gestartet ... Nr. N" und das Ergebnis stehen in "Details >>".
  - Bremse: hoechstens ein Neustart je Karte alle 30 s; danach bleibt es bei der Fehlermeldung. Kein Neustart, wenn die Karte keinen Link meldet (`verbunden == 0`, nur wo der Treiber das ermittelt: derzeit RTL8139) oder wenn der Aufrufer abgebrochen hat.
  - Technik: kein neuer Reset-Code. Der Neustart ruft den vorhandenen Neuaufbau nach dem Ruhezustand (`*_s3_wecken()`): e1000/I219, RTL8139, RTL8168, RTL8125, igc, virtio-net. Dabei werden gleichartige Karten mit zurueckgesetzt; Ringe, Puffer, Registrierung und IP-Konfiguration bleiben. Laufende TCP-Verbindungen ueberleben den Reset nicht zwingend (Pakete gehen waehrend des Resets verloren).
  - Ohne Neustart: `usb_net` (USB-Ethernet) und WLAN (hier steht in "Details >>" "Kein Neustart: dieser Treiber kann die Karte nicht neu starten").
  - Nicht geprueft: Ein vollstaendiger Bau und ein QEMU-Lauf waren hier nicht moeglich (kein gnu-efi/QEMU); nur `gcc -fsyntax-only -Wall` der geaenderten Dateien. Nicht auf Hardware getestet. Der Neuaufbau nach dem Ruhezustand ist ein bestehender Pfad, wurde aber bisher nie mitten im Betrieb gerufen. Header geaendert: `make clean` noetig.

## Nachtrag: DNS-Fehler "nach grossen Seiten" gefunden (17.10.2026)
- **Ursache (belegt im Rechnertest):** In `dns_aufloesen()` wurde die erwartete Antwort-ID seit Eilfix 0.20.1 zweimal gesetzt. Das Paket wurde mit der ID N gebaut, die erwartete ID aber danach noch einmal auf N+1 erhoeht. Jede echte Antwort (ID N) wurde in `dns_antwort_handler` als "nicht unsere Anfrage" verworfen: Jede nicht zwischengespeicherte Namensaufloesung endete im Zeitablauf (Grund 4), unabhaengig von Karte, Heap und Seitengroesse. Namen aus dem Cache (5 Minuten) funktionierten weiter, darum wirkte es wie ein Fehler "nach grossen Seiten".
- **Korrektur:** Paket-ID und erwartete ID werden jetzt an einer Stelle gesetzt, nachdem die Aufloesung "besessen" wird (`g_dns_besetzt`). Das fruehe Setzen des Antwortzustands vor dem Warten auf die laufende Aufloesung entfaellt (es zerstoerte deren Zustand).
- **Test:** `tools/dns_test/dns_id_test.c` (Rechner, kein Kernel). Vorher "-> 0" mit genau der Zeile vom Foto (`www.microsoft.com 4 3`), nachher "-> 1, IP 93.184.216.34". Nicht auf Hardware getestet.
- Der ARP-Ausfall beim ersten Senden (Foto 1) ist davon unabhaengig und bleibt offen.

## Nachtrag: DNS/Skripte fallen nach einigen Seiten aus (17.10.2026, Foto)
- Beobachtung: Hauptseite (microsoft.com) laedt, danach `DNS fehl. ... assets.onestore.ms 4 3` (Grund 4 = Zeit, 3 Server gesendet, kein Sendefehler) fuer mehrere Nachladehosts, dazu "Externes Skript nicht geladen" auch fuer `www.microsoft.com/onerfstatics/...` (dieser Name steht im DNS-Cache, es ist also nicht nur DNS). Erst nach einigen Seitenaufrufen.
- Ursache ist NICHT gefunden. Der Kartenneustart aus dem ARP-Pfad greift hier nicht: der ARP-Eintrag des Gateways ist gueltig (5 Minuten), es gibt keinen ARP-Fehler, also auch keinen Neustart. Passt zur Vermutung "Empfang der Karte steht nach grossem Download", ist aber nicht belegt.
- Neu: (1) DNS-Fehlerzeile zeigt "Rahmen empfangen waehrend der Wartezeit / gesamt". (2) Wurde gesendet und kam waehrend der ganzen Wartezeit KEIN Rahmen an (von keinem Absender), startet das System die Karte neu (`eth_karte_neu_starten()` in eth.c, dieselbe Bremse: hoechstens alle 30 s) und versucht die Aufloesung genau einmal neu; beides steht in "Details >>". Kommen dagegen Rahmen an, aber keine DNS-Antwort, gibt es KEINEN Neustart (dann liegt es nicht an einer tauben Karte). (3) DHCP-Rahmen zaehlen jetzt in `tx_ok/tx_fehl` mit (gingen an `eth_frame_senden` vorbei).
- Test: `tools/dns_test/dns_id_test.c` (Rechner): normaler Server -> geloest, Neustart 0; taube Karte -> 1 Neustart, danach geloest; Rahmen kommen an, Server schweigt -> kein Neustart. Kein Kernel-Bau, nicht auf Hardware getestet.
- Wie auswerten: Steht in "Rahmen empfangen waehrend der Wartezeit" eine 0 und danach "Karte wird neu gestartet", war der Empfang tot. Steht dort eine Zahl > 0 und es gibt keinen Neustart, kommen Rahmen an und der Fehler liegt in Router/DNS/Stack. Skript-Fehlschlaege bei gueltigem DNS-Cache (TCP/TLS) sind davon noch nicht erfasst.

## Nachtrag: System friert beim Seitenladen ein (17.10.2026, v6) – Absicherung, Ursache NICHT bestaetigt
- Meldung: "Es friert ein" (kein Neustart, keine EXCEPTION-Meldung) beim Laden von Webseiten. Welche Version (v5/v6) und ob die Maus sich noch bewegt, ist offen.
- Verdacht 1 (nur v6, MT7922): Seit der Firmware-Vorbereitung laeuft die ROM/Firmware des WLAN-Chips moeglicherweise erstmals an. `pci_geraet_aufwecken()` gibt INTx im PCI-Kommandoregister frei (Bit 10 = 0, im Foto "Kommando 0000>0006"); wir haben fuer die Karte keinen Handler. Ein Interrupt des Chips ohne Handler kann das System einfrieren. Jetzt: `HOST_INT_ENA` (MT_WFDMA0 0x204) = 0 nach WFSYS-Reset, nach DMA-Init und nach dem Firmware-Download, und INTx im PCI-Kommandoregister gesperrt (Bit 10 = 1).
- Verdacht 2 (v5): Der Kartenneustart (`eth_karte_neu_starten()`) konnte aus einer Treiber-Empfangsschleife heraus laufen (ein ACK braucht ARP -> ARP-Ausfall -> Neustart), waehrend die Schleife Zeiger auf den Empfangsring hielt. Jetzt: `netdev_in_poll()`; innerhalb einer Schleife wird der Neustart nur vorgemerkt (`neustart_offen`, Meldung "Kartenneustart aufgeschoben") und am Ende von `netdev_poll_alle()` ausgefuehrt.
- Beides ist Absicherung nach Quelltext-Lesen. Nicht gebaut (nur `gcc -fsyntax-only`), nicht auf Hardware getestet. Ob eine der beiden Aenderungen das Einfrieren behebt, ist offen.

## Nachtrag: Stackueberlauf-Mechanismus bei ARP in der Empfangsschleife + IP-Konflikt-Anzeige (17.10.2026)
- **Mechanismus (am Rechner nachgestellt, `tools/arp_test`):** Ein ARP-Eintrag lief 5 Minuten nach dem ANLEGEN ab, auch wenn er benutzt wurde. Lief dann ein TCP-Download, brauchte das ACK eines empfangenen Segments (`tcp_empfangen` -> `segment_senden` -> `ip_senden` -> `eth_senden`) erst eine ARP-Aufloesung. `arp_aufloesen()` wartete MITTEN in der Treiber-Empfangsschleife und pollte dabei weiter; das naechste, schon in der Warteschlange liegende Segment loeste das naechste ACK und die naechste Wartezeit aus, ineinander verschachtelt, bis die ARP-Antwort (hinter den Segmenten in der Warteschlange) erreicht war. Je Ebene rund 3 KB Stack (gemessen mit `-fstack-usage`: segment_senden 640 + ip_senden 1584 + Rest), ein 32-KB-TCP-Fenster sind 22 Segmente = rund 66 KB bei 64 KB Kernel-Task-Stack (`TASK_KERNEL_STACK`) -> Ueberlauf in den Nachbarblock im Heap. Im Test: 22 Segmente vor der ARP-Antwort -> Verschachtelung 22, 23 ARP-Anfragen.
- **Zeitbild:** passt zu "erst nach ein paar Seitenaufrufen" (ca. 5 Minuten nach dem ersten Gebrauch des Gateway-Eintrags). Ob dies die Ursache des Einfrierens auf der Hardware ist, ist NICHT bestaetigt.
- **Korrektur (eth.c):** (1) Aus einer Empfangsschleife (`netdev_in_poll()`) wird bei fehlendem ARP-Eintrag nicht mehr gewartet: hoechstens alle 100 ms eine ARP-Anfrage, der Rahmen wird verworfen (TCP wiederholt). Verschachtelung jetzt 1, auch bei 255 Segmenten. (2) Gleitender Ablauf: ein benutzter ARP-Eintrag laeuft nicht mehr mitten im Transfer ab.
- **IP-Konflikt (passiv):** Kommt ein ARP-Paket mit UNSERER IP als Absender, aber fremder MAC, steht einmal je fremder MAC "IP-KONFLIKT ..." in "Details >>" (Browser) und im seriellen Log; der Eintrag wird nicht in die ARP-Tabelle uebernommen. Keine Verhaltensaenderung sonst.
- **Konfiguration (Befund aus dem Quelltext):** Beim Start laedt nur `ip_konfig_laden()` die gespeicherte feste Konfiguration `C:\SYSTEM\NETWORK.CFG`. Es gibt KEIN DHCP beim Booten (nur Knopf "Per DHCP konfigurieren" und Shell-Kommando `dhcp`, beides nur fuer die Sitzung), obwohl der Hilfetext "wird automatisch per DHCP eingerichtet" sagt. `ipconfig <ip> <maske> <gateway>` setzt DNS = Gateway. Es wird weder eine ARP-Ankuendigung (gratuitous ARP) noch eine Adresspruefung (ARP-Probe) gemacht.
- Nicht gebaut (`gcc -fsyntax-only`), nicht auf Hardware getestet.

## Nachtrag: DHCP beim Start (17.10.2026)
- Vorher: Beim Start lud nur `ip_konfig_laden()` die gespeicherte feste Konfiguration (`C:\SYSTEM\NETWORK.CFG`); DHCP gab es nur per Knopf im Netzwerk-Applet oder mit `dhcp` (nur fuer die Sitzung), obwohl der Hilfetext "automatisch per DHCP" sagte.
- Jetzt (`programme.c`, `programm_netzwerk_tick`, einmal beim ersten Durchlauf der Hauptschleife): DHCP als Hintergrund-Task (wie der Knopf), WENN eine Ethernet-/USB-Ethernet-Standardkarte da ist (Name nicht "wlan...") UND keine feste Konfiguration geladen wurde. Eine gespeicherte feste Adresse (vom Nutzer im Applet oder mit `ipconfig` gesetzt) bleibt unberuehrt (der Nutzer hat das letzte Wort); "Details >>" im Browser nennt das ("DHCP beim Start uebersprungen: feste Adresse aus NETWORK.CFG"). DHCP-Ergebnisse werden nie gespeichert. Ergebnis/Fehler: "Details >>" und Netzwerk-Applet.
- Neu `ipconfig dhcp` (Shell): verwirft ausdruecklich die gespeicherte feste Konfiguration (Meldung sagt es) und fragt per DHCP; ab dem naechsten Start gilt DHCP. `ipconfig` ohne Argument zeigt jetzt auch DNS und die Quelle (DHCP/fest).
- `dhcp_konfigurieren()` laeuft nur noch einmal gleichzeitig (globale Antwortzustaende): Start beim Booten, Knopf und Shell nehmen sich die Antwort nicht gegenseitig weg; ein zweiter Aufruf wartet auf den laufenden und meldet dessen Ergebnis. Hilfetexte angepasst.
- Nicht gebaut/gestestet auf Hardware. (Lease-Erneuerung und Adresspruefung: siehe Nachtrag v13.)

## Nachtrag v13: Adresspruefung, DHCP-Erweiterungen, ehrliche Eingabemeldungen, WLAN-MAC
- **Frage "was, wenn die IP schon vergeben ist?"**: Bisher gab es weder eine Pruefung noch eine Ankuendigung. Neu (`eth.c`): `arp_adresse_pruefen()` sendet 3 ARP-Probes (Absender 0.0.0.0, Abstand 250 ms, danach 500 ms Wartezeit; RFC 5227 vereinfacht) und meldet `BELEGT` (mit MAC des Antwortenden), `KEINE_ANTWORT`, `KEIN_SENDEN` oder `ABBRUCH`. "Keine Antwort" heisst nur, dass sich keiner gemeldet hat - ein schlafendes oder ARP-filterndes Geraet bleibt unentdeckt; die Meldungen sagen das so. `arp_ankuendigen()` sendet 2 Gratis-ARP. Eigene Probes (eigene MAC) zaehlen nicht als Konflikt; Probes anderer Geraete (Absender 0.0.0.0) werden nicht in die ARP-Tabelle gelernt, wir antworten aber darauf, wenn es unsere IP ist.
- **Feste Adresse** (Applet): Nach dem Speichern prueft ein Hintergrund-Task (`arp_pruef`) die Adresse; das Ergebnis steht in der Statuszeile und in "Details >>". Die Adresse wird dadurch NIE veraendert - der Nutzer entscheidet. Dasselbe beim Start fuer eine gespeicherte feste Adresse (danach Gratis-ARP, wenn keine Antwort kam). Shell: `ipconfig <ip> <maske> <gw>` prueft ebenfalls und sagt das Ergebnis.
- **Gespeichert wird nur noch eine vollstaendige Konfiguration** (IP, Netzmaske, Gateway). Vorher wurde schon nach dem ersten Feld gespeichert (Rest 0.0.0.0) und beim naechsten Start geladen, was DHCP dauerhaft verhinderte. Die Statuszeile nennt, was noch fehlt. Eine aus aelteren Versionen vorhandene unvollstaendige NETWORK.CFG (IP oder Maske leer) wird beim Laden nicht angewendet und im Details-Text genannt; DHCP laeuft dann.
- **Ungueltige Eingaben** im Applet werden nicht mehr stillschweigend verworfen: Statuszeile `"<Eingabe>" ist keine gueltige Adresse (<Feld>), nicht uebernommen.` (Design-Regel 5). Der alte Wert bleibt. Die Meldung ist sachlich, ohne Empfehlung; zum Zurueckdrehen genuegt es, in `netcfg_ungueltig()` den Aufruf zu entfernen.
- **DHCP** (`dhcp.c`): Hostname (Option 12, `win95os`), Client-ID (61), erweiterte Parameterliste (Maske, Router, DNS, Domain, Lease, T1, T2); zweiter DNS-Server (`ip_dns2_*`, nicht in NETWORK.CFG - Dateiformat unveraendert; `dns.c` fragt ihn nach dem ersten), Domain, Lease-Dauer/T1/T2 (`dhcp_lease_get()`, `ipconfig` zeigt sie). Nach dem ACK ARP-Adresspruefung; ist die Adresse belegt: `DHCPDECLINE`, 3 s Pause, bis zu 3 Durchlaeufe, dann ehrliche Meldung ohne Konfiguration. **Lease-Erneuerung**: bei T1 ein Broadcast-REQUEST mit ciaddr (`dhcp_erneuern()`, als Hintergrund-Task aus `programm_netzwerk_tick`); bei Fehler alle 60 s neu, nach NAK alle 5 min. Die Adresse bleibt in jedem Fall in Benutzung (auch nach NAK oder Ablauf) und das wird in "Details >>" als Tatsache gemeldet. Kein Unicast-RENEWING, kein eigener REBINDING-Zustand.
- **WLAN MT7922**: Der feste Platzhalter `02:00:00:00:00:C7` ist ersetzt: die MAC wird aus der ersten Ethernet-Karte abgeleitet (lokal verwaltet, letztes Byte invertiert), ohne Ethernet aus der PCI-Position. Die echte, herstellervergebene MAC steht im eFuse des Chips und ist nur ueber die laufende Firmware auslesbar - das ist NICHT umgesetzt (die Firmware-Uebertragung ist selbst noch offen). WLAN -> Details zeigt die Herkunft ("echte MAC ungelesen").
- **Tests** (Rechner, nicht Hardware): `tools/arp_test/arp_probe_test.c` (Probe ohne/mit Antwort, fremde Probe, Spiegelung, Karte sendet nicht, Gratis-ARP), `tools/dhcp_test/dhcp_test.c` (simulierter Server: Optionen, 2 DNS, Domain, Lease/T1/T2, DECLINE bei belegter Adresse, 3 belegte Angebote, Erneuerung, NAK, Ablauf). Die bisherigen Tests (DNS-ID, ARP-Verschachtelung) laufen unveraendert. Alle Kerneldateien: `gcc -fsyntax-only` ohne Fehler. **Nicht auf Hardware getestet**, auch nicht in QEMU gebaut.

## Status 403 (Nachtrag 19.10.2026)
- Ursache (vermutet, am echten Server nicht pruefbar -- die Testumgebung erreicht chatgpt.com nicht): Der Browser meldete sich als "Win95OS-Browser/1.0 (Win95OS)" (jetzt 3.0) und schickte weder Accept-Language noch eine verbreitete Kennung. Viele Server/Schutzdienste (Cloudflare u.a.) beantworten das mit 403.
- Aenderung (`kernel/http.c`): bei Status 403 wird ein GET (auch nach Weiterleitungen) einmal mit einer kompatiblen Kennung wiederholt (`Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36 Win95OS-Browser/3.0`, dazu `Upgrade-Insecure-Requests`). `Accept-Language` (aus der Systemsprache) wird immer mitgeschickt. Die Standardkennung bleibt unveraendert, damit Seiten, die mit ihr funktionieren, nicht anders ausgeliefert werden. Test in QEMU mit einem Server, der Nicht-Mozilla-Kennungen mit 403 abweist: erste Anfrage 403, zweite mit kompatibler Kennung, Seite erscheint.
- Grenze: chatgpt.com und aehnliche Seiten hinter Cloudflare-"Browserpruefung" verlangen zusaetzlich ein ausgefuehrtes JavaScript-Rätsel und pruefen den TLS-Fingerabdruck (JA3/JA4) des Clients. Beides erfuellt dieser Browser nicht; dort bleibt es bei 403/Pruefseite, auch mit der neuen Kennung. Die Seite selbst (React-App mit Streaming-API) wuerde die Engine ausserdem kaum ausfuehren.
- YouTube-Videos: nicht angefasst, siehe Abschnitt "YouTube" oben und VIDEO_STATUS.md; ohne Internetzugang in der Testumgebung nicht nachstellbar.
- Version der Browserkennung auf 3.0 angehoben (19.10.2026): Standardkennung `Win95OS-Browser/3.0 (Win95OS)`, kompatible Kennung endet auf `Win95OS-Browser/3.0`, `navigator.userAgent` der Seiten-Skripte `Mozilla/5.0 (Win95OS) Win95OS-Browser/3.0`.

## "innerHTML: zu viele Aenderungen auf dieser Seite" (Nachtrag 19.10.2026)
- Die Meldung stammt aus `kernel/js_dom.c` (`dn_html_einfuegen`): jeder `innerHTML`/`insertAdjacentHTML`-Text muss bis zum Seitenende im Speicher bleiben (der HTML-Parser kopiert Namen/Werte nicht) und wurde in einer festen Liste mit 64 Plaetzen gemerkt. Ab dem 65. Aufruf wurde der Text verworfen und diese Meldung ausgegeben. YouTube (und jede Seite mit Vorlagen/Komponenten) macht tausende solcher Aufrufe; danach fehlten Teile der Oberflaeche.
- Aenderung: die Liste waechst nach Bedarf; Grenze jetzt 24 MB gemerkter Texte je Seite (danach Meldung "innerHTML: Speichergrenze fuer eingefuegte Texte erreicht"). Test in QEMU: Seite mit 400 `innerHTML`-Zuweisungen, alle 400 Zeilen erscheinen, keine Meldung. NICHT geprueft: echte YouTube-Seite (kein Internet in der Testumgebung); ob die Seite danach weiter kommt oder an anderer Stelle scheitert, ist offen. Eine zweite aehnlich klingende Meldung ("MediaSource: zu viele Aufloesungswechsel im Puffer", `kernel/mse.c`) betrifft nur Videos mit mehr als 16 Aufloesungswechseln im Puffer.

## Moderne Seiten: gzip, Module, Beobachter, Streams (Nachtrag 19.10.2026)
Vier Bausteine fuer moderne Seiten; alle in QEMU gegen lokale Testseiten geprueft (`tools/browser_modern_test/`), NICHT gegen echte Seiten.
1. **gzip/deflate** (`kernel/inflate.c`, `kernel/http.c`): Anfragen senden `Accept-Encoding: gzip, deflate` (nicht bei Range-Anfragen). Der komprimierte Koerper wird gesammelt und nach dem Empfang entpackt (gzip, zlib-"deflate", rohes Deflate; auch mit chunked). Brotli (`br`) wird nicht angeboten. Entpacker bit-genau gegen zlib getestet (`tools/inflate_test`: Groessen 0 bis 5 MB, Stufen 0/3/6/9, abgeschnittene Ein-/Ausgabe). QEMU: 716-KB-Seite kommt mit 6 KB ueber die Leitung und erscheint korrekt. Folge: das 10,9-MB-Hauptskript von YouTube braeuchte nur noch etwa ein Viertel der Uebertragung.
2. **ES-Module** (`kernel/browser.c`, `kernel/qjs_dom.c`): `<script type="module">` (inline und `src`) mit statischen `import ... from`, `export ... from`, `import "x"` und `import("x")`. Beim Seitenaufbau werden die Module vorab geholt (Importe in Anfuehrungszeichen, die mit `./`, `../`, `/` oder `http` beginnen, rekursiv bis Tiefe 12, hoechstens 1024 Dateien (BROWSER_SKRIPT_MAX, vorher 96; zu wenige Skripte fuehrten z.B. auf Microsoft-Seiten zu fehlenden Skripten)) und unter ihrer absoluten Adresse gemerkt; Namen werden wie im Browser aufgeloest (relativ zum importierenden Modul), `import.meta.url` ist gesetzt, `nomodule`-Skripte werden uebersprungen, Module bleiben bis zur naechsten Seite abrufbar (dynamisches `import()` spaeter). Grenzen: reine Namen ("bare specifiers", Importmaps), Importe mit berechneten Adressen und Module, die nicht beim Seitenaufbau gefunden werden, schlagen mit "Modul nicht geladen" fehl.
3. **MutationObserver / IntersectionObserver / ResizeObserver** (`kernel/qjs_prelude.js`): MutationObserver umhuellt die DOM-Grundfunktionen (childList, attributes mit oldValue/attributeFilter, characterData, subtree; Zustellung als Mikroaufgabe; previousSibling/nextSibling immer null). Intersection-/ResizeObserver pruefen alle 200 ms (nur solange Beobachter existieren) Lage und Groesse gegen den sichtbaren Bereich; die erste Meldung kommt sofort nach `observe()`. Neu: `window.innerWidth/innerHeight/scrollX/scrollY/pageXOffset/pageYOffset` und `getBoundingClientRect()` kennen jetzt den echten sichtbaren Bereich und den Bildlauf (vorher fest 640x400, Bildlauf 0; `D.viewport`).
4. **Web Streams** (`kernel/qjs_prelude.js`): `ReadableStream` (Leser, `tee`, `pipeTo`, `pipeThrough`, `from`, async-Iteration), `WritableStream`, `TransformStream`, `TextDecoderStream`/`TextEncoderStream`, Queuing-Strategien; `Response.body` (16-KB-Stuecke, auch `clone`), `new Response(stream)`, `Blob.stream()`, `TextDecoder.decode(..., {stream:true})`. Die Antwort liegt weiter komplett im Speicher, bevor der Seitencode sie sieht (kein fortlaufendes Laden); BYOB-Leser und `CompressionStream` fehlen.
Noch offen fuer YouTube: ob der Player damit weiterkommt, Echtheits-/Bot-Pruefungen, Geschwindigkeit der Videodekodierung.

## Netzstrom: WebSocket, EventSource, fortlaufendes fetch (Nachtrag 19.10.2026)
Neu: `kernel/netstrom.c`. Jede langlebige Verbindung ist eine eigene Kernel-Task (hoechstens 8 gleichzeitig; TCP-Plaetze 4 -> 24).
- **WebSocket** (RFC 6455, eigene Rahmenverarbeitung, SHA-1 ueber mbedTLS-PSA): `ws://`, `wss://` (TLS wie bei https), Unterprotokolle, Text und Binaer
  (`binaryType` blob/arraybuffer), Ping/Pong, Close-Handshake mit Code, Nachrichten bis 16 MB, Origin-Kopf und Cookies werden mitgeschickt.
  Das Schliess-*Reason* der Gegenseite wird nicht an `CloseEvent.reason` weitergegeben (immer leer). Keine Erweiterungen (permessage-deflate wird nicht angeboten).
- **EventSource** (Server-Sent-Events): Zeilenaufteilung nach Spezifikation (LF/CR/CRLF, UTF-8 ueber Stueckgrenzen), `event`/`data`/`id`/`retry`,
  automatisches Neuverbinden mit `Last-Event-ID`. Seitenuebergreifend nur mit passendem `Access-Control-Allow-Origin`, ohne Cookies.
- **fetch() fortlaufend**: Netzadressen (ausser dem Symbol-/Bild-Zwischenspeicher) kommen als Datenstrom; `response.body.getReader()` liefert Stuecke,
  waehrend sie eintreffen; Antworten sind nicht mehr auf 2 MB begrenzt (getestet: 12 MB). Weiterleitungen (301/302/303/307/308) werden verfolgt (bis 5).
  Haelt der Skript-Leser nicht Schritt, wird bei ca. 6 MB je Verbindung nicht weitergelesen (TCP-Fenster fuellt sich). Ist kein Platz frei, faellt fetch auf
  den alten gepufferten Weg zurueck (2-MB-Grenze). Gleiche Regeln wie vorher fuer verbotene Kopfzeilen, seitenuebergreifende Anfragen ohne Vorabanfrage.
- Getestet (QEMU, Testserver `tools/browser_modern_test/strom_server.py`, Seite `net.html`): WebSocket Text/100-KB-Binaer/Close-Code, SSE inkl. Neuverbinden mit Last-Event-ID,
  Weiterleitung, Chunked-Strom (Stuecke kommen im Abstand von 0,6 s an), 12-MB-Download mit Pruefsumme. Regressionslauf `browse_multi2` OK.
- **NICHT getestet:** `wss://`/https-Strom (TLS im nichtblockierenden Modus; im Sandbox-Netz nicht pruefbar), echte Hardware, YouTube.
- Fehler beim Test gefunden und behoben: zu wenige TCP-Plaetze (Verbindungsaufbau scheiterte), Lesegroesse 65536 als 16-Bit-Wert = 0 (WebSocket-Rahmen > 36 KB blieb haengen).

## CSS Stufe 2: Transformationen, Filter, Uebergaenge, Animationen, sticky, Spalten (Nachtrag 19.10.2026)
Alles selbst geschrieben (keine Bibliothek). Getestet in QEMU mit den Seiten `tools/browser_modern_test/css2.html`, `spalten.html`, `anim.html`, `anim2.html`, `anim3.html`, `css2e.html`
(Testserver `strom_server.py`). **Nicht auf echter Hardware getestet.**
- **Transformationen** (`csstf.c`, Festkomma 16.16): transform mit matrix, translate(X/Y), scale(X/Y), rotate, skew(X/Y), matrix3d/translate3d/scale3d/rotateZ (2D-Anteil), die
  Einzel-Eigenschaften translate/rotate/scale, transform-origin (Stichwoerter, Laengen, Prozent). 3D: seit 2026-10-31 echt (siehe Abschnitt "3D-Transformationen" unten); die 2D-Beschreibung hier gilt fuer Transformationen ohne 3D-Anteil unveraendert. Reine Verschiebungen werden ohne Zwischenpuffer gezeichnet; alles andere zeichnet den Teilbaum zweimal in einen Puffer (auf Weiss und auf Schwarz, daraus folgt die Deckkraft je
  Pixel) und bildet ihn bilinear ab. Klicks (Trefferpruefung) und `getBoundingClientRect` rechnen Transformationen ein (umschliessendes Rechteck).
- **Filter** (`cssfilter.c`): blur, brightness, contrast, grayscale, sepia, saturate, hue-rotate, invert, opacity, drop-shadow; mehrere hintereinander. `backdrop-filter` mit denselben Funktionen
  (Unschaerfe/Helligkeit hinter der Box, innerhalb abgerundeter Ecken). Kein `url()`-Filter, kein `mix-blend-mode`, kein `clip-path`.
- **position:sticky**: haftet beim Zeichnen am Fenster (top/bottom/left/right), begrenzt durch das Elternelement; hat ein Vorfahre `overflow` (hier ohne eigenen Bildlauf), haftet nichts (wie in Browsern
  bei overflow:hidden). Nur das Fenster ist Bildlaufbereich.
- **Mehrspaltensatz** (`layout_spalten.c`): column-count, column-width, columns, column-gap (normal = 1em), column-rule, column-fill (ausgeglichen; mit fester Hoehe der Reihe nach), break-inside:avoid.
  Bruchstellen zwischen Zeilen und zwischen unteilbaren Boxen. **Nicht:** column-span:all, break-before/after, Hintergruende/Rahmen von Bloecken, die ueber einen Spaltenwechsel reichen (sie werden in der
  ersten Spalte bis zum Spaltenende gezeichnet).
- **Uebergaenge und Animationen** (`cssanim.c`): transition-property/duration/timing-function/delay (und Kurzschreibung), animation-* (Kurzschreibung und Einzelwerte), @keyframes (from/to/Prozent),
  Zeitfunktionen linear/ease/ease-in/ease-out/ease-in-out/cubic-bezier/steps/step-start/step-end, Wiederholungen (auch infinite), Richtungen, fill-mode, play-state paused/running. Animierbar: opacity, Farben
  (color, background-color, Rahmenfarben), transform/translate/rotate/scale, filter, box-shadow, width/height/min-/max-, top/right/bottom/left, margin, padding, border-radius, border-width, font-size,
  letter-spacing. Listen aus Zahlen werden Zahl fuer Zahl gemischt, wenn beide Seiten gleich aufgebaut sind (z. B. dieselben transform-Funktionen); sonst springt der Wert in der Mitte um
  (keine Matrix-Zerlegung). Aenderungen, die nur das Zeichnen betreffen, brauchen kein neues Layout; Masse/Abstaende/Schriftgroesse legen die Seite hoechstens alle 50 ms neu.
  Ereignisse: transitionrun/start/end/cancel, animationstart/iteration/end/cancel (mit propertyName/animationName/elapsedTime).
  `element.animate()` (Web Animations): Keyframe-Listen und -Objekte, duration/delay/iterations/direction/fill/easing, `Animation` mit play/pause/cancel/finish, `finished`, `onfinish`, `playState`,
  `currentTime`, `getAnimations()`. Nicht: playbackRate/reverse(), commitStyles(), composite, Schluesselbild-eigene Zeitfunktionen.
  **Nicht umgesetzt:** `:hover`/`:focus`/`:active` (greifen weiter nie; Uebergaenge laufen daher nur bei Klassen-/Stil-Aenderungen durch Skripte oder per Animation), Uebergang beim Wechsel von display:none,
  Umkehr-Verkuerzung bei laufenden Uebergaengen.
- **Bei der Arbeit gefundener alter Fehler (behoben):** Direkt aufeinanderfolgende Inline-Bloecke/Bilder ohne Leerraum dazwischen (`<div class=k></div><div class=k></div>`), die umbrechen, verloren
  beim Zeilenumbruch das erste Element der neuen Zeile (es stand bei 0,0). `CSS.supports` meldete immer "nein"; jetzt "ja" fuer die oben genannten Eigenschaften.

## Shadow DOM, Custom Elements, Web Worker (Nachtrag 22.10.2026)
Alles selbst geschrieben. Getestet in QEMU mit `tools/browser_modern_test/shadow0.html`, `shadow1.html`, `worker1.html` (+ `w1.js`, `w2.mjs`, `helfer.js`; Server `strom_server.py`). **Nicht auf echter Hardware getestet.**
- **Shadow DOM (nativ):** `attachShadow({mode})` (open/closed; auch `<template shadowrootmode>` beim Laden und per innerHTML), `shadowRoot`, `ShadowRoot` (host, mode, innerHTML, querySelector(All), getElementById,
  adoptedStyleSheets mit `new CSSStyleSheet().replaceSync()`), `<slot>` (benannt und Standard, Ersatzinhalt, verschachtelte Slots), `slot.assignedNodes/assignedElements({flatten})`, `node.assignedSlot`, `slotchange`,
  `getRootNode({composed})`, `isConnected` ueber Schattengrenzen. Intern bleibt der Baum der Licht-Baum; Layout, Zeichnen, Trefferpruefung und Stilvererbung arbeiten auf dem "flachen" Baum
  (layout.c: Komposition). Stile: `<style>` und adoptedStyleSheets im Schatten-DOM gelten NUR dort (eigenes Stylesheet je Schattenwurzel, auch @keyframes), Regeln des Dokuments erreichen den Schatten-DOM nicht;
  `:host`, `:host(...)`, `:host-context(...)`, `::slotted(...)` werden unterstuetzt (Regeln des Dokuments haben Vorrang, wie in Browsern). **Nicht:** `::part()`/`part=`, `delegatesFocus`-Verhalten beim Fokus,
  `slotAssignment: "manual"`, Fokus-/Auswahlverhalten ueber Schattengrenzen, Stylesheets per `<link>` im Schatten-DOM.
  Ereignisse laufen ueber den flachen Pfad (Slots, Schattengrenzen bei `composed`), `event.target` wird an Schattengrenzen umadressiert (Retargeting), `composedPath()` liefert den Pfad. Systemereignisse (Klick usw.) sind composed.
- **Custom Elements (nativ):** `customElements.define/get/getName/whenDefined/upgrade`, `class X extends HTMLElement` mit `super()` (auch beim Aufwerten schon vorhandener Elemente), `connectedCallback`, `disconnectedCallback`,
  `attributeChangedCallback` mit `observedAttributes`, `document.createElement`, `new X()`, `cloneNode`, Aufwerten beim Einfuegen und beim `define`. `attachInternals()` liefert nur ein Platzhalterobjekt (keine Formularanbindung).
  **Nicht:** angepasste eingebaute Elemente (`extends: 'button'`, `is=`), `adoptedCallback`, Formular-assoziierte Elemente.
- **Selektoren in JavaScript:** `querySelector(All)`, `matches`, `closest` kennen jetzt den vollen Selektor-Umfang des Stilsystems (`:not()`, `:is()`, `:where()`, `:has()`, `:nth-*` ...). Vorher scheiterten diese stillschweigend.
- **Web Worker:** `new Worker(url, {type, name})` mit eigener QuickJS-Laufzeit je Worker (hoechstens 8, je 64 MB), `postMessage` in beide Richtungen (Kopie mit Strukturklon inkl. ArrayBuffer/TypedArray/Map/Set/Date),
  `onmessage`/`onerror`, `terminate()`, `self.close()`, Zeitgeber, Promises, `importScripts()`, Module (`type:'module'` mit statischen und `import('...')`-Imports), `fetch` im Worker, `blob:`- und `data:`-Skripte, `location`, `navigator`,
  `TextEncoder/Decoder`, `URL`, `Blob`, `Headers/Request/Response`, Streams, `structuredClone`, `crypto.getRandomValues`, `atob/btoa`. Fehler im Worker kommen als `error`-Ereignis beim Worker-Objekt an.
  **Grenzen (ehrlich):** Die Worker laufen kooperativ im Takt der Seite, nicht parallel: ein langer Rechenlauf im Worker haelt die Seite auf (nach 4 s wird der Worker beendet). Skripte und Module muessen von derselben
  Herkunft stammen (oder `blob:`/`data:`); `importScripts` und Module finden nur Adressen, die als Zeichenkette im Quelltext stehen (werden vorab geladen), keine berechneten. `fetch` im Worker laeuft ueber die Seite
  (gepuffert, kein Datenstrom). Im Worker fehlen XMLHttpRequest, WebSocket, EventSource, IndexedDB, Speicher; `SharedWorker` gibt es nicht; Transferlisten werden ignoriert (es wird immer kopiert).

## WebAssembly, Cache API, Service Worker (Nachtrag 22.10.2026)

Alles eigener Code, keine Bibliothek. **Auf echter Hardware nicht getestet** (nur QEMU/Host); die Geschwindigkeit des Interpreters dort ist unbekannt.

### WebAssembly (`kernel/wasm.c`, `wasm_run.c`, `wasm_simd.h`, Anbindung `qjs_wasm.c`, JS in `qjs_prelude.js`)
- **Umfang:** Kern 2.0 (Vorzeichen-Erweiterung, saettigende Float->Int-Umwandlung, Mehrfachwerte, Bulk-Memory, Referenztypen, Tabellen, veraenderliche Globals), **SIMD (alle 236 v128-Befehle ohne "Relaxed SIMD")**, dazu Tail Calls (`return_call`, `return_call_indirect`) und "extended const" (i32/i64 add/sub/mul in konstanten Ausdruecken; `global.get` auch auf vorangehende unveraenderliche Globals wie in Wasm 3.0).
- **JS-API:** `WebAssembly.Module/Instance/Memory/Table/Global`, `validate`, `compile`, `instantiate`, `compileStreaming`, `instantiateStreaming`, `CompileError/LinkError/RuntimeError`, i64 <-> BigInt, `Memory.buffer` (wird beim Wachsen losgeloest), Importe/Exporte, `Module.imports/exports/customSections`. Auch in Web Workern.
- **Nicht enthalten:** Threads/Atomics/geteilter Speicher, Memory64, mehrere Speicher, Exceptions (`try/catch/throw`), GC-Typen, Function-References, Relaxed SIMD, Component Model. Module mit diesen Befehlen werden mit `CompileError` abgelehnt. WebAssembly im Service Worker: nicht vorhanden.
- **Pruefung:** Zahlenbefehle (58318 Faelle) und alle SIMD-Befehle (75336 Faelle) bitgenau gegen Node/V8 verglichen (NaN-Nutzlast ausgenommen); 20 mit clang uebersetzte C-Programme (inkl. SIMD-Intrinsics) gleich zu Node; **offizielle WebAssembly-Testsuite (Stand Juli 2023, Wasm 2.0 + SIMD): 52294 Pruefungen bestanden, 0 echte Abweichungen** (`names.wast` wegen eines Werkzeugproblems nicht auswertbar; 6 Pruefungen der Extended-Const-Vorschlagstests bewusst anders, siehe oben). Zufallstest: 4 x 30000 mutierte Module unter ASan/UBSan ohne Fund. Im Browser (QEMU): 82 Pruefungen, Worker, Streaming. Werkzeuge: `tools/wasm_test/`.
- **Grenzen:** reiner Interpreter (deutlich langsamer als JIT-Browser). Lange Laeufe unterliegen der Zeitgrenze der Seite (Ereignis 2,5 s bzw. 10 s): danach wird der Aufruf mit `InternalError: interrupted` beendet und die Seite meldet einen Skriptfehler. Speicher/Tabellen/Instanzen leben bis zum Seitenwechsel (kein Einzelfreigeben). Wertestapel 4 MiB, Aufruftiefe 12000 (sonst `RangeError`). Linearer Speicher darf hoechstens so gross werden, wie das Speicherlimit der Seite zulaesst.

### Cache API (`window.caches`, auch in Workern und im Service Worker; `kernel/swcache.c`, `qjs_cache.c`)
`caches.open/has/delete/keys/match`, `Cache.match/matchAll/add/addAll/put/delete/keys` mit `ignoreSearch/ignoreMethod/ignoreVary`, `Vary`-Pruefung. Der Speicher liegt im Kernel-Heap und **ueberdauert Seitenwechsel bis zum Abschalten** (nicht auf Platte). Grenzen: 24 Caches, 64 MB insgesamt, 16 MB je Antwort. Nur in "sicheren Kontexten" (https, localhost, file:, und -- **Abweichung von Browsern** -- Adressen im privaten Netz 10.x/172.16-31.x/192.168.x/127.x).

### Service Worker (`qjs_sw.inc`, `qjs_sw_prelude.tpl.js`, Seite: `navigator.serviceWorker`)
- **Funktioniert (in QEMU geprueft):** `register` (Scope, MIME-Pruefung, `importScripts`), Lebenszyklus installing -> installed (waiting) -> activating -> activated -> redundant mit `statechange`, `skipWaiting`, `clients.claim`, `controllerchange`, `ready`, `getRegistration(s)`, `update`, `unregister`, `postMessage` in beide Richtungen, Aktualisierung (neue Version wartet, bis `skipWaiting` oder die Seite verlassen wird), `FetchEvent` mit `respondWith`/`waitUntil`, `fetch()` im Service Worker, Cache API im Service Worker. Eine Registrierung ueberlebt Seitenwechsel (bis zum Abschalten).
- **Abgefangen werden:** `fetch()` der Seite sowie **Seitenaufrufe (GET), Skripte, Stylesheets und Bilder** beim Laden (Weiterleitungen des Service Workers werden verfolgt). Nicht behandelte Anfragen gehen normal ins Netz; bei Fehler im Service Worker oder `Response.error()` entsteht ein Netzwerkfehler; ohne Antwort binnen 30 s geht die Anfrage normal ins Netz.
- **Nicht abgefangen:** `XMLHttpRequest`, WebSocket/EventSource, POST-Seitenaufrufe, Video/Audio, Schriftarten, Hintergrundbilder aus CSS, `<iframe>`-Inhalte, `import()`/Module-Skripte.
- **Grenzen (ehrlich):** nur ein Fenster (die Seite ist der einzige Client; `clients.openWindow`/`client.navigate` nicht unterstuetzt); keine Ports/Transferlisten in Nachrichten; kein Push, Background Sync, Navigation Preload, Benachrichtigungen; nur klassische Skripte (`type: "module"` wird abgelehnt); hoechstens 6 Registrierungen/8 Versionen; Leerlauf-Beenden nach 2 min (globale Variablen gehen dann verloren, wie in Browsern; **dieser Neustart-Pfad ist nicht gesondert getestet**); `Vary`/Cookies aus Service-Worker-Antworten werden fuer Lader-Anfragen nicht ausgewertet. Kein Neustart-fester Speicher (Registrierungen und Caches weg nach Abschalten). Auf echter Hardware nicht getestet.
- Intern: eigene Speicher-Arenen je Service-Worker-Laufzeit (`qjs_glue.c`), damit der Seitenwechsel sie nicht mit freigibt.

## Werbeblocker und werbefreier Player (Stand 22.10.2026)

**Werbeblocker** (`kernel/werbeblocker.c/.h`, Menue Ansicht -> "Werbeblocker ausschalten/einschalten", Vorgabe: an)
- Anfragefilter: Skripte, Stylesheets, Bilder (`browser_get_sw`, nicht die Seite selbst) und fetch()/XHR (`nz_ausfuehren`) an bekannte Werbe-Hosts
  (eingebaute Liste, Host und alle Unterhosts) oder mit typischen Werbe-Pfaden (`/pagead/`, `/api/stats/ads`, `/ptracking` ...) werden nicht gesendet.
  Die Adresse der Seite wird nie blockiert. Eigene Eintraege: `C:\WIN95OS\WERBEBLOCKER.TXT` (Zeile = `host.de` oder `/pfadteil`, `#` = Kommentar).
- Ausblenden: CSS-Regeln fuer leere Werbe-Rahmen (`.adsbygoogle`, `[id^="google_ads"]`, YouTube-Werbe-Elemente u.a.), als letztes Stylesheet mit `!important`.
- Player-Antwort (YouTube u.ae.): in Antworten von youtube.com/youtube-nocookie.com (eingebettetes `ytInitialPlayerResponse` der Seite und fetch-Antworten) werden die
  Schluessel `adPlacements`, `playerAds`, `adSlots`, `adBreakHeartbeatParams`, `adBreakParams` laengengleich umbenannt (`"axPlacements"`), damit der Player sie nicht kennt.
  KEINE Garantie: YouTube aendert das Format, und Werbung, die serverseitig in den Videostrom eingebaut ist, erkennt kein Filter.
- Statuszeile: "Fertig - Werbeblocker: N blockiert" (N seit Beginn des Seitenaufrufs, schliesst Bilder/Skripte ein, die danach nachgeladen werden).

**Werbefreier Player** (`kernel/videoquelle.c/.h`, Menue Ansicht -> "Video werbefrei oeffnen...", oder Adresse `player:<Adresse>`)
- Aus der Adresse einer Videoseite wird die direkte Adresse einer Datei geholt; die Seite des Anbieters wird nicht geladen. Der Browser zeigt eine eigene Seite
  (Titel, Kanal, Dauer, Format, `<video>`), der vorhandene Player spielt die Datei per HTTP-Range (H.264/VP9/AV1, AAC/Opus). Ein Klick ins Bild startet.
- YouTube (watch, shorts, embed, live, youtu.be): POST an `youtubei/v1/player` mit der Kennung eines App-Clients (Vorgabe `ANDROID_VR`). Gewaehlt wird die beste Datei mit
  Bild und Ton in EINER Datei (progressiv, meist 360p). Nicht moeglich: getrennte Spuren (DASH), HLS, verschluesselte Adressen (`signatureCipher`) - der Grund steht auf der Seite.
  Die Schnittstelle gehoert YouTube; Client-Name, -Version, -Nr., User-Agent und Zusatzfelder stehen in `C:\WIN95OS\SYSTEM\VIDEOQUELLE.CFG` (`client_name=`, `client_version=`,
  `client_id=`, `user_agent=`, `client_extra=`), damit eine Aenderung kein neues System braucht. Beim Abruf der Datei von googlevideo.com wird derselbe User-Agent gesendet.
- Andere Seiten: `og:video`(:url/:secure_url), `twitter:player:stream`, `<video src>`, `<source src>`, JSON-LD `contentUrl` (mp4/webm/m4v/mov/mkv). Eine Adresse, die selbst auf eine
  Videodatei zeigt, wird unveraendert genommen.
- Technisches: `http_ua_setzen()` (Kennung fuer die naechste Anfrage), `HTTP_MAX_PFAD` 1600 -> 3072 und `VS_URL_MAX` 1024 -> 4096 (Adressen der Videoserver sind lang);
  die Seite zeigt `<video src="player:strom">`, die Adresse selbst liegt in `vq_strom_url()`.

**Getestet**
- Am Rechner (`bash tools/videoquelle_test/test.sh`, ASan/UBSan): Adress- und ID-Erkennung, JSON-Auswertung (nachgebaute Player-Antworten: Auswahl nach Hoehe, Unicode/Surrogate, Fehlerfaelle
  LOGIN_REQUIRED/DASH/HLS/Cipher, abgeschnittenes JSON), Seitensuche (og:video, source, JSON-LD, relative Adressen, HLS wird abgelehnt), Seitenerzeugung (HTML-Maskierung, kleiner Puffer),
  Blockliste, Umbenennung der Werbefelder (laengengleich, nur echte Schluessel, nur auf YouTube-Adressen).
- In QEMU/OVMF mit lokalem Server (echte Oberflaeche, Maus/Tastatur ueber den Monitor): `player:http://…/seite.html` mit `og:video` -> Seite erscheint, Klick spielt das Video (Range-Abruf `bytes=0-1048575`
  im Serverprotokoll); Menue Ansicht zeigt beide neuen Punkte; Werbeblocker an: Anfrage an `/pagead/banner.png` wird nicht gesendet, `.adsbygoogle` ausgeblendet, normales Bild geladen,
  Statuszeile "Werbeblocker: 1 blockiert"; ausgeschaltet (Menue, Seite laedt neu): Banner und Anzeige erscheinen.
- NICHT getestet: die echte YouTube-Abfrage (HTTPS-POST, Antwortformat, ob der App-Client ohne weitere Pruefungen Adressen liefert, ob googlevideo.com den Abruf akzeptiert) - aus der Testumgebung
  ist YouTube nicht erreichbar; die Client-Kennung stammt aus dem Wissen ueber die App-Clients und kann veraltet sein. Ebenso nicht getestet: Wiedergabe von WebM/VP9/AV1 aus dieser Quelle,
  Eingabedialog "Video werbefrei oeffnen..." (nur der Weg ueber die aktuelle Seite und die Adressleiste), echte Hardware, andere Anbieter als YouTube.

## Seitenladen beschleunigt (23.10.2026): Verbindungs-Wiederverwendung und -O2

**Befund:** (1) `http.c` baute fuer jede Datei eine neue TCP-Verbindung und bei HTTPS einen neuen TLS-Handshake auf ("Connection: close", eine Anfrage zugleich). Eine Seite mit vielen Dateien wartete dadurch vor allem auf Handshakes. (2) Der gesamte Kernel wurde ohne Optimierung (-O0) uebersetzt, auch TLS-Kryptografie, Browser-Engine, Bilddekoder und inflate.

**Aenderung 1 - Keep-Alive (`kernel/http.c`):** bis zu 6 Verbindungen werden gemerkt (Schema, Name, Port, Netzwerkkarte). Eine Folgeanfrage an denselben Server nutzt sie weiter.
- Nur GET, nur wenn die Antwort sicher zu Ende gelesen ist (Content-Length oder chunked inkl. Nachspann bis zur Leerzeile; 204/304/1xx ohne Koerper), Antwort HTTP/1.1 ohne "Connection: close", keine Ueberschuss-Bytes. Alles andere schliesst wie bisher.
- 4 s Leerlauf (Apache schliesst nach 5 s), danach wird geschlossen. Vor der Wiederverwendung wird nicht blockierend geprueft, ob der Server inzwischen geschlossen hat oder Reste liefert.
- Scheitert eine wiederverwendete Verbindung beim Senden oder liefert keinen Antwortkopf, folgt genau ein Neuversuch mit frischer Verbindung.
- POST/PUT/DELETE senden weiter "Connection: close".
- Hinweis: `tls_lesen()` blockiert im normalen Modus bis zu 10 s auf Daten; die Pruefung schaltet deshalb kurz auf nicht blockierend.
- Neue Shell-Messung (Entwicklung): `httpbench <url> <anzahl> [neu]`.

**Aenderung 2 - Optimierung (`Makefile`):** `-O2` fuer mbedTLS, Browser-Engine (HTML/CSS/Layout/Zeichnen/Schrift), `browserbild` (PNG/JPEG/GIF-Dekoder), `svg`, `canvas`, `inflate`, `http`, `tls`. Treiber und uebriger Kernel bleiben -O0. `make FAST=0` schaltet es ab.

**Gemessen in QEMU/OVMF (TCG, kein KVM):**
- 40 GET an lokalen HTTP-Server: 8 Ticks ohne, 3 Ticks mit Wiederverwendung (39 von 40 wiederverwendet).
- 10 GET ueber HTTPS (lokaler Server, ECDSA P-256): vorher 235 Ticks (Handshake je Anfrage), jetzt 91 Ticks mit -O2 allein, 18 Ticks mit -O2 plus Wiederverwendung (1 Handshake).
- netbench: SHA-256 7,5 -> 16,1 MB/s, ChaCha20-Poly1305 2,3 -> 11,9 MB/s, ECDH P-256 53,6 -> 15,1 ms. AES-GCM unveraendert 0,9 MB/s (QEMU emuliert AES-NI).
- Seite mit ~7000 Elementen/1500 CSS-Regeln (526 KB): laedt und rendert im -O2-Build; JPEG/PNG/GIF werden korrekt dargestellt.
- Host-Test der Engine (nativ): Layout dieser Seite 0,16 s (-O0) gegen 0,11 s (-O2) -- die Engine ist nicht der Hauptengpass, die Wartezeit liegt im Netzwerk (Handshakes, nacheinander geladene Dateien) und in JavaScript.

**NICHT getestet / offen:** echte Hardware; echte Internetseiten (nur lokale Server, Testwurzel war nur fuer den Test eingebaut und ist entfernt); Server, die Keep-Alive anders handhaben (Neuversuch faengt geschlossene Verbindungen ab); parallele Downloads (Dateien werden weiter nacheinander geladen); TLS-Sitzungswiederaufnahme fuer neue Verbindungen zum selben Server; JavaScript-Zeiten. Treiber bleiben -O0.
- `tools/browsertest/lauf.sh` baut wieder (fehlende Dateien ergaenzt).

## Nachtrag 23.10.2026: bis zu 8 gemerkte Verbindungen

`HTTP_POOL_N` 6 -> 8; dafuer `TLS_MAX_VERBINDUNGEN` 10 -> 16 und `TCP_MAX_VERBINDUNGEN` 24 -> 32 (acht Leerlauf-Verbindungen des Pools duerfen andere Nutzer -- Netzwerkstrom, TLS-Server -- nicht verdraengen). Das sind gemerkte (Keep-Alive-)Verbindungen; gleichzeitig laufende Uebertragungen gibt es weiterhin nicht: `http.c` hat EINEN Antwort- und Kopfpuffer und serialisiert alle Anfragen (`g_http_belegt`). Parallele Downloads brauchen (1) einen Kontext je Anfrage statt der globalen Puffer (`g_antwort_puffer`, `g_kopf_roh`, `g_http_fehler`, `g_zusatz`, `g_ua_eigen`), (2) Hilfs-Tasks oder eine Zustandsmaschine fuer bis zu 8 gleichzeitige Verbindungen (TLS-Kontexte sind je Verbindung vorhanden, der Handshake blockiert aber), (3) einen Vorlader im Browser, der die Adressen aus dem Dokument sammelt und in einem Schwung holt.

## Nachtrag 23.10.2026: paralleles Laden (bis zu 8 gleichzeitige Verbindungen)
- `kernel/http.c`: alles, was eine Anfrage an Zwischenspeicher und Ergebnis braucht, liegt in `struct http_ctx` (Antwortpuffer, Kopf, Adresse, Fehler, Zusatzkopfzeilen ...). Gewoehnliche Aufrufer teilen den Standardkontext `g_ctx0` und laufen wie bisher nacheinander. Eine Hilfs-Task meldet mit `http_ctx_anmelden(&abbruch)` einen eigenen Kontext an (Zuordnung ueber `task_current_id()`); ihre Anfragen laufen unabhaengig. Verbindungen kommen aus dem gemeinsamen Pool (`pool_schliessen_eintrag` gibt den Eintrag vor dem Schliessen frei).
- `kernel/vorlader.c/.h`: Warteschlange (96 Adressen) + bis zu 16 Hilfs-Tasks (ab 256 MB Heap, 8 ab 128 MB, 4 darunter; der Heap ist hoechstens 256 MB gross), je Server hoechstens 8 zugleich, der erste Zugriff auf einen Server allein (Namensaufloesung, Verbindungsaufbau). Zwischenspeicher fuer fertige Antworten (24 MB bei 256 MB Heap, 12 MB bei 128 MB, sonst 4 MB, je Datei 1 MB bzw. 0,5 MB).
- `kernel/browser.c`: `browser_vorlader_html()` liest Stylesheet-, Skript- und Bildadressen aus dem Quelltext (vor dem Abruf von CSS/Skripten), `browser_bilder_vorladen()` die Bilder und Hintergruende nach dem Sammeln. `browser_get_sw()` fragt den Zwischenspeicher zuerst (nicht bei aktivem Service Worker, nicht fuer Werbe-Adressen). Seitenwechsel: `vorlader_abbrechen()` am Anfang des Seitentasks.
- `NETDEV_KOOP_MAX` 8 -> 20 (Hilfs-Tasks melden sich als kooperative Tasks an).
- Shell: `httppar <url> <anzahl>` misst den Vorlader (Treffer, geladen, gleichzeitig hoechstens, Dauer).

## Nachtrag 23.10.2026: Heap bis 512 MB
- `kernel/kernel.c`: ab 2,5 GB freiem Speicher unter 4 GB wird der Kernel-Heap 512 MB gross (vorher hoechstens 256 MB). Er muss unter 4 GB und am Stueck liegen (DMA-Puffer der Treiber, 32-Bit-Adressen); darueber hinaus wachsen kann er nicht ohne Umbau. Faellt die Reservierung aus, folgen 256, 128, 64, 32, 16 MB.
- Vorlader: bei 512 MB Heap Zwischenspeicher 48 MB, Dateien bis 2 MB. Getestet in QEMU mit 4 GB RAM (Boot "Kernel Heap (512 MB)", httppar 24 von 24 ok).

## Nachtrag 23.10.2026: HTTPS-Handshake-Fehler auf echter Hardware (google.com, youtube.com)
- Meldung "Der Server und dieser Computer haben sich nicht auf eine verschluesselte Verbindung einigen koennen" (TLS_FEHLER_HANDSHAKE) auf dem echten Rechner; in QEMU (4 GB, 512-MB-Heap, lokaler TLS-Server) geht HTTPS im selben Stand (4 von 4). Ursache noch NICHT gefunden.
- Neu: `tls.c` schreibt bei jedem fehlgeschlagenen Handshake Code, Klartext, Zustand und ggf. die Alarm-Nummer des Servers per `netz_diag()` -- sichtbar im Browser unter "Details >>" (vorher nur ueber die serielle Schnittstelle).
- Neu: `http.c` wiederholt einen gescheiterten Handshake (nicht bei Zertifikatsfehlern) einmal mit frischer Verbindung ("TLS: zweiter Versuch fuer <Host>" in den Details). QEMU: Fehlerpfad mit Wiederholung geprueft (Server ohne TLS), danach normale Anfragen ok.
- Verdaechtig, aber unbelegt: seit dem 23.10. groessere statische Tabellen (TCP 80 Verbindungen je 60 KB, BSS jetzt ca. 12,9 MB), 512-MB-Heap, WLAN-Aenderungen (falls ueber WLAN).

## Nachtrag 23.10.2026 (2): Ursache gefunden -- zwei TLS-Aufbauten bekamen denselben Verbindungsplatz
- Hinweis des Nutzers: auf echter Hardware ging die erste Seite (microsoft.com), ab der zweiten (google.com u.a.) kam der Handshake-Fehler. In QEMU nachgestellt: `httppar https://...` (16 gleichzeitige Aufbauten) -> 8 von 16 scheitern mit "Internal error" (-0x6C00).
- Ursache: `tls_verbinden()` suchte einen freien Platz in `tabelle[]`, setzte `in_benutzung` aber erst NACH TCP-Aufbau und Handshake. Beide warten kooperativ (andere Tasks laufen), mit den Hilfs-Tasks des Vorladers nahmen sich zwei Aufbauten denselben Platz und ueberschrieben gegenseitig ihren mbedTLS-Kontext. Betraf auch `tls_verbinden_pin`, `tls_klartext_verbinden`, `tls_annehmen`.
- Fix: `slot_vormerken()` reserviert den Platz sofort (`reserviert`), die eigentliche Arbeit steht in `*_roh()`. Ausserdem: hoechstens 4 Aufbauten zugleich (`TLS_HS_GLEICHZEIT`), und die Warteschleife des Handshakes bricht bei Seitenwechsel auch fuer Vorlader-Tasks ab (`http_abbruch_aktuell`, vorher nur fuer die Hintergrund-Task des Browsers).
- Ergebnis QEMU: 15 von 16 bzw. 29 von 30 (vorher 8 von 16). Offen: ein bis zwei Aufbauten je Serie scheitern weiter (Test-Server: Python mit einem Thread fuer das Annehmen); der Browser holt eine nicht vorgeladene Adresse dann ganz normal nach. 40 sequentielle frische HTTPS-Verbindungen: 40 von 40.

## Nachtrag 23.10.2026: Einfrieren auf grossen Seiten (YouTube) -- Neu-Layout gedrosselt

Meldung von echter Hardware: bei youtube.com laedt die Seite eine Weile (kurze Haenger), dann friert das ganze System ein.
- **In QEMU nachgestellt** (Testseite = 527 KB Seite mit 220000 px Hoehe, dazu CSS-Animation der Breite und ein `setInterval` alle 100 ms, das das DOM aendert): ein Layout dauert 1,5 s (davon ~0,5 s CSS-Parsen); `browser_neu_layout()` lief bei jeder Skript-/Animationsaenderung sofort erneut, die Hauptschleife kam nicht mehr zu Maus, Tastatur und Zeichnen. Messung: nach 2 Minuten stand der Skriptzaehler bei 45 (Soll ~1200).
- **Aenderung** (`kernel/browser.c`): Skript- und Animations-Aufrufer (`browser_js_nachlauf`, `browser_anim_tick`) loesen ein Neu-Layout nur noch aus, wenn seit dem letzten Layout mindestens das Dreifache von dessen Dauer vergangen ist; sonst wird die Aenderung gemerkt und von der Hauptschleife nachgeholt (hoechstens ein Viertel der Rechenzeit fuer Layout). Nutzeraktionen (aufklappen, Fenstergroesse, Seitenaufbau) layouten weiterhin sofort. Das Stylesheet wird bei einem Neu-Layout nur neu geparst, wenn sich der CSS-Text geaendert hat (FNV-Pruefsumme).
- **Ergebnis in QEMU** (gleiche Seite, 2 Minuten): Zaehler 886 statt 45, Animation laeuft, Maus bewegt sich.
- **Nicht geloest:** der erste Seitenaufbau (Parsen, Skripte, erstes Layout) laeuft weiter im Vordergrund und blockiert die Oberflaeche fuer seine Dauer (hier ~1,5 s). Das ins Hintergrund-Task zu legen waere ein groesserer Umbau (DOM wird von Hauptschleife und Skripten gemeinsam benutzt). Echte YouTube-Seite nicht getestet (nicht erreichbar).

## Nachtrag 23.10.2026 (2): TLS-Fehler -0x3B00 auf YouTube -- zu wenige PSA-Schluesselplaetze

Foto von echter Hardware (youtube.com): Seite baut sich auf (Platzhalter sichtbar), in den Details aber "TLS-Handshake fehlgeschlagen: -0x3B00" (auch beim zweiten Versuch), "Skript abgebrochen: Zeitlimit ueberschritten (Endlosschleife?)" und zwei fehlgeschlagene `fetch` an googlevideo.com. Stack-Hoechststand der Seiten-Task 30 von 128 KB (unkritisch).
- **Ursache (in QEMU nachgestellt):** -0x3B00 = `MBEDTLS_ERR_PK_INVALID_PUBKEY`. `mbedtls_pk_ecc_set_pubkey()`/`mbedtls_pk_rsa_set_pubkey()` pruefen den Schluessel durch `psa_import_key()`; schlaegt das fehl, kommt dieser Code. Fehl schlaegt es, wenn alle PSA-Schluesselplaetze belegt sind -- Standard `MBEDTLS_PSA_KEY_SLOT_COUNT` = 32, jede offene TLS-Verbindung haelt mehrere (Satzschluessel beider Richtungen, Handshake-Geheimnisse). Mit vielen gleichzeitigen/offenen HTTPS-Verbindungen (YouTube: Seite, Skripte, Bilder, API) ist der Vorrat leer. Das erklaert auch "erst ab der 2. Seite" und die frueher unerklaerten 1-2 Fehlschlaege im Parallel-Test.
- **Messung** (`httppar https://10.0.2.2:8444/x 60`, Testkopie ohne Zertifikatspruefung): vorher 58 von 60 mit zwei Mal -0x3B00; mit 256 Plaetzen 60 von 60, keine Fehlermeldung.
- **Aenderung:** `MBEDTLS_PSA_KEY_SLOT_COUNT 256` in `kernel/thirdparty/mbedtls/include/psa/crypto_config.h`.
- **Nicht behandelt:** "Skript abgebrochen: Zeitlimit" (Skriptzeitgrenze greift bei grossen Seiten, kein Haenger) und die `fetch`-Fehler an googlevideo.com (Videoabruf; Ursache nicht untersucht, koennte dieselbe TLS-Ursache haben). Auf echter Hardware nicht bestaetigt.

## Skript-Laden: Messung und Zeitlimit-Diagnose (2026-10-24)
- `eval_skript` misst Uebersetzen und Ausfuehren getrennt und schreibt bei >= 300 ms eine Zeile `[js] <Skript>: Uebersetzen X ms, Ausfuehren Y ms, Groesse KB Z` auf die serielle Konsole.
- Messung (QEMU/TCG, 1,2-MB-Skript): Uebersetzen 2,6 s, Ausfuehren 50 ms -> das Parsen dominiert, nicht die Ausfuehrung.
- Heap: Freilisten nach Groessenklassen (16..1024 Byte exakt, Bitmap-Suche O(1)) + Liste fuer grosse Bloecke. Gewinn in QEMU nur ca. 5 % -> der Allokator war nicht der Engpass.
- Zeitlimit-Meldung nennt jetzt Skriptname und die obersten zwei Stapelzeilen ("... in <Skript> | at spin (...) < at outer (...)"), damit sich der Verursacher auf echter Hardware finden laesst.
- Offen: Bytecode-Cache fuer grosse Skripte, Skriptausfuehrung in Zeitscheiben im Hintergrund.

## Seitenaufbau im Hintergrund (Oktober 2026)
Grosse Seiten (YouTube) liessen die Oberflaeche einfrieren ("Standbild"), weil HTML-Parsen, CSS, Skripte und Layout in der Hauptschleife
unter der grossen Kernel-Sperre liefen. Jetzt:
- `browser_seite_tick` startet nach dem Download die Task `browser_aufbau` (browser.c: `browser_aufbau_starten` / `_task_entry`).
  Sie baut den Baum (`..._aufbauen_teil1`) und gibt ueber `bg_hoeflich()` (kernel/hoeflich.h) regelmaessig die Sperre ab:
  in `html_parsen`, `regeln_parsen` (CSS), `lay_children`/`stil_baum` (Layout) und im QuickJS-Unterbrecher (`unterbrechen`, qjs_dom.c).
- Abgabe auch sofort, wenn ein anderer Kern wartet (`bg_lock_wartet()`): die Hauptschleife wartet mit gesperrten Interrupts, dann stehen
  die Zeitgeber-Ticks still und eine rein zeitgesteuerte Abgabe wuerde nie ausloesen (so entstand beim Testen ein echtes Standbild).
- Waehrenddessen zeigt das Browserfenster eine Fortschrittsanzeige (Phase, Sekunden, laufendes Skript) und den Knopf "Skripte abbrechen"
  (`browser_aufbau_nutzerabbruch` -> Skript wird angehalten, Seite wird mit dem Rest fertig aufgebaut). Der Baum wird in dieser Zeit nicht
  angefasst: Zeichnen, Ereignisse, Menues und Tick sind gesperrt (`browser_aufbau_laeuft`).
- Fenster schliessen waehrend des Aufbaus: wird nach dem Ende der Task nachgeholt (`browser_aufbau_schliessen`). Neue Navigation: Aufbau
  wird verworfen (`stale`), neuer Wunsch bleibt erhalten.
- Abschluss (Verlauf, Adressleiste, JS-Nachlauf) in der Hauptschleife: `browser_aufbau_abschliessen` -> `..._teil2`.
- Grenzen: Layout/Parser geben nur an den Haken ab (nicht mitten in einer sehr grossen Einzelberechnung). Getestet nur in QEMU
  (Endlosschleifen-Skript, 526-KB-Seite, Abbruchknopf, Schliessen waehrenddessen); echtes YouTube nicht geprueft.

## Nachgeladene Skripte (createElement('script'))
- Vorher nicht unterstuetzt (siehe oben "Nicht geladen werden: ... createElement"): Seiten wie Microsoft, Tag-Manager, webpack-Chunks laden den Grossteil
  ihres Codes erst per JavaScript nach - diese Skripte fehlten komplett.
- Jetzt (kernel/qjs_prelude.js, Abschnitt "Nachgeladene Skripte"): Skripte, die per `document.createElement('script')` entstehen und in das Dokument kommen
  (appendChild/insertBefore/append/prepend, auch `src` erst nach dem Einfuegen gesetzt), werden per fetch geholt und global ausgefuehrt
  (`document.currentScript` gesetzt); danach `load`, bei Fehler `error` (+ Meldung hinter "Details >>"). Inline-Skripte (text/textContent) laufen sofort.
  type=module per import(). Vom Parser gelesene Skripte bleiben beim C-Weg; per createElement erzeugte tragen `data-w95dyn` und werden dort uebersprungen.
- Grenzen: `async=false`-Reihenfolge und `defer` werden nicht beachtet; Skripte aus innerHTML laufen (wie im echten Browser) nicht; Module nur, wenn der
  Modul-Lader sie findet. Laeuft ein nachgeladenes Skript sehr lange, steht die Oberflaeche in dieser Zeit (Ereignis-Frist), denn es laeuft nach dem Aufbau
  in der Hauptschleife. Getestet in QEMU mit lokaler Testseite (Kette onload -> naechstes Skript, Inline, 404 -> error); echte Microsoft-Seite nicht geprueft.

## Lange Skripte (YouTube-Hauptskript) - Stichprobe
- QEMU-Log: Hauptskript 10,8 MB, Uebersetzen 5 s, Ausfuehren >87 s Eigenzeit -> Frist (6 s + 1 ms je 128 Byte) abgelaufen. Oberflaeche blieb dabei bedienbar (Hintergrund-Aufbau).
- Frist fuer grosse Skripte jetzt +1 ms je 64 Byte (11 MB = ca. 170 s); "Skripte abbrechen" bleibt jederzeit moeglich.
- Neu: alle 5 s Eigenzeit eine Stichprobe "Funktion" der laufenden Stelle (serielle Ausgabe "[js] Stichprobe: ..." und Zeile "@ ..." in der Fortschrittsanzeige),
  um Haengen (immer dieselbe Stelle) von Weiterkommen (wechselnde Stellen) zu unterscheiden. Zeilennummer fehlt in der Stichprobe (nur Funktionsname).
- "[vorlader] Abruf fehlgeschlagen ... (Antwort unvollstaendig oder Speicher voll)" bei Stylesheet/JS ueber der Einzelgrenze (1-2 MB) ist harmlos: der Browser laedt sie dann selbst.

## Cookies und Kopfzeilen (Grenzen angehoben)
- Bis 400 Cookies, Wert bis 4096 Zeichen, Name bis 127, Host 127, Pfad 159; Datei bis 4 MB (dynamisch geladen).
- Cookie-Kopfzeile beim Senden bis ca. 8200 Zeichen; Set-Cookie-Zeilen bis 4399 Zeichen (vorher auf dem Stromweg bei 399 abgeschnitten, deshalb nahmen Server wie Google Cookies nicht an).
- Antwortkopf bis 16384 Byte.
- fetch/XHR mit credentials:'include' bzw. withCredentials sendet und speichert Cookies auch ueber Ursprungsgrenzen; CORS verlangt dann genaues Access-Control-Allow-Origin und Allow-Credentials: true.

## Fortschrittsabhaengige Frist fuer grosse Skripte
- Laeuft ein Hauptskript an der Frist (6 s + 1 ms je 64 Byte) vorbei, zeigen aber die letzten 4 Stichproben (je 5 s) mindestens 3 verschiedene Stellen, wird die Frist um 60 s verlaengert (hoechstens 30 min ab Skriptstart). Gleiche Stelle = Schleife = Abbruch wie bisher. Der Knopf "Skripte abbrechen" wirkt jederzeit.
- Anlass: YouTube-Hauptskript (10,8 MB) lief in QEMU (ohne Beschleunigung) mit wechselnden Stellen 170 s lang und wurde dann von der festen Frist abgebrochen.

## Datei > Quelltext speichern
- Oeffnet den Dateidialog (Ort und Name frei waehlbar); Namensvorschlag aus der Adresse (mail.google.com -> google.htm, gmail.com -> gmail.htm, lokale Datei -> ihr Name). Gespeichert wird der HTML-Text der Seite plus die geladenen externen Stylesheets (als <style>-Bloecke angehaengt), zur Fehlersuche. Meldung in der Statuszeile.

## Skript-Geschwindigkeit im Hintergrund
- Die Hintergrund-Task gab die Kernel-Sperre frueher bei JEDEM Pruefpunkt ab, sobald die Hauptschleife wartete (praktisch immer). Jetzt nur bei jedem 8. Pruefpunkt (Zaehler, nicht Zeit: bei gesperrten Interrupts steht die Uhr; eine zeitbasierte Regel liess Endlosschleifen nicht mehr abbrechen) und sonst alle 25 ms. Die Oberflaeche bleibt bedienbar.
- Messung in QEMU (ohne Beschleunigung), gleiche Testseite, vorher -> nachher: objekte 100k 810 -> 60 ms, string 50k 290 -> 50 ms, array 300k 1430 -> 400 ms, Funktionsaufrufe 20k 240 -> 20 ms. Endlosschleife bricht weiter ab.
- Die Abbruchmeldung nennt jetzt "[Hauptskript, N s]" oder "[Ereignis/Zeitgeber, N s]".

## Gmail-/Google-Anmeldeseite unsichtbar (behoben)
Google setzt `<noscript><style>body{opacity:0}</style></noscript>`. Bei laufenden Skripten gilt <noscript> nicht; der Browser hat die Stile trotzdem gesammelt. Jetzt werden <noscript>-Teilbaeume beim Sammeln der <style>-Elemente uebersprungen (kernel/browser.c).

## Skript-Grenze angehoben
- `BROWSER_SKRIPT_MAX` 96 -> 1024 (Skripte und Module je Seite). Die Gesamt-/Einzelgroessen (`BROWSER_SKRIPT_GROESSE`/`GESAMT`) gelten weiter. Nur gebaut, nicht an Microsoft-Seiten getestet.

## :hover, :active, :focus, :focus-within, :focus-visible (2026-10-30)
- **Vorher:** alle diese Pseudoklassen waren in `css.c` fest auf "trifft nie zu" gesetzt (Aufklappmenues, Hover-Effekte, Fokusrahmen per CSS fehlten).
- **Jetzt:** `css.c` wertet sie aus. Zustand: `css_z_hover` (Element unter dem Zeiger), `css_z_active` (Element unter dem Zeiger waehrend die linke Taste gehalten wird) und `form_fokus` (formular.c). Ein Element passt auf `:hover`/`:active`, wenn es das Ziel selbst oder ein Vorfahr des Ziels ist (wie in Chromium); `:focus`/`:focus-visible` nur das fokussierte Feld, `:focus-within` auch seine Vorfahren. Auch in `:not()`, `:is()`, Kombinatoren und `matches()`/`closest()` wirksam.
- **Ablauf im Browser (browser.c):** `WM_EVENT_MOVE` setzt `css_zustand_setzen(el, ...)` (Trefferpruefung `jsd_element_an`), ein Klick im Inhalt setzt `:active`, die Hauptschleife beendet `:active` beim Loslassen; ein Fokuswechsel meldet `form_fokus_setzen` ueber `css_zustand_melden()`. Die Hauptschleife holt das Flag (`css_zustand_geaendert_holen`) und layoutet neu (`browser_neu_layout_ex(1)`, gedrosselt wie bei Skripten).
- **Nur wenn noetig:** Das Neu-Layout und die Trefferpruefung bei jeder Mausbewegung laufen nur, wenn die Seite ueberhaupt solche Regeln enthaelt (`css_zustandsregeln_da()`, gesetzt beim Parsen). Seiten ohne sie kosten nichts. Beim Seitenwechsel wird alles zurueckgesetzt.
- **Bewusst nicht:** (`:visited` siehe die spaetere Runde vom 2026-10-31). `:target`, `:valid`/`:invalid` und andere bleiben wie bisher.
- **Grenzen:** Bei jedem Zustandswechsel wird die ganze Seite neu gelegt (kein Teil-Neu-Layout); auf grossen Seiten (YouTube, 1-2 s je Layout) wirkt Hover dadurch verzoegert, die Drosselung schuetzt nur vor Einfrieren. Die JavaScript-Ereignisse `mouseover`/`mouseout`/`mouseenter`/`mouseleave` werden NICHT ausgeloest (Menues, die per Skript statt CSS aufklappen, funktionieren weiter nicht).
- **Getestet:** Host-Test (`tools/browsertest/lauf.sh zustand1.html`, Umgebungsvariable `ZUSTAND="hover=id,active=id,focus=id"`): `#a:hover`, `#b:active`, `#w:hover #c` (Hover auf einem Kind trifft den Vorfahren), `#f:focus-within`, `#g:hover:not(.x)` -- alle Farben wie erwartet. Kernel baut fehlerfrei. **Nicht** auf dem laufenden System und nicht auf echten Seiten getestet.


## Eigene Bildlaufbereiche: overflow:auto / overflow:scroll (2026-10-30)
- `overflow:auto|scroll` (je Achse) macht ein Element zum Bildlaufbereich (`dom_node.scr_flags/scr_x/scr_y/scr_w/scr_h`, `OVF_AUTO` neu). `html`/`body` bleiben Fenster-Bildlauf; ersetzte Elemente (textarea, select) haben ihren eigenen.
- Inhaltsgroesse = Huelle der Nachkommen (Text, Boxen; verschachtelte Bereiche zaehlen nur mit ihrer Box, `position:fixed` nicht). Stand wird bei jedem Zeichnen/Treffer auf 0..Max begrenzt, bleibt ueber Neulayout erhalten.
- Zeichnen: `clip_ein` verschiebt `R->ox/oy` um den Stand; Rollbalken (14 px, Win95-Optik, Pfeile, Griff, Ecke) werden **ueberlagert** (reservieren keine Breite). `auto` zeigt sie nur bei Ueberstand, `scroll` immer.
- Positionierte Nachkommen (`z-index`, `position:relative/absolute`) werden jetzt mit dem Beschnitt/Versatz ihres Bezugsblocks gezeichnet (vorher ungeklemmt). `absolute` mit Bezugsblock ausserhalb des Bereichs scrollt nicht mit; `fixed` ebenfalls nicht.
- Trefferpruefung (Links, Formularfelder, `<summary>`, `<video>`, `jsd_element_an` fuer Klick/`:hover`) rechnet den Stand der Vorfahren ein; ausserhalb des Bereichs wird nicht in seine Kinder gegriffen.
- Bedienung: Mausrad scrollt den tiefsten Bereich unter dem Zeiger, der in der Richtung noch kann (sonst die Seite; Umschalt = waagerecht); Klick auf Pfeil (30 px), Spur (seitenweise), Griff ziehen (`WM_EVENT_MOVE` bei gehaltener Taste).
- Test (Host): `tools/browsertest/scroll1.html`, `scroll2.html`; Umgebungsvariablen `SCROLLEN="id:x:y,..."`, `WHEEL="x,y,dx,dy"`, `LEISTE="x,y"` (+`ZIEHEN=px`).
- **Luecken:** Rollbalken reservieren keine Layoutbreite; Touch/Auto-Wiederholung auf Pfeilen fehlt; nicht auf dem laufenden System getestet.

## JS-Mausereignisse und Element-Bildlauf (2026-10-30)
- `mouseover`/`mouseout` (blasen), `mouseenter`/`mouseleave` (je betroffenes Element der Kette, ohne Blasen), `mousemove` (hoechstens alle 50 ms) und `mousedown`/`mouseup` (unmittelbar vor `click`). Quelle: `jsd_element_an` unter dem Zeiger bei `WM_EVENT_MOVE`; Zustand `br_js_hover` (beim Seitenwechsel verworfen).
- Elemente: `scrollTop/scrollLeft` (lesen/setzen), `scrollWidth/scrollHeight/clientWidth/clientHeight` (bei Bildlaufbereichen echte Werte), `scroll()/scrollTo()/scrollBy()` (auch mit Optionsobjekt), `scrollIntoView()` (durch alle Bildlaufbereiche darueber; das Fenster selbst nicht). Das Ereignis `scroll` wird nach Mausrad/Rollbalken/Skript-Scrollen im naechsten Tick ausgeloest (kein Blasen).
- Luecken: `IntersectionObserver` fuer Bereiche nicht angepasst (siehe Runde 4 unten fuer Mauskoordinaten, Fenster-Bildlauf, scrollend, smooth). Nur gebaut und syntaktisch geprueft (QuickJS laeuft nicht im Host-Test), nicht auf dem System getestet.

## Runde 4 (2026-10-30): Nesting, @layer, @container, Spalten, JS-Bildlauf
- **CSS-Nesting:** verschachtelte Regeln (`.a { .b {} &:hover {} & > x {} }`, auch ohne `&`, mit Kombinator vorn) und verschachtelte `@media/@supports/@container/@layer` werden beim Einlesen zu flachen Regeln mit `:is(Eltern)`-Selektor (Spezifitaet wie in der Spezifikation). Deklarationen nach verschachtelten Regeln werden nicht gesondert behandelt.
- **@layer:** `@layer a, b;`, `@layer name { }`, anonyme Ebenen, Namen wie `a.b` (als eigene Ebene, Reihenfolge nach erster Nennung je Stylesheet). Normal: Regeln ohne Ebene > spaetere Ebene > fruehere Ebene; `!important` umgekehrt. `@import ... layer()` fehlt.
- **@container:** `container-type` (`size`, `inline-size`), `container-name`, Kurzform `container`; Bedingungen wie bei Medienabfragen (`min/max-width|height|inline-size|block-size`, Bereichssyntax, `and/or/not`) gegen die zuletzt gemessene Inhaltsgroesse des naechsten passenden Vorfahren. Nach dem Layout werden die Container gemessen; weicht eine Groesse von der bei der Auswertung benutzten ab, folgt ein weiterer Durchlauf (hoechstens 3). `style()`-Abfragen und `cqw/cqh`-Einheiten fehlen. `scroll-behavior` wird gelesen.
- **Spalten:** `column-span:all` (direkte Kinder): volle Breite, davor/danach je Abschnitt eigene Spaltenverteilung. Bloecke ueber Spaltenwechsel bekommen Fortsetzungen (`dom_node.br`): Hintergrund/Rahmen in jeder Spalte, oben/unten nur an den echten Enden. Offen: `break-before/after`, Spanner tief im Baum (nur direkte Kinder).
- **Mausereignisse:** `clientX/Y`, `pageX/Y`, `screenX/Y`, `offsetX/Y`, `x/y`, `buttons` (mousedown 1).
- **Fenster-Bildlauf per JS:** `window.scrollTo/scroll/scrollBy` (auch Optionsobjekt, `behavior:'smooth'`), `documentElement/body.scrollTop/scrollLeft/clientHeight`, `document.scrollingElement`. Ereignis `scroll` am Dokument/Fenster, `scrollend` (120 ms nach der letzten Aenderung bzw. Animationsende) fuer Fenster und Bereiche.
- **scroll-behavior:smooth** (Element) und `behavior:'smooth'`: 220 ms ease-out fuer Skript-Bildlauf (Fenster und Bereiche); Mausrad/Balken/Tasten springen.
- **Tasten:** Pfeile, Pos1, Ende scrollen den Bereich unter dem Zeiger, sonst die Seite (nicht in Eingabefeldern/Adressleiste). Der Browser bekommt dafuer jetzt diese Tasten (`wm_handle_key`). Bild auf/ab und Leertaste fehlen (keine Tastencodes).
- **position:sticky in Bildlaufbereichen** haftet an der Kante des Bereichs (in `overflow:hidden` weiter nicht).
- Host-getestet: `css4.html` (Nesting/Layer/Container), `spalten1.html`, `scroll3.html`; JS-Teile nur gebaut/syntaxgeprueft. Nicht auf dem System getestet.

## Webschriften: @font-face (2026-10-30)
- **Laden:** der Seiten-Task durchsucht jedes geholte Stylesheet und die `<style>`-Bloecke nach `@font-face` (`browser_fonts_aus_css`), holt die Datei (Netz oder `data:`-Adresse, base64/Prozent) und uebergibt sie `wfont.c`. Das passiert **vor** dem Seitenaufbau (kein spaeterer Schriftwechsel). `src`: erste lesbare Angabe; `format()` wird beachtet, ohne `format` zaehlt die Endung. Grenzen: 8 Dateien je Seite, je Datei 3 MB (kleiner Heap 512 KB), insgesamt 10 MB (1,5 MB); geladene Schriften bleiben fuer die Sitzung (Zeiger bleiben stabil), gleiche Familie+Schnitt wird nicht doppelt geladen.
- **Formate:** TrueType (`glyf`) und WOFF1 (zlib ueber `inflate.c`). **Nicht:** CFF-/OpenType-`.otf` werden uebersprungen (WOFF2 siehe spaetere Runde) (dann gilt die naechste `src`-Angabe, sonst die Bitmap-Schrift) — viele Seiten bieten nur WOFF2 an, dort bleibt es bei der eingebauten Schrift.
- **Schnitte:** normal und fett (`font-weight >= 600`, auch Bereichsangaben wie `100 900`); kursive Schnitte (`font-style: italic|oblique`) werden nicht geladen, Kursiv wird wie bisher geneigt. Fehlt der fette Schnitt, wird Fett nachgebaut. `unicode-range`: nur Regeln, die bei <= U+00FF beginnen, werden geladen (Google-Fonts-Teilmengen: nur Latin).
- **Auswahl:** `font-family` (und `font`-Kurzform) nimmt den ersten Namen der Liste, der als Webschrift geladen ist; er steht im Stilfeld `mono` (0 = Proportional, 1 = Monospace, >= 2 = Webschrift). Dadurch bleiben alle Aufrufstellen (Layout, Painter, Formulare) unveraendert; Formularfelder erben die Schrift nur, wenn sie `font-family` setzen/erben.
- **Zeichnen:** Umrisse (einfach und zusammengesetzt, Quadratkurven) -> Flaechenabdeckung in Festkomma (`wfont.c`), Alpha-Masken je (Schrift, Schnitt, Zeichen, Groesse) im Puffer (384 Eintraege). Vorschub aus `hmtx` (in 1/16 px, wie bisher). Grundlinie wie bei der Bitmap-Schrift (`txt_aufstieg`). Zeichen ohne Glyphe fallen einzeln auf die Bitmap-Schrift zurueck.
- **Luecken:** kein Kerning/GPOS/Ligaturen (GSUB), kein Hinting, keine Variationsachsen (nur Standardinstanz), Text ist Latin-1 (Zeichen > U+00FF, z.B. Gedankenstrich, gehen schon beim Einlesen verloren), `<canvas>`-Text und SVG-Text nutzen weiter die Bitmap-Schrift, `FontFace`/`document.fonts`-JS-API fehlt, `font-display` wird ignoriert (immer blockierend vor dem Aufbau), `local()` in `src` wird ignoriert.
- **Getestet:** Host-Harness `tools/browsertest/lauf.sh webfont1.html 900 420` mit `WEBFONT="Familie:fett:pfad;..."` (WOFF aus DejaVu Serif, TTF-Fett, Poppins, DejaVu Sans): Umlaute (zusammengesetzte Glyphen), grosse/kleine Groessen, Fett, Neigung. Der Lader (`browser_fonts_aus_css`) wurde nur gebaut, nicht gegen echte Seiten oder auf dem laufenden System getestet.

## clip-path und mix-blend-mode (2026-10-30)
- **clip-path:** `inset(t r b l round r)` (ein Radius), `circle(r|closest-side|farthest-side at x y)`, `ellipse(rx ry at x y)`, `polygon([nonzero|evenodd,] x y, ...)` (bis 64 Punkte); Einheiten px, %, em, rem, vw, vh, pt, cm, mm, in. Bezugsbox: Border-Box, mit `padding-box` die Padding-Box. Das Element wird wie bei `filter` in einen Gruppenpuffer gezeichnet und danach mit 4x4-Abtastung am Rand maskiert (kombinierbar mit `transform`, `filter`, `opacity`). Code: `cssclip.c`.
- **mix-blend-mode:** `multiply, screen, overlay, darken, lighten, color-dodge, color-burn, hard-light, soft-light, difference, exclusion, hue, saturation, color, luminosity, plus-lighter`; das Element (Gruppenpuffer) wird beim Zusammensetzen mit dem Modus ueber den bereits gezeichneten Hintergrund gelegt.
- **Luecken:** `path()`, `url(#clip)`, `margin-box/content-box/fill-box`, Eckenradien einzeln bei `inset`, `clip-path`-Animation; Treffertests (Klick/Hover) ignorieren die Form; `mix-blend-mode` wirkt nicht, wenn ein Vorfahre selbst eine Gruppe ist (Transformation, Filter, Deckkraft, `clip-path`) — dort gilt normales Mischen; `isolation` und `background-blend-mode` fehlen. Nicht auf dem laufenden System getestet; Host-Test `tools/browsertest/clip1.html`.

## Zeichen-Zwischenspeicher und Seitenhintergrund (2026-10-30)
- **Hintergrund von `html`/`body`:** ein weitergereichtes Bild bzw. ein Verlauf fuellt jetzt die ganze Zeichenflaeche (nicht nur die Farbe). Bezugsbereich ist die Box von `html`; Verlaeufe wiederholen sich ueber die Flaeche (`background-repeat` x/y), Bilder kacheln durchgehend ab dem Ursprung von `html`. Hat `html` selbst Farbe oder Bild, wird `body` nicht weitergereicht (wie in Chromium). Nicht: `background-attachment: fixed`.
- **Zwischenspeicher (`render.c`, `render_baum`):** der zuletzt gezeichnete Ausschnitt bleibt im Puffer. (1) Hat sich seit dem letzten Zeichnen nichts am Inhalt, Layout, der Groesse und dem Bildlauf geaendert, wird nur noch auf den Schirm kopiert (kein Neuzeichnen, wenn das Fenstersystem nur wegen anderer Fenster oder des Mauszeigers neu zeichnet). (2) Aendert sich nur der Bildlauf in Y, wird der Puffer verschoben und nur der neu sichtbare Streifen gezeichnet. Das Ergebnis ist pixelgleich zum Vollzeichnen (Host-Test `SHIFT="0,40,100,..."` ueber seite1, css4, scroll1, spalten1, clip1: 0 Abweichungen).
- **Ungueltig-Meldung:** in `browser.c` ist `wm_mark_dirty()` so umdefiniert, dass es zugleich `render_ungueltig()` ruft; ausserdem jeder Browser-Event ausser reinem Bildlauf (Mausrad, Pfeile/Pos1/Ende ausserhalb von Eingabefeldern) und jeder Layoutlauf (`layout_generation`). Reiner Fenster-Bildlauf und die weiche Bildlauf-Animation rufen das echte `wm_mark_dirty` und behalten den Puffer. Ein vergessener Aufrufer fuehrt damit hoechstens zu Vollzeichnen (sicher), nicht zu einem stehenden Bild — es sei denn, ein Inhalt aendert sich ohne `wm_mark_dirty` und ohne Browser-Event (dann bliebe er bis zum naechsten Ereignis stehen).
- **Kein Verschieben** bei `position:fixed`/`sticky` und `backdrop-filter` im Dokument (dann Vollzeichnen). Verschieben nur in Y, nicht bei Aenderung in X.
- **Luecken:** kein Teil-Neuzeichnen fuer Hover/Animation (dort weiter ganzes Bild), kein GPU-Compositor, keine eigenen Ebenen je Element; nicht auf echter Hardware gemessen — `render_statistik()` liefert die Zaehler (voll/Streifen/Kopie) fuer eine spaetere Messung. Nicht auf dem laufenden System getestet.

## Iframes und Zeilenumbruch-Fehler (2026-10-30)
- **Zeilenumbruch (Fehlerbehebung):** beim Umbruch ging das Wort verloren, das den Umbruch ausloeste (`aaa bbb ccc ddd eee` in schmaler Box zeigte `ddd` nicht). Ursache: `umbruch_pruefen` schloss die Zeile ab, oeffnete die neue aber nicht, das gleich eingefuegte Wort wurde beim spaeteren Oeffnen verworfen. Jetzt oeffnet `umbruch_pruefen` die neue Zeile sofort. Der Fehler steckt (im Host-Test nachgewiesen) schon in den frueheren Lieferungen (u.a. Runde 4).
- **Iframes:** `<iframe src=...>` (http/https/file/data:) und `srcdoc` werden beim Seitenaufbau geholt (`browser_frames_anhaengen`, bis 8 Frames je Seite, 2 Ebenen tief, je Datei 1 MB), als eigenes Dokument geparst und als **Schattenbaum** in den iframe gehaengt. Dadurch gilt im Frame nur sein eigenes CSS (`<style>` und `<link rel=stylesheet>`, bis 4 Dateien je 256 KB, `@font-face` inklusive), das der Hauptseite wirkt nicht hinein und umgekehrt. Der iframe wird ein inline-block mit eigenem Bildlauf (`overflow:auto`, Rollbalken, Mausrad, Tasten wie bei den anderen Bildlaufbereichen). Vererbte Eigenschaften des iframe-Elements werden per UA-Regel auf Anfangswerte gesetzt. Adressen im Frame (src/href/poster/data-src) werden gegen die Frame-Adresse aufgeloest; Bilder im Frame laden wie auf der Hauptseite.
- **Luecken:** Skripte im Frame laufen nicht (und `contentWindow/contentDocument` fehlen), Formulare im Frame sind nicht bedienbar, Links im Frame oeffnen im ganzen Fenster (`target`/Frame-Navigation fehlt), nachtraeglich per Skript eingefuegte iframes laden nichts, Medienabfragen und `vw/vh` im Frame beziehen sich auf das Fenster statt auf den Frame, `html/body`-Hintergrund fuellt den Frame nicht ganz (nur die Box), `sandbox`/CSP/`X-Frame-Options` werden nicht ausgewertet, Frames, die nur per Skript Inhalt aufbauen (Video-Player, Werbung), bleiben leer. Ohne Inhalt (nicht ladbar) bleibt der Platzhalter "Eingebetteter Inhalt". Nicht auf dem laufenden System getestet; Host-Test `tools/browsertest/frame1.html` (srcdoc) bildet nur das Anhaengen nach, der Lader selbst (Netz/`file:`) wurde nur gebaut.

## SVG-Runde: Muster, Marker, Masken, Filter, Bilder, Text auf Pfad, CSS, SMIL, foreignObject (2026-10-31)
- **Muster (`pattern`):** `patternUnits`/`patternContentUnits`/`patternTransform`, `viewBox`, Verweis ueber `href` (Vererbung); Kachel wird gerendert und als Quelle fuer `fill`/`stroke` genutzt.
- **Marker:** `marker-start/mid/end` (und `marker`-Kurzform) an Pfaden, Linien, Polylinien/Polygonen; `markerUnits`, `orient` (auto, auto-start-reverse, Winkel), `refX/refY`, `viewBox`, Beschnitt.
- **Masken:** `mask` mit Luminanz (linearRGB-Gewichte) bzw. `mask-type=alpha`, `maskUnits`/`maskContentUnits`.
- **Filter (`svgfx.c`):** feGaussianBlur, feOffset, feDropShadow, feFlood, feColorMatrix (matrix/saturate/hueRotate/luminanceToAlpha), feComponentTransfer (identity/table/discrete/linear/gamma), feComposite (over/in/out/atop/xor/arithmetic), feBlend, feMerge, feMorphology, feDisplacementMap, feConvolveMatrix, feTile, feTurbulence (Perlin nach Spezifikation), feDiffuseLighting/feSpecularLighting (distant/point/spot), `in`/`result`-Namen (bis 12), `filterUnits`/`primitiveUnits`, Filterregion, `color-interpolation-filters` (Standard linearRGB). Rechnung auf vormultiplizierten ARGB-Puffern in Festkomma.
- **`<image>`:** `data:`-URIs (Raster und verschachteltes SVG) und externe Bilder (ueber den Bild-Lader), `preserveAspectRatio`.
- **Text:** `textPath` (`href`, `startOffset`, `method`), `font-family` inkl. Webfonts, `font-style`.
- **CSS im SVG:** Seiten-CSS und `<style>` im SVG (Selektoren der Seiten-Engine, Spezifitaet, `!important`), `var()`.
- **SMIL:** `animate`, `set`, `animateTransform`, `animateMotion` (path/mpath, `rotate=auto`); `begin` mit Versatz und `id.begin/end ± t`, `dur`, `end`, `repeatCount`, `repeatDur`, `fill=freeze`, `values`/`keyTimes`/`keySplines`/`calcMode`, `from/to/by`, `additive`/`accumulate`, Farben und Zahlenlisten. Die Seite wird hoechstens alle 40 ms neu gezeichnet, solange eine animierte Grafik sichtbar ist.
- **`foreignObject`:** HTML-Inhalt wird als eigene Box gelegt (`layout.c`, `svg_fremdobjekte`) und nach der Vektorgrafik gemalt (`render.c`, `svg_malen`). Lage/Groesse des Rechtecks folgen der `viewBox`-Abbildung; der Inhalt selbst wird nicht skaliert.
- **Luecken:** feImage fehlt (liefert leeres Ergebnis); Filter rechnen in einem Farbraum je Filter; Element-Bounding-Box ergibt sich aus Pixeln (inkl. Strich); Masken/Filter an gedrehten Elementen nur naeherungsweise; SMIL ohne Ereignis-`begin` (click o. ae.); CSS-`@keyframes` im SVG fehlen; vom HTML-Vorfahren vererbte Eigenschaften gelangen nicht ins SVG; `foreignObject`: keine Transformation durch umgebende `<g>`, keine Treffertests/Links/Formulare darin, kein Skalieren des Inhalts; externer `<image>`-Lader nur gebaut, nicht ausgefuehrt (Alpha wird auf Weiss geflacht). **Nicht auf dem laufenden System getestet**; Host-Tests `tools/browsertest/svg1.html` … `svg7.html`.

## Runde: Canvas-Effekte, WOFF2, Frame-JS, :visited und viele Kleinigkeiten (2026-10-31)
Alles in dieser Runde ist **nur im Host-Test** (Harness unter `tools/browsertest`, `tools/canvastest`, QuickJS) geprueft und baut sauber in den Kernel; auf dem laufenden System wurde es **nicht** ausprobiert.
- **Canvas `shadowBlur/shadowColor/shadowOffsetX/Y` und `filter`:** Zeichenbefehle (Fuellen, Strich, Bild, Text) werden in eine transparente Zwischenflaeche gerendert, auf den benutzten Bereich beschnitten, durch die Filterkette gefuehrt (`blur() brightness() contrast() grayscale() hue-rotate() invert() opacity() saturate() sepia() drop-shadow()`) und der Schatten als getoente, geweichzeichnete Alpha-Kopie darunter gelegt; danach mit Beschnitt, `globalAlpha` und `globalCompositeOperation` aufgebracht. Kosten: je Befehl eine Zwischenflaeche in Canvas-Groesse (bei grossen Canvas-Flaechen merklich). Kein `filter: url(#...)`.
- **`clip-path: path()`:** SVG-Pfadsyntax (M L H V C S Q T A Z), `evenodd`/`nonzero`; bis 512 Punkte nach Zerlegung.
- **Container-Einheiten und Stilabfragen:** `cqw cqh cqi cqb cqmin cqmax` (naechster Vorfahr mit `container-type`, gemessene Groesse; braucht einen zusaetzlichen Layoutdurchlauf), `@container style(--x: y)` (nur benutzerdefinierte Eigenschaften, berechneter Wert des Containers).
- **`break-before/break-after: column`** in Mehrspaltenlayout (`page`/`always`/`avoid` werden ignoriert).
- **SVG `feImage`** (`href` auf Elemente und Bilder, `x/y/width/height`, `preserveAspectRatio`) und **SMIL-Ereignisse** (`begin="id.click"`, `mouseover/mouseout/mousedown/mouseup/mousemove`, auch `click` auf dem Element selbst): Trefferpruefung ueber ein Neuzeichnen nur des Zielknotens (Alpha am Zeiger); der Browser leitet Klick und Mausbewegung an `svg_ereignis`/`svg_zeiger` weiter (`browser.c`). Verschachtelte Bildlaufbereiche werden dabei nicht umgerechnet; Animationen, die nur auf Ereignisse warten, zaehlen als animiert (Dauerzeichnen im 40-ms-Takt).
- **Schrift:** kursive Schnitte (vier Schnitte je Familie, `font-style: italic/oblique` waehlt den echten Schnitt; nur wenn keiner da ist, gilt die kuenstliche Schraege) und **Kerning** (GPOS `kern` PairPos Format 1/2 inkl. Extension, sonst alte `kern`-Tabelle; Latin-1, "Null-Wert"-Teiltabellen-Regel nicht nachgebildet).
- **WOFF2:** eigener **Brotli-Decoder** (`kernel/brotli.c`, RFC 7932, Wortschatz/Transformationen als Spezifikationsdaten in `brotli_daten.c`; bytegenau gegen Python-Brotli geprueft: 441 Laeufe, Qualitaet 0-11, drei Fenstergroessen) und **WOFF2-Leser** (`kernel/woff2.c`: UIntBase128-Verzeichnis, `glyf`/`loca`-Rueckbau aus den Teilstroemen inkl. Verbundglyphen, `hmtx`-Rueckbau). Sechs echte Schriften (DejaVu, Poppins, FreeSans, Crimson u. a.) stimmen nach dem Entpacken in allen Umrissen und Laufweiten mit dem Original ueberein; eine WOFF2-Seite ist pixelgleich zur TTF-Seite. `.woff2` und `data:font/woff2` werden nicht mehr uebersprungen. Nicht: Schriftsammlungen (ttcf), CFF-Schriften, Variationsachsen. Das entpackte `glyf` ist etwas groesser als das Original (Flags ohne Wiederholungskuerzung).
- **Frame-JS:** `iframe.contentDocument` (Dokument-Objekt ueber dem Frame-Baum: `getElementById`, `querySelector(All)`, `getElementsBy*`, `body/head/documentElement/title`, `createElement`, `open/write/close`, Ereignisfunktionen) und `iframe.contentWindow` (`document`, `location`, `parent/top/self`, `postMessage`, `innerWidth/Height`, Scrollen, Zeitgeber der Elternseite). Die Knoten sind die echten Knoten des Frames, Aenderungen von aussen wirken sofort. Ein `<iframe>` ohne `src` (oder `about:blank`) bekommt beim ersten Zugriff einen leeren Frame; `iframe.srcdoc = ...` funktioniert zur Laufzeit. **Fremde Herkunft** (andere Adresse, `data:`): `contentDocument` ist `null`, `contentWindow.document` wirft `SecurityError`. Skripte IM Frame laufen weiterhin nicht, ein `load`-Ereignis fuer Frames gibt es nicht.
- **`:visited`:** besuchte Seiten (ohne `#Fragment`, auch die Adresse vor einer Weiterleitung) werden als 32-Bit-Hashwerte gemerkt (`C:\WIN95OS\SYSTEM\BESUCHT.DAT`, 4096 Plaetze, bei 3/4 Fuellung geleert). `:link` trifft nur unbesuchte Links, `:any-link` alle. Anders als in Chromium sind bei `:visited` alle Eigenschaften erlaubt (kein Datenschutz-Beschnitt).
- **Noch offen aus der Luecken-Liste:** (WebGL: siehe Abschnitt "WebGL" am Ende), teilweises Neuzeichnen bei Hover, GPU-Compositor, Zeitmessung auf echter Hardware. (3D/Perspektive und teilweises Neuzeichnen bei Animationen: siehe die beiden folgenden Abschnitte.)

## Teilweises Neuzeichnen bei Animationen (2026-10-31)

- **Prinzip:** Animationen (CSS-Animationen/-Uebergaenge, SMIL, Canvas, Video) melden die Seitenbereiche, die sich geaendert haben (alte plus neue Umrandung, `cssanim.c` `anim_tick`, `svg_animierte`, `cv_neu_gemalt_liste`, `videoplayer_seite_neu_fn`). `render.c` vereinigt sie zu einem Rechteck (`render_ungueltig_bereich`), zeichnet nur dieses in den Zwischenspeicher (Painter hatte schon ein Klipprechteck; `render_in_puffer_impl` bekam zusaetzlich Spaltengrenzen) und das Fenstersystem bekommt nur dieses Rechteck als schmutzig (`wm_mark_dirty_rect`).
- **Rueckfall auf Vollzeichnen:** Knoten oder Vorfahre ist `position:fixed/sticky`, ein Vorfahre ist Bildlaufbereich oder hat `transform`/`filter`/`backdrop-filter`/`perspective`/`transform-style:preserve-3d`, Groesse/Bildlauf/Layout haben sich geaendert, die Animation meldet "alles" (Flag 16). Der Streifen-Verschiebepfad ist ausgeschaltet, solange ein Rechteck aussteht.
- **Gemessen (Host):** pixelgleich zum Vollzeichnen (0 Abweichungen) bei Verschiebung + Schatten, Farbe, Deckkraft und Drehung, bei Bildlauf 0/40/120; Textseite mit Spinner 9,07 ms -> 0,52 ms je Bild. Nicht auf echter Hardware und nicht auf dem laufenden System gemessen.
- **Weiter offen:** Hover (Geschwister-Kombinatoren und `:has` machen den betroffenen Bereich unbegrenzt: dort Layout + Vollzeichnen).

## 3D-Transformationen (2026-10-31)

- **Rechnung (`csstf.c`):** 4x4-Matrizen in Festkomma (28 Nachkommastellen, 128-Bit-Zwischenwerte, ohne Gleitkomma und ohne libgcc-Division). `rotateX/Y/Z`, `rotate3d`, `translateZ/3d`, `scaleZ/3d`, `perspective()`, `matrix3d`, `skew*`, `matrix`, die Einzel-Eigenschaften `translate x y z`, `rotate x|y|z <winkel>` / `rotate <x y z> <winkel>`, `scale x y z` und der dritte Wert von `transform-origin`. Transformationen ohne 3D-Anteil laufen unveraendert ueber den alten 2D-Weg (pixelgleich zu vorher).
- **Abbildung:** die flache Elementebene wird als perspektivische 3x3-Abbildung (`struct mat` hat dafuer `g`/`h`) in den Teilbaum-Puffer gezeichnet und per Umkehrabbildung mit bilinearer Abtastung zusammengesetzt (`gruppe_komposit`). Hinter der Kamera liegende Ecken (w <= 0): das Element wird nicht gezeichnet (kein Nahebenen-Beschnitt).
- **Eigenschaften:** `perspective` und `perspective-origin` (auf dem Elternelement), `transform-style: preserve-3d`, `backface-visibility: hidden`.
- **preserve-3d:** Kind-Boxen werden einzeln mit ihrer aufsummierten Matrix gezeichnet, nach Tiefe (z im Kameraraum, Mittelpunkt) sortiert, hinten zuerst (Malerverfahren, **keine** Aufteilung durchdringender Flaechen); verschachtelte preserve-3d-Ebenen werden rekursiv eingesammelt. Eine Ebene mit `filter`, `clip-path` oder `opacity < 1` wird wie in CSS flach gehalten. Inline-Elemente, `fixed`/`sticky` und Boxen ohne Groesse nehmen nicht am Raum teil.
- **Treffertest:** Umkehrabbildung je Blatt, vorderstes zuerst; Rueckseiten mit `backface-visibility:hidden` treffen nicht.
- **Grenzen:** keine Durchdringung, kein Mip-Mapping (weit entfernte Flaechen flimmern/alias), Teilbaum-Puffer begrenzt (`GRUPPE_MAX_PIXEL`, darueber ohne Transformation gezeichnet), `perspective` nicht animierbar, `getComputedStyle`/`DOMMatrix` kennen die 3D-Werte nicht. Bei Animationen von 3D-Elementen wird das ganze Bild neu gezeichnet. Host-Test: `3d1.html` (Karte mit perspective, Wuerfel mit preserve-3d, backface-visibility), `3d2.html` (Treffertest auf Wuerfelflaechen, Ergebnisse stimmen), `3d3.html` (animierter Wuerfel). Nicht auf dem laufenden System getestet.

## WebGL 2.0 (2026-10-31)

- **Umfang:** `getContext('webgl2')` liefert einen `WebGL2RenderingContext` (auf `<canvas>` und `OffscreenCanvas`); `webgl`/`experimental-webgl` bleiben WebGL 1.0. Ein Canvas hat genau einen Kontext-Typ (der jeweils andere liefert `null`). Alles selbst geschrieben. Es gibt keine GPU: Der Rasterizer rechnet auf der CPU in den Framebuffer.
- **Shader:** `glsl.c` versteht jetzt GLSL ES 3.00 (`#version 300 es`): `in/out`, `layout(location)`, `flat`/`smooth`, Ganzzahl-/vorzeichenlose Typen und Operatoren, Uniform-Bloecke (std140), `gl_VertexID`/`gl_InstanceID`, `texelFetch`, `textureLod/Grad/Offset/Size`, Schattentextur-Sampler, Ganzzahl-Sampler, 3D-/2D-Array-/Cube-Sampler, `switch`, Felder/Strukturen als Ein-/Ausgabe, mehrere Farbausgaben. ES 1.00 bleibt unveraendert gueltig (WebGL 1).
- **Texturen:** 2D, Cube, 3D, 2D-Array; Formattabelle mit ca. 80 Formaten (R8/RG8/RGBA8, SNORM, sRGB, 8/16/32-Bit-Ganzzahl, 16/32-Bit-Gleitkomma, R11F_G11F_B10F, RGB9_E5, RGB10_A2(UI), Tiefe 16/24/32F, Tiefe+Schablone); `texStorage2D/3D` (unveraenderlich), Mip-Ketten, Sampler-Objekte, Vergleichsmodus (`sampler2DShadow`), Min-/Max-LOD und Basis-/Maximalebene, Texel-Versatz. **Implizites LOD**: wird ueber den Ableitungslauf des Interpreters bestimmt (kein Naeherungsverfahren). Er laeuft nur, wenn der Shader `dFdx/fwidth` benutzt oder eine gebundene Textur Mip-Filter hat (drei Shader-Laeufe je Fragment).
- **Zeichnen:** `drawArraysInstanced`, `drawElementsInstanced`, `drawRangeElements`, Primitive-Restart (fest), Ganzzahl-Attribute (`vertexAttribIPointer`, `vertexAttribI4*`), gepackte Attribute (2_10_10_10, Half-Float), Vertex-Array-Objekte, **Transform Feedback** (verschachtelt/getrennt, Pause/Fortsetzen, `RASTERIZER_DISCARD`), Uniform-Puffer (`bindBufferBase/Range`, `getActiveUniformBlockParameter`, `getActiveUniforms`), `copyBufferSubData`, `getBufferSubData`, Pixel-Puffer (PBO) fuer `readPixels`/`texImage`, Abfragen (`ANY_SAMPLES_PASSED`, `TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN`), Sync-Objekte (CPU, immer sofort fertig).
- **Framebuffer:** bis zu 4 Farbanhaenge (`drawBuffers`, `readBuffer`), `clearBufferfv/iv/uiv/fi`, `blitFramebuffer` (mit Skalierung, Farbe/Tiefe/Schablone, `NEAREST`/`LINEAR`), Texturebenen/-schichten als Anhang, `getFramebufferAttachmentParameter`, `getInternalformatParameter`. Gleitkomma-Farbpuffer ueber `EXT_color_buffer_float`.
- **Erweiterungen WebGL 2:** `EXT_color_buffer_float`, `EXT_color_buffer_half_float`, `EXT_float_blend`, `OES_texture_float_linear`, `EXT_texture_filter_anisotropic` (Parameter vorhanden, Filter einfach), `KHR_parallel_shader_compile`, `WEBGL_debug_renderer_info`, `WEBGL_lose_context` (ohne Wirkung). **WebGL 1** zusaetzlich: `OES_texture_float(_linear)`, `OES_texture_half_float(_linear)`, `EXT_blend_minmax`, `WEBGL_depth_texture`.
- **Fehlerverhalten:** `uniformMatrix*` mit `transpose=true` meldet jetzt `INVALID_VALUE` (frueher ignoriert). Unbekannte `getParameter`-Namen melden `INVALID_ENUM`. Texturen auf dem falschen Ziel, Aenderung unveraenderlicher Texturen, unvollstaendige Framebuffer usw. liefern die Fehlercodes des Standards.
- **Vertex-Texturen** gehen jetzt (`MAX_VERTEX_TEXTURE_IMAGE_UNITS` = 16, auch in WebGL 1). Grenzen: 16 Textureinheiten, `MAX_DRAW_BUFFERS` 4, 3D-Textur 256, Array-Schichten 256, 24 Uniform-Puffer-Bindungen, Texturgroesse 4096.
- **Grenzen:** keine Mehrfachabtastung (`antialias` wird ignoriert; Renderbuffer mit `samples>0` sind Einzelabtastung, `MAX_SAMPLES` 4 wird gemeldet), keine komprimierten Texturen (`compressedTex*` -> `INVALID_ENUM`), kein Kontextverlust, `EXT_disjoint_timer_query` fehlt, `gl_FragDepth` ja, `gl_PointSize` ja, Geometrie-/Tessellations-Shader gibt es in WebGL nicht. Software-Geschwindigkeit: Bildschirmgrosse Flaechen mit teuren Shadern bleiben langsam, laufen aber auf mehreren Kernen (naechster Punkt).
- **Mehrkern (`par_fuer`):** Dreiecke (nicht Punkte/Linien) eines Zeichenbefehls werden gesammelt (bis ca. 2 MB je Stapel) und nach Bildschirmbaendern verteilt (6 Baender je Kern). Jedes Band geht alle Dreiecke in Zeichenreihenfolge durch, aber nur seine Zeilen; je Pixel bleibt die Reihenfolge wie seriell, das Ergebnis ist bitgleich (Host-Test `gl8.html`: 300 Dreiecke mit Tiefe, Mischen, Mip-Textur, `discard`, `flat`; gleicher Hash mit 1, 2 und 4 Faeden; auf dem 2-Kern-Host 1,1 s -> 0,6 s). Jeder Helfer hat eigenen Fragment-Zwischenspeicher, Varying-Puffer und eigenen Interpreter-Stapel (`glsl_fs_run_st`; bis 8 Plaetze x 512 KB, einmal je Kontext angelegt); Vollstaendigkeitspruefung der Texturen laeuft vorher im Aufrufer. Im Helfer wird nichts angefordert und keine Sperre genommen. Aktiv nur ab 2048 Pixeln Zielgroesse und mit mehr als einem Kern; `par_fuer` entscheidet selbst, ob die Arbeit die Schwelle erreicht. Ohne Zusatzkerne oder bei Zeituebertretung (Notschalter) laeuft alles seriell wie vorher. **Auf echter Hardware mit mehreren Kernen nicht getestet** (nur Host-Faeden).
- **Dateien:** `kernel/webgl.c` (ca. 2400 Zeilen), `kernel/webgl.h` (Op-Liste), `kernel/glsl.c/.h`, `GLKern`/`WebGLRenderingContext`/`WebGL2RenderingContext` in `qjs_prelude.js`. Host-Tests: `tools/canvastest/pages/gl1.html` bis `gl7.html` (gl5: 40 Pruefungen WebGL 2 - Uniform-Bloecke, Instanzen/`flat`, 3D/Array-Texturen, MRT mit Gleitkomma/Ganzzahl, Transform Feedback, Sampler, Sync, Fehler; gl6: Schattentextur, implizites LOD, sRGB, gepackte Formate, PBO, Primitive-Restart, Ganzzahl-Attribute; gl7: WebGL-1-Erweiterungen, Vertex-Textur), `tools/gltest/glsl_test.c` und `glsl3_test.c`. Alle bestanden; AddressSanitizer ohne Befund in `webgl.c`/`glsl.c`. **Nur auf dem Host getestet, nicht auf dem laufenden System.**

## WebGPU Stufe A: Compute (2026-10-31)

- **Umfang:** `navigator.gpu` mit `requestAdapter()`, `getPreferredCanvasFormat()`, `wgslLanguageFeatures`; `GPUAdapter` (`features`, `limits`, `info`, `requestDevice` mit `requiredLimits`), `GPUDevice` (`queue`, `limits`, `lost`, `destroy`, `pushErrorScope`/`popErrorScope`, `onuncapturederror`/`uncapturederror`), Puffer (`createBuffer` mit allen Nutzungsflaggen und `mappedAtCreation`, `mapAsync` READ/WRITE, `getMappedRange`, `unmap` mit Abtrennen der Bereiche, `destroy`), `createShaderModule` mit `getCompilationInfo()` (Zeile/Spalte), `createBindGroupLayout` / `createPipelineLayout` / `createBindGroup` (Puffer-Bindungen, dynamische Offsets, Ausrichtung 256, `minBindingSize`, Nutzungspruefungen), `createComputePipeline` und `createComputePipelineAsync` (`layout: 'auto'` mit Reflexion aus dem Shader, `constants` fuer `override`), `GPUCommandEncoder` (`beginComputePass`, `copyBufferToBuffer` in beiden Schreibweisen, `clearBuffer`, `finish`), `GPUComputePassEncoder` (`setPipeline`, `setBindGroup` mit dynamischen Offsets, `dispatchWorkgroups`, `dispatchWorkgroupsIndirect`, `end`, Debug-Gruppen), `GPUQueue` (`submit`, `writeBuffer`, `onSubmittedWorkDone`), Fehlerklassen (`GPUValidationError`, `GPUOutOfMemoryError`, `GPUInternalError`, `GPUPipelineError`), `GPUBufferUsage`/`GPUMapMode`/`GPUShaderStage`. Fehler werden wie im Standard nicht geworfen, sondern an Fehlerbereiche bzw. `uncapturederror` gemeldet (unbehandelt: Konsole); ungueltige Objekte bleiben als Huelle bestehen.
- **WGSL (alles selbst geschrieben, kein JIT):** `kernel/wgsl.c`. Lexer (verschachtelte Kommentare, Hex-/Gleitkommaliterale, Suffixe i/u/f), Parser mit Zwei-Durchgaenge-Deklarationen (Reihenfolge frei), abstrakte Zahlenliteral (AbstractInt/AbstractFloat) mit Konstantenfaltung, Typpruefung mit Fehlermeldung samt Zeile/Spalte. Typen: `bool i32 u32 f32`, `vecN`, `matCxR`, `array` (fest und Laufzeitgroesse), Strukturen mit `@align`/`@size`, `atomic<i32|u32>`, Zeiger (`ptr<function|private|workgroup|storage|uniform>`), Aliase. Anweisungen: `let var const`, Zuweisungen (alle zusammengesetzten, `++ --`, `_ =`), `if/else`, `switch` (mehrere Selektoren, `default`), `for`, `while`, `loop` mit `continuing` und `break if`, `break/continue/return`, `const_assert`. Ausdruecke: alle Operatoren inkl. Kurzschluss, Matrix-/Vektor-Mischoperationen, Swizzles (lesend; einzelne Komponente schreibend), Konstruktoren und Umwandlungen, `bitcast`, Zeiger `&`/`*` mit impliziter Dereferenzierung bei `.`/`[]`. Eingebaut: alle mathematischen Funktionen (inkl. hyperbolische), Geometrie (`dot cross length distance normalize reflect refract faceForward`), `transpose`, `determinant`, Bitfunktionen (`countOneBits countLeadingZeros countTrailingZeros firstLeadingBit firstTrailingBit reverseBits extractBits insertBits`), `all any select`, `arrayLength`, alle Atomics (`atomicLoad/Store/Add/Sub/Max/Min/And/Or/Xor/Exchange/CompareExchangeWeak`), `workgroupBarrier/storageBarrier/textureBarrier`, `workgroupUniformLoad`, `pack/unpack` (4x8 und 2x16 snorm/unorm/float), `dot4U8Packed/dot4I8Packed`, `ldexp`. `override` mit Standardwert oder ueber `constants`.
- **Ausfuehrung:** Alle Invocations einer Workgroup laufen Anweisung fuer Anweisung im Gleichschritt (Aktivlisten, je Lane eigener Ablaufzustand fuer break/continue/return), dadurch sind Barrieren einfache Synchronisationspunkte, auch in Schleifen. Workgroups verteilen sich ueber `par_fuer` auf alle Kerne; Atomics sind echte Atomics (`__atomic`). Dynamische Indizes werden auf den gueltigen Bereich geklemmt (Lesen/Schreiben ausserhalb liefert nie einen Absturz). Schrittgrenze je Workgroup (Endlosschleife -> `GPUInternalError` statt Haenger). Speicherlayout aller Werte entspricht dem WGSL-Layout (vec3 mit 16 Byte Raster, Matrixspalten, Array-Stride), Puffer koennen also unveraendert von JavaScript befuellt werden.
- **Grenzen / Abweichungen:** (Texturen, Sampler, Render-Pipelines, Canvas-Kontext `webgpu` sind seit Stufe B vorhanden, siehe unten) keine Abfrage-Mengen (`timestamp-query`), kein `shader-f16`, keine Subgroups, keine Features ausser dem Kernstandard. `workgroupBarrier` in einer aufgerufenen Hilfsfunktion synchronisiert nur die jeweilige Lane (Barriere im Einstiegskörper und in dessen Schleifen/Verzweigungen ist korrekt). `modf`/`frexp` fehlen. Befehle werden bei `queue.submit` der Reihe nach ausgefuehrt (kein echtes Asynchron; `onSubmittedWorkDone` ist sofort erfuellt). Puffergroesse ist durch den Speicher begrenzt (Zuteilung scheitert mit `GPUOutOfMemoryError`).
- **Geschwindigkeit:** reiner Auslegungsbetrieb ohne JIT, grob 5 Mio. einfache Lane-Schritte je Sekunde und Kern (Host-Messung: 256x256-Matrixprodukt mit je 256 Schleifendurchlaeufen je Element ca. 3,5 s einkernig, 1 Mio. einfache Invocations ca. 0,1 s). Gedacht fuer Sichtbarkeits-/Rechenaufgaben mittlerer Groesse, nicht fuer grosse neuronale Netze.
- **Dateien:** `kernel/wgsl.c` (ca. 2000 Zeilen), `kernel/wgsl.h`, Bruecke `D.wg` (`wg_aufruf` in `qjs_dom.c`), JavaScript-Schicht im Vorspann `qjs_prelude.js` (Abschnitt "WebGPU, Stufe A"). Host-Tests: `tools/wgsltest/lauf.sh` (138 Pruefungen: Vektoraddition, Matrixprodukt auch gekachelt, Reduktion/Scan mit Barrieren, Atomics, Teilchen mit Zeigern/Strukturen/Overrides, Layout-Pruefung vec3/mat3/Strukturen/Laufzeit-Array, Game of Life, Sortierung, Kontrollfluss, Fehlermeldungen mit Position, Endlosschleife), `tools/canvastest/pages/wg1.html` und `wg2.html` (komplette API: Pipelines, Layouts, dynamische Offsets, Map/Unmap, Indirect, Fehlerbereiche, Mehrfach-Durchlaeufe in einem Encoder, Teilchen). Alle bestanden, auch mit echten Threads (`PAR=4`) bitgleich; AddressSanitizer ohne Befund. **Nur auf dem Host getestet, nicht auf dem laufenden System.**

## WebGPU Stufe B: Texturen, Render-Pipelines, Canvas-Kontext (2026-10-31)

- **Umfang:** Alles aus Stufe A plus `createTexture` (1d/2d/2d-array/3d, Mip-Ketten, 4x Mehrfachabtastung), `createView` (1d, 2d, 2d-array, cube, cube-array, 3d; Aspekte; `viewFormats`), `createSampler` (Adressmodi, Filter, Mip-Filter, LOD-Grenzen, Vergleich, Anisotropie als Angabe), Bind-Gruppen mit Textur-, Sampler- und Speichertextur-Bindungen (`texture`, `sampler`, `storageTexture` samt Pruefung gegen den Shader), `createRenderPipeline`/`createRenderPipelineAsync` (alle Topologien, `stripIndexFormat`, Seitenwahl, Culling, alle Vertexformate, Schritt-Modi, Mischen mit allen Faktoren/Operationen, Schreibmasken, Tiefe/Schablone mit Bias, Mehrfachabtastung mit Maske), `beginRenderPass` (Load/Store, Loeschwerte, `resolveTarget`, schreibgeschuetzte Tiefe/Schablone, Null-Anhaenge), `GPURenderPassEncoder` (`draw`, `drawIndexed`, `drawIndirect`, `drawIndexedIndirect`, `setViewport`, `setScissorRect`, `setBlendConstant`, `setStencilReference`, `executeBundles`), `createRenderBundleEncoder`/`GPURenderBundle`, `copyBufferToTexture`, `copyTextureToBuffer`, `copyTextureToTexture`, `queue.writeTexture`, `queue.copyExternalImageToTexture` (`<img>`, `<canvas>`, `OffscreenCanvas`, `ImageBitmap`, mit `flipY`/`premultipliedAlpha`), `canvas.getContext('webgpu')` mit `configure`/`unconfigure`/`getConfiguration`/`getCurrentTexture` (Ausgabe in die Zeichenflaeche des Canvas, `alphaMode` opaque/premultiplied). Merkmale: `depth32float-stencil8`, `float32-filterable`, `float32-blendable`, `bgra8unorm-storage`, `rg11b10ufloat-renderable`, `indirect-first-instance`.
- **WGSL-Erweiterung:** Textur-/Sampler-Typen (`texture_1d/2d/2d_array/3d/cube/cube_array/multisampled_2d`, `texture_depth_*`, `texture_storage_*` mit allen Formaten und Zugriffen, `sampler`, `sampler_comparison`), `textureDimensions/NumLevels/NumLayers/NumSamples/Load/Store/Sample/SampleBias/SampleLevel/SampleGrad/SampleCompare/SampleCompareLevel/Gather/GatherCompare`, `dpdx/dpdy/fwidth` (grob/fein), `discard`, `@interpolate`, Builtins `vertex_index`, `instance_index`, `position`, `front_facing`, `frag_depth`, `sample_index`, `sample_mask`. Ableitungen und implizite Detailstufe kommen aus dem 2x2-Quad (vier Lanes laufen im Gleichschritt; Hilfs-Lanes am Rand werden mitgerechnet).
- **Rasterizer (Software):** Vertex-Stufe stapelweise (bis 256 Lanes je Aufruf, gleiche Indizes werden nur einmal gerechnet), Zusammenbau fuer Punkte/Linien/Dreiecke/Streifen (mit Primitive-Restart), Beschneidung an den z-Ebenen und an einem Randband, Dreiecke mit festkommagenauer Kantenfunktion (1/256 Pixel, Top-Left-Regel, keine Luecken/Doppeltreffer), perspektivisch korrekte Interpolation (`flat`/`linear`/`perspective`), fruehe Tiefenpruefung wo erlaubt, Streifen von 16 Zeilen werden ueber `par_fuer` auf mehrere Kerne verteilt (Reihenfolge je Pixel bleibt erhalten, Ergebnis bitgleich zu seriell). 4x MSAA mit festen Abtastpositionen und Aufloesung. Texturen liegen als ArrayBuffer im JS-Speicher (Layout `kernel/wgpu.h`), Tiefe als 32-Bit-Gleitkomma (Tiefe16 als unorm16), 43 Texturformate inklusive sRGB, gepackter Formate (rgb10a2, rg11b10ufloat, rgb9e5ufloat) und Ganzzahlformate.
- **Grenzen / Abweichungen:** (Abfragen, `alphaToCoverage` und `unclippedDepth` kamen mit Stufe C) keine Texturkompression, kein `shader-f16`, keine Subgroups, kein Dual-Source-Blending, keine 3D-Texturen als Renderziel, `centroid`/`sample` werden wie Pixelmitte behandelt (ausser `sample_index` => Schattierung je Sample), Linien immer 1 Pixel breit (vereinfachte Raute), `storeOp: 'discard'` laesst den Inhalt stehen, `importExternalTexture` nicht vorhanden. Anisotropie wird angenommen, aber isotrop gefiltert. `textureSample` fuer Float32-Texturen ohne `float32-filterable` wird wie in Chrome beim Bindgruppen-Anlegen abgelehnt.
- **Geschwindigkeit:** Software-Auslegung ohne JIT. Gedacht fuer Demos, Kachel-Renderer, Compute-lastige Seiten mit kleiner Flaeche; ein Vollbild-Fragmentshader mit Textur in 1280x720 braucht grob Sekunden je Bild. Keine Echtzeit-3D-Spiele.
- **Dateien:** `kernel/wgpu.c` (erzeugt aus `wp1.c` Texturformate/Abtastung/Kopien und `wp2.c` Pipeline/Rasterizer; Quellen im Erzeugungsordner `ws/`), `kernel/wgpu.h`, Erweiterungen in `kernel/wgsl.c`/`wgsl.h`, Bruecke `D.wg` Operationen 30-62 in `qjs_dom.c`, JavaScript-Schicht im Vorspann `qjs_prelude.js`. Host-Tests: `tools/wgsltest/lauf.sh` (138 WGSL-Pruefungen), `tools/wgsltest/rlauf.sh` (43 Rasterizer-Pruefungen: Dreieck, Top-Left-Regel, Quad ohne Luecke, Tiefe, Blend, Interpolation, MSAA, Textur+Sampler+discard, Index/Streifen/Restart/Instanzen, Punkte, Linien, Schablone; mit AddressSanitizer), `tools/canvastest/pages/wg3.html` (Ende-zu-Ende: Dreieck, Textur, MSAA+Resolve+Bundle+Indirect, Canvas-Ausgabe, Validierung) und `wg4.html` (Speichertextur, Mips, Vergleichssampler, Mischen, Ableitungen, rgba16float, Kopien, externes Bild, Fehlerfaelle). Alle bestanden, `PAR=4` bitgleich, AddressSanitizer ohne Befund. **Nur auf dem Host getestet, nicht auf dem laufenden System.**

## WebGPU Stufe C: Abfragen, Alpha-to-Coverage, unclippedDepth, modf/frexp (2026-10-31)

- **Neu:** `device.createQuerySet` (`occlusion`, `timestamp`; `GPUQuerySet` mit `type`/`count`/`destroy`), `beginOcclusionQuery`/`endOcclusionQuery` im Render-Pass (`occlusionQuerySet` in der Pass-Beschreibung; Ergebnis = Anzahl der Samples, die Tiefen-/Schablonentest bestehen und nicht verworfen wurden), `timestampWrites` fuer Render- und Compute-Passes, `encoder.resolveQuerySet` (64-Bit-Werte, Ziel braucht `QUERY_RESOLVE`, Versatz Vielfaches von 256). Merkmal `timestamp-query`; Zeitstempel in Nanosekunden auf 100 µs gerundet (wie Chrome), je Schreibvorgang streng wachsend, Werte stammen aus der Ausfuehrung bei `queue.submit` (die Befehle laufen dort nacheinander, die Zahlen sind also echte Wanduhr-Zeit der Software-Ausfuehrung). `multisample.alphaToCoverageEnabled` (4 Samples: Alpha von Ziel 0 waehlt 0 bis 4 Samples mit fester Verteilung, bei 1 Sample Schwelle 0,5). `primitive.unclippedDepth` mit Merkmal `depth-clip-control` (keine Beschneidung an den z-Ebenen, Tiefe wird je Fragment auf 0..1 begrenzt). WGSL `modf` und `frexp` fuer `f32`-Skalare (Ergebnisstrukturen `__modf_result_f32`/`__frexp_result_f32`).
- **Weiterhin nicht vorhanden:** `shader-f16`, Dual-Source-Blending (`dual-source-blending`), Texturkompression (BC/ETC2/ASTC), `importExternalTexture` (Video-Einzelbilder), `modf`/`frexp` fuer Vektoren, Subgroups, `writeTimestamp` innerhalb von Passes (in Chrome nur als Experiment), Pipeline-Statistik-Abfragen.
- **Tests:** `tools/wgsltest/lauf.sh` 145 Pruefungen (7 neue fuer modf/frexp), `rlauf.sh` 43, Seiten `wg3`/`wg4` unveraendert gruen, neue Seite `tools/canvastest/pages/wg5.html` (Okklusion sichtbar/verdeckt/leer, Fehlerfaelle, Zeitstempel in Compute- und Render-Pass, Alpha-to-Coverage 0/0,5/1, unclippedDepth bei z=1,5 und z=-0,5, Merkmalspruefung). **Nur auf dem Host getestet, nicht auf dem laufenden System.**

## WebGL 1.0 (2026-10-31)

- **Umfang:** `getContext('webgl' | 'experimental-webgl', attribute)` auf `<canvas>` und `OffscreenCanvas`; `webgl2` liefert `null` (Seiten fallen meist auf webgl zurueck). Alles selbst geschrieben, ohne Fremdcode: `glsl.c` (GLSL-ES-1.00-Uebersetzer und Baum-Interpreter: Strukturen, Felder, Schleifen, Funktionen, `discard`, alle eingebauten Funktionen inkl. `texture2D/Cube/Lod/Proj`, `dFdx/dFdy/fwidth`), `webgl.c` (Zustand, Puffer, Texturen mit Mip-Ketten, Framebuffer/Renderbuffer, Rasterizer mit perspektivisch korrekter Interpolation, Tiefen-/Schablonentest, Mischen, Beschneiden, Polygon-Offset, Punkte/Linien/Dreiecke, Indexpuffer 8/16/32 Bit), Anbindung ueber `D.gl` (`qjs_dom.c`) und `WebGLRenderingContext` im Vorspann (`qjs_prelude.js`).
- **Erweiterungen:** `OES_vertex_array_object`, `ANGLE_instanced_arrays`, `OES_element_index_uint`, `OES_standard_derivatives`. Texturquellen: Typed Arrays, `<img>`, `<canvas>`, `OffscreenCanvas`, `ImageBitmap`, `ImageData` (mit `UNPACK_FLIP_Y_WEBGL`/`PREMULTIPLY_ALPHA`).
- **Zeichenflaeche:** GL malt in einen eigenen Puffer; erst beim Lesen (Painter, `drawImage`, `toDataURL`, `getImageData`) wird er in die Flaeche kopiert. `preserveDrawingBuffer:false` leert nach der Anzeige beim naechsten Zeichnen/Loeschen, wie im Standard. Groessenaenderung von `width/height` legt die Puffer neu an.
- **Zahlen:** WebGL rechnet mit SSE2-Gleitkomma (wie QuickJS); die Dateien liegen deshalb in der QuickJS-Gruppe des Makefiles. Der restliche Kernel bleibt ohne Gleitkomma.
- **Grenzen:** keine Mehrfachabtastung (`antialias` wird ignoriert), (Stand WebGL 1.0; spaeter durch WebGL 2 ersetzt: Gleitkomma-/Tiefentexturen und Vertex-Texturen gibt es jetzt, `transpose=true` meldet einen Fehler) kein Kontextverlust, Software-Geschwindigkeit (Bildschirm-Aufloesungen mit vielen Dreiecken sind langsam). Host-Tests: `tools/canvastest/pages/gl1.html` (Dreieck, texturierter beleuchteter Wuerfel mit Tiefe/Culling), `gl2.html` (21 Pruefungen: Scissor, Blend, Tiefe, Stencil, Render-in-Textur, Mipmaps, Instancing, VAO, Fehlercodes, Shader-Felder/Strukturen/Schleifen; alle bestanden), `gl4.html` (Zusammenspiel mit 2D/`toDataURL`/Groessenaenderung), `tools/gltest/glsl_test.c`. Nicht auf dem laufenden System getestet.

## Kleine Luecken: SVG-Verweise ueber Grafiken hinweg, Schrift im Inline-SVG (2026-10-31)

- **`<use>`/Verlauf/Muster/Filter in einer anderen `<svg>` derselben Seite:** Ids werden zuerst im eigenen `<svg>` gesucht, dann in der ganzen Seite. Damit gehen die ueblichen Symbolsammlungen (`<svg style="display:none"><symbol id=...>` und weiter unten `<svg><use href="#id"/></svg>`, auch `xlink:href`) und ausgelagerte Verlaeufe. Vorher wurde dabei nichts gezeichnet.
- **Schrift im Inline-`<svg>`:** Schriftgroesse, fett, kursiv und Festbreite des umgebenden HTML (`font-size` am `<svg>` oder von Vorfahren) gelten als Ausgangswert fuer `<text>` (vorher immer 16 px, normal). Die Schriftfamilie selbst wird nicht vererbt (der Stil kennt nur "Festbreite oder nicht").
- **Weiter offen:** CSS-`@keyframes`/`animation`/`transition` auf Elementen innerhalb eines SVG (die SVG-Engine kennt nur SMIL), 3D-Werte in `getComputedStyle`/`DOMMatrix`, `iframe`-`load`-Ereignis, CFF-/`.otf`-Schriften und variable Schriften. Host-Tests: `tools/browsertest/luecke1.html`, `luecke2.html`. Nicht auf dem laufenden System getestet.

## Maler schneller: SSE2 und weniger Rechnung je Pixel (2026-10-31)

- **Neu: `kernel/pixsimd.h`** - Mischen mit SSE2 (4 Pixel je Schritt): konstante Farbe ueber eine Spanne (`px_blend_span`, genutzt von `gx_span`, also alle halbdurchsichtigen Flaechen) und zwei Puffer mit festem Gewicht (`px_mische_puffer`, genutzt beim Zusammensetzen von Deckkraft-Gruppen in `render.c`). Das Ergebnis ist **bitgleich** zur alten Einzelpixel-Rechnung (`(alt*(255-a) + neu*a + 127) / 255`, Host-Test ueber alle Deckkraefte mit Zufallswerten: 0 Abweichungen).
- **Verlaeufe (`gx_verlauf`):** lineare Verlaeufe laufen im Innenstueck jeder Zeile inkrementell (kein Multiplizieren je Pixel); die Eckenabdeckung wird nur noch dort gerechnet, wo die Rundung wirkt; deckende Pixel werden direkt geschrieben.
- **Schatten (`gx_schatten_aussen/innen`):** die weiche Kante kommt aus einer Tabelle je Schatten statt aus Division und Glaettungsfunktion je Pixel; Mischen ohne erneute Beschnittpruefung.
- **Makefile:** `render.c` und `render_gfx.c` werden jetzt mit `-msse2 -mstackrealign` uebersetzt (`KERN_SIMD_SRC`); der Rest des Kernels bleibt ohne SSE. Das ist nur in Task-Kontext zulaessig (der Task-Wechsel sichert den XMM-Zustand, `task.c`) - Zeichnen laeuft dort. `make FAST=0` uebersetzt ohne SSE und faellt auf die gleiche Rechnung einzeln zurueck.
- **Gemessen (Host, 1600x1000, Seite mit 60 Verlaufskarten, Schatten, Rundungen, Deckkraft, Unschaerfe):** Vollzeichnen 45,7 ms -> 24,6 ms (`BENCH=20 sh tools/browsertest/bench.sh bench1.html 1600 1000`). **Alle 42 Testseiten pixelgleich zum Stand davor** (Vergleich der PPM-Ausgaben). Auf dem Zielgeraet nicht gemessen.
- **Noch nicht:** Mehrkern-Malen. Pruefung ergab: der Maler hat gemeinsamen veraenderlichen Zustand (Glyphen-Maskencache `text.c g_cache`, `g_alpha`, `render.c g_blend/g_puffer`, Webschrift-Caches in `wfont.c`, Heap-Aufrufe fuer Gruppenpuffer); ein Streifenmalen der ganzen Seite braeuchte erst eine Aufteilung dieses Zustands je Kern.

## Mehrkern-Gestell `parallel_fuer` (2026-10-31)

- **Was:** `kernel/par.c`/`par.h`: `par_fuer(n, chunk, arbeit, fn, ctx)` verteilt Zeilen-/Spaltenbereiche auf Zusatzkerne. Je Zusatzkern ein Kern-fester Helfer-Task (`task_create_kernel_auf_kern`), der im vorhandenen Warte/Weck-Mechanismus schlaeft (`task_warten_*`/`task_wecken`, IPI). Die Zuteilung geschieht lock-frei ueber einen 64-Bit-Zaehler (Auftragsnummer + naechster Beginn, Compare-and-Swap): ein verspaeteter Helfer kann nie Teile eines neuen Auftrags mit der Funktion des alten ausfuehren. Der Aufrufer arbeitet mit.
- **Regeln fuer die Funktion:** nur eigene Zeilen schreiben, nichts aufrufen, was die Kernel-Sperre nimmt (kein kmalloc, keine Ausgabe, kein VFS, kein Fenstersystem). Der Maler als Ganzes ist NICHT einbezogen (gemeinsamer Zustand, siehe oben).
- **Rueckfall:** seriell im Aufrufer ohne Zusatzkerne, bei zu wenig Arbeit (< 120000 Pixeloperationen), wenn schon ein Auftrag laeuft, und nach einer Zeituebertretung (0,6 s auf einen angefangenen Bereich; dann ist Parallelarbeit bis zum Neustart abgeschaltet). `par_abschalten(1)` ist der Notschalter im Code (noch ohne Oberflaeche).
- **Genutzt von:** Kastenunschaerfe (`filter: blur`, beide Durchgaenge), Transformation/3D-Zusammensetzen (`gruppe_komposit`, je Zielzeile), Deckkraft-Gruppen (`px_mische_puffer`). Naechste Nutzer: WebGL-Rasterung (WebGL 2/WebGPU in Software).
- **Geprueft (Host, echte Threads):** `tools/partest/test.c`: 4000 zufaellige Auftraege (n, chunk, Rechenlast) mit 4 Helfern, jeder Auftrag gleich der seriellen Rechnung (0 Fehler; auch bei nicht-idempotenten "+1 je Element"-Funktionen: jede Einheit genau einmal), Beschleunigung 1,9x auf 2 Host-Kernen; `test2.c`: ein haengender Helfer bringt den Aufrufer nach der Frist zurueck, danach seriell. Alle 42 Browser-Testseiten sind mit `PAR=4` (Host-Threads ueber `tools/browsertest/parstub.c`) pixelgleich zu seriell. **Auf echter Hardware/mit echten Zusatzkernen nicht getestet** - SMP selbst ist laut SMP_STATUS.md das am wenigsten erprobte Fundament.

## Chromium-Abgleich, Etappe 1 (Okt 2026)
Referenz: Blink-IDL-Liste (nur gelesen, kein Code uebernommen). Testseite pruefte 1187 Schnittstellennamen, 340 fehlten.
Neu: DOMPoint/DOMRect/DOMQuad/DOMMatrix (+ReadOnly, WebKitCSSMatrix), getBoundingClientRect liefert DOMRect, crypto.subtle (digest SHA-1/256/384/512, HMAC sign/verify, PBKDF2 deriveBits; AES/RSA/EC -> NotSupportedError), Crypto/SubtleCrypto/CryptoKey,
matchMedia mit echter Auswertung (Breite/Hoehe/Aufloesung/Orientierung/prefers-*), MediaQueryList(+Event), CSS*Rule-Klassen, HTMLMediaElement als Basis von Video/Audio, weitere HTML*Element-Klassen, Attr, DocumentType, DOMImplementation, StaticRange, FormDataEvent/BlobEvent/GamepadEvent u.a.
Noch offen (Auswahl): WebAudio (AudioContext), Clipboard-API, FileSystem Access, IndexedDB-Vollstaendigkeit pruefen, CSSOM-Typed-Values, Navigation API, Service-Worker-Ereignisse, WebCodecs, Gamepad-Daten, Trusted Types.

## Chromium-Abgleich, Etappe 2 (Okt 2026)
Neu: navigator.clipboard (writeText/readText/write/read, ClipboardItem; Anbindung an die System-Zwischenablage, nur Text; Zugriff nur bis 5 s nach Klick/Taste, sonst NotAllowedError), document.execCommand('copy'/'cut') mit copy/cut-Ereignis und DataTransfer,
navigator.userActivation, History mit echten Eintraegen (back/forward/go, popstate, hashchange, SecurityError bei fremder Herkunft, structuredClone fuer state), location.hash bleibt im Dokument,
Navigation API (navigation.navigate/back/forward/traverseTo/reload/updateCurrentEntry, entries, currentEntry, navigate-Ereignis mit intercept(), navigatesuccess/-error, currententrychange, transition),
Trusted Types (Policy-Fabrik, TrustedHTML/Script/ScriptURL, getAttributeType/getPropertyType; keine Erzwingung ueber CSP), Textauswahl in Eingabefeldern (selectionStart/End, setSelectionRange, select, setRangeText; nur JS-Ebene, folgt nicht dem sichtbaren Cursor).
Grenzen: history.back() ueber den ersten Eintrag des Dokuments hinaus tut nichts; ein Hash-Link (<a href="#x">) laedt die Seite weiterhin ueber den Browser neu.

## Chromium-Abgleich, Etappe 3: Web Audio (Okt 2026)
Neu: AudioContext/webkitAudioContext/OfflineAudioContext, AudioBuffer, AudioParam mit voller Automation (setValueAtTime, lineare/exponentielle Rampen, setTarget, setValueCurve, cancel*), Knoten: Oscillator (sine/square/sawtooth/triangle bandbegrenzt, PeriodicWave), Gain, BufferSource (Schleife, playbackRate, detune, Versatz/Dauer), ConstantSource, BiquadFilter (alle 8 Typen, getFrequencyResponse), IIRFilter, Delay, StereoPanner, Panner (equalpower + Abstandsmodelle), AudioListener, DynamicsCompressor, WaveShaper, Convolver, Analyser (FFT, Blackman, Glaettung), ChannelSplitter/Merger, ScriptProcessor, Media*-Knoten, decodeAudioData (WAV PCM 8/16/24/32 + Float, mit Umrechnung auf die Kontext-Rate).
Weg zum Ton: Skript rechnet 128-Frame-Bloecke (gesteuert von einem 15-ms-Zeitgeber), D.wa -> kernel/webaudio.c (Ring + Aufgabe "webaudio") -> audio_open/audio_write (Mischer). Gibt es keinen freien Ausgang, laeuft die Zeit trotzdem weiter und Details zeigt einen Hinweis. Nach 2 s Stille gibt die Aufgabe den Ausgang wieder frei.
Grenzen: kein AudioWorklet (addModule lehnt ab), Panner nur equalpower (kein HRTF), Faltung auf 2048 Samples gekuerzt, decodeAudioData nur WAV (MP3/Ogg/AAC -> EncodingError), createMediaElementSource liefert Stille und schaltet das Element nicht stumm (der Ton eines <video> laeuft weiter ueber den Player), Rechenaufwand im Interpreter: Host ca. 0,3 s je Sekunde Ton bei vier Saegezahn+Filter-Stimmen - auf dem System sind Aussetzer bei vielen Knoten moeglich.
Autoplay: ein AudioContext startet erst nach einer Nutzeraktion (Klick/Taste), sonst bleibt er "suspended" bis resume() nach einer Aktion.

## Chromium-Abgleich, Etappe 4: Audio-Dekodierung und <audio> (Nov 2026)
Neu: kernel/audiodec.c (Datei im Speicher -> PCM) erkennt am Inhalt: Ogg/Opus, WebM (Opus), MP4/M4A (AAC-LC oder Opus), rohes AAC (ADTS), auch mit ID3-Kopf. Nutzt die vorhandenen Dekoder (aac.c, libopus, mp4.c/webm.c). Grenze 32 MB PCM (rund 2,9 Minuten Stereo 48 kHz), danach Fehler "Datei zu lang".
Nicht unterstuetzt (ehrlicher Fehlertext, EncodingError): Ogg Vorbis, FLAC, HE-AAC (SBR), Opus mit mehr als 2 Kanaelen. MP3: siehe Etappe 5. MP4/AAC: die Edit-Liste (Priming) wird nicht ausgewertet, am Anfang kann deshalb etwas Stille stehen.
decodeAudioData: WAV im Skript, alles andere ueber D.dekod -> audiodec.c. Host-Test: tools/audiodectest/lauf.sh datei (vergleicht mit ffmpeg: Opus/AAC/WebM stimmen in Frequenz und Pegel).
<audio> / new Audio(): Dateien (http, blob:) werden per fetch geholt, dekodiert und ueber Web Audio abgespielt: play/pause/currentTime/duration/volume/muted/loop/playbackRate, Ereignisse (loadedmetadata, canplay, play, playing, pause, ended, timeupdate, volumechange, seeked, error), Autoplay erst nach Nutzeraktion. MediaSource-Elemente bleiben beim Videoplayer. Grenze: fetch-Puffer 2 MB (groessere Dateien melden Fehler), ganze Datei wird vor dem Start dekodiert.

## Chromium-Abgleich, Etappe 5: MP3-Dekoder (Nov 2026)
Neu: kernel/mpa.c (+ mpa.h, mpa_tab.h) - MP3 (MPEG-1/2/2.5 Layer III) komplett im Browser, damit `decodeAudioData` und `<audio>` auch MP3 spielen (`canPlayType('audio/mpeg')` = "probably"). Der Dekoder-Code ist selbst geschrieben nach der Norm (Huffman-Baeume, Requantisierung, M/S- und Intensity-Stereo, Antialias, IMDCT mit Lang-/Start-/Kurz-/Stopp-Fenstern, Polyphasen-Synthese). Die Zahlentabellen (Huffman-Codes, Skalenfaktorbaender, Synthesefenster) sind Normdaten; sie wurden aus einer gemeinfreien Referenz (minimp3, CC0) gelesen, in Baumform umgerechnet und geprueft (alle Codes vollstaendig; Fenster per Perfect-Reconstruction-Test).
- Unterstuetzt: 8-48 kHz, Mono/Stereo/Joint/Dual, CBR/VBR/ABR, Bit-Reservoir, ID3v2-Kopf, Xing/Info/VBRI-Rahmen (kein Ton), LAME-Kopf (Encoder-Verzoegerung und Auffuellung werden wie in Chromium abgeschnitten, Laenge stimmt mit ffmpeg bis auf das Sample).
- Nicht unterstuetzt: Layer I/II, Freiformat (Bitrate 0), Wechsel von Abtastrate/Kanalzahl mitten in der Datei (solche Rahmen werden uebersprungen). Kaputte Rahmen werden als Stille ausgegeben.
- Geprueft (Host, gegen ffmpeg-Dekodierung, Abstand 66-70 dB = Rundungsgrenze): LAME CBR/VBR, Shine, 44,1/48/32/24/22,05/16/11,025/8 kHz, Mono/Stereo, Joint-Stereo, reines L/R, 16-320 kbit/s, Kurzblock-Faelle (Klicks), mit und ohne Xing, mit ID3. Fuzz-Test (120 verfaelschte/abgeschnittene Dateien) unter AddressSanitizer/UBSan ohne Fund.
- NICHT mit Dateien geprueft (kein Encoder dafuer vorhanden): Intensity-Stereo, gemischte Bloecke (mixed_block_flag), Skalenfaktor-Wiederverwendung (scfsi) - nach der Norm geschrieben, aber ohne Gegenprobe.
- Grenzen wie bei den anderen Formaten: `fetch`-Puffer 2 MB (also nur kurze MP3), 32 MB PCM (rund 2,9 Minuten Stereo 48 kHz). Rechenzeit auf dem echten System unbekannt (Gleitkomma, ohne SIMD-Feinschliff; Host: weit ueber Echtzeit).
- Host-Test: `tools/audiodectest/lauf.sh datei.mp3 aus.raw`; Zwischenwerte mit `EXTRA=-DMPA_DEBUG`.

## Chromium-Abgleich, Runde 6: Dateisystemzugriff (Nov 2026)
Neu: kernel/dateizugriff.c/.h (Kernel-Dienste), kernel/fsa.inc.js (im Vorspann), Dialog-Modus "Ordner auswaehlen" in dialog.c.
- Web-API: `showOpenFilePicker`, `showSaveFilePicker`, `showDirectoryPicker`; `FileSystemHandle`/`FileSystemFileHandle` (getFile, createWritable mit keepExistingData, isSameEntry, queryPermission/requestPermission = "granted"), `FileSystemDirectoryHandle` (entries/keys/values/for await, getFileHandle/getDirectoryHandle mit create, removeEntry mit recursive, resolve), `FileSystemWritableFileStream` (write mit String/Puffer/Blob/WriteParams, seek, truncate, close schreibt die Datei).
- `navigator.storage.getDirectory()` (OPFS), `estimate()`; `<input type=file>`: Klick bzw. Klick auf zugehoeriges `<label>` oeffnet den Dateidialog, `files` (FileList), `value` (C:\fakepath\name), Ereignisse input/change, Wert leeren; `FormData` und `multipart/form-data` nehmen Dateien binaersicher mit.
- Sicherheit: Picker ohne Benutzeraktion (5 s) -> SecurityError; Abbrechen -> AbortError; Namen mit "..", "/", "\", ":" oder leer -> TypeError; Fehlercodes NotFoundError, TypeMismatchError, InvalidModificationError.
- Grenzen: Open-Picker liefert genau eine Datei (kein multiple), ganze Datei wird gelesen (bis 64 MB), OPFS nur im Arbeitsspeicher und nur fuer die Lebensdauer der Seite, `createSyncAccessHandle` -> NotSupportedError, keine Worker, kein Drag&Drop, Dialog zeigt hoechstens 48 Eintraege. Speichern-Picker legt die Datei beim Auswaehlen an (wie Chromium).
- Nur auf dem Host geprueft (tools/canvastest/pages/fsa1.html, 34 Pruefungen; Regression gap1/gap2/gap2b/wa3 gruen), nicht auf dem laufenden System.

## Fehlerabgleich Microsoft-Startseite (Nov 2026)
Aus der gespeicherten Seite (index.html plus mitgelieferte CSS/JS) im Host-Test nachgebaut (tools/canvastest/pages/ms2.html, alle mitgelieferten Dateien eingebettet).
- Behoben: `<button>` mit height/min-height groesser als der Inhalt zeigte den Text oben; jetzt senkrecht zentriert wie in Chromium (Cookie-Banner Annehmen/Ablehnen/Cookies verwalten). Test: tools/canvastest/pages/btn1.html.
- Die mitgelieferten Skripte (httpclient, exp-cookiecomp, reimaginesharedhead/-body, Footnotes, Clarity, micro) laufen im Host-Test ohne Fehler.
- Nicht reproduzierbar: die Reimagine-Webkomponenten (reimagine-*, Module index-*.js) fehlen im Upload; entry.js importiert ./index-BoAUqyYg.js. Daher sind scrollWidth/tag.const-Fehler damit noch nicht nachgestellt.
- Test-Harness: tools/canvastest/main.c wandelt jetzt wie der Browser UTF-8 nach Latin-1 (ROH=1 schaltet das ab). Schriftsymbole aus einer Icon-Schrift (Private-Use-Zeichen) werden nicht gezeichnet.

## Lokal gespeicherte Seiten (Nov 2026)
Ursache-Suche "Seite mit Ordner heruntergeladen -> weisse Seite": Auf dem Host laesst sich die Groesse der Microsoft-Seite (266 KB HTML, 447 KB Stylesheet, 1073 Tags) nicht als Ursache nachweisen (Aufbau unter 0,5 s). Gefunden wurden stattdessen Luecken im Ladeweg fuer lokale Dateien (browser_datei_laden):
- Behoben: `<link rel=stylesheet>` wurde fuer lokale Seiten gar nicht geladen (nur Netzseiten); jetzt aus dem Ordner der Seite (nur wenn die Seite selbst lokal ist, nie von einer Netzseite aus).
- Behoben: lokale HTML-Dateien wurden nicht von UTF-8 nach Latin-1 umgewandelt.
- Behoben: hoechstens 10 Stylesheets je Seite -> 32.
- Behoben (Runde danach): ES-Module bei lokalen Seiten. Modulnamen sind aufgeloeste Dateipfade; `import "./x.js"` / `from "../y.js"` werden gegen den Ordner des importierenden Moduls aufgeloest und beim Import aus dem Dateisystem gelesen (browser_modul_holen, Flag browser_modul_lokal; qjs_dom.c modul_normalisieren nutzt den Aufloeser auch fuer lokale Basisadressen). Gilt nur waehrend des Seitenstarts, wie bei lokalen klassischen Skripten.
- Behoben: lokale Pfadaufloesung kennt jetzt "./", "../", '/' und '\\' gemischt, %XX (z. B. %20) sowie ?Abfrage/#Marke (browser_pfad_normal, browser_lokal_pfad); file://-Adressen werden dabei wie Pfade behandelt. Der Aufloeser ist auf dem Host getestet, der Rest nur gebaut, nicht auf dem laufenden System geprueft (browser.c ist nicht im Host-Test).
- Weiter offen: Skripte, die lokal erst nach dem Seitenstart per createElement('script') nachgeladen werden.

## Chromium-Abgleich, Runde 7: Startschnittstellen (Nov 2026)
Ziel: Schnittstellen, deren Fehlen Seiten schon beim Start abbrechen laesst. Alles im Vorspann (kernel/web7a.inc.js, web7b.inc.js, web7c.inc.js, eingespleisst in kernel/qjs_prelude.js vor `D.setprotos`). Nur auf dem Host geprueft (tools/canvastest/pages/web7a.html, web7b.html, web7c.html; mit `RELAYOUT=1` laeuft zwischen den Zeitgebern ein Layoutdurchlauf), nicht auf dem laufenden System.
- **7a Kleinigkeiten:** crossOriginIsolated, opener, external, reportError, AbortSignal.timeout/any, scheduler (postTask/yield), TaskController/TaskSignal, VisualViewport, Element.checkVisibility, Intl.Segmenter/DisplayNames/Locale/getCanonicalLocales/supportedValuesOf. Touch/TouchList.
- **7a Geraete-Abfragen (ehrlich "nicht verfuegbar"):** navigator.permissions (Status "denied"), Notification (permission "denied", Konstruktor meldet "error"), geolocation (Fehler 1), userAgentData, connection, deviceMemory, mediaSession/MediaMetadata, plugins/mimeTypes (leer), getBattery (voll/laedt), vibrate (false), getGamepads (4 leere Plaetze).
- **7a Messung:** PerformanceEntry/Mark/Measure/ResourceTiming/NavigationTiming/PaintTiming, echter PerformanceObserver (buffered, takeRecords, supportedEntryTypes), performance.mark/measure/getEntries*/clear*/memory/eventCounts. Navigation- und Malen-Eintrag werden beim Laden angelegt; `__perfRessource(url, art, start, status, groesse)` ist die Meldestelle fuer Ressourcen (fetch/XHR noch nicht angeschlossen).
- **7b Speicher:** indexedDB (nur im Arbeitsspeicher, geht mit der Seite verloren; Fabrik, Datenbank, Transaktion mit Zurueckrollen bei Abbruch/Fehler, Objektspeicher mit keyPath/autoIncrement, Indizes unique/multiEntry, Cursor in allen vier Richtungen, KeyRange, Versionswechsel), caches (CacheStorage/Cache), BroadcastChannel (nur innerhalb derselben Seite, nicht zwischen Workern), navigator.locks, cookieStore (ueber document.cookie), CompressionStream/DecompressionStream (deflate, deflate-raw, gzip; rein in JavaScript, Strom wird erst beim Schliessen verarbeitet).
- **7b Aenderung am Kern:** `__tick` fuehrt Zeitgeber, die waehrend desselben Durchlaufs neu angelegt werden, erst beim naechsten Aufruf aus, damit zwischen zwei Aufgaben die Microtasks laufen (wie im Browser). TransformStream meldet Fehler aus transform/flush jetzt an den lesenden Strom.
- **7c getComputedStyle** liefert jetzt echte Werte aus dem Stil des letzten Layoutdurchlaufs (neue Operation `D.cstil` / `dn_cstil` in js_dom.c: display, position, Farben, Masse, Abstaende, Rahmen, Schrift, Flex u. a., dazu benutzerdefinierte `--var`); vorher gab es nur Inline-Stile. Nicht abgedeckt Eigenschaften fallen auf den Inline-Stil zurueck; Pseudoelemente liefern leere Werte.
- **7c Stilblaetter:** CSSStyleSheet mit echten Regeln (cssRules, insertRule/deleteRule, Medien-/Keyframes-/Font-Face-Regeln), `style.sheet`, `document.styleSheets` (nur `<style>`/`<link>`; Regeln von `<link>`-Blaettern sind nicht lesbar), document.adoptedStyleSheets (als verstecktes `<style data-w95-adopted>`), Aenderungen eines Blattes wirken auf alle Besitzer. Neue Selektoren: `:modal`, `:popover-open`, `:open`, `:fullscreen` (und in `matches()`/`querySelector` jetzt alle Zustandsklassen ueber die volle Stilmaschine).
- **7c Bedienung:** `<dialog>` (show/showModal/close/requestClose, returnValue, Esc, `<form method=dialog>`), Popover (showPopover/hidePopover/togglePopover, popovertarget, beforetoggle/toggle, Klick ausserhalb und Esc schliessen), Vollbild (Element wird ueber die Seite gelegt; kein echtes Vollbildfenster; nur mit Benutzeraktion), setPointerCapture (Schnittstelle und Ereignisse; die Zielwahl der Zeigerereignisse aendert sich nicht), requestPointerLock lehnt ehrlich ab (pointerlockerror).
- **7c Sonstiges:** ElementInternals (ARIA-Felder, states, setValidity/validity, setFormValue), CSS.registerProperty (nur Verzeichnis, wirkt nicht auf den Stil), CSS.highlights/Highlight (kein Malen), CSS Typed OM Grundlagen (CSSUnitValue/KeywordValue, CSS.px usw., attributeStyleMap, computedStyleMap), FontFace/document.fonts (nur Schnittstelle: die Schrift wird nicht nachgeladen).
- Weiter offen aus der Liste: getUserMedia/MediaStream/MediaRecorder, WebRTC, WebCodecs, WebTransport, WebAuthn, Payment Request, Speech, SharedWorker, XPath/XSLT, View Transitions, Scroll-Timelines, FontFace-Laden, Zeigersperre, Highlight-Malen, echte Berechtigungsabfragen und Standort.

## Systemzeiger (Nov 2026)
Der Mauszeiger kennt jetzt 14 Formen wie Windows 95/98: Normale Auswahl, Groesse horizontal/vertikal/diagonal 1+2, Hilfeauswahl, Hintergrundaktivitaet (Pfeil mit Sanduhr), Ausgelastet (Sanduhr), Genauigkeitsauswahl (Fadenkreuz), Textauswahl, Nicht verfuegbar, Verschieben, Alternativauswahl, Verweisauswahl (Hand). Nicht dabei: Handschrift. Jede Form hat einen eigenen Hotspot (Fadenkreuz, Text, Verschieben usw. zielen mit der Mitte); alle folgen der Zeigergroesse und dem Schatten aus der Systemsteuerung (Maus). Das Maus-Fenster zeigt oben rechts eine Vorschau aller Formen (bis 2-fach). Beim Bildschirmfoto zeigt der Zeiger das Fadenkreuz. Verdrahtet: Fensterraender (wie bisher), Verweise im Browser (Hand). Die uebrigen Formen sind per `cursor_form_setzen()` verfuegbar, aber noch nicht an Programme/Ladezustaende angeschlossen. Nur gebaut und als Bitmap am Host geprueft, nicht auf dem laufenden System.

## Systemzeiger: Verdrahtung

- Neues Zeigerregister in `widgets.c` (`wg_zeiger_bereich`, `wg_zeiger_form`): Programme melden beim Zeichnen Rechtecke samt Zeigerform an; das Fenstersystem (`wm_handle_mouse`) fragt es im Innenbereich ab. Die Bereiche eines Fensters werden bei jedem Neuzeichnen neu aufgebaut; später gemeldete Bereiche haben Vorrang.
- I-Balken: jedes `wg_textfeld_zeichnen` (alle Dialoge, Adressleiste), Editor, WordPad (unter der Werkzeugleiste), Terminal, Paint-Textwerkzeug, Eingabefelder auf Webseiten (`form_ist_texteingabe`).
- Fadenkreuz: Paint-Leinwand (Bildschirmfoto wie zuvor).
- Pfeil mit Sanduhr: Browser beim Laden/Seitenaufbau (nicht über Verweisen), ScanDisk, Defragmentierer, Virenscan, WLAN-Aufgaben, Netzwerk (DHCP/Prüfung/Erneuern).
- Nicht verfügbar: Fenster außerhalb eines geöffneten modalen Fensters.
- Benutzerraum-Programme: neuer Systemaufruf `SYS_WIN_ZEIGER` (106); `w95lib` meldet bei jeder Mausbewegung die Form des unter dem Zeiger angemeldeten Bereichs (Textfelder aus `widgets.c` melden sich selbst an). Der Kernel merkt sich die Form je Fenster.
- CSS `cursor` (Wert, auch Liste mit Rückfall; Bilder werden nicht geladen) wird ausgewertet, geerbt und ist über `getComputedStyle` lesbar. `help` → Hilfe-Zeiger, `alias/copy/context-menu` → Alternativ-Zeiger, `move/grab` → Vierfachpfeil, `not-allowed` → nicht verfügbar, `none` → Pfeil.
- Seitentext im Browser: I-Balken über Elementen mit eigenem Text (Näherung, kein Zeichen-genauer Treffer); Schaltflächen und Auswahlfelder behalten den Pfeil.
- Sanduhr (blockierende Arbeit, sofort sichtbar): Programm installieren, Update suchen/einspielen, Sicherung erstellen/wiederherstellen, Einfügen im Explorer, Löschen/Papierkorb-Leeren. Pfeil mit Sanduhr zusätzlich bei laufendem Download.
- Vierfachpfeil beim Ziehen von Desktop-Symbolen.
- Hauptschleife prüft die Zeigerform auch ohne Mausbewegung (`wm_zeiger_auffrischen`), z. B. wenn ein Ladevorgang endet.
- Hilfe-/Alternativ-Zeiger sind nur über CSS `cursor` erreichbar; im Betriebssystem selbst gibt es dafür keine Stelle (keine „Was ist das?“-Hilfe).
- Offen: CSS-`cursor`-Bilder (`url(...)`), Zeichen-genaue Textfläche. Nur auf dem Host gebaut, nicht auf dem laufenden System getestet.

### Zeiger in Benutzerraum-/installierten Programmen
- `w95lib`: `zeiger_bereich(x, y, w, h, ZG_…)` für Programme ohne Widgets (eigene Text- und Zeichenflächen); Programme mit `wg_textfeld_zeichnen` melden sich automatisch.
- Angeschlossen: Notepad, Mini-C-Editor, E-Mail-Felder, Textverarbeitung (Text-I-Balken); Ebenen und CAD (Fadenkreuz); Bildbetrachter (Hand, Bild ziehbar).
- Nicht angeschlossen: Programme, die über die Mini-C-Laufzeit (`mcrt`) laufen, und übrige Programme mit eigenen Eingabeflächen (Tabelle, Hex, Plotter, Regedit …).

### Zeiger: alle Programme (Stand 5.11.)
- Mini-C: neuer Befehl `cursor(form)` setzt die Zeigerform über dem Grafikfenster (0 Pfeil, 5 Hilfe, 6 Pfeil+Sanduhr, 7 Sanduhr, 8 Fadenkreuz, 9 Text, 10 nicht verfügbar, 11 Verschieben, 13 Hand). Bytecode bleibt kompatibel (neuer Befehl ganz hinten).
- I-Balken: Tabelle (Formelzeile), Hex-Editor, Plotter (Funktionsfelder), Regedit-Felder, Gruppenrichtlinien-Zahlenfelder, Kalender-Eingabe, PDF-Seite, Dateidialog (Ordner-/Namensfeld).
- Fadenkreuz: Tabelle (Zellen), Plotter (Diagramm), Kommandant und Ameisen (Karte).
- Hand: Schach (Brett), Sudoku, Solitaire (Karten).
- Pfeil bleibt bewusst: Rechner, Wissenschaftlicher Rechner, Minesweeper, Spiele mit Tastensteuerung, Kamera, Video, Rekorder, Remote, Archiv.
- Wichtig für Updates: Benutzerprogramme (`*.ELF`) liegen im Abbild unter `Programme\`, nicht im Kernel. Ein Update braucht `KERNEL.BIN` + `KERNEL.SUM` + die `.ELF`-Dateien.

## Web: Anker-Navigation ohne Neuladen, lokale Skripte, Ressourcen-Zeiten (Stand 5.11.)
- Reine Fragment-Wechsel (Linkklick, Zurück/Vor, location.href/assign/replace/hash) laden die Seite nicht neu; Sprung zum Anker (id/name) nativ, hashchange/popstate im JS.
- Lokale Seiten: dynamisch nachgeladene Skripte/Module (import, createElement('script')) über D.aufl/D.lokaltext – gebaut, im Host-Test nicht prüfbar (data:-fetch fehlt im Harness).
- fetch/XMLHttpRequest melden Abschluss an performance.getEntriesByType('resource') (initiatorType fetch/xmlhttprequest, Dauer, Größe).
- Host-getestet: hash1, web7a/b/c, gap2. Nicht auf laufendem System geprüft.
- Offen: Webfehler Microsoft/DuckDuckGo/Gemini/YouTube/clarity.ms – Logs/HTML müssen neu geschickt werden.

## FontFace: echtes Laden (Stand 5.11.)
- new FontFace(name, ArrayBuffer/TypedArray) und FontFace.load() (url(...) per fetch) übergeben die Daten über D.schrift an wf_registrieren (TrueType/WOFF1/WOFF2); nicht lesbar → Status error, SyntaxError; Gewicht/kursiv bestimmen den Schnitt. Nach Registrierung wird neu gelayoutet.
- Host-getestet: ff1 (Breite ändert sich, ungültige Daten → SyntaxError). Nicht auf laufendem System geprüft.
- Grenzen: nur Schnitte normal/fett/kursiv, keine CFF-Schriften, FontFace.display/unicodeRange werden bei JS-Schriften nicht ausgewertet.

## Kamera und Mikrofon im Browser (Stand 5.11.)
- Neu: kernel/medienzugriff.c/h. navigator.mediaDevices (nur sicherer Kontext, sonst undefined wie in Chrome): getUserMedia, enumerateDevices, getSupportedConstraints; getDisplayMedia → NotSupportedError. Altes navigator.getUserMedia/webkitGetUserMedia.
- Rückfrage: Systemfenster „Kamera und Mikrofon“ mit Erlauben/Blockieren (Schließen = Blockieren). Die Entscheidung gilt nur bis zum Seitenende; Geräte werden dann geschlossen. Permissions-API: camera/microphone = prompt → granted/denied.
- Kamera: erste UVC-Kamera, Modus nahe der Wunschgröße (max. 1280x720; MJPEG bevorzugt, YUY2 möglich); MJPEG ohne DHT wird ergänzt (browserbild_mjpeg_argb). Mikrofon: Audio-Eingang, 16 Bit mono (48000/44100/16000 Hz).
- MediaStream, MediaStreamTrack (enabled, stop, clone, getSettings …), ImageCapture (grabFrame, takePhoto als PNG), <video>.srcObject (videoWidth/Height, drawImage(video), createImageBitmap(video), requestVideoFrameCallback), createMediaStreamSource (Web Audio), MediaRecorder (nur Ton, audio/wav).
- Ehrliche Grenzen: <video> zeigt das Kamerabild nicht selbst (nur über Canvas); MediaRecorder hat keinen Video-Encoder (Strom mit Video ohne mimeType audio/… → NotSupportedError); keine Auswahl mehrerer Kameras, keine echten Constraints (nur Wunschgröße), kein captureStream, keine Echo-/Rauschunterdrückung.
- Host-getestet mit Testkamera/-mikrofon (medien1, medien2: Blockieren, kein Gerät, unsicherer Kontext). Mit echter Kamera/Mikrofon nicht geprüft.

## Textbearbeitung, Zwischenablage, Menüs (Stand 5.11., Teil 1)
- Textfelder (widgets.c, damit alle Kernel-Dialoge, Adressleiste und Benutzerprogramme mit wg_textfeld): Markierung dunkelblau/weiße Schrift, Pfeile (Strg = wortweise), Pos1/Ende, Entf, Umschalt+Bewegung markiert, Strg+A/C/X/V, Maus: Klick setzt Schreibmarke, Ziehen markiert, Doppelklick = Wort, Dreifachklick = alles. Kennwortfelder kopieren/schneiden nie.
- Systemweite Zwischenablage für Benutzerprogramme: SYS_ZW_SETZEN/SYS_ZW_LESEN (220/221), w95lib: zwischenablage_text_setzen/lesen. Textfelder und Editor nutzen sie; dieselbe Ablage wie Explorer/Paint/Browser.
- Menüs (wm.c): Eintrag unter dem Zeiger ist dunkelblau (Kontextmenüs, Menüleisten, Untermenüs); bei Auswahl leuchtet er wie in Windows 95 kurz auf (an – aus – an), dann schließt das Menü und die Aktion läuft.
- Editor (Notepad): echte Schreibmarke, Markierung, Pfeile inkl. Auf/Ab, Pos1/Ende, Entf, Maus (Klick/Ziehen/Umschalt-Klick), Strg+A/C/X/V auf der Markierung (textedit.c).
- NOCH NICHT angeschlossen (nächste Runden): WordPad (Attribute je Zeichen), Eingabefelder in Webseiten (formular.c), Shell/Konsole, Tabelle, Hex-Editor, Regedit und andere Programme mit eigenen Eingabeflächen, Mini-C-Programme, Menüs außerhalb von wm.c (Startmenü).
- Host-getestet: Textfeld- und Editor-Logik (Markieren, Kopieren, Ausschneiden, Einfügen, Pfeile). Das Zeichnen, die Maus und das Aufleuchten sind nur gebaut, nicht auf dem laufenden System gesehen.

## Textbearbeitung, Zwischenablage, Menüs (Teil 2)
- WordPad: Schreibmarke, dunkelblaue Markierung, Pfeile/Pos1/Ende/Entf, Maus (Klick, Ziehen, Umschalt+Klick), Strg+A/C/X/V (Klartext über die systemweite Ablage; eingefügter Text bekommt die Formatierung der Werkzeugleiste).
- Notepad (Benutzerprogramm): gleiche Bearbeitung über kernel/textedit.c; 8 KB Text, Bildlauf nach der Schreibmarke.
- Webseiten-Eingabefelder (formular.c): Markierung (Tastatur, Maus ziehen, Doppelklick = Wort, Dreifachklick = alles, Umschalt+Klick), Strg+A/C/X/V, Pfeile inkl. Auf/Ab im Textbereich, Strg+Pfeil = Wortsprung; Kennwortfelder nie kopierbar/ausschneidbar. Markierung von Seitentext (kein Eingabefeld) fehlt noch.
- Systemweite Ablage angeschlossen: Textverarbeitung (formatiert intern, Klartext extern), MiniC, Hex-Editor (als Hex-Text), Konsole (Strg+V fügt die erste Zeile ein, Strg+C kopiert die Eingabezeile).
- Konsole: Ausgabe mit der Maus markieren (dunkelblau, Umschalt+Klick erweitert), Strg+C kopiert die Markierung (Zeilenenden ohne Leerraum), sonst die Eingabezeile.
- Tabelle: Zellbereich markieren (Ziehen, Umschalt+Pfeile/Klick, Strg+A), Strg+C/X/V als Tabulator-/Zeilen-Text über die Systemablage; Entf leert den Bereich. Eingefügte Formeln behalten ihre Bezüge (werden nicht verschoben).
- Startmenü: Eintrag unter dem Zeiger dunkelblau, Auswahl leuchtet kurz auf (alle drei Ebenen), danach läuft die Aktion.
- Seitentext im Browser: Markieren mit der Maus (Ziehen, Umschalt+Klick), Strg+A, Strg+C (Textknoten tragen sel_von/sel_bis, text_malen malt dunkelblau/weiß; Reihenfolge = flacher DOM-Baum). Grenzen: Text in eigenen Bildlaufbereichen wird an der Layoutposition gesucht (ohne Bildlauf-Versatz); ein Klick auf einen Link navigiert sofort, Ziehen beginnt dort nicht; kein Doppel-/Dreifachklick auf Seitentext; Lücken zwischen Fragmenten sind nicht blau hinterlegt.
- E-Mail: Markierung in allen Feldern und im Textkörper (Umschalt+Pfeile/Klick, Strg+A/C/X/V; Kennwortfeld nie kopierbar). Regedit: Strg+C/X/V im Eingabefeld (ganzes Feld).
- Hosttests (tools/canvastest): SEL="x0,y0,x1,y1" (Seitentext-Auswahl + Text), FORMTEST=1 (Eingabefeld-Tasten).

## Anfrage-Aufzeichnung, window.open, target=_blank, Payment Request (2026-11-08)
- **Anfrage-Aufzeichnung ("Details >>"):** `kernel/http.c` merkt sich die letzten 18 Anfragen (jede Weiterleitungsstufe einzeln): Methode, vollstaendige Adresse, gesendete Bytes, Statuscode oder "Fehler"/"keine Antwort". Sie steht im Details-Feld unter "Anfragen (zuletzt)". Das Feld bricht lange Zeilen jetzt um (bis 14 Zeilen sichtbar) statt sie bei 98 Zeichen abzuschneiden. Zweck: den Gmail-404 beim Passwortschritt finden (E-Mail eingeben, Passwort, "Anmelden", dann 404). Chromium liess sich in der Sandbox nicht gegen Googles Anmeldung aufzeichnen (die Seite bleibt bei "Wird geladen...").
- **window.open:** oeffnet die Adresse in einem neuen Tab (`D.tab` -> `jsd_neuer_tab` -> `browser_tab_mit_adresse`); sind schon 6 Tabs offen, gilt der aktuelle Tab. Rueckgabe ist ein Platzhalterfenster (`closed`, `close()`, `focus()`, `postMessage()` ohne Wirkung, `opener` null). **Luecke:** es gibt nur eine laufende Seite mit Skripten; der Ausgangs-Tab wird beim Zurueckwechseln neu geladen. Pop-up-Ablaeufe, die per `window.opener`/`postMessage` zuruecklaufen (PayPal-Fenster), funktionieren deshalb nicht.
- **target=_blank:** Links mit `target="_blank"` oeffnen in einem neuen Tab (Formulare mit `target` noch nicht).
- **Payment Request:** `PaymentRequest` (Pruefung der Argumente wie in Chromium, `id`, `canMakePayment()`/`hasEnrolledInstrument()` = false, `show()` lehnt mit `NotSupportedError` ab, `abort()`), `PaymentResponse`, `PaymentRequestUpdateEvent`, `PaymentMethodChangeEvent`. Es gibt keine Zahlungsmittel im System; Shops weichen damit auf ihr eigenes Formular aus. Auf dem Host-Rechner mit Node getestet (Argumentpruefung, false/NotSupportedError); im Browser des Systems nicht.
- **Noch offen fuer Kaeufe:** Skripte und bedienbare Formulare in iframes (Kartenfelder von Zahlungsanbietern). Dafuer braucht jeder Frame eine eigene JavaScript-Umgebung (eigenes `window`/`document`, Herkunft, `postMessage` zwischen Frames); heute gibt es genau eine Umgebung je Seite und Frames sind Schattenbaeume ohne Skripte. Das ist ein eigenes, grosses Vorhaben.
- Nicht auf dem laufenden System getestet (Kernel baut fehlerfrei).

## Skripte und Formulare in eingebetteten Seiten (iframe) (2026-11-12)
- **Eigene Laufzeit je Frame:** Ein `<iframe>` der obersten Ebene, dessen Inhalt `<script>` enthaelt, bekommt eine eigene QuickJS-Laufzeit mit eigenem Vorspann (`kernel/qjs_dom.c`, "Frames mit eigenen Skripten"). `document` ist ein Dokument-Objekt ueber der Schattenwurzel des Frames, `location`, Cookies, `localStorage` und relative Adressen (`fetch`, XHR, Skripte) gelten fuer die Adresse des Frames. Hoechstens 4 solche Frames je Seite, 32 MB Speichergrenze je Frame. Frames ohne Skripte und Seiten ohne iframes laufen durch den bisherigen Code.
- **Wechsel der Umgebung:** Gerechnet wird immer nur in einer Umgebung. `env_ein`/`env_aus` tauschen den Zustand der Engine (`S`), den Zustand von `js_dom.c` (`dn_zust_*`: Dokument, Adresse, Navigation), die Promise-Liste und die Seitenadresse. Meldungen aus Frames stehen mit `[Frame ...]` hinter "Details >>".
- **Trennung:** Die Seite sieht den Inhalt eines solchen Frames nicht (`contentDocument` = null, `contentWindow.document` wirft SecurityError), der Frame sieht die Seite nicht. `window.parent`/`top` im Frame sind Stellvertreter: `postMessage` und `top.location.href = ...` (Navigation der ganzen Seite) gehen, alles andere wirft SecurityError.
- **postMessage:** Seite -> Frame ueber `iframe.contentWindow.postMessage`, Frame -> Seite ueber `parent.postMessage`, Antwort ueber `event.source.postMessage`. Daten werden kopiert (wie bei Web Workern), `event.origin` ist die Herkunft des Absenders, `targetOrigin` wird beim Empfaenger gegen dessen Herkunft geprueft (passt sie nicht, wird die Nachricht verworfen). Frame <-> Frame direkt geht nicht.
- **Bedienung:** Klicks, Tasten, Fokus, Eingabefelder und `submit` im Frame gehen an die Laufzeit des Frames (Treffertest ueber den flachen Baum: `jsd_element_an`, `form_treffer`, Tab-Reihenfolge).
- **Navigation im Frame:** Link im Frame, Formular im Frame (GET und POST, mit `Origin` und `Referer` des Frames) und `location = ...` im Frame laden nur den Frame neu (`browser_frame_navigieren`, Abruf ueber die Netz-Warteschlange im Hintergrund); `target="_top"`/`"_parent"` laedt die ganze Seite, `target="_blank"` einen neuen Tab. Die Laufzeit des alten Inhalts endet, die des neuen startet.
- **Fehler bleiben im Frame:** Skriptfehler, Zeitlimit und Absturz der Engine betreffen nur den Frame; nach dem dritten Abbruch wegen Zeitlimit wird JavaScript in diesem Frame beendet. Entfernt ein Skript der Seite das `<iframe>`, wird die Laufzeit vom Baum geloest (`html_schatten_haken`).
- **sandbox:** Ein `<iframe sandbox>` ohne `allow-scripts` bekommt keine Laufzeit.
- **Schalter:** Ansicht > "Skripte in eingebetteten Seiten ausschalten/einschalten" (`jsd_frames_erlaubt`, Standard: an; gilt bis zum Neustart). Aus = Verhalten wie vorher.
- **Nicht gebaut:** Laufzeit fuer Frames in Frames (zweite Ebene bleibt ohne Skripte); Web Worker, Service Worker im Frame; `window.open`-Fenster mit `opener`/`postMessage`; benannte Ziele (`target="name"`) gelten als der eigene Frame; Zurueck/Vorwaerts innerhalb eines Frames; `<style>`, die ein Frame-Skript nachtraeglich einfuegt, wirken nicht; ein Endlos-Skript im Frame haelt den Seitenaufbau bis zum Zeitlimit (6 s) auf.
- **Getestet in QEMU** (lokaler Testserver, zwei Herkuenfte): Frame-Skript, Timer, `fetch` relativ zum Frame, postMessage in beide Richtungen mit Herkunft, Knopf/Eingabe/`onsubmit` im Frame, POST-Formular im Frame (Ergebnis im Frame, Skript darin laeuft), Link im Frame, `top.location`, Schalter aus/an, Endlosschleife und Skriptfehler im Frame bei weiterlaufender Seite, Entfernen des iframes per Skript. Nicht getestet: echte Zahlungsseiten (Stripe, PayPal) und echte Hardware.

## Chromium-Abgleich, Runde 8: Web-Platform-Tests (Nov 2026)
Diesmal nicht nur Namen, sondern Verhalten: die offiziellen Web-Platform-Tests laufen ueber die Engine (Host-Harness
`tools/canvastest`, Werkzeuge in `tools/wpt/`, siehe LIESMICH dort), Gegenprobe in einem echten Chromium (Playwright).
Stichprobe: von 284 Flexbox-Tests, die bei uns scheiterten, bestand Chromium 269 - die Fehler liegen also bei uns.

**CSS-Reftests** (11 041 ohne Bild-Tests): 3933 -> 5629 bestanden.
- Parser: XHTML-Modus (`.xht/.xhtml`): `<div/>` ist geschlossen, `<![CDATA[` in style/script (`html_xml_modus`, `html_xml_url`).
- Webschriften: Grundlinie/Zeilenhoehe aus der Schrift selbst (hhea bzw. OS/2 mit USE_TYPO_METRICS, `wf_metrik`, `TXT_A/TXT_D`),
  `line-height: normal` = Aufstieg+Abstieg+Zeilenabstand; Glyphen exakt skaliert (vorher 15,99 statt 16 px -> halbe Kanten).
- Flexbox: justify/align `left/right/start/end/self-*` (getrennt von flex-start/-end), `*-reverse`, `wrap-reverse`, Ueberlauf bei
  `center`/`end` (space-around/-evenly: sicher am Anfang), automatische Mindestgroesse nicht mehr durch flex-basis verkleinert,
  einzeiliger Container: min-/max-height begrenzt die Zeile, `direction: rtl`.
- Ungueltige negative Werte bei padding/width/height/min-/max- sowie `padding: auto` werden verworfen.
- Leere Bloecke (Abstaende fallen durch): Lage wie CSS 2.1 8.3.1.
- Neu (`kernel/cssmehr.c`): outline (+offset, auto, inset), text-shadow (Unschaerfe angenaehert), word-spacing (auch %),
  text-decoration-color/-style (wellig, gepunktet ...)/-thickness, text-underline-offset (Farbe der dekorierenden Box, Unter-/Ueberstrich
  vor dem Text), background-clip/-origin, pointer-events, user-select, isolation, -webkit-line-clamp/line-clamp (mit "..."),
  counter-reset/-increment/-set mit counter()/counters() und list-item, quotes/open-quote/close-quote, attr() und mehrere Teile in
  content, direction (Ausrichtung start/end, Flex), tab-size, font-variant (nur gelesen), accent-/caret-color, table-layout: fixed,
  caption-side, empty-cells, `<col>`/`<colgroup>`-Breiten, Zellen ohne Zeile (anonyme Zeile), `display: table-caption/-header-group`.
  Nur gelesen (gueltig, ohne Wirkung): unicode-bidi, list-style-image, will-change, touch-action, overscroll-behavior, appearance, contain u. a.
  getComputedStyle kennt die neuen Eigenschaften.

**DOM/JS** (testharness): dom/ 1726 von 3289 Untertests (vorher etwa 1000).
- DOMException mit Codes, Knoten-Konstanten an Instanzen, CharacterData (append/insert/delete/replace/substringData), before/after/
  replaceWith an Text/Kommentar, splitText, normalize, compareDocumentPosition, lookupNamespaceURI/Prefix, *AttributeNS,
  getElementsByTagNameNS, `new Text()/Comment()/DocumentFragment()`, Pruefungen beim Einfuegen (HierarchyRequestError/NotFoundError).
- DOMParser/createHTMLDocument liefern echte Dokumente (neue Operation `D.neudok`), window.event, kein doppeltes dispatchEvent,
  Symbol.toStringTag ("[object HTMLDivElement]").
- Range vollstaendig (Grenzpunkte, clone/extract/deleteContents, insertNode, surroundContents, Vergleiche, lebende Ranges),
  Selection, Attr/NamedNodeMap (lebend), Tabellen-DOM (insertRow/Cell, rows, tBodies ...), ARIA-Spiegelattribute, inert/inputMode ...,
  input: valueAsNumber/valueAsDate/stepUp/stepDown/labels/indeterminate, XPath (document.evaluate, Teilmenge von XPath 1.0),
  SVG-Klassen je Tag (SVGRectElement ...; neue Operation `D.svgprotos`) mit getBBox/getTotalLength/getPointAtLength/getScreenCTM/
  createSVGPoint, View Transitions (Rueckruf ohne Animation), Sprachausgabe/-erkennung (ehrlich ohne Stimmen: Fehlerereignis),
  URLPattern, CloseWatcher, Sanitizer/setHTML, fehlende on...-Eigenschaften, BarProp, Document-Altlasten (bgColor ...).
  Quelltext der Schnittstellen: `kernel/runde8.inc.js` (eingespleisst am Ende von qjs_prelude.js).

**Grenzen / offen:** (Subpixel-Layout und writing-mode: siehe naechster Abschnitt) kein Bidi-Algorithmus (rtl nur Ausrichtung/Flex); Tabellenbeschriftungen liegen innerhalb des Tabellenrahmens;
Bild-Tests laufen im Harness nicht; XML-Dokumente nur angenaehert (Namensraeume als Attributnamen); Ranges auf Attr-Knoten;
iframe-basierte Tests (der Harness laedt keine Frames). Im laufenden System (QEMU) geprueft: Seite mit outline, welliger
Unterstreichung, text-shadow, line-clamp, fester Tabelle, Range/XPath/DOMParser; die alte Testseite (CSS + 6 Bilder) unveraendert.

## Subpixel-Layout und senkrechter Text (writing-mode) (Nov 2026)

**Subpixel-Layout (wie Chromiums LayoutUnit):** Alle Layout-Module (`layout*.c`) rechnen intern in 1/64 Pixel ("Einheiten", `LU` in
`layoutint.h`). Umgerechnet wird nur an den Grenzen: `lay_len` (Laengen mit Bruchteil: `struct len` hat jetzt `pad` = 1/64-px-Rest und
`pfr` = Rest der Prozentangabe, gefuellt in `cssval.c`), Rahmenbreiten (`LBW`), Textbreiten (`lay_tb` = Summe der 1/16-px-Vorschuebe,
ungerundet; neu `txt_breite16`), Zeilenhoehe (`lay_zh`, Zahl/Prozent/em genau; `lh_fr` fuer px-Bruchteile), Schrifthoehen (`LTA/LTD`),
natuerliche Groessen ersetzter Elemente, feste Konstanten. Prozente werden wie in Chromium abgeschnitten, der halbe Durchschuss auf
ganze Pixel abgerundet. Am Ende von `lauf_impl` rastet `einrasten()` alles auf ganze Pixel ein: Kanten runden, Breite/Hoehe = gerundete
rechte/untere Kante minus gerundete linke/obere (aneinanderstossende Boxen bleiben ohne Luecke und Ueberlappung). Alles ausserhalb des
Layouts (Zeichnen, JS, Trefferpruefung) sieht weiter ganze Pixel. `cox/coy/sp_w/sp_g` sind jetzt 32 Bit. CSS-Animationen mischen Laengen in 1/64 px.

**writing-mode:** `vertical-rl`, `vertical-lr`, `sideways-rl`, `sideways-lr` (auch alte Werte `tb-rl` usw.), `text-orientation` wird gelesen.
Umsetzung (`layout.c`, Abschnitt "senkrechter Fluss"): ein Element mit senkrechtem writing-mode in waagerechter Umgebung behaelt seine
eigene Box; sein Inhalt liegt in einem anonymen Innenblock (`dom_node.senk`), der waagerecht mit vertauschten Achsen gesetzt und beim
Zeichnen per transform gedreht wird (rl: 90 Grad im Uhrzeigersinn, sideways-lr: gegen den Uhrzeigersinn, vertical-lr: wie rl mit
gespiegelter Zeilenfolge). Die Kasten-Eigenschaften der Nachfahren werden im Stilpass auf die logische Lage umgestellt (`stil_drehen`);
logische Angaben (inline-size, block-size, margin-block-start ...) bleiben dabei logisch (`style.logisch`). Die UA-Abstaende von p, h1-h6,
ul/ol, blockquote, dd sind jetzt logisch angegeben (wie in Chromium). Breite einer senkrechten Box mit width:auto = Blockgroesse des
Inhalts; verfuegbare Inlinegroesse = definite Hoehe des Containers, sonst Hoehe des Anfangsblocks. Waagerechter Text in einem senkrechten
Element wird zurueckgedreht. Achsparallele Drehungen werden pixelgenau (ohne bilineares Mischen) zusammengesetzt.
WPT css-writing-modes (neu im Testumfang): 72 -> 192 bestandene Reftests (vorher wurde writing-mode ignoriert).
**Grenzen:** Ostasiatische Schriftzeichen stehen nicht aufrecht (alles wird gedreht gesetzt); text-combine-upright fehlt; bei vertical-lr
liegen ungleich breite Rahmen einer Box auf der falschen Seite (Abstaende stimmen); `getBoundingClientRect` und Trefferpruefung liefern
innerhalb eines senkrechten Elements die ungedrehte Lage; Tabellen und Inline-Elemente als Wurzel eines senkrechten Flusses werden nicht gedreht.

**Darstellung (DuckDuckGo-Fehler aus dem Foto):** Die eingebaute Proportionalschrift hatte bei kleinen Groessen weniger als 1 px Abstand
zwischen den Zeichen ("][" verschmolz, nach einem fetten Wort war das Leerzeichen kaum zu sehen: "Steamis"). Jetzt mindestens 1 px
Abstand; nachgebildetes Fett bekommt wie in Chromium 1 px mehr Vorschub je Zeichen (es wird 1 px breiter gezeichnet). Die Einheit `ch`
ist jetzt der Vorschub der Ziffer 0 in der aktuellen Schrift (vorher pauschal 0,5 em). `margin-block`/`-inline` (auch padding/inset) mit
zwei Werten setzten beide Seiten auf den ersten Wert - behoben.

**Tests:** CSS-Reftests (ohne writing-modes) 5629 -> 5698 (siehe Zahlen der Auslieferung), `position: sticky` rechnete nach der Umstellung
kurz in Einheiten - behoben.

## Per Skript eingefuegte iframes (2026-11-14)
- **Nachladen:** `<iframe>`, die erst ein Skript erzeugt (`createElement('iframe')`, `src` setzen, einfuegen) oder deren `src` ein Skript spaeter aendert, werden nach jedem Skriptlauf erkannt (`browser.c` `br_fdyn_suchen`, Attribut `data-w95src` = zuletzt geladene Angabe) und nacheinander im Hintergrund geladen (`browser_frame_navigieren`). Danach bekommen sie wie statische Frames ihre eigene Laufzeit. So binden Zahlungsanbieter und Anmeldedienste ihre Felder ein.
- **load-Ereignis:** Die Seite bekommt danach `load` am `<iframe>` (auch bei Ladefehler, wie in Chrome), ueber `__anim` mit Typ `frameload`.
- **Grenzen:** nur Frames der Seite selbst (keine Frames in Frames), hoechstens 16 nachgeladene je Seite, eine Ladeanfrage zur Zeit. Waehrend des Ladens ist `contentDocument` `null`.
- **Getestet in QEMU** (zwei Herkuenfte, Ports 18080/18081): per Skript erzeugtes iframe der fremden Herkunft laedt, sein Skript laeuft, `load` kommt an, `postMessage` in beide Richtungen mit richtiger Herkunft. Nicht getestet: echte Zahlungsseiten.

## "Keine Antwort" nach grossen Seiten (Steam), 2026-11-15
Foto vom echten Rechner: nach store.steampowered.com kamen alle Skripte mit 200, danach scheiterte JEDE neue Verbindung
("Die Verbindung zum Server kam nicht zustande", Details: "-> keine Antwort"), auch zu anderen Seiten.
- `tcp_verbinden` merkt sich jetzt den Grund: alle Plaetze belegt / kein Speicher / Server antwortet nicht, andere Pakete
  kommen an / Karte empfaengt gar nichts / RST / abgebrochen. Details >> im Browser zeigt ihn hinter "keine Antwort",
  `wget` gibt ihn als zweite Zeile aus.
- Kam waehrend des ganzen Verbindungsaufbaus kein einziger Rahmen an, wird die Karte einmal neu gestartet und neu versucht
  (wie bisher schon bei DNS/ARP). Mit DNS-Zwischenspeicher und bekannter Router-Adresse griff vorher keiner dieser Wege,
  ein stehengebliebener Empfang blieb dann bis zum Neustart.
- Offen: welcher Grund auf dem echten Rechner wirklich vorliegt - der naechste Details-Text zeigt es.
- Nachtrag (gleicher Tag): Auf dem echten Rechner ging es nach ~10 Minuten von selbst wieder, danach lief eine Seite nur
  mit 65 B/s. Selbstheilung nach Minuten passt eher zu belegten Verbindungsplaetzen (Server schliessen Leerlauf-
  Verbindungen erst nach Minuten) als zu einer haengenden Karte. Deshalb steht jetzt ganz unten in Details >> (und mit
  dem Shell-Befehl `netzzustand`) der TCP-Gesamtzustand: belegte Plaetze nach Zustand (offen/Aufbau/Abbau/vom Server
  geschlossen), Empfangspuffer gegen Budget, freier Speicher, Zaehler (Zeitueberschreitungen, Wiederholungen,
  Empfang voll, Luecken, gescheiterte Aufbauten mit letztem Grund). Ein Rueckholen "verwaister" offener Verbindungen
  ist bewusst nicht gebaut: Handles sind Tabellenindizes, ein wiederverwendeter Platz koennte bei einem spaeteren
  Zugriff des alten Besitzers fremde Daten liefern. Erst die Zahlen vom echten Rechner abwarten.
- Nachtrag 2 (gleicher Tag, LAN): Foto mit `netzzustand`: 16/80 Plaetze, 405 MB frei, kein gescheiterter Aufbau, aber
  "Luecken 1291" und 36 Zeitueberschreitungen bei ~50 KB/s Empfang. Also Rahmenverluste beim Empfang, keine Platz-/
  Speichernot. Massnahmen:
  - Empfangsring RTL8125 256 -> 1024, RTL8168 32 -> 1024 Eintraege (die Familie erlaubt 1024; Ende per EOR-Bit).
  - Empfangsfenster je Verbindung zusammen hoechstens ~2 MB (2 MB / (offene Verbindungen + 1), mindestens 64 KB):
    16 Verbindungen mit je 1 MB Fenster durften zusammen 16 MB auf einmal schicken.
  - `netzzustand`/Details zeigt je Karte "Empfangsring N, davon voll X-mal" (X > 0 heisst: dort gingen Rahmen
    verloren) und die laengste Pause zwischen zwei Abholrunden bei laufendem Verkehr.
  - Auf echter Hardware ungetestet (QEMU hat keine RTL8125/8168).

## Netzwerkkarten waehrend langer Rechenarbeit leeren (2026-11-15)
Ursache der Rahmenverluste (vorheriger Abschnitt): Waehrend der Browser in der Hauptschleife rechnet (Skripte aus Zeitgebern
und Ereignissen, Neuaufbau nach innerHTML, Uebersetzen grosser Skripte, Speicherbereinigung von QuickJS), holt niemand die
Empfangsringe der Karten ab. Nur der Seitenaufbau in der Hintergrund-Task gab regelmaessig ab.
- Messung in QEMU (Testbau mit `-DNETZ_PAUSE_DEBUG`, Testseite qt/www/last2.html: 12 Runden je 1,5 s Rechnen + 400 Zeilen
  innerHTML, parallel 3 MB + 450 KB Download): vorher 10 Pausen von 1,7 bis 2,0 s, beendet von `netstrom.c`/kmain.
  Nachher laengste Pause 460 ms (Erstzeichnen in der Hauptschleife, im Emulator), sonst unter 250 ms.
- Neu `netdev_poll_zwischendurch()` (netdev.c): holt hoechstens alle 10 ms die Ringe aller Karten leer und bedient die
  TCP-Sendepuffer. Ohne Sperrabgabe, ohne Kartenneustart, ohne Hintergrundschritt; wirkungslos aus einer laufenden
  Abholrunde heraus und ohne Kernel-Sperre. Netzwerk-Empfang ruft nie JavaScript auf.
- Aufrufer: QuickJS-Unterbrechungshaken (qjs_dom.c, wenn keine Hintergrund-Task abgibt), `bg_hoeflich()` ohne Haken
  (HTML-Parser, CSS), `lay_box_inhalt()` (Layout), QuickJS selbst alle 4096 Woerter beim Uebersetzen und alle 1024
  Objekte in der Speicherbereinigung (Makro `W95_NETZ_ZWISCHENDURCH` in quickjs.c).
- `netzzustand` zeigt zusaetzlich "Zwischendurch geleert (lange Rechenarbeit): N".
- Nachtrag 16.11.: der vermutete arrayBuffer-Fehler war ein Fehler der Testseite. last2.html zeigte die geladenen Bytes nur
  in ihren Rechenrunden an; die 3 MB kamen erst nach der letzten Runde an. Geprueft mit qt/www/last3.html: arrayBuffer()
  3.000.000 Byte, getReader() 3.000.000 Byte in 367 Teilen, gross.js 449.724 Byte; last2.html mit Anzeige beim Eintreffen
  zeigt 3.449.724 Byte.

## Chromium-Ausbau, Etappe 1: Favorit, Suchen, Zoom, Drucken, HTTP-Cache, Brotli (2026-11-27)

**Knopf "Favorit"** (neben "Neu laden"): fuegte schon vorher die Seite hinzu, zeigte aber nichts an und frischte das
Favoriten-Menue nicht auf -- der neue Eintrag fehlte darin, der Knopf wirkte kaputt. Jetzt: Meldung in der Statuszeile
("Zu den Favoriten hinzugefuegt." / "schon in den Favoriten" / "voll (32)"), Menue sofort aktuell, neuer Eintrag
"Aktuelle Seite entfernen", lange Adressen im Menue gekuerzt (ohne http(s)://, hoechstens 60 Zeichen).
Nebenbei: Aufklappmenues (wm.c) waren fest 140 Pixel breit, laengere Eintraege ragten heraus; jetzt so breit wie der
laengste (uebersetzte) Eintrag, am rechten Bildschirmrand eingepasst. WM_MENU_MAX_ITEMS 16 -> 36.

**Suchen auf der Seite** (Strg+F, Ansicht > Suchen...): Leiste oben rechts mit Eingabe, "<" / ">" (auch Enter /
Umschalt+Enter), "x" (auch Esc) und "3 von 17". Sucht waehrend des Tippens; Gross/Klein egal (ASCII und UTF-8-Umlaute),
Leerraum der Seite zaehlt wie ein Leerzeichen. Der Treffer wird markiert (Strg+C kopiert ihn) und ins Bild gescrollt.
Grenzen gegenueber Chromium: nur der aktuelle Treffer ist hervorgehoben (nicht alle gelb), keine Marken in der
Bildlaufleiste, kein Treffer ueber Elementgrenzen hinweg ("a<b>b</b>"), keine Suche in iframes und eigenen
Bildlaufbereichen wird nicht gescrollt.

**Zoom** (Strg+Plus / Strg+Minus / Strg+0, Strg+Mausrad, Ansicht > Vergroessern/Verkleinern/Originalgroesse):
Stufen wie Chromium (25 ... 500 %), je Website (Hostname) gemerkt in C:\WIN95OS\SYSTEM\ZOOM.DAT. Ungleich 100 % steht der Wert
rechts in der Statuszeile; ein Klick darauf stellt 100 % ein. Umsetzung wie in Chromium ueber die Groesse des
CSS-Pixels (cssval.c, g_css_zoom_pm): absolute Einheiten, Grundschrift (16 px), Schriftgroessen-Woerter,
Rahmenwoerter (thin/medium/thick) und die natuerliche Groesse von Bildern/Video/Canvas/SVG werden multipliziert;
Schrift wird neu in der groesseren Groesse gezeichnet (scharf). Media Queries und JavaScript sehen CSS-Pixel:
innerWidth, getBoundingClientRect, scroll*, Mauskoordinaten und getComputedStyle teilen durch den Zoom,
devicePixelRatio = Zoom. Grenzen: SVG-Inhalt ohne viewBox und einige fest in Pixeln gezeichnete Teile
(Bildlaufleisten eigener Bereiche, Formular-Pfeile) werden nicht mitvergroessert.

**Drucken** (Datei > Drucken, Strg+P) und **Als PDF speichern...** (Datei): die Seite wird in der Fensterbreite und
mit dem aktuellen Zoom in A4-hohe Stuecke geteilt und als Bild je Seite ausgegeben. PDF: RGB-Bilder mit /FlateDecode
(neuer Packer deflate.c, LZ77 + feste Huffman-Codes) -- pdf_schreiben.c pdf_bild_*. Drucker wie in Editor/WordPad:
ein erkannter USB-Drucker zuerst (PCL-Raster, 100 dpi schwarz/weiss, geordnetes Dithering), sonst der Netzwerk-
drucker aus Systemsteuerung > Drucker (IPP mit dem PDF; neu ipp_drucken_pdf ohne 70-KB-Grenze). Grenzen gegenueber
Chromium: kein eigenes Papier-Layout (@media print, @page, break-before/after), keine Druckvorschau, Text im PDF ist
Bild (nicht durchsuchbar), eine Zeile kann zwischen zwei Seiten geteilt werden, hoechstens 300 Seiten.
Fehler dabei gefunden und behoben: http.c schnitt jeden Anfragekoerper nach 65535 Byte ab (Grenze von tcp_senden je
Aufruf) -- betraf auch Hochladen per Formular/fetch. Jetzt in 32-KB-Stuecken gesendet.

**HTTP-Cache** (httpcache.c, im Arbeitsspeicher): Antworten mit Status 200 werden nach Cache-Control (max-age,
s-maxage, no-store, no-cache), Expires/Date/Age und heuristisch (10 % des Alters seit Last-Modified, hoechstens
1 Tag) gespeichert; frische Eintraege kommen ohne Netz, veraltete werden mit If-None-Match/If-Modified-Since
nachgefragt, 304 bestaetigt den Eintrag. Nicht gespeichert: no-store, Vary ausser Accept-Encoding, Anfragen mit
Range/Authorization/eigenen Bedingungen. "Neu laden" fragt die Seite bedingt nach (wie Chromium). Budget Heap/16
(4-64 MB), LRU, hoechstens 1024 Eintraege. fetch(): cache "no-store"/"reload"/"no-cache" umgehen ihn.
"Cookies, Speicher und besuchte Links loeschen" leert ihn mit. Nicht persistent (nach Neustart leer).

**Brotli** (Content-Encoding: br): Accept-Encoding "gzip, deflate, br" wie Chromium nur ueber HTTPS; entpackt mit dem
vorhandenen brotli.c. Getestet mit einem lokalen Server, der br sendet (Testbaum mit br auch ueber HTTP).

Getestet in QEMU: Favorit-Knopf + Menue, Suchen (62 Treffer, vor/zurueck mit Umlauf, Scrollen), Zoom 75/125/175 %
(Media Query schaltet bei 700 CSS-px um, innerWidth/devicePixelRatio/getBoundingClientRect richtig), PDF-Datei
(qpdf --check ohne Fehler, 2 Seiten), Druck an einen IPP-Testdrucker (136 KB-PDF vollstaendig angekommen),
"Kein Drucker eingerichtet", Neu laden mit 304, Seite aus dem Cache ohne Anfrage, Brotli-Seite.

## Etappe 2 (Nov 2026): Unicode durchgehend (UTF-8), Bidi, Eingabe beliebiger Zeichen

**UTF-8 in der ganzen Kette.** Text im DOM, in Skripten, Formularfeldern und Layout ist UTF-8 (vorher Latin-1). `kernel/utf8.h` liefert
Lesen/Schreiben/Rueckwaertsgehen. Start/Laenge im Layout sind Byteversatz. JS-Bruecke (`qjs_dom.c`) rechnet UTF-16 <-> Byte fuer Auswahl;
`'Größe'.length` ist 5, `'😀'.length` 2, `encodeURIComponent('ä')` = `%C3%A4`. Formular-Absenden sendet die Rohbytes.
**Zeichensaetze** (`zeichensatz.c`): UTF-8, ISO-8859-1/-2/-15, Windows-1250/1251/1252, KOI8-R, ASCII; Erkennung per Content-Type,
BOM und `<meta charset>`. Nicht unterstuetzt: Shift_JIS, EUC-JP/-KR, GBK, Big5 (Seite wird dann als UTF-8/Latin-1 gelesen).
**Schriften** (`text.c`/`wfont.c`): Liberation, DejaVu, DroidSansFallback (CJK), NanumGothic (Hangul), NotoEmoji; Ersatzkette
SANS, DEJAVU, CJK, KOREANISCH, SYMBOL, EMOJI, dann Kaestchen. Emoji einfarbig. Lizenzen liegen in `lizenzen/`, Herkunft in `HERKUNFT.md`.
Ansicht > "Eingebaute Bitmap-Schrift verwenden" schaltet auf die alte Bitmap-Schrift um.
**Bidi** (`bidi.c`): vereinfachter UAX #9 je Zeile (Ebenen aus dem ersten starken Zeichen, Zahlen, Neutrale, Regel L2), Spiegelung von
Klammern, `dir`/`direction` fuer Absaetze. Arabisch mit Kontextformen (Praesentationsformen, Lam-Alef). Grenzen: keine expliziten
Einbettungen/Isolate (`unicode-bidi`), kein Richtungswechsel innerhalb eines Worts ohne Leerraum, Schreibmarke und Auswahl in RTL-Text
nicht gespiegelt, keine OpenType-Formung (GSUB) fuer andere Schriften.
**Eingabe beliebiger Zeichen:** Ansicht > "Unicode-Zeichen eingeben..." (Strg+Umschalt+U) oeffnet eine Leiste "U+": Hex-Codepunkt
(z. B. 20AC, 1F600), Knopf "Einfuegen" oder Eingabetaste fuegt ins ausgewaehlte Feld ein. Die Seite sieht dabei `compositionstart`,
`compositionupdate`, `beforeinput` (abbrechbar), `input` (`isComposing`, `inputType: insertCompositionText`), `compositionend`.
Eine echte Eingabemethode (Pinyin, Kana, Hangul-Komposition) gibt es nicht; die Tastatur liefert weiterhin das, was das Layout hergibt.
**Getestet** in QEMU: Umlaute, Griechisch, Kyrillisch, Hebraeisch/Arabisch (Bidi), Japanisch/Chinesisch/Koreanisch, Emoji, Zeichensatz-Seiten
(Latin-1, cp1251, windows-1252), Eingabefelder mit UTF-8, Unicode-Leiste mit Ereignisprotokoll.

## Etappe 3 (Nov 2026): Formularpruefung, Datum/Zeit, contenteditable und execCommand

**Formularpruefung** (`validierung.c`, native; `pattern` ueber QuickJS-libregexp mit dem `v`-Flag). `required`, `type` (email, url, number, Datum/Zeit),
`pattern`, `minlength`/`maxlength`, `min`/`max`/`step`, `setCustomValidity`, `validity` (`ValidityState` mit allen Flags),
`checkValidity()`, `reportValidity()`, `willValidate`, `validationMessage`, `form.requestSubmit()`, `novalidate`/`formnovalidate`.
Absenden prueft zuerst; beim ersten ungueltigen Feld erscheint eine Blase mit der Meldung (deutsch/englisch ueber `tr()`), Ereignis `invalid` ist abbrechbar.
CSS: `:valid`, `:invalid`, `:in-range`, `:out-of-range`, `:user-valid`, `:user-invalid`. `maxlength` greift bei der Eingabe (UTF-16-Einheiten).
Zahlenfelder nehmen nur `0-9 + - . , e E` an. Grenzen: `pattern` braucht eingeschaltetes JavaScript; der interne Marker `data-w95-cv` ist ueber
`getAttributeNames()` sichtbar; Datumswerte sind ISO-Text (keine landesuebliche Anzeige); Wochen-`step` ist genaehert.
**Datum/Zeit:** `date`, `time`, `datetime-local`, `month`, `week` mit Auswahlknopf am rechten Rand (Kalender-Fenster, Heute-Knopf "Jetzt" fuer Zeit),
Pfeil hoch/runter aendert schrittweise (`val_schritt`). Pfeiltasten in Eingabefeldern und Adressleiste scrollen die Seite nicht mehr mit.
**contenteditable / designMode / execCommand:** die Bearbeitung laeuft in JavaScript (`qjs_prelude.js`, Abschnitt "contenteditable") auf `Range`/`Selection`;
der Kern liefert Trefferpruefung (Maus -> Textstelle), Schreibmarke/Auswahl zeichnen und "eine Zeile hoch/runter" (`jsd_edit_*`, `qjs_dom.c`).
Unterstuetzt: `contenteditable` (`true`, `false`, `plaintext-only`, `inherit`), `isContentEditable`, `document.designMode`, `focus()`/`blur()`, `document.activeElement`;
Tippen (Leerzeichen als `&nbsp;` wo noetig), Enter (neuer Absatz), Umschalt+Enter (`<br>`), Rueckwaerts-/Vorwaertsloeschen (auch Strg = Wort, ueber Absatzgrenzen),
Pfeile, Pos1/Ende, Strg+Pos1/Ende, Umschalt-Auswahl, Mausklick/-ziehen, Doppelklick = Wort, Dreifachklick = Absatz, Rueckgaengig/Wiederholen (Schnappschuesse, Tippen wird gebuendelt),
Ausschneiden/Kopieren/Einfuegen (Ablage, `cut`/`copy`/`paste`-Ereignisse mit `clipboardData`), Fett/Kursiv/Unterstrichen (Strg+B/I/U, auch bei leerer Auswahl fuer den naechsten Text).
`document.execCommand`: bold, italic, underline, strikeThrough, subscript, superscript, insertText, insertHTML, insertParagraph, insertLineBreak, insertOrderedList,
insertUnorderedList, indent, outdent, createLink, unlink, removeFormat, formatBlock, delete, forwardDelete, selectAll, undo, redo, cut, copy, paste, justifyLeft/Center/Right/Full,
foreColor, hiliteColor/backColor, fontName, fontSize, insertHorizontalRule, insertImage; `queryCommandState/Enabled/Supported/Value`. Ereignisse: `beforeinput` (abbrechbar) und `input` mit `inputType`,
`focus`/`blur`/`focusin`/`focusout`, `selectionchange`, Composition-Ereignisse bei der Unicode-Leiste.
Menue **Bearbeiten** (Rueckgaengig, Wiederholen, Ausschneiden, Kopieren, Einfuegen, Alles auswaehlen, Fett, Kursiv, Unterstrichen): jeder Tastenkuerzel hat damit einen Menueeintrag; wirkt auf den bearbeitbaren Bereich, ein Eingabefeld oder die Seitenauswahl.
Tastenereignisse tragen jetzt `key` (ArrowLeft/ArrowRight/ArrowUp/ArrowDown/Home/End/Insert/Delete), `ctrlKey` und `shiftKey` (`D.mod`).
Grenzen: Bearbeitung nur mit eingeschaltetem JavaScript; kein Bearbeiten ueber mehrere Hosts hinweg, keine Tabellenbearbeitung; Listen/Einrueckung einfach (`<blockquote>`);
`fontSize` setzt `font-size` per `<span>` statt `<font size>`; Schreibmarke an einem `<br>` nur auf der Zeile dahinter; keine Rechtschreibpruefung, kein Ziehen von Text,
keine Bilder-Groessenaenderung, keine Eingabemethoden (IME) im bearbeitbaren Bereich ausser der Unicode-Leiste.
**Getestet** in QEMU: Validierungsseite (Blasen, :invalid, pattern), Datum/Zeit mit Kalender und Pfeilen, Tippen/Loeschen/Enter/Pfeile/Umschalt-Auswahl/Strg+B/Rueckgaengig/Wiederholen
auf echter Tastatureingabe, Bearbeiten-Menue (Fett, Rueckgaengig), Euro-Zeichen per Unicode-Leiste, Wechsel zwischen bearbeitbarem Bereich und Eingabefeld, 26 execCommand-Faelle (Formate, Absaetze, Listen, Zusammenfuehren, Einfuegen).

## Etappe 4 (Nov 2026): Bildformate WebP, AVIF, animierte GIFs

**Neu (alles eigene Dekoder, ohne Fremdcode):**
- `kernel/webp.c` (+ `webp_head.inc`, `webp_tab.inc`, `webp_ll.inc`, `webp_vp8.inc`): WebP nach RFC 6386 (VP8, verlustbehaftet: Schluesselbilder, Segmente,
  Schleifenfilter normal/einfach, mehrere Partitionen, "fancy upsampling" wie libwebp) und der WebP-Lossless-Spezifikation (VP8L: Huffman-Gruppen, Farbcache,
  Rueckwaertsverweise, Praediktor-/Farb-/Gruen-/Farbindex-Transformationen). Dazu `ALPH` (roh oder VP8L-komprimiert, Filter 0-3), VP8X, `ANIM`/`ANMF` (Blend und Dispose).
  Auf dem Host mit Pillow/libwebp verglichen: ueber 50 Testdateien (alle Qualitaeten, Methoden, Alpha, Paletten, Animationen), **Pixel fuer Pixel identisch**.
- `kernel/avif.c`: ISOBMFF/HEIF (ftyp/meta/pitm/iinf/iloc/iprp/iref), Einzelbilder, Raster (`grid`), Alpha ueber `auxl`-Hilfsbild, `irot`/`imir`/`clap`, Bildfolgen (`avis`,
  moov/trak mit stts/stsz/stsc/stco, Alpha als zweite Spur), 8/10/12 Bit, 4:2:0/4:2:2/4:4:4, Farbmatrix und Wertebereich aus `colr`/nclx (BT.601/709/2020, Identity).
  Der AV1-Teil ist der vorhandene Dekoder `av1.c`. Gegen Pillow/libavif: hoechstens 1 Stufe Abweichung (ungerade Randpixel bis 11), Animationen und 10 Bit eingeschlossen.
- Animierte GIFs: `bilddec.h` setzt Bild fuer Bild auf eine Leinwand (Entsorgung "nichts/Hintergrund/voriges Bild", Transparenzindex, Bildverzoegerung).
- `browserbild.c`: Formatermittlung (RIFF/WEBP, ftyp avif/avis, GIF mit mehreren Bildern), Bildfolgen (`browser_bild.alle/nf/cur/dauer`): alle Bilder werden fertig
  skaliert gehalten (Gesamtgrenze 24 MB, danach weniger Bilder), `browserbild_weiter()` schaltet nach der Bilddauer weiter (0/10 ms zaehlen als 100 ms wie in den Browsern).
  `browser.c` tickt die Folgen nur, solange eine lebt (`browserbild_anim_zahl`), und zeichnet neu. `<picture><source type="image/webp|avif">` wird akzeptiert.

**Grenzen (ehrlich):** Schleifenanzahl von Animationen wird ignoriert (Endlosschleife); ICC-Profile und Metadaten (EXIF/XMP) werden ignoriert; AVIF mit vormultipliziertem Alpha
(`prem`), Ebenenauswahl und HDR-Tonemapping fehlen; Transparenz wird wie bei PNG auf Weiss gerechnet. WebP/AVIF ueber 2 Mio. Pixel werden wie alle Bilder abgelehnt.
**JPEG XL ist nicht enthalten**: ein vollstaendiger Dekoder (VarDCT, Modular, ANS, Squeeze, Spline/Noise ...) ist ein eigenes grosses Vorhaben; er bleibt offen und
wird, wenn ueberhaupt, in einer spaeteren Etappe nachgeholt.

## Etappe 5 (Nov 2026): Fenster, Frames in Frames, target=Name, Frame-Verlauf

- **Frames in Frames**: ein `<iframe>` in einem `<iframe>` bekommt (bis Tiefe 3) eigene Laufzeit, eigene Skripte, eigenes `parent`/`top`. `parent` ist der einbettende
  Frame, `top` die Seite; `postMessage` laeuft mit Herkunftspruefung ueber alle Ebenen (von innen ueber den aeusseren Frame bis zur Seite getestet). Neu geladene
  Frame-Inhalte holen ihre Skripte auf jeder Tiefe vorab.
- **target=Name**: Links und Formulare kennen `_self`, `_top`, `_parent` (jetzt der uebergeordnete Frame, nicht mehr immer die Seite), `_blank` und Namen. Ein Name
  trifft zuerst ein `<iframe name=...>` (auch in Frames), sonst einen Tab mit diesem Namen (wird wiederverwendet), sonst entsteht ein neuer benannter Tab.
  Formulare mit POST in neue/benannte Tabs gehen nicht (sie werden dann im eigenen Frame bzw. der Seite gesendet).
- **Popups**: `window.open(url, name, "width=..,height=..")` oeffnet ein verschiebbares Fenster im Seitenbereich (Schaltflaechen "In Tab" und "Schliessen"). Das Popup
  hat `window.opener`, `window.name`, `window.close()`, und redet per `postMessage` mit der Seite. `window.open(url)` ohne Fenstermerkmale bleibt ein neuer Tab.
- **Zurueck/Vor in Frames**: Wechselt ein Frame seinen Inhalt, merkt sich der Browser das (24 Schritte je Seite). Die Schaltflaechen Zurueck/Vor und
  `history.back()/forward()/go(n)` im Frame gehen zuerst im Frame zurueck, danach in der Seite.
- **Web Worker in Frames** laufen jetzt auch (Besitzer = der Frame; endet der Frame, enden seine Worker). Zusammen mit der Seite hoechstens 8.

**Grenzen (ehrlich):** Direkter Zugriff auf das Dokument eines anderen Frames/Popups (`frame.contentWindow.document`, `popup.document`) gibt es nur lesend ueber
`contentDocument` fuer Frames gleicher Herkunft ohne eigene Laufzeit; zwischen Laufzeiten gilt nur `postMessage`. `parent.location` von einem Frame, dessen Elternteil
nicht die Seite ist, ist nicht navigierbar. Dynamisch per Skript eingefuegte Frames in Frames werden nicht nachgeladen (nur Frames der Seite selbst). Popups sind
Fenster innerhalb der Seite, keine eigenen Betriebssystem-Fenster; Tabs sind nicht live (Wechsel laedt neu). Der gemeinsame Verlauf ordnet Frame-Schritte vor
Seitenschritten, nicht streng nach Zeit. Zeichenfolge im Frame-Verlauf nach `pushState` im Frame wird nicht einzeln gefuehrt.

## Etappe 6 (Nov 2026): Medien

- **`<video>` im Seitenfluss**: `volume`, `muted`, `loop`, `autoplay` und der Zustand (`paused`, `ended`, `currentTime`, Ereignisse `play`/`playing`/`pause`/`ended`) wirken auf den
  eingebauten Videospieler (MP4 H.264 + AAC). Die Schleife laeuft nahtlos im Spieler. `autoplay` startet nur bei stummem Video (wie Chromium), sonst erscheint ein Hinweis.
- **FLAC** (`flac.c`): `decodeAudioData` und `<audio>` dekodieren FLAC (Festkomma, gegen ffmpeg geprueft). `canPlayType("audio/flac")` meldet es.
- **AudioWorklet**: `audioWorklet.addModule()`, `AudioWorkletProcessor`, `AudioWorkletNode` (Parameter, `port`, `process()` im 128-Frame-Takt).

**Grenzen (ehrlich):** Ogg Vorbis ist weiterhin nicht enthalten (ein Dekoder-Entwurf liegt vor, rechnet aber bei Rauschen falsch und ist deshalb nicht eingebunden);
HE-AAC (SBR) fehlt; der Panner rechnet gleichmaessig statt HRTF; der Faltungshall nutzt nur die ersten 2048 Abtastwerte der Impulsantwort; Kamera in `<video>`,
`MediaRecorder` ausser WAV und Constraints fehlen; Audio ist auf rund 2,9 Minuten begrenzt; `blob:`-Video geht nicht. Der AudioWorklet laeuft im Seiten-Thread
(kein eigener Thread) und ohne `import`/`export` in Modulen.

## Etappe 7 (Nov 2026): CSS/DOM-Luecken (Teil 1)

- **`background-attachment: fixed`** wird jetzt gezeichnet (vorher nur geparst): das Hintergrundbild bezieht sich auf den Sichtbereich, nicht auf die Box, und bleibt beim Scrollen stehen.
- **`background-blend-mode`**: alle Mischmodi von `mix-blend-mode` (multiply, screen, overlay, difference, hue ...) fuer die Bildebenen (url() und Verlaeufe) gegen die Hintergrundfarbe.
  Es gilt der erste Wert fuer alle Ebenen; Boxen ueber 1,5 Mio. Pixel werden ohne Mischen gezeichnet.
- **Textauswahl**: Doppelklick markiert das Wort, Dreifachklick den Absatz (naechster Blockvorfahr). Zeitfenster 500 ms, 4 Pixel Toleranz.
- Schon vorhanden und nicht veraendert: `caption-side`, CORS-Pruefung (`Access-Control-Allow-Origin`/`-Credentials`) bei `fetch`/XHR.

**Siehe Etappe 7b** fuer die vorher offenen Punkte (eigene Zeigerbilder, `::highlight()`, `@property`, XML, foreignObject, Service-Worker-Ereignisse).
Weiter offen: `background-blend-mode` mit je Ebene verschiedenen Werten; `background-attachment: fixed` auf `html`/`body` nicht gesondert geprueft.

## Etappe 7b (Nov 2026): die offenen Punkte aus Etappe 7

- **`cursor: url(...)`**: das Bild wird geladen (data:, lokal, Netz), auf hoechstens 32x32 verkleinert und als Zeiger gezeichnet, mit Hotspot (`url(x.png) 8 8`).
  Fehlt das Bild oder ist es kein PNG/JPEG/GIF/WebP, gilt das Schluesselwort danach. Keine `.cur`/`.ico`, keine Zeiger ueber 32x32, keine `image-set()`.
- **`::highlight(name)`**: `CSS.highlights` + `Highlight` werden gezeichnet. Stil: `background-color`, `color`, `text-decoration` (Linie/Farbe). Prioritaet nach `priority`, dann Anlegereihenfolge.
- **`@property` / `CSS.registerProperty`**: Syntax (`<color>`, `<length>`, `<number>`, `<percentage>`, `<length-percentage>`, `<integer>`, `<angle>`, `<time>`, `<url>`, `<image>`, Alternativen mit `|`, `*`, Listen mit `+`/`#`) wird beim Setzen geprueft:
  ungueltige Werte fallen auf den Vorgabewert (`initial-value`) zurueck; `inherits: false` setzt Kinder auf den Vorgabewert. **Nicht** umgesetzt: Uebergaenge/Animationen getypter Eigenschaften (springen weiterhin).
- **XML**: eigener Parser fuer `DOMParser` (`application/xml`, `text/xml`), `XMLHttpRequest.responseXML`, `implementation.createDocument`. Gross/Kleinschreibung der Namen bleibt, Namensraeume (`xmlns`, Praefixe, `namespaceURI`/`localName`/`prefix`),
  CDATA, Verarbeitungsanweisungen, Kommentare, DOCTYPE mit internen Entitaeten (`<!ENTITY n "v">`), Zeichenverweise. Fehler (Tag-Konflikt, nicht definierter Praefix/Entitaet, doppeltes Attribut, leeres Dokument ...)
  ergeben wie in Chromium ein `<parsererror>`-Dokument. `XMLSerializer` schreibt XML (`<c/>`, Escapes, `xmlns` bei Namensraumwechsel); `createCDATASection`, `createProcessingInstruction`, `createElementNS`, `createDocumentType`,
  `innerHTML` auf XML-Elementen. **Grenzen**: `image/svg+xml` und `application/xhtml+xml` laufen weiter ueber den HTML-Parser (bei SVG wird nur die Wohlgeformtheit mit dem XML-Parser geprueft);
  keine externen DTDs/Entitaeten, keine Parameter-Entitaeten, kein XML 1.1, Fehlerspalten sind ungefaehr (libxml-Wortlaut, nicht immer dieselbe Spalte), Selektoren in XML-Dokumenten vergleichen Namen ohne Beachtung der Gross/Kleinschreibung.
- **SVG `foreignObject`**: bis 64 je `<svg>` (vorher 16); umgebende `<g transform>` und das eigene `transform` mit `translate`, `scale`, `matrix` (ohne Drehung/Scherung) verschieben und skalieren Lage und Groesse der Box.
  **Grenzen**: der HTML-Inhalt wird in der skalierten Groesse gesetzt, nicht gestreckt (Schrift wird bei `scale`/viewBox nicht mitskaliert); `rotate`/`skew` werden ignoriert; verschachtelte `<svg x= y=>` verschieben nicht.
- **Service-Worker-Ereignisse**: `sync` (`registration.sync.register/getTags`, aus Seite und Worker; `SyncEvent`), `PushEvent`/`PushMessageData`, `NotificationEvent` (`notificationclick`/`notificationclose`), `PeriodicSyncEvent`,
  `on...`-Eigenschaften. `periodicSync.register` und `pushManager.subscribe` lehnen mit `NotAllowedError` ab, `getSubscription()` ergibt `null`, `showNotification` lehnt ohne Berechtigung mit `TypeError` ab (wie Chromium ohne Erlaubnis).
  **Grenzen**: es gibt keinen Push-Dienst und keine Berechtigungsabfrage/Benachrichtigungsanzeige (`Notification.permission` bleibt `denied`) — `push`/`notificationclick` werden deshalb nie von selbst ausgeloest (Berechtigungen und Anzeige kommen mit Etappe 10);
  `sync` wird sofort zugestellt (kein Wiederholen bei Fehlern, kein `lastChance`).
- **Hinweis Bauwerkzeug**: `tools/mkworker.py` erzeugt `qjs_worker_prelude.js`/`qjs_sw_prelude.js` aus den `//#W+`-Abschnitten neu; seit der letzten Ausfuehrung kamen dort Abschnitte (u. a. WebGPU) hinzu, die im Worker/Service Worker nicht laufen (`D.wg`).
  Die beiden erzeugten Dateien wurden deshalb NICHT neu erzeugt, sondern die Service-Worker-Aenderungen von Hand in `qjs_sw_prelude.js` (und `.tpl.js`) nachgezogen. Vor einem erneuten Lauf des Werkzeugs erst die Abschnittsauswahl pruefen.

## Etappe 8a (Nov 2026): HTTP/2

- **HTTP/2 (RFC 9113) mit HPACK (RFC 7541)** in `kernel/h2.c`/`h2.h`. TLS bietet jetzt ALPN `h2`, `http/1.1` an (`tls_verbinden_web`); waehlt der Server `h2`, laeuft der Verkehr ueber `h2.c`, sonst wie bisher ueber HTTP/1.1.
  Gilt fuer Seitenaufrufe, Unterressourcen und `fetch()`/XHR (`http.c` und `netstrom.c`); WebSocket bleibt HTTP/1.1. `http.c` baut die Anfrage weiter als HTTP/1.1-Text, `h2_strom_anfrage()` wandelt sie in HEADERS um und `h2_lesen()` liefert die Antwort
  als HTTP/1.1-artigen Strom zurueck; Weiterleitungen, Cookies, Content-Encoding, Zwischenspeicher und Download-Pruefer blieben unveraendert.
- **Multiplex**: bis 8 Stroeme je Verbindung, mehrere Tasks teilen eine TLS-Verbindung (eigene Sperre je Verbindung, da mbedTLS nicht nebenlaeufig ist). Flusskontrolle in beide Richtungen: 128 KB je Strom, 1 MB je Verbindung, grosse POST-Koerper werden innerhalb der Server-Fenster gesendet
  (getestet bis 900 KB). Verbindungen werden wiederverwendet; GOAWAY/Schliessen des Servers wird vor der Wiederverwendung erkannt. Leerlauf 30 s.
- **Test**: hypercorn (HTTP/2) mit eigener Test-CA: Protokoll `HTTP/2`, 16 parallele Anfragen, 3 MB Download, 900 KB POST (Pruefsumme stimmt), Kopfzeilen/mehrere Cookies, 404, gzip. HTTP/1.1 bleibt unveraendert (Regression geprueft).
- **`fetch()`**: Anfragekoerper bis 32 MB (vorher 65000 Byte). Antworten mit `Content-Encoding` (gzip, deflate, br) werden im streamenden Pfad (`netstrom.c`) jetzt entpackt (die Antwort wird dazu bis 64 MB gesammelt und am Ende entpackt, kein Strom-Teilbezug).
- **Grenzen**: kein Server-Push (abgeschaltet), keine Prioritaeten, kein h2c/Upgrade, kein Erweitertes CONNECT. Anfragen werden mit Literal-HPACK ohne Huffman/Indizierung gesendet (korrekt, aber nicht kompakt); Antworten werden vollstaendig dekodiert (Huffman, dynamische Tabelle 4096 Byte).
  Die fetch-Warteschlange startet mehr als 8 gleichzeitige Anfragen nur gestaffelt (unabhaengig von HTTP/2). Anfragekoerper werden komplett im Speicher gehalten.
- **Noch offen in Etappe 8**: nichts (8b IPv6 und 8c HTTP/3 folgen unten).

## Etappe 8b (Nov 2026): IPv6

- **Eigener IPv6-Stack** (`kernel/ip6.c`/`ip6.h`) neben IPv4: Ethernet-Typ 0x86DD, ICMPv6 (Echo, Neighbor Discovery, Router Solicitation/Advertisement), SLAAC (Praefix aus RA, Adresse aus MAC per EUI-64) plus Link-Local-Adresse, Nachbar-Cache, Pruefsummen mit Pseudo-Header. TCP (`tcp.c`) traegt ein v6-Flag (Verbindungen, Pruefsumme, MSS 1440).
- **DNS** bleibt UDP ueber IPv4; AAAA wird zusaetzlich zu A abgefragt (`dns_ziel_aufloesen`). Literale `http://[::1]:8080/` und `[2001:db8::1]` werden in Seiten, Unterressourcen und `fetch()` (`http.c`, `netstrom.c`) verstanden; Host-Zeile mit Klammern; TLS (`tls_verbinden_web6`) mit SNI/Zertifikatspruefung auf Hostname.
- **Verbindungsaufbau** "Happy-Eyeballs-lite": IPv6 zuerst, nach 3 s ohne Antwort Rueckfall auf IPv4 (sofern A-Eintrag vorhanden). Reines IPv4-Netz: einmaliges kurzes Warten auf Router-Advertisement, danach nur IPv4.
- **Shell**: `ip6` zeigt Adressen/Router, `ping <v6-Adresse>` sendet ICMPv6-Echo.
- **Test**: QEMU mit Python-Gegenstelle (Router, Nachbar, HTTP-Server, DNS): SLAAC, Seite + fetch ueber IPv6-Literal, 300 KB Download (Inhalt geprueft), AAAA per Hostname, Rueckfall bei unerreichbarer AAAA (Seite laedt ueber IPv4), reines IPv4-Netz ohne Regression.
- **Grenzen**: kein DHCPv6/RDNSS (DNS nur ueber IPv4), keine Privacy-Extensions, kein Pfad-MTU-Discovery (feste MTU 1500), keine Fragmentierung, Zertifikat-Pinning nur ueber IPv4. Shell-Befehle `ip6`/`ping <v6>` sind nur gebaut, nicht im Test geprueft.

## Etappe 8c (Nov 2026): HTTP/3 ueber QUIC + Alt-Svc

- **Neue Dateien**: `kernel/quic.c`/`quic.h` (QUIC-Transport, RFC 9000/9002), `kernel/quic_tls.c`/`quic_tls.h` (TLS 1.3 fuer QUIC, RFC 9001), `kernel/h3.c`/`h3.h` (HTTP/3 + QPACK + Alt-Svc-Speicher), `kernel/qpack_tabelle.inc` (statische QPACK-Tabelle, aus einer Referenzbibliothek erzeugt).
  mbedTLS liefert die Kryptografie (AES-GCM, AES-ECB fuer den Kopfschutz, SHA-256, X25519 ueber PSA, X.509 und Signaturpruefung); der Handshake selbst ist eigen, weil QUIC keine TLS-Datensaetze kennt und `quic_transport_parameters` braucht.
  Die Zertifikatskette wird mit `tls_kette_pruefen()` gegen dieselbe Vertrauensbasis geprueft wie bei HTTPS ueber TCP.
- **Alt-Svc** (RFC 7838): `Alt-Svc: h3=":443"; ma=...` einer HTTPS-Antwort (`http.c`) wird je Ursprung gemerkt (24 Eintraege, nur im Speicher, nicht gespeichert); `clear` loescht. Die naechste Verbindung (Seiten, Unterressourcen, `fetch()`/XHR) versucht zuerst QUIC.
  Scheitert der Aufbau (UDP gesperrt, kein Antwort-Paket in 2,5 s, Zertifikatsfehler, Server verlangt Retry usw.), wird der Eintrag 5 Minuten gesperrt und es geht wie bisher ueber TCP (HTTP/2 oder 1.1); bei Zertifikatsproblemen sieht der Nutzer dann die gewohnte Meldung der TCP-Verbindung (Nutzer hat das letzte Wort). Hosts mit vom Nutzer bestaetigter Ausnahme (Pin) nehmen immer TCP.
- **Anbindung**: HTTP/3-Verbindungen und -Stroeme laufen ueber die Nummernraeume von `h2.c` (Verbindung 100 + i, Strom 1000 + i), `http.c`/`netstrom.c` sehen sie wie HTTP/2-Stroeme (Antwort als HTTP/1.1-artiger Strom, Ende = -2). Wiederverwendung, Weiterleitungen, Cookies, Content-Encoding, Zwischenspeicher bleiben unveraendert. Bis 8 gleichzeitige Anfragen je Verbindung, bis 4 Verbindungen.
- **QUIC-Umfang**: Version 1, Initial/Handshake/1-RTT, CRYPTO- und STREAM-Rahmen mit Neuordnung (Ring je Strom, 128 KB), ACK-Bereiche, Verlusterkennung (Paketschwelle 3, Zeitschwelle 9/8 RTT, PTO mit Verdopplung), Neuuebertragung, NewReno (Anfangsfenster 10 Pakete, bis 768 KB), Flusskontrolle je Strom (128 KB) und Verbindung (1 MB) in beide Richtungen, PATH_CHALLENGE-Antwort, CONNECTION_CLOSE beim Schliessen. Leerlauf 30 s.
- **HTTP/3-Umfang**: Kontrollstrom mit SETTINGS, QPACK-Encoder-/Decoder-Strom (Kapazitaet 0: nur statische Tabelle und Literale, kein Blockieren), Anfragen mit Koerper (DATA-Rahmen), Antwort-HEADERS mit Huffman, Zwischenantworten (1xx) verworfen, GOAWAY merkt die Verbindung als nicht mehr verwendbar.
- **Test** (QEMU, Test-CA, aioquic-Server): Seite und `fetch()` ueber HTTP/3 ("proto: HTTP/3"), 16 parallele Anfragen, 3 MB Download, 900 KB POST (Pruefsumme stimmt), Kopfzeilen, 404; dasselbe mit 5 % Paketverlust in beide Richtungen (3 MB und POST unveraendert korrekt); Server ohne UDP-Antwort: Rueckfall auf HTTP/2, Seite laedt.
  Nicht getestet: Zertifikatsfehler ueber QUIC, Retry, Schluesselwechsel, echte Server im Internet.
- **Grenzen**: nur IPv4; kein Retry, keine Versionsaushandlung, kein 0-RTT/Sitzungswiederaufnahme, kein Schluesselwechsel (Key Update: ein Server, der waehrend der Verbindung die Schluessel wechselt, beendet sie faktisch; der Browser baut dann neu auf), keine Migration, feste Datagrammgroesse 1200 (keine Pfad-MTU-Erkennung), kein Pacing, kein ECN, keine HelloRetryRequest (Server, der keine x25519-Gruppe nimmt, -> TCP).
  TLS nur TLS_AES_128_GCM_SHA256, Signaturen ECDSA P-256/P-384 und RSA-PSS. Kein Server-Push, keine Priorisierung (WebTransport und QUIC-Datagramme: siehe Etappe 9b-2), keine dynamische QPACK-Tabelle. Alt-Svc nur fuer gleichen Host (`":port"`), nicht gespeichert, nur aus Seiten-/Unterressourcenantworten gelernt (nicht aus `fetch()`-Antworten). WebSocket bleibt HTTP/1.1.

## Etappe 9a (XSLT, SharedWorker, scroll-gesteuerte Animationen, Clear Key)
- **XSLT 1.0**: echter `XSLTProcessor` (importStylesheet, transformToFragment/-Document, set/get/removeParameter) auf dem vorhandenen XPath-Auswerter. Unterstuetzt template (match/name/mode/priority), apply-templates, call-template, for-each, if, choose, value-of, text, copy, copy-of, element, attribute, comment, processing-instruction, number, variable/param/with-param, sort, key()/xsl:key, message, einfache Stylesheets, Attributwert-Vorlagen, current(), generate-id(), format-number(), system-property(). Ausserdem (Nachtrag): import/include, apply-imports, attribute-set/use-attribute-sets, decimal-format, document() und `<?xml-stylesheet?>` auf XML-Seiten. include/import/document('..') kann nicht synchron geladen werden: nach `importStylesheet` werden Teile per fetch nachgeladen, `proc.ladeFertig` (Promise) abwarten, vorher wirft transform einen Fehler. document() nur mit Textliteral oder bereits geladenen Adressen. Nicht: namespace-alias, strip-space (Quellleerraum bleibt).
- **SharedWorker**: ein Worker je (Adresse, Name), jeder `new SharedWorker` bekommt einen Port (onconnect, port.onmessage/postMessage/start/close). Geteilt wird nur innerhalb eines Dokuments, nicht zwischen Tabs.
- **Scroll-Animationen**: `ScrollTimeline` und `ViewTimeline` fuer `element.animate(..., {timeline})`. CSS-Eigenschaft `animation-timeline`, `scroll()`/`view()` in Stylesheets sowie Bereichsangaben (animation-range) fehlen noch.
- **Clear Key (EME)**: `requestMediaKeySystemAccess('org.w3.clearkey')`, MediaKeys, MediaKeySession (generateRequest keyids/cenc/webm, update mit JWK, keyStatuses, close), `setMediaKeys`. Verschluesselte Medien (CENC) werden nicht entschluesselt, es gibt kein `encrypted`-Ereignis; Widevine/PlayReady werden abgelehnt.

## Etappe 9b-1 (WebAuthn / Passkeys)
- `navigator.credentials.create/get` mit `publicKey`, `PublicKeyCredential` (inkl. `toJSON()`, `getClientExtensionResults()`, `getPublicKey()`), `AuthenticatorAttestationResponse/AssertionResponse`. Software-Authenticator: ES256 (P-256) ueber PSA/mbedTLS (`kernel/ec_p256.c`, `D.ec`), Attestation `none`, `excludeCredentials`, `allowCredentials`, auffindbare Passkeys (leere Liste: juengster Passkey der Relying Party), Signaturzaehler, `credProps`.
- Speicherung dauerhaft im eigenen Namensraum `webauthn:v1` des Webspeichers (LSTORE.DAT), fuer Seiten-Skripte nicht ueber localStorage erreichbar, aber unverschluesselt auf dem Datentraeger.
- Nutzerpraesenz: nur mit vorheriger Nutzeraktion der Seite (`navigator.userActivation`). Ein eigenes Bestaetigungsfenster gibt es noch nicht (kommt mit der Berechtigungsoberflaeche in Etappe 10); Passkeys lassen sich noch nicht ueber eine Oberflaeche ansehen oder loeschen.
- Nicht: Nutzerverifikation (`userVerification: 'required'` wird mit NotAllowedError abgelehnt), conditional mediation, Sicherheitsschluessel (USB/NFC/BLE, hybrid), Algorithmen ausser ES256, Attestation-Formate ausser `none`, PRF/largeBlob, passwoerter/federated (`get` liefert null).
- Relying-Party-ID: Domain-Suffix des Hosts; IP-Adressen nur wenn die Seite selbst unter genau dieser Adresse laeuft und sie als sicherer Kontext gilt (lokales Netz, wie bei `isSecureContext` hier).
- Getestet in QEMU: create, doppelte Registrierung (InvalidStateError), get; Signatur und rpIdHash der Anmeldung mit Python/cryptography gegengeprueft (gueltig).

## Etappe 9b-2 (Geraete-APIs, WebRTC, WebCodecs, WebTransport)
Unterbau: `kernel/webgeraete.c` (USB/HID/Serial/Bluetooth, Auswahlfenster), `kernel/webrtc.c` (UDP-Steckdosen, DTLS ueber mbedTLS), `kernel/webcodecs.c`, `kernel/webtransport.c`. Alles laeuft ueber `D.geraet(op, a, b, puffer)` (qjs_dom.c). Der Kernel hat mbedTLS auch fuer DTLS (`MBEDTLS_SSL_PROTO_DTLS`, `..._DTLS_SRTP`) -- zweite Ausnahme neben HTTPS/QUIC.
- **WebUSB** (`navigator.usb`): requestDevice mit Auswahlfenster, getDevices, open/close, selectConfiguration, claimInterface, controlTransfer In/Out, transferIn/Out (Bulk, Interrupt), Anschluss-/Trennen-Ereignisse. Sichtbar sind nur Geraete, die der Kernel nicht selbst benutzt (keine Tastaturen/Maeuse, Speicher, Hubs, Audio, Kameras, Drucker, Bluetooth-Adapter, Netzwerk). Nicht: isochrone Uebertragungen, clearHalt/reset je nach Geraet, `filters` nur nach vendorId/productId/Klasse. Der xHCI-Treiber wurde nicht geaendert (die Seite benutzt die vorhandene Steuer-/Bulk-Schnittstelle des Kernels). Getestet in QEMU (usb-serial: Steuerung, Bulk Out/In).
- **WebHID** (`navigator.hid`): Code vollstaendig (requestDevice, open, sendReport, sendFeatureReport, receiveFeatureReport, inputreport-Ereignis, Berichtsbeschreibung), **in QEMU nicht getestet** (kein freies HID-Geraet vorhanden). Waehrend eine Seite ein HID-Geraet nutzt, ruht die Kernel-Abfrage dafuer.
- **Web Serial** (`navigator.serial`): COM2 bis COM4 (COM1 ist die Debug-Konsole), open mit Baudrate/Datenbits/Stoppbits/Paritaet, readable/writable-Streams, getSignals/setSignals. Getestet in QEMU (COM2-Echo).
- **Web Bluetooth** (`navigator.bluetooth`): requestDevice (LE-Suche, Auswahlfenster), GATT-Client (connect, getPrimaryService(s), getCharacteristic(s), readValue, writeValue(WithResponse/WithoutResponse), startNotifications, Beschreibungen nur gelesen), `BluetoothUUID`. **Nicht getestet** (kein Bluetooth-Adapter im Emulator). Kein Pairing aus der Seite, kein getDevices-Wiederverbinden.
- **NFC** (`NDEFReader`) fehlt: der Kernel hat keinen NFC-Treiber. Es gibt ihn nicht, die Seite sieht `undefined`.
- **WebRTC** (`RTCPeerConnection`): **nur Datenkanaele**. ICE mit host- und srflx-Kandidaten (STUN per IP oder DNS, kein TURN, kein mDNS-Maskieren, kein TCP-Kandidat), DTLS 1.2 (mbedTLS), SCTP selbst gebaut (Neuuebertragung, Fragmentierung, geordnet/ungeordnet, maxRetransmits-Grundform). `addTrack`/`addTransceiver` (Audio/Video-Medien, SRTP) werfen `NotSupportedError`. SRTP-Profil wird ausgehandelt (aiortc verlangt es), Medien werden aber nicht uebertragen. Getestet in QEMU gegen aiortc: Offerer-Rolle (open, Text, Binaer, 100-KB-Nachricht, close). Die Antworter-Rolle ist implementiert, aber nicht getestet; srflx ebenfalls nicht.
- **WebCodecs**: `VideoFrame`, `AudioData`, `VideoDecoder` (H.264, VP9, AV1 ueber die vorhandenen Dekoder des Videoplayers), `AudioDecoder` (Opus, AAC-LC, MP3), `ImageDecoder` (nur das erste Bild jedes Bildformats, der Browser-Bilddekoder: PNG, JPEG, GIF, WebP, AVIF, BMP). **Keine Encoder**: `VideoEncoder`/`AudioEncoder` sind vorhanden, `isConfigSupported` liefert aber `false` und `configure` wirft `NotSupportedError`. Getestet in QEMU: VideoFrame, AudioData, H.264 (4 von 5 Bildern, wenn der ganze Strom als ein Stueck uebergeben wird: der Bildpuffer ueberlaeuft), MP3, ImageDecoder (PNG). VP9/AV1/Opus/AAC-Wege nicht einzeln getestet.
- **WebTransport** (`new WebTransport(url)`): HTTP/3 mit erweitertem CONNECT (`:protocol webtransport`), SETTINGS (H3_DATAGRAM, ENABLE_WEBTRANSPORT, WT_MAX_SESSIONS), bidirektionale und unidirektionale Strome in beide Richtungen, Datagramme (RFC 9221/9297, bis ca. 1,1 KB), `close({closeCode, reason})` samt Gegenstelle-Capsule, `ready`/`closed`, `incomingBidirectionalStreams`/`incomingUnidirectionalStreams`. Eigene QUIC-Verbindung je Sitzung (kein Poolen; hoechstens 2 Sitzungen). QUIC bekam dafuer DATAGRAM-Rahmen, vom Server geoeffnete Strome (bis 64 je Verbindung, ohne MAX_STREAMS-Nachschub) und die Transportparameter 0x20 und 0x05. Nicht: `serverCertificateHashes` (wird ignoriert, das Zertifikat wird immer normal geprueft), Umrechnung der Strom-Fehlercodes (gehen unveraendert auf die Leitung), Flusskontroll-Capsules, `getStats()` liefert Nullen, Prioritaeten, `WebTransportError` ohne exakte Fehlercodes. Getestet in QEMU gegen aioquic: Aufbau, Bidi-Echo, Uni-Strom, Server-Strome, Datagramm-Echo, 200 KB Echo, Close.
- Bildspeicher: `browserbild_dekodieren` hat jetzt die Bildstruktur genullt (vorher blieben `alle`/`dauer` uninitialisiert; trat nur beim Freigeben ausserhalb des Browsers auf).
- Weiterhin offen (Etappe 10): Berechtigungsabfragen fuer diese APIs als eigene Oberflaeche, Notification-/Push-Simulation, Passkey-Verwaltung.

## Etappe 10 (PDF, Entwicklerwerkzeuge, dauerhafte Web-Daten, Berechtigungen, Benachrichtigungen, Passkey-Fenster, WebGL/WebGPU)
- **PDF**: ein PDF aus dem Netz (Content-Type `application/pdf` oder Endung `.pdf`) wird nach `C:\TEMP\<name>.pdf` geladen und im vorhandenen Programm `PDF.ELF` (PDF-Betrachter) geoeffnet; es gibt keinen zweiten Betrachter. Der Download steht auch im Download-Protokoll.
- **Interne Seiten** (`about:verlauf`, `downloads`, `favoriten`, `berechtigungen`, `passkeys`, `speicher`, `einstellungen`, Uebersicht): erzeugt aus `kernel/intern/*.html` (`tools/mkintern.py` -> `browserdaten_seiten.c`), Daten ueber `window.__win95` (nur auf `about:`-Seiten sichtbar, Ops 100-153 in `browserdaten.c`). Menue **Verwalten** im Browser. Verlauf (`VERLAUF.DAT`, 300 Eintraege) und Download-Protokoll (`DOWNLOADS.DAT`, 100) bleiben nach dem Neustart erhalten; Favoriten lassen sich loeschen und verschieben.
- **Entwicklerwerkzeuge** (Menue Verwalten > Entwicklerwerkzeuge, Taste F12 nur wenn die Seite sie weitergibt): Einblendung in der Seite mit Konsole (Ausgaben, Fehler, Eingabezeile mit Verlauf), Elemente (aufklappbarer Baum, Attribute, Position, berechnete Werte, Element loeschen, `$0`), Netzwerk (fetch/XMLHttpRequest), Anwendung (localStorage, sessionStorage, Cookies, IndexedDB-Namen, Service Worker abmelden, **Push senden**, Berechtigungen zuruecksetzen). Konsole und Netzwerkaufzeichnung laufen von Seitenbeginn mit. Grenze: keine Quelltext-Ansicht mit Haltepunkten, kein Profiler.
- **Dauerhafte Web-Daten**: IndexedDB und OPFS (`navigator.storage.getDirectory`) werden je Herkunft in `C:\WIN95OS\SYSTEM\WEBDATEN\` gespeichert (Kopf-JSON + Rohdaten, bis 30 MB je Herkunft und Art). Gespeichert werden Zahlen, Texte, Date, RegExp, Map, Set, Arrays, Objekte (auch mit Zyklen), ArrayBuffer, Typed Arrays, Blob/File, BigInt. Gesichert wird 250 ms nach einer abgeschlossenen Schreib-Transaktion; wer die Seite vorher verlaesst, kann die letzte Aenderung verlieren. `about:speicher` zeigt und loescht diese Daten; Menue Ansicht > Cookies/Speicher loeschen raeumt sie ebenfalls ab. `navigator.storage.persist()` fragt nach.
- **Berechtigungen**: `permissions:v1` je Herkunft; Abfragefenster (Erlauben / Blockieren) fuer Benachrichtigungen, Push, Standort, Zwischenablage lesen, Kamera, Mikrofon, dauerhaften Speicher. Ausgewertet von `Notification.requestPermission`, `Notification.permission`, `navigator.permissions.query`, `PushManager`, `geolocation` (erlaubt: POSITION_UNAVAILABLE, es gibt keine Ortungshardware), `storage.persist`. Verwaltung in `about:berechtigungen`. Kamera/Mikrofon fragen weiterhin ueber ihren eigenen Weg (nicht umgestellt).
- **Benachrichtigungen**: `new Notification` und `registration.showNotification` zeigen ein Fenster unten rechts (`WGW_TOAST`, Ops 20-22); Klick -> `click`, Schliessen/Zeitablauf (8 s, mit `requireInteraction` 30 s) -> `close`. Aus dem Service Worker heraus: `self.registration.showNotification`.
- **Push-Simulation**: `pushManager.subscribe/getSubscription/permissionState`, `PushSubscription` (Endpunkt `push.win95os.invalid`, Schluessel zufaellig; es gibt keinen Push-Dienst im Netz). Ausloesen nur ueber Entwicklerwerkzeuge > Anwendung > Push senden (oder `__pushSenden(text)` in der Konsole); der Service Worker bekommt ein echtes `push`-Ereignis, `notificationclick`/`notificationclose` gehen zurueck.
- **Passkeys**: Bestaetigungsfenster vor `create` (Konto, Website) und vor `get` (Auswahl des Passkeys, wenn mehrere passen); Verwaltung/Loeschen in `about:passkeys`.
- **WebGL**: `WEBGL_lose_context` (loseContext/restoreContext, `webglcontextlost`/`webglcontextrestored` mit `WebGLContextEvent`, getError = CONTEXT_LOST_WEBGL, Objekte werden ungueltig, `getExtension` nach der Wiederherstellung noetig). `antialias: true` glaettet beim Anzeigen Kanten per Nachfilter (nach Art von FXAA) - **keine echte Mehrfachabtastung**, `SAMPLES` bleibt 0. Komprimierte Texturen: `WEBGL_compressed_texture_s3tc` (+ `_srgb`), `_etc1`, `EXT_texture_compression_rgtc` (nur vorzeichenlos), `compressedTexImage2D/SubImage2D`; werden beim Hochladen nach RGBA8 entpackt (sRGB-Namen ohne Umrechnung). Nicht: ETC2/EAC, ASTC, BPTC, 3D-Varianten.
- **WebGPU**: nicht erweitert. Die Funktionsliste war bereits breit (Timestamp-Abfragen, Render-Bundles, Indirect, 16 Kanaele usw.); es fehlen weiterhin `texture-compression-*`, `shader-f16`, `subgroups`.
- Getestet in QEMU: PDF -> PDF.ELF, about:verlauf/downloads/speicher/passkeys/berechtigungen, Berechtigungsfenster + Toast, Passkey-Bestaetigung, Service-Worker-Push -> showNotification, IndexedDB/OPFS ueber Neustart, DXT1/DXT5/ETC1, Kontextverlust samt Wiederherstellung, Entwicklerwerkzeuge (Konsole, Netzwerk, Anwendung). Nicht live getestet: Download-Protokoll mit mehreren Eintraegen, Favoriten verschieben, Elemente-Reiter, RGTC.

## Etappe 11: Unicode im ganzen System, OTF/CFF, variable Schriften, Farb-Emoji
- **Oberflaeche (8x16-Zellraster):** `font_utf8.c` (`font_utf8_glyph`, `font_text_fb`, `font_utf8_zellen`). Latin-1 bleibt die Bitmap-Schrift, alles andere wird einmal aus den TrueType-Systemschriften auf 8x16 (CJK/Emoji: 16x16, zwei Zellen) gerastert und gepuffert (512 Eintraege); fehlt das Zeichen, steht ein Kaestchen. Ein einzelnes Byte >= 0x80, das kein gueltiges UTF-8 ist, gilt weiter als Latin-1 (Tastatur, aeltere Namen). Umgestellt: Fensterzeichnen (wm), Widgets, Explorer (Pfad, Namen, Groesse), Desktop-Symbole, Aufgaben-Manager, Bildschirmtastatur, Programme (`draw_text_at`), GUI-Systemaufruf fuer Anwenderprogramme. `widgets.c` bleibt fuer Userspace unveraendert (schwache Verknuepfung).
- **Dateinamen:** FAT32-Langnamen und exFAT lesen/schreiben UTF-16 <-> Systemname (Zeichen < U+0100 ein Byte wie bisher, ab U+0100 UTF-8, Ersatzpaare). Kurznamen mit Nicht-ASCII-Zeichen werden `_`. exFAT: die alte `_`-Ersatzregel entfaellt. In QEMU geprueft: `Привет_日本語.txt` und `Grüße_Ärger.txt` stehen im Explorer richtig.
- **Noch NICHT auf Unicode umgestellt (feste Zeichenzellen = ein Byte pro Zelle):** Konsole/CMD-Zellraster, WordPad-Textpuffer und Schreibmarke, Textfelder der Widgets (Bearbeiten/Rueckschritt arbeiten byteweise), Hex-Editor. Anzeige dort zeigt nur Latin-1 richtig. Es gibt keine nicht-lateinischen Tastaturbelegungen und keine IME; Unicode-Text kommt per Zwischenablage oder aus Dateinamen.
- **OpenType/CFF** (`cff.c`): `.otf` mit `CFF ` (Type-2-Charstrings, lokale/globale Subrs, CID-FDSelect, Flex-Operatoren); Kubiken werden in je 4 Quadratiken zerlegt. Geprueft mit Inter und Latin Modern. Nicht: CFF2, seac-endchar.
- **Variable Schriften** (glyf): fvar, avar, gvar (einfache Glyphen, IUP), HVAR (Vorschuebe). Der Schnitt waehlt `wght` = 400 bzw. 700 (fett), alle anderen Achsen Standard. Nicht: beliebige `font-weight`-Zwischenwerte, `font-variation-settings`, gvar fuer zusammengesetzte Glyphen (Akzentversatz bleibt unveraendert), MVAR, CFF2. Geprueft mit Lora (Host, Vergleich mit FreeType-Ausgabe).
- **Farb-Emoji** (`wf_farbbild`): CBDT/CBLC-Bitmaps (PNG, Formate 17-19), auf die Schriftgroesse verkleinert, mit Alpha gezeichnet; Systemschrift `NotoColorEmoji.ttf` (SIL OFL, +10 MB) fuer Zeichen ab U+1F000. Nicht: COLR/CPAL, sbix, ZWJ-Folgen/Flaggen/Hauttoene (Einzelzeichen), Farb-Emoji in der 8x16-Oberflaeche (dort einfarbiges Noto Emoji).
- **Webschriften-Grenze:** die Systemschriften zaehlen nicht mehr zur 10-MB-Grenze fuer Webschriften.
- **JPEG XL: NICHT umgesetzt.** Ein Dekoder ohne Referenz (cjxl/libjxl zum Erzeugen von Testbildern und Vergleichen) waere ungeprueft; Installation einer Referenzbibliothek wurde in dieser Sitzung nicht freigegeben.
