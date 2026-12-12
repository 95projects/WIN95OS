# Update-Server fuer Win95OS

Ein Update-Server ist ein gewoehnlicher HTTP-Server, der einen Ordner ausliefert (`http://` und `https://`; das Paket ist signiert, siehe `UPDATE_ERSTELLEN.md`).

## Ordner erzeugen (auf dem Bau-PC, WSL/Linux, python3)
    python3 tools/erstelle_update.py        (Kurzfassung: siehe UPDATE_ERSTELLEN.md)
- Nur geaenderte Dateien kommen hinein: kernel.bin, EFI-Dateien, Programme\*.ELF, Pakete\*.PKG, LINUX.000 ...
- Dateien ueber 32 MB (Linux-Abbild) liegen als `<name>.TEIL0000`, `.TEIL0001` ... (je 4 MB). Der Client laedt Teil fuer Teil, wiederholt einen Teil bis zu 3x, haengt an und prueft am Ende Groesse und CRC der ganzen Datei.
- Netz-Update des Linux-Abbilds (700 MB) blockiert die Oberflaeche waehrend des Ladens; im Emulator ca. 4 MB/s.

## Ordner ausliefern
Jeder Webserver fuer statische Dateien (nginx, Apache, `python3 -m http.server`). Der Ordner muss unter der Basis-URL liegen: `<URL>/UPDATE.DAT`, `<URL>/Pakete/LINUX.PKG`, `<URL>/LINUX.000.TEIL0000` ...

## In Win95OS
Systemsteuerung > Updates > "Netzwerk (HTTP-Server)" > Adresse aendern (z. B. `http://192.168.1.20:8000`) > "Update-Programm oeffnen" > Ansicht > Nach Updates suchen > Haken setzen > Ansicht > Angehakte einspielen.

## Beobachtet
- Im Emulator stuerzte "Systempruefung > Manifest neu erstellen" ab (auch mit dem Vorgaengerkernel); das System-Manifest entsteht normalerweise bei der Installation.
- virtio-net: Der Empfangsring wurde nach grossen Schueben nicht neu gemeldet (alle weiteren Verbindungen scheiterten per Timeout) — behoben (virtio_net_poll).
