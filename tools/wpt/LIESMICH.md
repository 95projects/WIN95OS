# Chromium-Abgleich mit den Web-Platform-Tests

Werkzeuge, mit denen die Browser-Engine gegen die offizielle Testsuite (web-platform-tests, dieselbe, gegen die Chromium
geprueft wird) und gegen ein echtes Chromium verglichen wird. Laeuft nur auf dem Host (Linux), nicht im Win95OS.

Vorbereitung:

    cd tools/wpt
    git clone --depth 1 --filter=blob:none --sparse https://github.com/web-platform-tests/wpt.git wpt
    cd wpt && git sparse-checkout set resources fonts css dom html/dom url encoding && cd ..
    sh ../canvastest/lauf.sh ../canvastest/pages/c0.html 100 100 10      # baut build/canvastest/harness

- `wpt.py ref <ordner>` Reftests: Test und Referenz mit unserer Engine rendern (800x600, Schrift Ahem), Pixel vergleichen.
  Seiten mit Bildern werden uebersprungen (der Harness laedt keine Bilder). XHTML-Dateien laufen im XHTML-Modus.
- `wpt.py js <ordner>` testharness.js-Tests: zaehlt bestandene Untertests (Ausgabe ueber die serielle Konsole).
- `nachlauf.py <alt.json> <praefix> [ref|js] [neu.json]` neuen Harness (`HARNESS=...`) gegen einen alten Stand: besser/schlechter.
- `chr.py ref <liste|praefix>` Gegenprobe in Chromium (Playwright): bestehen die Tests dort?
- `zeig.py <test>` Bild: unser Test | unsere Referenz | Chromium. `eigen.py <seite.html>` eigene Seite: unsere Engine | Chromium.
- `oberflaeche.js`, `ob2.js` Schnittstellenliste (globale Klassen und Prototyp-Mitglieder) fuer den Vergleich mit Chromium.

## Weitere Werkzeuge (Nov 2026)
- `lauf_dir.py <ausgabe.json> <verzeichnis>...` -- alle Reftests eines Verzeichnisses mit `$HARNESS` laufen lassen (ohne alte Ergebnisdatei).
- `netztest/` -- Win95OS in QEMU mit echten Webseiten und kuenstlichem Paketverlust pruefen: `bruecke.py` verbindet QEMU (`-netdev dgram`, UDP 5555/5556)
  mit einem tap0-Geraet und verwirft/verzoegert Rahmen (`VERLUST=0.03 VERZ=0.05`), `relay.py` leitet :443 (nach SNI) und :80 (nach Host) ueber
  einen HTTPS-Proxy weiter, `alles.sh` startet beides plus dnsmasq (DHCP, alle Namen -> 10.9.0.1). Braucht root, /dev/net/tun, iproute2, dnsmasq.
