# Update server for Win95OS / Update-Server für Win95OS

An update server is an ordinary HTTP server that delivers a folder (`http://` and
`https://`; the package is signed, see [UPDATE_ERSTELLEN.md](UPDATE_ERSTELLEN.md)).

Ein Update-Server ist ein gewöhnlicher HTTP-Server, der einen Ordner ausliefert
(`http://` und `https://`; das Paket ist signiert, siehe
[UPDATE_ERSTELLEN.md](UPDATE_ERSTELLEN.md)).

## Creating the folder / Ordner erzeugen

On the build PC (WSL/Linux, python3) / Auf dem Bau-PC (WSL/Linux, python3):

```
python3 tools/erstelle_update.py
```

- Only changed files go in: kernel.bin, EFI files, `Programme\*.ELF`, `Pakete\*.PKG`,
  `LINUX.000` …
- Files over 32 MB (Linux image) are stored as `<name>.TEIL0000`, `.TEIL0001` … (4 MB
  each). The client downloads part by part, repeats a part up to 3 times, appends, and
  at the end checks size and CRC of the whole file.
- A network update of the Linux image (700 MB) blocks the user interface while
  downloading; in the emulator about 4 MB/s.

- Nur geänderte Dateien kommen hinein: kernel.bin, EFI-Dateien, `Programme\*.ELF`,
  `Pakete\*.PKG`, `LINUX.000` …
- Dateien über 32 MB (Linux-Abbild) liegen als `<name>.TEIL0000`, `.TEIL0001` … (je
  4 MB). Der Client lädt Teil für Teil, wiederholt einen Teil bis zu 3×, hängt an und
  prüft am Ende Größe und CRC der ganzen Datei.
- Ein Netz-Update des Linux-Abbilds (700 MB) blockiert die Oberfläche während des
  Ladens; im Emulator ca. 4 MB/s.

## Delivering the folder / Ordner ausliefern

Any web server for static files (nginx, Apache, `python3 -m http.server`). The folder
must be under the base URL: `<URL>/UPDATE.DAT`, `<URL>/Pakete/LINUX.PKG`,
`<URL>/LINUX.000.TEIL0000` …

Jeder Webserver für statische Dateien (nginx, Apache, `python3 -m http.server`). Der
Ordner muss unter der Basis-URL liegen: `<URL>/UPDATE.DAT`, `<URL>/Pakete/LINUX.PKG`,
`<URL>/LINUX.000.TEIL0000` …

## In Win95OS

Control Panel → Updates → "Network (HTTP/HTTPS server)" → **Change address...** (e.g.
`http://192.168.1.20:8000`) → **Open update program** → View → Check for updates → tick
→ View → Apply ticked.

Systemsteuerung → Updates → „Netzwerk (HTTP/HTTPS-Server)“ → **Adresse ändern...**
(z. B. `http://192.168.1.20:8000`) → **Update-Programm öffnen** → Ansicht → Nach Updates
suchen → Haken setzen → Ansicht → Angehakte einspielen.

## Observed / Beobachtet

- In the emulator, "System Check → Rebuild manifest" crashed (also with the previous
  kernel); the system manifest is normally created during installation.
- virtio-net: the receive ring was not re-announced after large bursts (all further
  connections failed with a timeout) – fixed (`virtio_net_poll`).

- Im Emulator stürzte „Systemprüfung → Manifest neu erstellen“ ab (auch mit dem
  Vorgängerkernel); das System-Manifest entsteht normalerweise bei der Installation.
- virtio-net: Der Empfangsring wurde nach großen Schüben nicht neu gemeldet (alle
  weiteren Verbindungen scheiterten per Timeout) – behoben (`virtio_net_poll`).
