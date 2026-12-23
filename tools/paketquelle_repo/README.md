# WIN95OS-Pakete

**English / Deutsch**

Public package source for [Win95OS](https://github.com/95projects/WIN95OS):
programs you can install with `95get` or from the Control Panel.

Öffentliche Paketquelle für [Win95OS](https://github.com/95projects/WIN95OS):
Programme, die du mit `95get` oder über die Systemsteuerung installieren kannst.

## Use / Benutzen

Requires Win95OS v0.3.0 or newer.

Ab Win95OS v0.3.0.

This source is built into Win95OS as `95projects` and switched on. Nothing
has to be set up.

Diese Quelle ist in Win95OS als `95projects` fest eingetragen und
eingeschaltet. Einzurichten ist nichts.

Command Prompt / Eingabeaufforderung:

```
95get suche
95get install <name>
```

Switch it off or on / aus- oder einschalten: `95get quelle aus 95projects`,
`95get quelle an 95projects`

With a window / mit Fenster: Control Panel → Software → **Package source...** /
Systemsteuerung → Software → **Paketquelle...**

Packages (`.PKG`) open the normal installer, which shows the rights the
program asks for. Nothing is installed without your confirmation.
Portable programs (`.ELF`) are copied to `C:\Programme`.

Pakete (`.PKG`) öffnen den normalen Installer, der die Rechte des Programms
anzeigt. Ohne deine Bestätigung wird nichts installiert. Portable Programme
(`.ELF`) landen in `C:\Programme`.

## Contents / Inhalt

`INHALT.TXT` lists every program with version, size and SHA-256.

`INHALT.TXT` listet jedes Programm mit Version, Größe und SHA-256.

## Signature / Signatur

The catalog (`KATALOG.SIG`) is signed with the same key as the Win95OS
updates. Win95OS checks it against the certificate built into the system.
The signature confirms where the packages come from – not that a program is
harmless. What an installed program may do is limited by its rights.

Der Katalog (`KATALOG.SIG`) ist mit demselben Schlüssel signiert wie die
Win95OS-Updates. Win95OS prüft ihn gegen das eingebaute Zertifikat. Die
Signatur bestätigt die Herkunft der Pakete – nicht, dass ein Programm
harmlos ist. Was ein installiertes Programm darf, begrenzen seine Rechte.

## Contributing / Mitmachen

Pull requests are not accepted. To suggest a program, open an issue with a
link to its source code. There is no guarantee that a suggestion is taken up.

Pull Requests werden nicht angenommen. Wer ein Programm vorschlagen möchte,
öffnet ein Issue mit Link zum Quellcode. Es gibt keine Garantie, dass ein
Vorschlag übernommen wird.

You can also run your own source with your own key; nobody needs approval from
this repository for that. / Du kannst auch eine eigene Quelle mit eigenem
Schlüssel betreiben, dafür braucht niemand eine Freigabe von hier.

Build your own programs and your own package source:
[programm-sdk](https://github.com/95projects/WIN95OS/tree/main/programm-sdk) and
[PAKETQUELLE.md](https://github.com/95projects/WIN95OS/blob/main/PAKETQUELLE.md).

Eigene Programme und eine eigene Paketquelle bauen: siehe die Links oben.

## License / Lizenz

MPL-2.0 unless a package states otherwise. Provided as is, without warranty.

MPL-2.0, sofern ein Paket nichts anderes angibt. Ohne Gewähr.
