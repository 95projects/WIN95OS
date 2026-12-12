Testseiten fuer gzip/deflate, ES-Module, MutationObserver/IntersectionObserver/ResizeObserver und Web Streams (QEMU, Browser des Systems).
Server: cd in dieses Verzeichnis kopieren/anpassen (gzserver.py liefert /tmp/www mit gzip, /deflate/... mit zlib, /chunk/... chunked) und
http://10.0.2.2:8083/m.html | obs.html | stream.html | gz.html im Browser oeffnen. Erwartet siehe BROWSER_STATUS.md (Abschnitt "Moderne Seiten").
Rechnertest fuer inflate: gcc -w -O1 -Ikernel -o /tmp/inflatetest tools/inflate_test/inflate_test.c kernel/inflate.c -lz && /tmp/inflatetest

Netzstrom (WebSocket/EventSource/fortlaufendes fetch): python3 strom_server.py 8084 starten, im System http://10.0.2.2:8084/net.html oeffnen. Erwartet: WS Text + 102400 Byte binaer OK + close code=4001; SSE msg id=1..6; langsam: Stuecke im Abstand ~0,6 s; gross: 12582912 Byte, Inhalt OK.
