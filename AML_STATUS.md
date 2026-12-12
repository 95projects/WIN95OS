# AML-Interpreter — Stufe 1: Namespace-Parser + _HID/_CID-Katalog

**Status:** 🟡 Nativ gründlich getestet, **nie gegen echte Firmware
gelaufen** (kein AML in dieser Sandbox verfügbar).

**Umfang laut Absprache** (siehe Chat-Verlauf): ein enger, aber auf
mehrere Geräteklassen ausgelegter Interpreter — Akku, Netzteil,
Deckelschalter, `_HID`/`_CID`-Geräteerkennung, `_CRS`-Ressourcen
(I2C/SPI/GPIO), Bildschirmhelligkeit, Lüfter/Thermik. **Diese Stufe
liefert nur das Fundament:** Namespace aufbauen + `_HID`/`_CID`
finden, noch keine Methodenausführung (kommt in Stufe 2) und noch
keine Anbindung an Akku/Deckel/Touchpad (die nutzen weiterhin ihre
alten Notlösungen, bis das jeweils umgebaut wird).

## Grundlage

Die Bytestrom-Kodierung stammt 1:1 aus der offiziellen ACPI-6.5-
Spezifikation, Kapitel 20 (https://uefi.org/specs/ACPI/6.5/
20_AML_Specification.html, insbesondere Tabelle 20.2 "AML Byte
Stream Byte Values") — ein öffentlicher, vollständig dokumentierter
Standard, keine Herleitung aus fremdem Quellcode nötig (anders als
beim WLAN-Treiber-Vorhaben).

## Was funktioniert (`kernel/aml.{c,h}`)

- Vollständiges `PkgLength`-Dekodieren (1-3 Folgebytes)
- Vollständige `NameString`-Auflösung: `RootChar`, beliebig viele
  `ParentPrefixChar` (`^`), `NullName`, einzelnes `NameSeg`,
  `DualNamePrefix`, `MultiNamePrefix` — gegen einen echten
  Scope-Stapel aufgelöst, nicht nur oberflächlich geparst
- Rekursiver Abstieg durch `Scope`/`Device`/`PowerResource`/
  `ThermalZone` mit korrekt mitgeführtem Namespace-Pfad (beliebig
  tief verschachtelt, getestet bis 4 Ebenen: `\_SB.PCI0.I2C1.TPD0`)
- `_HID`/`_CID` in beiden üblichen Kodierungen: als kompilierter
  `EisaId()`-DWord (z.B. aus `EisaId("PNP0C0A")`) UND als reiner
  ASCII-String — beide dekodiert getestet
- `_CID` als `Package` mehrerer kompatibler IDs (gemischt DWord+String
  im selben Package)
- `_CRS` als rohe Byte-Folge gemerkt (Zeiger+Länge in den laufenden
  AML-Puffer, keine Kopie) — die eigentliche Auswertung der
  Ressourcenbeschreibung ist Stufe 4
- `Method()`-Deklarationen werden erfasst (Pfad + Argumentzahl aus den
  MethodFlags) und ihr Körper per `PkgLength` sauber übersprungen,
  OHNE ihn auszuführen — Ausführung ist Stufe 2
- Generisches Überspringen von allem, was für Stufe 1 nicht gebraucht
  wird, aber trotzdem korrekt durchquert werden muss, um dahinter
  liegende Geschwister-Objekte zu erreichen: `OperationRegion`,
  `Field`/`IndexField`/`BankField`, `If`/`Else`/`While`, `Mutex`/
  `Event`, `Alias`, `External`, die `CreateXxxField`-Familie, sowie
  die gängigen Rechen-/Vergleichsausdrücke (`Add`, `Subtract`, `And`,
  `Or`, `LEqual`, …) als `TermArg`, rekursiv

## Bewusste Einschränkungen (siehe Kommentar in `aml.h`)

- **Named-Objekte innerhalb von `If`/`Else`/`While`-Blöcken werden
  NICHT erfasst** — der ganze Block wird als Einheit per `PkgLength`
  übersprungen, ohne hineinzuschauen. In der Praxis selten (gilt
  selbst unter ASL-Autoren als schlechter Stil) und beim Testen
  absichtlich geprüft (siehe unten).
- **Eine nackte `MethodInvocation`, deren Zielmethode zum
  Parse-Zeitpunkt noch nicht bekannt ist** (Vorwärtsreferenz, oder in
  einer noch nicht geladenen Tabelle), kann nicht zuverlässig
  übersprungen werden (die Anzahl der TermArgs hängt von der
  Zielmethode ab) — bricht die jeweilige `TermList`-Ebene sauber ab,
  alles bis dahin Gefundene bleibt gültig. Ein Zähler
  (`serial_debug_print`) meldet beim Booten, wie oft das passiert ist.
- Komplexere `TermArg`-Ausdrücke innerhalb von `OperationRegion`-
  Grenzen (`RegionOffset`/`RegionLen`) werden nur in ihrer üblichen,
  einfachen Form unterstützt (Konstanten, LocalX/ArgX, die gängigen
  Zwei-Operanden-Rechenausdrücke) — exotischere Verschachtelungen
  brechen ebenfalls (kontrolliert) ab.

## Getestet (nativer Testaufbau, zwei Testfälle, 14 Prüfungen)

Programmatisch mit einem kleinen Python-Encoder erzeugte, exakt nach
Spezifikation kodierte AML-Schnipsel (Handkodierung wäre zu
fehleranfällig gewesen) — echter `aml.c`-Code gegen Stub-`acpi.c`
gelinkt und ausgeführt:

**Testfall 1** (`\_SB` mit 4 Geräten + einem `If`-Block):
- `BAT0` mit `_HID` als `EisaId`-DWord (`PNP0C0A`) — korrekt dekodiert
- `LID0` mit `_HID` als String (`PNP0C0D`) — korrekt dekodiert
- `TPD0` mit `_HID`-String UND `_CID`-`Package` (DWord+String gemischt)
  — beide Elemente korrekt dekodiert
- `MTH0` mit einer `Method()` VOR seinem `_HID` — Methode korrekt
  übersprungen, `_HID` danach trotzdem gefunden
- Ein `Device` versteckt in einem `If(One)`-Block — **bewusst NICHT**
  gefunden, wie dokumentiert
- Alle 9 Prüfungen bestanden

**Testfall 2** (4 Ebenen verschachtelt, wie beim echten I2C-Touchpad):
`\_SB.PCI0.I2C1.TPD0` mit `_HID` und `_CRS` als `Buffer`
- Pfadauflösung über 4 Verschachtelungsebenen exakt korrekt
- `_CRS`-Rohbytes byte-genau extrahiert
- Alle 5 Prüfungen bestanden

## Ehrlich offen

- **Nie gegen echte Firmware getestet.** Reale DSDTs sind oft deutlich
  größer, tiefer verschachtelt und benutzen gelegentlich Konstrukte,
  die in Testfällen nicht vorkommen — insbesondere die dokumentierten
  Einschränkungen oben könnten auf echter Hardware öfter greifen als
  gedacht. Der Abbruchzähler im Boot-Log zeigt das an.
- **Noch keine Anbindung an bestehende Treiber** — `akku.c`,
  `deckel.c`, `i2c_hid_touchpad.c` laufen unverändert mit ihren alten
  Notlösungen weiter. Das Umstellen auf `aml_geraet_nach_id_suchen()`
  ist ein separater, noch offener Schritt.
- **Kein `MethodInvocation`-Vorwärtsreferenz-Fallback** — siehe oben,
  ein bekannter, dokumentierter Kompromiss.

## Nächste Schritte (siehe Chat-Verlauf für die Gesamtreihenfolge)

- Stufe 2: Bytecode-Auswerter (Method-Ausführung) — braucht `_STA`
  für Akku/Deckel/Netzteil
- Stufe 3: `OperationRegion`-Feldzugriff inkl. `EmbeddedControl`-
  Protokoll — braucht `_BST`/`_BIF` (Akku) und Thermik
- Stufe 4: `_CRS`-Ressourcenbeschreibungen auswerten — löst das
  Dreifach-Raten im I2C-HID-Touchpad-Code ab
- Stufe 5: Bildschirmhelligkeit (`_BCL`/`_BCM`/`_BQC`)

## Fallback-Prinzip (wie besprochen)

Sobald Akku/Deckel/Touchpad auf den AML-Weg umgestellt werden: AML
zuerst versuchen, bei Fehlschlag (Katalog leer, Methode nicht
gefunden, Ausführungsfehler) automatisch auf die bestehenden
QEMU-spezifischen Notlösungen zurückfallen — kein Rückschritt, nur
ein zusätzliches Sicherheitsnetz.

---

# Stufe 2: Bytecode-Auswerter (Ganzzahl-Ausdrücke + Kontrollfluss)

**Status:** 🟡 Nativ gründlich getestet (12 Prüfungen, inkl. eines
echten, gefundenen und behobenen Bugs), **nie gegen echte Firmware
gelaufen**.

**Umfang** (siehe `kernel/aml_exec.h` für die volle Begründung):
Konstanten, `Local0-7`/`Arg0-6`, `Store`, die gängigen Rechen-/
Vergleichsausdrücke (`Add`/`Subtract`/`Multiply`/`Divide`/`Mod`/`And`/
`Or`/`Xor`/`Nand`/`Nor`/`ShiftLeft`/`ShiftRight`/`Not`/
`FindSetLeftBit`/`FindSetRightBit`/`LEqual`/`LGreater`/`LLess`/`LAnd`/
`LOr`/`LNot` inkl. der zusammengesetzten `LNotEqual`/`LLessEqual`/
`LGreaterEqual`-Sonderkodierung), `Increment`/`Decrement`,
`If`/`Else`/`While`/`Break`/`Continue`/`Return`, sowie rekursive
Methodenaufrufe (beliebig verschachtelt, mit Sicherheitsgrenze gegen
Endlosrekursion/-schleifen).

**Bewusst NICHT abgedeckt** (brauchen einen reicheren Wertetyp als
eine einzelne Ganzzahl — sinnvollerweise zusammen mit Stufe 3, wenn
Feldzugriff sowieso Buffer-Werte liefert): String, Buffer, Package,
Index, RefOf/DerefOf/CondRefOf, ObjectType, SizeOf, Concat/Mid/Match/
ToBuffer/ToString/…, Notify, Acquire/Release/Mutex, jeder
OperationRegion-Feldzugriff. Eine Methode, die davon eins braucht,
bricht sauber mit einem Fehler ab, statt falsch weiterzumachen — der
Aufrufer fällt dann auf die alte Notlösung zurück (siehe oben).

## Ein echter Bug, gefunden und behoben

Der native Test für eine `While`-Schleife schlug zunächst fehl:
**`Local0` (Byte `0x60`) als Store-Ziel wurde fälschlich als Beginn
einer 4-Byte-`NameString` gelesen** (die Ziel-Auflösung prüfte nicht
zuerst auf `LocalX`/`ArgX`, bevor sie general `NameString` zu lesen
versuchte) — dadurch wurden drei fremde, folgende Bytes mit
verschluckt und der ganze Rest der Methode verschoben gelesen. Mit
gezielten Debug-Ausgaben (Opcode+Position pro Schritt) in wenigen
Minuten eingegrenzt und an der Wurzel behoben: ein gemeinsamer
`supername_verbrauch()`-Helfer, der `Local`/`Arg` IMMER zuerst prüft,
an allen fünf betroffenen Stellen (Store, die Zwei-Operanden-
Rechenausdrücke, Divide, Not/FindSetBit, Increment/Decrement).

## Getestet (12 Prüfungen, ein Testfall mit 9 AML-Methoden)

Wieder mit demselben Python-Encoder-Ansatz wie Stufe 1 (garantiert
spezifikationskonforme Testdaten statt fehleranfälliger Handkodierung):

- `Return(42)` — einfache Konstante
- `Add(Arg0,Arg1)` — Zwei-Operanden-Arithmetik über Argumente
- `If/Else` — beide Zweige einzeln getestet
- `While`-Schleife mit `Local0`/`Increment` — genau der Fall, an dem
  der Bug oben hing
- Ein verschachtelter Methodenaufruf (eine Methode ruft eine andere)
- Eine Namensvariable, die über drei aufeinanderfolgende Aufrufe
  hinweg ihren Zustand behält (`Store`+`Add` als Zähler)
- Die `LNotEqual`-Sonderkodierung (`0x92 0x93`) — beide Wahrheitswerte
- Eine nicht existierende Methode — liefert sauber einen Fehlschlag
  statt eines Absturzes, wie es der Fallback-Mechanismus braucht

Alle 12 bestanden.

## Ehrlich offen

- **Nie gegen echte Firmware getestet** — reale `_STA`/ähnliche
  Methoden könnten Konstrukte benutzen, die hier nicht vorkommen.
- **Scope() innerhalb eines Methodenkörpers wird nicht unterstützt**
  (der Ausführungs-Scope bleibt für die ganze Methode fest) — in
  echter Firmware praktisch nie anzutreffen, aber ein bewusster,
  dokumentierter Kompromiss.
- **Noch keine Anbindung an echte Geräte** — das ist erst mit Stufe 3
  (Feldzugriff) praktisch sinnvoll, da die meisten echten `_BST`/`_LID`
  direkt auf den Embedded Controller zugreifen.

---

# Stufe 3: OperationRegion-/Feldzugriff (inkl. Embedded Controller)

**Status:** 🟡 Nativ gründlich getestet (33 Prüfungen über vier
Testfälle, inkl. eines echten Ende-zu-Ende-Durchlaufs), **nie gegen
echte Firmware/echte Hardware gelaufen** (EC-Protokoll insbesondere
nicht — Port-I/O lässt sich im Userspace nicht ausführen, nur die
Bit-Extraktions-/Region-Logik selbst).

**Neue Dateien:** `kernel/aml_field.{c,h}`. Erweiterungen in
`kernel/aml.{c,h}`: `OperationRegion()` wird jetzt tatsächlich
katalogisiert (Name, Adressraum, Offset, Länge) statt nur
übersprungen; `Field()`/`IndexField()` werden vollständig geparst
(jedes `NamedField` einzeln mit Bit-Offset/-Breite/Zugriffsart in den
Katalog, inkl. `ReservedField`/`AccessField`-Behandlung für die
Bit-Buchhaltung dazwischen).

## Unterstützte Adressräume

- **SystemMemory** — direkter Speicherzugriff (setzt vorherige
  Abbildung/Identity-Mapping voraus, wie der Rest des Projekts es
  für physische Adressen schon durchgehend annimmt)
- **SystemIO** — über die vorhandenen `inb`/`outb`
- **EmbeddedControl** — vollständiges EC-Protokoll (Befehl schreiben,
  Adresse schreiben, auf Bereitschaft warten, Datenbyte lesen/
  schreiben), mit einer **festen Versuchsobergrenze bei jeder
  Wartepolling-Schleife** — nach der Heap-Deadlock-Lehre aus diesem
  Projekt (siehe `SMP_STATUS.md`) wird hier nirgends unbegrenzt auf
  Hardware gewartet; ein nicht antwortender EC bricht sauber mit
  einem Fehler ab, statt das System einzufrieren.

**Bewusst NICHT unterstützt:** PCI_Config, SMBus, CMOS,
PCIBarTarget, IPMI, GenericSerialBus, GeneralPurposeIO, PCC — ein
Feld in einer dieser Regionen liefert sauber "nicht gefunden" statt
falsch weiterzumachen. `BankField()` bleibt (wie schon in Stufe 1)
komplett übersprungen, nicht katalogisiert.

## Eine bewusste, dokumentierte Vereinfachung: feste EC-Ports

Die beiden I/O-Ports für das EC-Protokoll (0x66 Status/Kommando, 0x62
Daten) sind **fest verdrahtet**, statt aus dem echten EC-Gerät
(`_HID` `PNP0C09`) und dessen `_CRS` gelesen zu werden — das wäre der
spezifikationstreue Weg, braucht aber Stufe 4 (`_CRS`-Auswertung).
0x66/0x62 sind seit den frühen 1990ern ein durchgehend eingehaltener
De-facto-Standard für den primären EC auf x86-PCs — eine bewusste
Vereinfachung, kein Rateversuch ins Blaue, aber eben eine Annahme,
die auf sehr ungewöhnlicher Hardware theoretisch nicht zutreffen
könnte.

## Bit-Extraktion und Read-Modify-Write

Felder werden byteweise aus der zugrundeliegenden Region gelesen
(so viele Bytes wie nötig, um `bit_offset`..`bit_offset+bit_breite`
abzudecken, bis zu 64 Bit), dann per Bitverschiebung/-maske
herausgelöst. Schreibzugriffe lesen zuerst den betroffenen
Byte-Bereich, ändern nur die eigenen Bits und schreiben zurück —
Nachbar-Bits (z.B. reservierte oder andere Felder im selben Byte)
bleiben unangetastet. `IndexField()`-Zugriffe laufen über die
Index/Data-Register-Choreografie (Byte-Index ins Index-Register
schreiben, dann das Data-Register lesen/schreiben), rekursiv über
dieselbe Feldzugriffs-Logik.

## Getestet (33 Prüfungen über vier Testfälle)

- **Katalogisierung:** `OperationRegion(EmbeddedControl,...)` +
  `Field()` mit `ReservedField`-Lücken — Bit-Offsets aller
  nachfolgenden `NamedField`s korrekt fortgeschrieben (14 Prüfungen)
- **Bit-Extraktion (echter Speicherzugriff):** ein 8-Bit-, ein
  16-Bit- und ein nicht-byte-ausgerichtetes 4-Bit-Feld — alle korrekt
  gelesen; Schreibzugriffe auf ein Einzelbyte-Feld und ein
  Halb-Byte-Feld — Nachbarbits nachweislich unangetastet (7 Prüfungen)
- **Ende-zu-Ende:** eine per Stufe 2 ausgeführte `_STA`-Methode
  (`If(LEqual(STAT,One)){Return(0x0F)} Return(0x00)`), deren `STAT`
  ein echtes `SystemMemory`-Feld ist — beide Wahrheitswerte korrekt
  (2 Prüfungen)
- Alle vorherigen Stufe-1/2-Tests erneut bestanden (keine Regression
  durch die Umsortierung/Erweiterung in `aml.c`)

Ein Fehler unterwegs gefunden — diesmal in der eigenen Testkonstruktion
(ein vermeintlicher "Platzhalter-Kommentar" hatte tatsächlich fünf
überzählige Bytes in den Teststrom geschrieben) — durch Byte-für-Byte-
Nachrechnen der Hex-Ausgabe selbst gefunden und behoben, kein Fehler
in `aml.c`/`aml_exec.c`/`aml_field.c` selbst.

## Ehrlich offen

- **EC-Protokoll nie gegen einen echten Embedded Controller getestet**
  — nur die Logik drumherum (Bit-Extraktion, Katalogisierung).
- **Feste EC-Ports** (siehe oben) statt aus `_CRS` gelesen.
- **Felder über 64 Bit Breite** werden abgelehnt (liefern sauber
  "nicht gefunden") — in der Praxis extrem selten für Status-/
  Steuerregister.
- **`GenericSerialBus`-`ConnectField`** (I2C/SPI-angebundene ECs)
  nicht unterstützt — bricht die jeweilige Feldliste sauber ab,
  bisher Gefundenes bleibt gültig.

---

# Stufe 2, Nachtrag: Paket-Rückgabewerte (`_BST`/`_BIF`)

`_BST` und `_BIF` (die eigentlichen Akku-Datenmethoden) geben ein
**Paket** mehrerer Ganzzahlen zurück, nicht eine einzelne — das deckte
Stufe 2 in ihrem ursprünglichen Umfang nicht ab. Gezielt erweitert
(nicht die volle Package-Sprache, nur "`Return(Package(){...})` mit
einfachen Konstanten als Elementen"):

- `aml_methode_aufrufen_mehrfach()` — neue öffentliche Funktion,
  liefert bis zu 16 Elemente
- **String-Elemente werden übersprungen statt die ganze Auswertung
  abzubrechen** — wichtig für `_BIF`, dessen letzte vier Elemente
  (Modell, Seriennummer, Typ, Herstellerinfo) Strings sind; diese
  werden als Platzhalter `0` geführt, die übrigen (numerischen)
  Elemente bleiben korrekt
- Getestet: ein synthetisches `_BST` (4 Elemente) und ein
  gemischtes `_BIF` (13 Elemente, davon 4 Strings) — beide korrekt
  ausgewertet, 12 Prüfungen bestanden

---

# Stufe 4: `_CRS`-Ressourcenbeschreibungen (I2C/SPI/GPIO)

**Status:** 🟡 Nativ getestet (9 Prüfungen), aber **nur gegen selbst
erzeugte Testdaten** — anders als bei den AML-Bytestrom-Stufen gibt es
hier keine öffentliche Bytestrom-Spezifikation, die ich direkt
abrufen konnte; das Byte-Layout stammt aus mehreren unabhängigen
Quellen (siehe unten), nicht aus einem echten Hardware-Mitschnitt.

**Neue Datei:** `kernel/aml_crs.{c,h}`. Wertet die rohen `_CRS`-Puffer
aus, die Stufe 1 bereits in `aml_geraet.crs_daten` sammelt.

**Quellenlage:**
- **I2C (`GenericSerialBus`, Tag `0x8E`):** Byte-Layout 1:1 aus
  Microsofts `PNP_SERIAL_BUS_DESCRIPTOR`/`PNP_I2C_SERIAL_BUS_DESCRIPTOR`
  (reshub.h, offizielle Treiber-Dokumentation) — hohe Zuversicht.
- **GPIO-Interrupt (Tag `0x8C`):** Feldreihenfolge doppelt bestätigt
  (echter ACPICA-Referenzquellcode `rsserial.c` UND EDK2/UEFI-Header
  `Acpi50.h`, zwei unabhängige, sich deckende Quellen) — die exakte
  Byte-Auffüllung des festen Kopfes hatte zwischen den Quellen eine
  kleine Diskrepanz (2 Byte), die sich nicht restlos auflösen ließ.
  **Deshalb eine Plausibilitätsprüfung eingebaut:** die aus dem
  Deskriptor gelesenen Offset-Felder (Pin-Tabelle, Ressourcenname)
  müssen in einer sinnvollen Reihenfolge innerhalb der
  Deskriptorgrenzen liegen — verletzt das eine dieser Bedingungen,
  wird "nicht gefunden" zurückgegeben statt falscher Werte.

**Unterstützt:** `GenericSerialBus`/I2C, `GpioInt`. **Nicht
unterstützt:** `GpioIo`, SPI/UART (werden erkannt, aber nicht
ausgewertet), klassische IRQ/DMA/Memory/IO-Deskriptoren.

**Getestet:** Ein `_CRS`-Puffer mit einem echten Beispiel aus einem
Community-Forum (`I2cSerialBusV2(0x0054, ..., 0x00061A80, ...,
"\_SB.PCI0.I2C0", ...)`, ein realer, von einem Nutzer bestätigt
funktionierender ACPI-Eintrag) plus einem selbst konstruierten
GPIO-Interrupt-Deskriptor — beide korrekt extrahiert (Adresse,
Geschwindigkeit, Bus-Pfad, Pin-Nummer, Modus, Polarität), 9 Prüfungen
bestanden.

**Ehrlich offen:** Die GPIO-Byte-Layout-Unsicherheit oben. Und: die
Tests prüfen nur, ob mein Code das erkennt, was mein eigenes
Verständnis der Spezifikation erwarten würde — keine echte,
unabhängig erzeugte Hardware-Bytefolge zum Gegenprüfen.

---

# Anbindungen: Akku, Deckel, Touchpad

Wie besprochen: AML-Weg zuerst versuchen, bei Fehlschlag automatisch
auf die bestehende Notlösung zurückfallen — kein Rückschritt, nur ein
zusätzliches Sicherheitsnetz.

- **`akku.c`:** sucht zuerst ein Gerät mit `_HID` `PNP0C0A`
  (Control-Method-Akku, ACPI-Standard). Bei Erfolg: `_BIF` einmalig
  für die Vollladungskapazität, `_BST` für Zustand/Rate/Ladung bei
  jeder Abfrage — beide liefern echte Einheiten (mAh/mA), werden auf
  dieselbe 0–10000-Skala umgerechnet, die die bestehenden
  `akku_prozent()`/`akku_restlaufzeit_minuten()`-Formeln erwarten, also
  bleiben die unverändert. Schlägt `_BST` fehl, fällt der Code auf die
  alte QEMU-spezifische `DBST`-Suche zurück.
- **`deckel.c`:** sucht ein Gerät mit `_HID` `PNP0C0D` (Lid-Gerät),
  ruft dessen `_LID`-Methode auf (einfacher Wahrheitswert, voll durch
  Stufe 2 abgedeckt). Bei Fehlschlag: alte `LIDS`-Bytescan-Notlösung.
- **`i2c_hid_touchpad.c`:** die I2C-Adressensuche läuft jetzt zuerst
  über den validierten Stufe-4-`_CRS`-Weg (über den kompletten
  Stufe-1-Katalog), erst bei null Treffern über die alte rohe
  Byte-Suche. Als Nebenprodukt wird ein gefundener GPIO-Interrupt-
  Deskriptor jetzt geloggt (noch nicht für echten interruptgesteuerten
  Betrieb genutzt — bleibt bei Abfragebetrieb).

**Ehrlich offen:** Der ACPI-Gerätepfad eines I2C-Bus-Controllers aus
`_CRS` (z.B. `"\_SB.PCI0.I2C1"`) wird noch nicht auf einen unserer per
PCI-Klasse erkannten Controller abgebildet (bräuchte eine
ACPI-Pfad-zu-PCI-Bus/Gerät/Funktion-Auflösung über `_ADR`, die es noch
nicht gibt) — der Touchpad-Code probiert deshalb weiterhin alle
erkannten Controller durch, jetzt aber mit der exakten (statt
geratenen) I2C-Adresse.

---

# Stufe 5: Bildschirmhelligkeit (`_BCL`/`_BCM`/`_BQC`)

**Status:** 🟡 Nativ getestet (6 Prüfungen), nie gegen echte Firmware
gelaufen. Deutlich kleiner als die vorherigen Stufen — braucht keine
neue Bytestrom-Ebene, nur Katalog (Stufe 1) + Methodenausführung
inkl. Paket-Rückgabe (Stufe 2).

**Neue Datei:** `kernel/helligkeit.{c,h}`.

**Besonderheit gegenüber Akku/Deckel:** `_BCL`/`_BCM`/`_BQC` hängen
laut ACPI 6.5 Anhang B ("Video Extensions") an keinem festen `_HID` —
das Display-Ausgabegerät wird normalerweise über `_ADR` innerhalb
eines Grafikkarten-Geräts identifiziert, nicht über eine ID wie beim
Akku. `helligkeit_init()` sucht deshalb nicht nach einer ID, sondern
nach dem ERSTEN katalogisierten Gerät, das alle drei Methoden
gleichzeitig besitzt.

**`_BCL`-Sonderfall beachtet:** Die ersten beiden Elemente der von
`_BCL` zurückgegebenen Liste sind laut Spezifikation die vom
Hersteller empfohlenen Werte für Akku-/Netzbetrieb (die auch nochmal
später in der Liste auftauchen) — werden übersprungen, der Rest gilt
als die eigentliche Stufenliste.

**`helligkeit_setzen()` rundet auf die nächstgelegene tatsächlich
unterstützte Stufe** statt den angeforderten Wert ungeprüft
durchzureichen — viele Bildschirme lehnen beliebige Zwischenwerte ab.
Im Test bestätigt: Anfrage 76% bei Stufen {0,10,…,100} wird korrekt
auf 80% gerundet, Anfrage 3% auf 0%.

**Getestet:** ein simuliertes Display-Gerät mit allen drei Methoden
(`_BQC` liest/​`_BCM` schreibt eine gemeinsame Namensvariable) — Lesen
der Anfangshelligkeit, Setzen mit Rundung nach oben UND unten, alle
6 Prüfungen bestanden.

**Noch offen:** Keine UI-Anbindung (Bedienelement/Tastenkürzel) in
dieser Lieferung — nur die Backend-API
(`helligkeit_vorhanden()`/`_prozent()`/`_setzen()`), bereits beim
Booten eingehängt und im Treiber-Log sichtbar.


## Nachtrag (25.09.): PCI-Brücken-bewusste ACPI-Auflösung + Opcode-Lücken geschlossen

**Anlass:** Reale Hardware zeigte Maus/Tastatur-Ausfall NUR am
Mainboard-Rear-I/O-USB-Anschluss (Ursache: ACPI-Power-Resource nicht
aktiviert, siehe XHCI_REAL_HARDWARE_BUG.md) — bei der Fehlersuche
stellte sich heraus, dass die bisherige `_ADR`-Zuordnung
PCI-Gerät→ACPI-Namespace-Knoten bus-blind war (erster Treffer über
alle Geräte hinweg, ohne Rücksicht auf PCI-Brücken-Hierarchie).

**Neu in `kernel/xhci.c`:** `pci_bruecken_kette_ermitteln()`
rekonstruiert die tatsächliche Bus-0→Ziel-Bus-Brückenkette (über das
Secondary-Bus-Number-Register jeder PCI-zu-PCI-Brücke), und
`acpi_pfad_fuer_pci_ermitteln()` läuft diese Kette Sprung für Sprung
im ACPI-Katalog ab (`_ADR`-Abgleich, Nachfahre-Prüfung per
Pfad-Präfix, Scope()-Zwischenebenen transparent). `_ADR`-Werte sind
laut ACPI-Spezifikation nur INNERHALB des jeweiligen Bus/Brücken-
Gültigkeitsbereichs eindeutig — ohne Brücken-Bewusstsein konnte die
alte, bus-blinde Suche bei mehreren PCI-Funktionen mit denselben
Device/Function-Nummern hinter verschiedenen Brücken das falsche
ACPI-Gerät treffen. `xhci_acpi_ps0_versuchen()` versucht jetzt zuerst
diesen bus-bewussten Weg und fällt nur bei dessen Fehlschlag auf das
alte, bus-blinde Verfahren zurück.

**Dabei gefunden und behoben: `ProcessorOp` (Ext-Opcode 0x83) fehlte
komplett** im Parser (`termlist_parsen()` in `kernel/aml.c`) — ein seit
ACPI 6.0 offiziell veralteter, aber in der Praxis (u.a. in QEMUs
eigenem DSDT für CPU-Objekte) weiterhin sehr verbreiteter Opcode.
Das war die Ursache des einen Parse-Abbruchs, der bisher sowohl in
QEMU als auch im echten Hardware-Log als "1 TermList-Ebene(n)
vorzeitig abgebrochen" auftauchte (per neuer Diagnose-Ausgabe exakt
als `Ext=0x83` identifiziert — siehe unten). Behandelt jetzt wie
`Device()`/`PowerResource()`: `scope_artig_parsen()` mit 6
Kopf-Bytes vor der TermList (ProcID(1)+PblkAddr(4)+PblkLen(1)), nicht
als eigenständiges Katalog-Gerät erfasst (kein `_HID`/`_ADR`-Vergleich
dafür nötig). **In QEMU bestätigt:** vor dem Fix exakt 1 Abbruch im
Log, danach 0.

**Zusätzliche Opcode-Lücken in `termarg_ueberspringen()` geschlossen**
(bisher fielen diese fälschlich auf den MethodInvocation-Fallback und
konnten bei fehlgeschlagener Methodennamen-Auflösung einen Abbruch
auslösen): `CondRefOf` (Ext-Opcode 0x12), `ObjectType` (0x8E),
`Match` (0x89), `Mid` (0x9E), `ToString` (0x9C), `CopyObject` (0x9D).
Alle als reine Bytestrom-Überspringlogik (Stufe 1 betritt keine
Werte, siehe Gesamteinordnung oben) — `CondRefOf` und `CopyObject`
behandeln ihr Quell-/Zielobjekt vereinfacht als NullName/NameString/
Local/Arg (das in der Praxis Übliche), `Match` überspringt seine
beiden rohen MatchOpcode-Bytes korrekt OHNE sie als TermArg zu lesen
(ACPI 6.5, 19.6.74).

**Neue Diagnose-Hilfe (`aml_abbruch_diagnose()` in `kernel/aml.c`):**
Jeder verbleibende Parse-Abbruch gibt jetzt zusätzlich zur
Zähler-Zeile eine konkrete Zeile mit Opcode, ggf. Ext-Opcode und
Byte-Position aus (`Opcode=0x.. Ext=0x.. Pos=0x........`) — damit ein
zukünftiger Abbruch auf einem anderen Board sofort sagt, welcher
Opcode als nächstes fehlt, statt nur die Anzahl zu nennen.


## Nachtrag (26.09.): 5 gezielte Hardwarekompatibilitäts-Lücken geschlossen

**Anlass:** Auf Wunsch systematisch die verbleibenden bekannten
Lücken durchgegangen (siehe Gesamteinordnung oben) — alle fünf
zusammen umgesetzt, nicht nur eine Teilmenge.

**1) Benannte Objekte in If/Else/While jetzt erfasst.** `termlist_parsen()`
(Stufe 1, `kernel/aml.c`) steigt beim `If`/`While`/`Else` jetzt in den
Blockkörper ab (Prädikat wird dabei nur übersprungen, nicht
ausgewertet — Stufe 1 führt nichts aus), statt den ganzen Block per
`PkgLength` als Einheit zu überspringen. Grund: reale Firmware
wickelt `Device()`-Deklarationen häufig in
`If (CondRefOf(...)) { Device(...) }` für BIOS-Abwärtskompatibilität
ein — das blieb bisher unkatalogisiert.

**2) Vorwärtsreferenzen bei nackten Methodenaufrufen deutlich
entschärft.** `aml_katalog_aufbauen()` macht jetzt einen
**Vorlauf-Durchgang** über DSDT+alle SSDTs, der ausschließlich
`Method()`-Namen+Argumentzahlen einsammelt (`methode_registrieren()`,
dedupliziert), bevor der eigentliche Katalog-Aufbau (zweiter,
vollständiger Durchgang) beginnt. Trifft der echte Durchgang auf eine
Methode, die erst später im selben oder einem späteren SSDT deklariert
ist, ist sie jetzt meist schon bekannt. Bewusst nicht gelöst: eine
Methode, die der Vorlauf selbst erst NACH einem eigenen Abbruchpunkt
erreicht hätte — seltener Grenzfall, bricht weiterhin nur die
jeweilige TermList-Ebene sauber ab.

**3) Bytecode-Auswerter (Stufe 2, `kernel/aml_exec.c`) um mehrere
Opcodes erweitert, die bisher jede Methode, die sie benutzte, mit
einem Fehler abbrechen ließen:**
- `CondRefOf` — jetzt eine ECHTE Existenzprüfung (Methode/
  Namensvariable/Feld), keine reine Skip-Logik mehr wie in Stufe 1.
  Deckt die sehr verbreitete
  `If (CondRefOf (_OSC)) { ... }`-Abwärtskompatibilitätsprüfung ab.
- `ObjectType`/`SizeOf` — strukturelle Klassifizierung (Methode=8,
  Feld=5, Namensvariable=1/Integer, sonst 0/Uninitialized) bzw. feste
  Größe 8 (Byte) für alles, was dieser Interpreter kennt. Ehrliche
  Grenze: für echte String-/Buffer-/Package-Größen bräuchte es einen
  reicheren Wertetyp (siehe unten) — wird hier nicht vorgetäuscht.
- `Notify` — bewusstes No-Op (kein Konsument im System), Operanden
  werden korrekt übersprungen statt die TermList abzubrechen.
- `Acquire`/`Release`/`Reset`/`Signal`/`Wait` — bewusste No-Ops
  (`Acquire` liefert immer "sofort erworben", `Wait` immer "sofort
  signalisiert") — dieses Projekt hat keine echte Nebenläufigkeit,
  um die es bei Mutex/Event ginge.
- Weiterhin NICHT unterstützt (bewusst, siehe `aml_exec.h`): String/
  Buffer/Package als eigenständige Werte, `Index`, echtes
  `RefOf`/`DerefOf`, `Concat`/`Mid`/`Match`/`ToBuffer`/`ToString` —
  das bräuchte einen Wertetyp jenseits einer einzelnen Ganzzahl für
  JEDEN Local/Arg/Namensvariablen-Slot, also einen grundlegenden
  Umbau des Ausführungsrahmens statt einer gezielten Ergänzung.

**4) `PCI_Config`-Adressraum jetzt unterstützt** (`kernel/aml_field.c`):
Bus/Device/Function werden aus dem `_ADR` des umschließenden Geräts
abgeleitet (`struct aml_region.geraet_pfad`, neu in `kernel/aml.h`,
beim `OperationRegion`-Parsen mitgeschrieben), Zugriff über die neue
Funktion `pci_write8()` (`kernel/pci.c`) plus dem bereits vorhandenen
`pci_read8()`. **Bewusste Vereinfachung:** die Busnummer wird immer
als 0 angenommen (keine PCI-zu-PCI-Brücken-Auflösung wie in
`xhci.c`) — deckt den weit überwiegenden Praxisfall ab (Chipsatz-/
LPC-Brücken-Register direkt unter der Root-Bridge), ist aber für ein
Gerät hinter einer echten Bridge falsch. `SMBus` bleibt bewusst
unterstützt-NICHT (kein SMBus-Host-Controller-Treiber in diesem
Projekt vorhanden) — liefert weiterhin sauber "nicht gefunden".

**5) `GpioIo`-`_CRS`-Deskriptoren jetzt ausgewertet** (`kernel/aml_crs.c`,
neue Funktion `aml_crs_gpio_io_suchen()`) — gleiches, bereits
zweifach bestätigtes Byte-Kopflayout wie `GpioInt`, nur nach
`GpioConnectionType` unterschieden (`gpio_kopf_pruefen()` jetzt für
beide gemeinsam). **`BankField()`** wird nicht mehr wholesale
übersprungen, sondern wie `Field()`/`IndexField()` katalogisiert
(`struct aml_feld.ist_bankfeld`/`bank_auswahl_pfad`/`bank_wert`, neu
in `kernel/aml.h`) — vor jedem Zugriff wird der konstante `BankValue`
in das Bank-Auswahlregister geschrieben (`kernel/aml_field.c`), dann
wie ein normales `Field()` zugegriffen. Nur ein KONSTANTER `BankValue`
wird unterstützt (ein berechneter Ausdruck bliebe unkatalogisiert,
Rest des Parse-Laufs geht sauber weiter).

**Getestet:** `make clean && make` fehler-/warnungsfrei (inkl. der
neuen Dateien). QEMU-Boot bis zur Startauswahl, keine neuen
Panics/Faults/Resets, `[OK] AML: 53 Geraet(e) im Namespace gefunden`
ohne einen einzigen `g_abbrueche`-Hinweis im Log (vorher: 1, siehe
Nachtrag 25.09.) — Akkustand/Deckelschalter/Intel-HDA weiterhin
funktionsfähig. Ein echtes PCI_Config- oder GpioIo-nutzendes
Firmware-Beispiel lag für diesen Test nicht vor (QEMUs eigenes DSDT
braucht keins) — die neuen Codepfade sind gegen die ACPI-6.5-
Spezifikation gebaut und kompilieren/booten sauber, eine Bestätigung
auf echter Hardware mit passendem Gerät steht noch aus.
