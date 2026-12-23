# Windows-Schicht (Stufe 1: PE64-Lader + Konsole)

Windows-x64-Programme (.EXE, PE32+, Subsystem Konsole) laufen nativ in Ring 3 (keine Befehlsemulation).
Importe zeigen auf Stubs (`mov eax,N / syscall / ret`); `syscall` loest #UD aus, `windows_syscall_emulieren()` (idt.c)
fuehrt die Kern-Funktion aus (Windows-x64-ABI). Nicht unterstuetzte Funktionen: Meldung
"[Windows] nicht unterstuetzte Funktion: NAME", Ende mit 0xC0000139.

## Orte
- Paketdateien: `C:\PROGRAMME(Ix64)\<Name>\` (INF: `Laufzeit=Windows`)
- Daten: `C:\DATEN\<Name>\`, privates "C:\" = `C:\DATEN\<Name>\WINDOWS\`
- Host-Zugriff ueber Laufwerk `Z:` (= Win95OS C:), mit den ueblichen Rechten ("Dateien")
- Start: Doppelklick auf .EXE im Explorer, `run \Programme\X.EXE`, Pakete mit Laufzeit=Windows

## Stufe 1 (fertig)
PE-Lader (Relocations, Imports, TLS), kernel32/ntdll (Heap, VirtualAlloc, TLS/FLS, Zeit, Konsole, Dateien,
FindFirstFile, Pfade, Umgebung), msvcrt/UCRT-Teilmenge (string/mem/ctype, printf-Familie mit exakter Fliesskomma-
Ausgabe, malloc, fopen/fgets/..., exit/atexit, _getch).

## Gefundener und behobener FAT32-Fehler
Dateisuche (find_entry/find_long/delete_long/kurzname_belegt u. a.) brach beim ersten leeren Eintrag eines
Verzeichnis-Clusters ab. Wurde ein Verzeichnis um einen Cluster erweitert, weil ein langer Name nicht mehr in den Rest passte,
blieben im alten Cluster Leereintraege stehen -> neu angelegte Dateien waren zwar sichtbar, aber nicht oeffnbar.
Jetzt wird im naechsten Cluster weitergesucht.

## Noch offen
## Stufe 2a-c (fertig)
- Threads (CreateThread, _beginthreadex, TLS), Mutex/Semaphore/Event/CriticalSection/SRW/CondVar.
- Echte DLLs: Import-Aufloesung, LoadLibrary/GetProcAddress, DllMain, TLS je Modul.
- Hilfs-DLL `w95crt.dll` (userlib/windows_helfer/helfer.c, gebaut mit tools/windows_helfer_bauen.sh, eingebettet in kernel/windows_helfer.c):
  qsort/bsearch, Mathe, scanf-Familie, Wide-Zeichen, Zeit (strftime, gmtime, mktime), Umgebung, _open/_read/_write, _s-Varianten.
  Aufloesungsreihenfolge fuer Importe: DLL-Datei, Kern-Tabelle, w95crt, Meldungs-Stub.

## Stufe 2d (fertig): Ausnahmen und echte Programme
- SEH wie bei Windows: Der Unwinder laeuft im Programm (userlib/windows_helfer/seh.c in w95crt.dll): RtlVirtualUnwind, RtlUnwindEx, RaiseException,
  __C_specific_handler, Vektor-Handler, SetUnhandledExceptionFilter, setjmp/longjmp. Der Kern (kernel/windows_seh.c) liefert RtlLookupFunctionEntry
  (.pdata) und leitet Hardware-Fehler (Division durch 0, Zugriffsverletzung, ungueltiger Befehl ...) in KiUserExceptionDispatcher um.
  Getestet: __try/__except/__finally (clang -fms-extensions -fasync-exceptions), C++ try/catch mit Destruktoren (mingw g++ -static).
- MSVC-C++-Ausnahmen: _CxxThrowException ist da; die Behandlung (__CxxFrameHandler3/4) kommt aus einer vorhandenen vcruntime140.dll im Programmordner
  oder in \Windows\System32 der privaten C:\-Welt. Ohne diese DLL laufen solche Ausnahmen bis zum Programmende durch.
- Weitere kernel32/ntdll/advapi32-Funktionen (windows_k32b.c): Dateizuordnung, DuplicateHandle, wartende Timer, FormatMessage, SLists, Nt*File, Zufall.
- PEB->ProcessParameters (Kommandozeile, Pfade) und Shell: `run <datei> <argumente>`.
- Geprueft mit echten Programmen von GitHub: ripgrep (rg.exe 14.1.1) und fd (fd.exe 10.2.0) — Version, Verzeichnislauf, Suche mit Regex, mehrere Threads.
- Werkzeug: tools/windows_importe_pruefen.sh <exe> zeigt fehlende Importe eines Programms.

Offen in Stufe 2: Registry (advapi32 Reg*), Prozesse starten (CreateProcess), Pipes, Sockets (ws2_32), Entladen von Modulen, echte DLLs aus \Windows\System32 pruefen.
 Stufe 3: user32/gdi32. Stufe 4: Direct3D -> Vulkan.

## Stufe 2e: Registry, Kindprozesse, Pipes
- Registry (advapi32 Reg*): HKCU/HKLM/HKCR/HKU, persistent als REGISTRY.TXT im privaten Windows-Ordner (windows_reg.c).
- CreateProcessA/W (windows_proc.c): Kind laeuft im selben Datenordner, erbt Umgebung/Verzeichnis, Befehlszeile unveraendert; STARTUPINFO-Standardhandles (Pipes, Dateien); Prozess-Handles (Warten, GetExitCodeProcess, TerminateProcess, OpenProcess, GetProcessId).
- Anonyme Pipes (CreatePipe, PeekNamedPipe, 64 KB Puffer, EOF bei geschlossenem Schreibende); stdin/stdout/stderr umgeleitet auch ueber die CRT.
- Offen: CREATE_SUSPENDED, benannte Pipes, Job-Objekte, Sockets.

## Stufe 2f: Winsock (ws2_32)
- windows_sock.c: socket/connect/bind/listen/accept/send/recv/sendto/recvfrom/WSASend/WSARecv/select/WSAPoll/ioctlsocket/setsockopt/getaddrinfo/GetAddrInfoW/gethostbyname/inet_*; TCP ueber den Kern-Stapel, UDP (4 Sockets), DNS ueber den Kern.
- Offen: IPv6, TCP-Halbschliessen (shutdown), WSAEventSelect/Overlapped, mehrere gleichzeitige Listener, Loopback (127.0.0.1 -> eigener Rechner).

## Stufe 3a: Fenster und Zeichnen (user32/gdi32) — Grundlagen fertig
- GUI-Programme (Subsystem 2) starten; jedes Fenster ist ein eigenes Win95OS-Fenster (eigene Rasterung in die Fensterflaeche).
- Kern: `windows_gui.c` (Fensterklassen, Nachrichtenschlange, Timer, Eingabe, Metriken), `windows_gdi.c` (Stifte, Pinsel, Schrift 8x16 skaliert, DIB/Bitmaps, BitBlt/StretchBlt, Clipping, Text, DrawText, Kanten).
- Hilfs-DLL `userlib/windows_helfer/gui.c`: alles mit Fensterprozedur-Aufrufen (CreateWindowEx, SendMessage, DispatchMessage, DefWindowProc, DestroyWindow, UpdateWindow, wsprintf).
- Getestet (wt/gui1.exe): Fenster, Rechteck/Linie/Ellipse/Text, Klick, Timer, Tastatur (WM_CHAR), Schliessen (WM_CLOSE -> Exitcode).
- Offen: eingebaute Steuerelemente (BUTTON/STATIC/EDIT/...), Dialoge, echte MessageBox, Menues, Zwischenablage, Fensterstile/Z-Reihenfolge, DirectX/Direct3D (Stufe 4), Explorer-Anbindung (Stufe 5).

## Stufe 3b: Steuerelemente und MessageBox
- Eingebaute Klassen BUTTON (Schaltflaeche, Standardschaltflaeche, Kontrollkaestchen, 3-Zustand, Optionsfeld mit Gruppen, GroupBox), STATIC (Text, Rechtecke, Rahmen, Linien, SS_NOTIFY) und EDIT (einzeilig/mehrzeilig, Auswahl, Passwort, nur lesen, EM_*-Nachrichten, EN_CHANGE) in `userlib/windows_helfer/controls.c`; werden beim ersten CreateWindow lazy registriert.
- MessageBox(A/W/Ex) ist ein echtes Fenster mit Symbol, Text und Schaltflaechen (Enter/Esc, alle MB_*-Schaltflaechensaetze).
- Fenstertext-Funktionen laufen ueber WM_SETTEXT/WM_GETTEXT; WM_CTLCOLOR*-Standardbehandlung; DefWindowProc(WM_PAINT) loescht den Hintergrund; GetWindow, GetDlgItem, GetDlgCtrlID neu.
- Offen: LISTBOX, COMBOBOX, SCROLLBAR, Dialoge (DialogBox/Ressourcen), Menues, Tab-Navigation, Zwischenablage-API, comctl32-Klassen.

## Stufe 3c: Listen, Dropdowns, Bildlaufleisten, Dialoge
- SCROLLBAR, LISTBOX (Einzel-/Mehrfachauswahl, Sortierung, eigene Leiste, LB_*), COMBOBOX (Dropdown/DropdownList, CB_*) in `controls2.c`; SetScrollInfo/GetScrollInfo & Co. (Werte fuer Fenster ohne eigene Leiste werden gemerkt, nicht gezeichnet).
- Ressourcen: FindResource/LoadResource/LockResource/SizeofResource/LoadString direkt aus dem PE-Ressourcenverzeichnis (`dialogs.c`).
- Dialoge: DialogBox(Indirect)Param, CreateDialog(Indirect)Param, EndDialog, DLGTEMPLATE/-EX, Klasse #32770 mit DWLP_MSGRESULT, IsDialogMessage (Tab, Enter, Esc, Pfeile bei Optionsfeldern), GetNextDlgTabItem/GroupItem, Dlg-Hilfsfunktionen (Set/GetDlgItemText/Int, CheckDlgButton, CheckRadioButton, SendDlgItemMessage ...). Dialogeinheiten: 8x16-Schrift (verkleinert sich, wenn der Dialog nicht auf den Bildschirm passt).
- SendMessageW wandelt Zeichenketten fuer eingebaute Steuerelemente (intern ANSI).
- Kern: SetFocus sendet WM_KILLFOCUS/WM_SETFOCUS an die richtigen Fenster (keine Endlosschleife mehr), Fokus-Ereignisse gehen an das Kindfenster mit Fokus; GetWindow nach Erstellreihenfolge.
- Offen: Menues (LoadMenu/TrackPopupMenu), Symbole aus Ressourcen, Tooltips, comctl32 (ListView/TreeView/Toolbar/Statusbar ...), Zwischenablage-API, Eingabemethoden.

## Stufe 3d: Menüs und Tastenkürzel
- Menü-Objekte liegen in der Hilfs-DLL (`userlib/windows_helfer/menus.c`): CreateMenu/CreatePopupMenu/DestroyMenu, Append/Insert/Modify/Delete/RemoveMenu, (Get/Set/Insert)MenuItemInfo A/W, Check/EnableMenuItem, CheckMenuRadioItem, GetMenuState/String/ItemCount/ItemID/SubMenu, Standardeintrag, SetMenu/GetMenu/DrawMenuBar, LoadMenu A/W + LoadMenuIndirect (MENU und MENUEX), CreateWindow mit hMenu.
- Menüleiste zeichnet der Fenstermanager (max. 8 Menüs × 16 Einträge, eine Untermenü-Ebene in der Leiste). Häkchen in Untermenüs erscheinen als „* “. Jede Änderung baut die angehängten Leisten neu auf.
- TrackPopupMenu/Ex über das Kontextmenü des Fenstermanagers (TPM_RETURNCMD oder WM_COMMAND), WM_INITMENUPOPUP wird vorher gesendet; verschachtelte Untermenüs werden nacheinander geöffnet.
- Tastenkürzel: CreateAcceleratorTable, LoadAccelerators (RT_ACCELERATOR), TranslateAccelerator A/W (VIRTKEY + Strg/Umschalt, ASCII); Strg/Umschalt werden für kurze Zeit nach dem Tastendruck als gehalten gemeldet.
- Grenzen: kein WM_INITMENUPOPUP bei Klick in die Leiste, keine Alt-Kürzel/Mnemonics, kein Owner-Draw, keine Menü-Bitmaps.

## Stufe 4a: Direct3D 9 (eigener Software-Renderer)
- Ablauf: `Direct3DCreate9` (aus der Hilfs-DLL w95crt; d3d9.dll-Importe werden namensbasiert aufgelöst) liefert ein Gerät, das komplett in userlib/windows_helfer/d3d9.c rechnet und per `SetDIBitsToDevice`/`StretchDIBits` auf das Fenster präsentiert.
- Feste Pipeline: Transformation, Licht (Richtung/Punkt/Spot ohne Kegel), Texturstufen (bis 8, alle gängigen Operationen), Alpha-Test, Blending, Nebel (grob), Tiefenpuffer, Culling, perspektivisch korrekte Texturierung, Punkt-/bilineare Filter, Wrap/Mirror/Clamp, DXT1–5.
- Shader: userlib/windows_helfer/d3d9s.c, Vertex- und Pixel-Shader 1.1 bis 3.0 (Interpreter mit if/else, loop, rep, call, break, relative Adressierung, def/defi/defb, Quellmodifikatoren, Zielmasken, Sättigung, Skalierung). Texturabfragen über denselben Abtaster wie die feste Pipeline.
- Offen: Würfel-/Volumentexturen, Stencil, Mip-Auswahl (nur Stufe 0), Prädikate und dsx/dsy in Shadern, D3DX9-Hilfs-DLL, Zustandsblöcke, `Direct3DCreate9Ex`, GetDC auf Oberflächen.
- Tests: wt/d3dt.c (feste Pipeline), wt/d3ds.c (handgeschriebene vs_2_0/ps_2_0-Token).

## Stufe 4b: Direct3D 11 / DXGI (eigener Software-Renderer)
- Einstieg: `D3D11CreateDevice(AndSwapChain)`, `CreateDXGIFactory/1/2` (aus der Hilfs-DLL w95crt, namensbasiert aufgelöst). Module in userlib/windows_helfer: `d3d11.c` (COM-Objekte, Gerät, Kontext, Swapchain, DXGI), `d3d11r.c` (Ressourcen, Formate, Abtaster), `d3d11d.c` (Zeichnen, Rasterisierer, Blend/Tiefe/Stencil), `d3d11s.c` (DXBC-Interpreter), Gemeinsames in `d3d11i.h`.
- Gemeldet: Feature Level 11_0, Adapter mit Hersteller-ID 0x1414 (Flags 0). Swapchain (IDXGISwapChain1-Tabelle) präsentiert per `StretchDIBits`/`SetDIBitsToDevice`.
- Pipeline: Eingabelayout, Vertex-/Indexpuffer, alle Topologien (Punkt, Linie, Dreieck, Streifen, Neustart-Index), Instanzierung, Clipping, Culling, Tiefen-Bias, Scissor, perspektivisch korrekte Interpolation, Tiefen-/Stencil-Test, Blending mit Faktoren/Operationen/Schreibmaske, discard.
- Shader: DXBC (Shader Model 4/5 ohne Compute/GS/HS/DS): Gleitkomma-, Ganzzahl- und Bitoperationen, Schleifen, Verzweigungen, switch, call/ret, sample/sample_l/_b/_d/_c, gather4, ld, resinfo, bufinfo, Roh-/Strukturpuffer lesen.
- Ressourcen: Puffer, Texturen 1D/2D/3D/Array/Würfel, Mip-Ketten, Ansichten (SRV/RTV/DSV), typlose Formate, sRGB, BC1–BC5, D16/D24S8/D32/D32S8; Filter, Adressmodi, Randfarbe, Vergleichsabtastung.
- Offen: Mip-Auswahl über implizite Ableitungen (immer Stufe 0, ddx/ddy liefern 0), BC6H/BC7, UAV/Compute, Geometrie-/Tessellations-Shader, Deferred Contexts, MSAA, Wireframe, `D3DCompile` (kein HLSL-Compiler), Rendern in 3D-Texturen nur teilweise.
- Tests: wt/d3d11t.c (texturierter, beleuchteter Würfel), wt/dxasm.py (erzeugt die DXBC-Shader als Header).

## Stufe 5a: Programmsymbole aus .EXE
- `kernel/pe_icon.c`: liest aus dem PE-Ressourcenverzeichnis (RT_GROUP_ICON -> RT_ICON) das erste Symbol und liefert es als 32x32 (Desktop) und 16x16 (Schnellstart); Ergebnis wird je Pfad gemerkt (24 Pfade), auch "kein Symbol".
- Bitmap-Symbole mit 1/4/8/24/32 Bit (Alpha oder UND-Maske); Auswahl moeglichst nahe 32 Pixel, Skalierung per Mittelwert. Alpha beim Zeichnen nur an/aus.
- PNG-Symbole (neuere 256x256) in der .EXE werden ueber den Bild-Dekoder des Browsers gelesen, wenn kein Bitmap-Symbol da ist. Nur PE32+. Ohne lesbares Symbol bleibt das allgemeine Fenstersymbol.
- Pakete: `Symbol=DATEI.PNG` im Manifest (PAKETE_STATUS.md) hat Vorrang; es geht auch fuer Linux-Pakete. Test: Paket SYMBOLT.PKG (paket: wt/sym) zeigte das Symbol auf dem Desktop.
- Gilt fuer Desktop-Verknuepfungen und Schnellstart auf .EXE-Dateien (auch Pakete mit Laufzeit=Windows). Explorer-Dateiliste und Startmenue zeigen weiter die kleinen Standardsymbole.
- Test: wt/aaa.exe (Test-EXE mit eingebettetem 32x32-Symbol), QEMU: Desktop und Schnellstart zeigen das Symbol.

## Installer-Hinweis
- Der Installer (kernel/setup.c) kopiert jetzt auch `\LINUX.000` … `\LINUX.009` (Linux-Dateisystem des Emulators), wenn vorhanden; vorher fehlten diese Dateien auf der installierten Platte.

## Stufe 5b: Lücken grosser Programme schliessen (Messung mit Notepad++ 8.7.1 x64)
- Messung: `tools/windows_importe_pruefen.sh notepad++.exe` meldete 227 von 577 Importen als fehlend. Jetzt fehlen keine mehr (auch Ordinal-Importe werden aufgelöst, s.u.).
- Neue Module der Hilfs-DLL: `extra.c` (kernel32: lstrcmp*/lstrcpyn*, MulDiv, Zeit-/Datumsformat, Gebietsschema, CompareStringEx, Threadpool-Arbeit (läuft sofort), Dateikleinkram; advapi32 Crypt*/Sid; crypt32/wintrust/wininet/sensapi/dwmapi: ehrlich „nicht verfügbar“; ole32/oleaut32 (BSTR, CoInitialize, DragDrop-Stubs); shell32; shlwapi Pfad-/Farbfunktionen (echt umgesetzt); uxtheme (keine Designs → klassische Zeichnung); version.dll; imm32 (kein IME); comdlg32 ChooseColor/PrintDlg → Abbruch) und `extra2.c` (user32: Zwischenablage im Prozess (Text, ANSI/Unicode), Caret, Props, Monitor (ein Monitor), Get/SetWindowPlacement, DeferWindowPos, EnumChildWindows, WindowFromPoint, MapWindowPoints, SystemParametersInfo, TrackMouseEvent; gdi32 GetTextExtentExPoint, Druck-Stubs; comctl32 Bildliste (nur Zähler/Größe, zeichnet nichts) und SetWindowSubclass/DefSubclassProc/RemoveWindowSubclass).
- Ordinal-Importe: `kernel/windows_mod.c` übersetzt bekannte Ordinale (comctl32 17/381/410–413, shell32 165, oleaut32 2/4/6/7) in Namen.
- **C++-Ausnahmen (MSVC, FH4) behoben:** Beim Abfangen ruft Windows am Zielrahmen die Funktion aus `ExceptionInformation[0]` auf (`STATUS_UNWIND_CONSOLIDATE`, 0x80000029); sie führt den catch-Block aus und liefert die Fortsetzungsadresse. Das fehlte in `RtlUnwindEx` (seh.c): catch-Blöcke wurden nie ausgeführt, das Programm lief hinter dem throw weiter. Betrifft alle MSVC-Programme.
- **Bilder:** LoadBitmap/LoadImage (A/W) laden Bitmaps aus Ressourcen und .BMP-Dateien echt; Zeiger (Cursor) sind Platzhalter-Handles. LoadIconWithScaleDown/LoadIconMetric (comctl32-Ordinal 381). Bildliste jetzt echt (ein breiter Streifen, Zeichnen per BitBlt/TransparentBlt mit Farbschlüssel).
- **Gemeinsame Steuerelemente** (`controls3.c`): Statusleiste, Registerkarten, Symbolleiste, Rebar, Fortschrittsbalken, Quick-Info (unsichtbar); Trackbar, Up-Down u.ä. nur als leere Platzhalter-Klassen (ListView/TreeView/Header: siehe unten, echt) (damit CreateWindow nicht fehlschlägt). SetWindowsHookEx liefert ein Dummy-Handle.
- **Notepad++ im Test:** startet, zeigt Menüleiste (aus der Fensterklasse), Registerleiste, Editor (Scintilla mit Zeilennummern, Caret, aktuelle Zeile) und Statusleiste; in der Taskleiste erscheint nur das Hauptfenster.
  - Fenster-Verwaltung (kernel/windows_gui.c): Hauptfenster ohne WS_VISIBLE bekommen erst beim ShowWindow ein Fenster im Fenstermanager (Verbergen entfernt es wieder); `SetParent` und Stiländerung zu/von WS_CHILD wandeln Haupt- in Kindfenster um und zurück; WS_VISIBLE per SetWindowLong ändert die Sichtbarkeit nicht (wie Windows); Sichtbarkeit gilt über die Elternkette (`gui_kette_sichtbar`), unsichtbare Eltern zeichnen/malen ihre Kinder nicht; ShowWindow markiert Nachkommen zum Neuzeichnen.
  - Nachrichten: WM_MOVE/WM_SIZE nur bei echter Änderung (vorher Endlosschleife aus MoveWindow→WM_SIZE→MoveWindow, die alles andere aushungerte); WM_PAINT reihum statt immer das niedrigste Fenster; WS_CLIPCHILDREN spart sichtbare Kindfenster beim Zeichnen des Elternfensters aus (`gdc.ex`).
  - Menü aus `lpszMenuName` der Fensterklasse wird beim Erzeugen geladen (`w95k_ClassMenu`); `SetMenu` vor dem Anzeigen merkt sich die Leiste und setzt sie beim Anlegen des Fensters.
  - comctl32-Klassen zeichnen auch auf `WM_PRINT`/`WM_PRINTCLIENT` (Notepad++ zeichnet Register-/Statusleiste in einen Zwischenspeicher); Register-Steuerelement füllt den Anzeigebereich nicht mehr und sendet bei TCS_OWNERDRAWFIXED `WM_DRAWITEM`.
  - **Symbole (`icons.c`):** echte Symbole aus Ressourcen (RT_GROUP_ICON/RT_ICON, Bildgrösse wählbar) und .ico-Dateien, PNG-Bilder (eigener Entpacker, alle Filter, Farbtypen 0/2/3/4/6) und BMP-Bilder mit AND-Maske; `LoadIcon/LoadImage/LoadIconWithScaleDown/LoadIconMetric`, `DrawIcon(Ex)` (Alpha-Mischung über die Kernel-Funktion `w95k_BlitARGB`), `CopyIcon`, `GetIconInfo`, `CreateIconIndirect`, `CreateIconFromResource(Ex)`, `LookupIconIdFromDirectory(Ex)`. Bildlisten halten die Symbolpixel (`ImageList_ReplaceIcon`, `ImageList_GetIcon`, `ImageList_GetImageInfo`).
  - **Symbolleiste:** `TB_ADDBITMAP` wird umgesetzt (Notepad++ legt die Schaltflächenbilder so an); Schaltflächengrösse mindestens Bild + Rand; die Rebar-Bandhöhe richtet sich nach der Symbolleiste (Notepad++ meldet nur 13 px); Rebar hat WS_CLIPCHILDREN und lässt Kinder neu zeichnen.
  - **Kernel (GDI):** `CreateDIBitmap(CBM_INIT)` und `SetDIBits` kopierten bisher keine Bilddaten (alle mit LoadBitmap geladenen Bitmaps waren leer) – jetzt echt für 1/4/8/16/24/32 Bit.
  - **ListView / TreeView / Header (`controls4.c`):** Listenansicht mit Bericht-, Liste-, kleine-Symbole- und Symbolansicht, Spalten (Breite per Maus), Spaltenkopf mit `LVN_COLUMNCLICK`, Einzel-/Mehrfachauswahl (Strg/Umschalt, Pfeiltasten, Bild/Pos1/Ende), `LVS_OWNERDATA` und Textrückruf über `LVN_GETDISPINFOW`, Bildlisten, Sortieren, Suchen, erweiterte Stile (Vollzeilenauswahl, Gitternetz); Baumansicht mit Auf-/Zuklappen (Schaltflächen, Linien), Bildern, Tastatur, Sortieren, Rückrufen (`TVN_SELCHANGEDW`, `TVN_ITEMEXPANDINGW/EDW`, `TVN_DELETEITEMW`); beide mit eigenen Bildlaufleisten und Mausrad, A- und W-Nachrichten.
  - **Kernel-Absturz beim Zeichnen (Ursache gefunden):** schlug `BeginPaint` fehl, blieb die PAINTSTRUCT unbelegt; `EndPaint` benutzte dann einen zufälligen DC-Wert. `BeginPaint` löscht die Struktur jetzt zuerst, `EndPaint` prüft das DC-Handle streng.
  - **Beschriftung bearbeiten, Ziehen, Gruppen (ListView/TreeView):** Eingabefeld über dem Eintrag (Klick auf den gewählten Eintrag oder F2, Enter übernimmt, Esc bricht ab, `LVN_/TVN_BEGIN/ENDLABELEDITW`, `LVM_/TVM_EDITLABEL`); `LVN_BEGINDRAG/BEGINRDRAG` und `TVN_BEGINDRAGW/BEGINRDRAGW` beim Ziehen mit gedrückter Taste (Maus wird festgehalten; das eigentliche Ablegen macht das Programm; noch nicht live getestet); ListView-Gruppen in der Berichtsansicht (`LVM_INSERTGROUP`, Kopfzeilen, Einklappen per Klick, `LVIF_GROUPID`).
  - Noch offen: Zieh-Bild (`ImageList_BeginDrag` liefert FALSE), Gruppen in den Symbolansichten, einzelne Menüpunkte der dynamisch gebauten Menüs, WM_DRAWITEM der Registerleiste (Versuch: Notepad++ zeichnet dann mit eigener Breite und verdeckt das Symbol; bleibt abgeschaltet).
  - Regression: GUI-/Steuerelement-/Dialog-/Menü-Tests, SEH-Tests und der Linux-Emulator (busybox-Shell aus \LINUX.000) laufen unverändert.
- Weiter offen: kein echter IME, keine Designs, kein Drucken, keine Dateiüberwachung (ReadDirectoryChangesW → nicht unterstützt), Zwischenablage nicht mit dem System-Zwischenspeicher verbunden.

## Paket WINDOWS.PKG und Fehlermeldungen
- `Pakete\WINDOWS.PKG` (`Laufzeit=Windows`): Info-Programm "Windows-Schicht Info" (`paket/windowswerk/winschicht.c`, als `winschicht.elf` im Paket, ist ein PE-Programm). In QEMU installiert und gestartet.
- Start-Fehler eines .EXE heissen nicht mehr "Kein gueltiges ELF64-Programm": `ELF_ERR_PE32` (32-Bit-Programm, z. B. SteamSetup.exe und viele Installer), `ELF_ERR_PE_ANDERS` (DLL, andere Architektur, Teilsystem), `ELF_ERR_WINDOWS` (PE beschaedigt/nicht ladbar; Einzelheiten im Konsolenprotokoll).
- Offen: 32-Bit-PE (PE32, WoW64-artig) wird nicht ausgefuehrt.

## 32-Bit-Programme (PE32), z. B. SteamSetup.exe
Stand: werden erkannt und mit der Meldung "32-Bit-Windows-Programm: die Windows-Schicht fuehrt nur x64 aus." abgewiesen. Ausfuehren braucht eine WoW64-aehnliche Schicht (32-Bit-Lader, Umschaltung in den Compat-Modus, 32-Bit-DLL-Schnittstellen fuer kernel32/user32/gdi32). Geplant in Stufen: S1 PE32-Lader + Konsolenprogramme, S2 GUI-Schnittstellen, S3 NSIS-Installer.

## Manifest neu erstellen (behoben)
Die Systempruefung las jede Datei komplett in einen nie freigegebenen Puffer; auf grossen Platten war der Heap erschoepft. Jetzt wird die CRC32 in 64-KB-Stuecken berechnet (manifest.c, datei_crc_streamen); gilt auch fuer die Pruefung.

### SteamSetup.exe — Messung (Nov 2026)
PE32, NSIS, 5 Abschnitte, ImageBase 0x400000, GUI, 168 Importe (KERNEL32 66, USER32 65, ADVAPI32 13, GDI32 9, SHELL32 6, ole32 5, COMCTL32 4).
Davon im x64-Teil schon als Funktion vorhanden: ca. 95; es fehlen ca. 73 (vor allem USER32-Fenster/Dialoge: CreateWindowExW, DialogBoxParamW, SendMessageW, DefWindowProcW, BeginPaint; SHELL32; COMCTL32 ImageList; Registry-Aufzaehlung; ole32). Dazu kommt der gesamte 32-Bit-Teil (Lader unter 4 GB, int-Bruecke mit stdcall-Argumentzahl, 32-Bit-Strukturen WNDCLASSW/MSG/..., Rueckrufe WndProc/DlgProc im 32-Bit-Code, Dialogvorlagen aus den Ressourcen).

## 32-Bit-Windows (PE32) — Stufe 1 fertig (Nov 2026)
- kernel/windows32.c: Adressbelegung unter 4 GB (Abbild 0x400000 oder 0x50000000, Daten 0x10000000, Stubs 0x10100000, TEB 0x10200000, FS-TEB32 0x10300000, Stapel bis 0x20000000, Arena ab 0x30000000), Stubs `mov eax,N / int 0x80 / ret n`, Start-Code, 32-Bit-TEB/PEB, Aufrufbruecke `windows32_syscall` (stdcall-Argumente vom 32-Bit-Stapel in dieselben Kern-Funktionen wie x64).
- kernel/windows32_sd.c (generiert mit tools/gen_stdcall.sh aus den MinGW-i686-Importbibliotheken): Argument-Bytes (`Name@N`) von ~8500 Funktionen fuer `ret n`.
- Lader: PE32-Kopf wird in die x64-Darstellung umgesetzt (windows_abi.c), 32-Bit-Importtabellen (windows_mod.c), FS-Selektor 0x4B (GDT 9) + Kompatibilitaetsmodus-Start (elf.c), FS-Neuladen beim Taskwechsel (task.c), `int 0x80` mit CS 0x3B und Windows-PE32-Prozess -> windows32_syscall (idt.c).
- Neu in kernel32: lstrcpyA/W, lstrcpynA/W, lstrcatA/W, lstrcmpA/W, lstrcmpiA/W, MulDiv.
- Test: tools/windows32_test/hallo32.exe laeuft (Ausgabe, Befehlszeile, Heap, Exit-Code). SteamSetup.exe startet und laeuft durch die NSIS-Initialisierung bis zur ersten fehlenden Funktion (wsprintfW).
- Offen (Stufe 2/3): fehlende Funktionen (siehe Liste: USER32 Fenster/Dialoge, SHELL32, COMCTL32-Bildlisten, ole32, ADVAPI32-Rechte, wsprintf*, GetPrivateProfileString*, ...), 32-Bit-Strukturen und Rueckrufe (WndProc/DlgProc), Dialogvorlagen aus den Ressourcen, GetModuleHandle/GetProcAddress fuer 32 Bit (Pseudo-Handles liegen noch ueber 4 GB), CreateThread/Prozesse in 32 Bit, x64-Hilfs-DLL darf nicht in PE32-Prozesse.
- Hinweis Bauen: das Makefile kennt keine Header-Abhaengigkeiten; nach Aenderungen an windows_abi.h/task.h immer `make clean && sh tools/windows_helfer_bauen.sh && make`.

## 32-Bit-Windows (PE32) — Stufe 2 (Nov 2026): SteamSetup.exe zeigt seine Oberflaeche
- Neu: kernel/windows_api3.c (~35 weitere Funktionen: Shell, Bildlisten, OLE-Stubs, GetTempFileNameW legt die Datei an, IsUserAnAdmin ueber Shell32-Ordinal 680, MessageBoxIndirectW).
- 32-Bit-Hilfsbibliothek (w95crt32.dll, tools/windows_helfer32_bauen.sh, 588 Exporte): Fenster, Dialoge, Steuerelemente, Menues, Bildlisten, wsprintf (eigener 32-Bit-Formatierer).
- 32-Bit-Strukturen in den Kernfunktionen: WNDCLASS(EX), CREATESTRUCT, PAINTSTRUCT, MSG (GetMessage/PeekMessage), Kindfensterliste.
- Fehler behoben: Ressourcenverzeichnis wurde mit PE32+-Strukturen gelesen (Absturz in LoadImage); PE32-Arena wird sofort abgebildet (Kern-Zugriffe auf die Identitaetsseiten unter 4 GB verloren Daten bzw. beschaedigten den Speicher); CreateMutex/Event/Semaphore setzen den letzten Fehler auf 0.
- Ergebnis: Der NSIS-Installer legt sein Plugin-Verzeichnis an, baut sein Fenster ("Steam Setup") mit Seitenkopf, Beschriftungen, Gruppenrahmen und Knoepfen (Zurueck/Installieren/Abbrechen) und laeuft in der Nachrichtenschleife.
- Offen (Stufe 3): Seitenwechsel per Maus/Tastatur pruefen, Kindfenster mit Elternfenster 0 (nsDialogs-Seiten erscheinen noch als eigene Fenster), Verzeichnisfeld/Durchsuchen, Installation selbst (Dateien entpacken, Registry, Download), Pseudo-Modulhandle unter 4 GB.

## Stufe 3 (PE32)
- PE32-Threads: eigener 32-Bit-Thread-Start (Thunk + Dword-Stapelrahmen), CreateThread/_beginthreadex laufen; NSIS-Installer erreicht die Installationsseite und fuehrt Extraktion im Arbeitsthread aus.
- Offen: Fortschrittsbalken (msctls_progress32), ole32 StringFromGUID2/CLSIDFromString, comdlg32 GetOpenFileName/GetSaveFileName, Download-/Registry-Verhalten.

## Systemtools / Systemsteuerung
- Systemtools (Update, Systempruefung, Geraete, Sicherung, Ressourcen, ScanDisk, Defrag, Virenschutz, Taskmanager): zusaetzlich zur Fenstermenueleiste eine Knopfleiste (wm_menubar_knoepfe); Menues bleiben.
- Systemsteuerung: erster Klick markiert dunkelblau, zweiter Klick (Doppelklickzeit) oeffnet das Applet.

## Benutzerprogramme / Fenster-Fixes (Nov 2026)
- Programme "Nur fuer den aktuellen Benutzer": C:\BENUTZER\<Name>\Programme(I_Bx64)\<Paket>, Daten C:\BENUTZER\<Name>\Daten(Be)\<Paket>; Installer fragt Bereich; Listen tragen (I_Bx64); Startmenue: Gruppen "Alle Benutzer"/"Nur aktueller Benutzer" in Installierte Programme.
- Abmelden: statische Fensternummern aller Programme werden zurueckgesetzt (WM_ID_REG), Ring-3-Programme der alten Sitzung beendet.
- Fensterziehen: haengengebliebener Zieh-Zustand wird bei losgelassener Primaertaste verworfen.
- Portable Programme pro Benutzer: C:\BENUTZER\<Name>\Programme(Be)\*.ELF/.EXE (Ordner wird mit dem Profil angelegt, anfangs leer); Startmenue Portable Programme: Gruppen "Alle Benutzer" (oben) und "Nur aktueller Benutzer" (unten); Namensaufloesung (run) sucht dort zuletzt.
- Portable/Installierte Programme pro Benutzer auch in Neue Verknuepfung, Software-Liste, Oeffnen mit.
- vfs_loeschen_baum: Loeschen in Durchgaengen mit frisch geoeffnetem Ordner (Lesezeiger sprang beim Loeschen ueber Eintraege; Explorer musste mehrfach loeschen).
- Installer (setup.c): C:\BENUTZER wird mitkopiert (Programme/Daten pro Benutzer); LIVEMEDIUM.DAT bleibt ausgenommen.
- Stufe 3 (SteamSetup.exe, 32-Bit-NSIS): Der Installer laeuft jetzt komplett durch (Dateien nach Program Files\Steam entpackt, Fortschrittsbalken, nsExec-Aufruf, "Installation Complete"). Behobene Ursachen: FAT32-Kurznamen ab ~10 (STEAMB~10 kollidierte mit ~1; betraf jeden Ordner mit >9 aehnlichen langen Namen), CreatePipe/CreateProcess schrieben fuer 32-Bit-Programme 64-Bit-Handles (STARTUPINFO/PROCESS_INFORMATION jetzt 32-Bit-Layout), Sicherheitsdeskriptor-Funktionen (InitializeSecurityDescriptor u. a.) als Stubs, ole32/comdlg32-Stubs (StringFromGUID2, CLSIDFromString, GetOpen/SaveFileName).

- Stufe 3 (Fortsetzung): Absturz am Installer-Ende behoben (RegCreateKeyExW/RegOpenCurrentUser schrieben das Handle fuer 32-Bit-Programme als 8 statt 4 Byte und zerstoerten den Stack des NSIS-Ausfuehrers). 32-Bit-DLLs, die zur Laufzeit geladen werden (nsDialogs, System...), bekommen ihr DllMain (Thunk im Stub-Bereich +0xFA00); dadurch keine losen Einzelfenster mehr. DWL_DLGPROC-Unterklassen (nsDialogs) werden im Dialog beachtet. Der Installer laeuft bis zur Abschlussseite durch.
- Neu fuer 32-Bit: operator new/delete (MSVCRT), __wgetmainargs, SystemTimeToFileTime, VariantInit/-Clear, IsOS, AllowSetForegroundWindow, ShellExecuteW/ShellExecuteExW (starten Windows-Programme; Dateizuordnungen gibt es nicht -> ehrlicher Fehler), Ordinal-Importe WS2_32/SHLWAPI/OLEAUT32.

- Steam.exe (Stand): wird vom Installer ("Run Steam") ueber ShellExecuteW gestartet und laeuft ueber die MSVC-Laufzeit-Initialisierung hinaus. Behoben: GetStartupInfoW schrieb 104 statt 68 Byte (32 Bit) und zerstoerte die Rueckkehradresse (Sprung auf 0). Neu: CRYPT32-Zertifikatsfunktionen und WSASendTo/WSARecvFrom melden ehrlich Fehler; SetUnhandledExceptionFilter, UnhandledExceptionFilter, GetTimeZoneInformation u.a.; stdcall-Tabelle (windows32_sd.c) umfasst jetzt viele weitere System-DLLs (psapi, crypt32, wsock32 ...).
- (erledigt, siehe unten) frueher offen bei Steam.exe: Lesefehler in Steams eigenem Code (0x501E6740, Leseadresse 0xA110C000, sucht eine Zeichenkette ueber den Speicherbereich hinaus) nach der Initialisierung; fehlend u.a. CommandLineToArgvW, PSAPI-Funktionen, VerQueryValueW, CertOpenStore/CertGetCertificateChain, Fibers (ConvertThreadToFiber u.a.), viele USER32-W-Funktionen (CreateWindowExW, DefWindowProcW, SendMessageW ...). Der Installer-Dialog bleibt nach "Run Steam" offen.
- Steam.exe, Ursache des Lesefehlers gefunden und behoben: DLLs, die vor dem Start-Aufbau nachgeladen wurden, landeten bei Adresse 0 (arena_next war noch 0; w_varreserve belegte die Seiten 0..0xF000), und der Start-Aufbau setzte arena_next danach zurueck. Jetzt wird arena_next bei Bedarf vorher gesetzt und nicht mehr zurueckgesetzt; die ersten 64 KB (w_wmap_neu) bleiben unbelegt, damit NULL-Zugriffe als Zugriffsverletzung auffallen.
- 32-Bit-TLS (IMAGE_TLS_DIRECTORY32) fuer EXE und DLLs: Index wird vergeben, Block pro Modul im Feld bei TEB32+0x600 (gemeinsam fuer alle Threads, weil FS fuer alle Threads dasselbe TEB zeigt; eigene TEB32 je Thread ist offen). TLS-Rueckrufe von 32-Bit-EXEs werden noch nicht aufgerufen.
- Neu: CommandLineToArgvW, SHELL32 #680 (IsUserAnAdmin), CertOpenStore/-CloseStore/-GetCertificateChain (melden ehrlich Fehler), PSAPI, Fibers, RtlUnwind, DeviceIoControl, OpenEventA, GetProcessHeaps, GetDiskFreeSpaceA, GetModuleHandleExA, IO-Completion-Ports, HeapWalk, Ereignisprotokoll-Funktionen, RegOpenKeyA u.a. (ehrliche Fehlercodes statt Abbruch; Fibers/PSAPI/IO-Completion sind noch nicht wirklich umgesetzt).
- (erledigt, siehe "32-Bit-Strukturen" unten) frueher offen bei Steam.exe: Zugriffsverletzung bei 0x500B6E10.


## 32-Bit-Strukturen in Synchronisation, Winsock, CRT; 32-Bit-SEH (12.11.2026)
Ursache des Steam-Absturzes bei 0x500B6E10: Steam legt eine CRITICAL_SECTION (unter 32 Bit 24 Byte) direkt vor ein globales Objekt. InitializeCriticalSection/Enter/Leave schrieben das x64-Format (40 Byte) und loeschten den vtable-Zeiger des Objekts dahinter.
- windows_thr.c: CRITICAL_SECTION x86 (Zaehler @4, Rekursion @8, Besitzer @12, 24 Byte); SRWLOCK, CONDITION_VARIABLE, INIT_ONCE zeigergross (4 Byte); WaitForMultipleObjects liest 4-Byte-Handles; GetProcessAffinityMask schreibt DWORD_PTR.
- windows_sock.c: WSADATA (400 Byte, Texte ab 4/261), WSABUF (8 Byte), fd_set (u_int + 64 x 4 Byte) fuer select/__WSAFDIsSet, WSAPOLLFD (8 Byte), hostent (16 Byte), addrinfo (32 Byte; das Ergebnis wurde als 8-Byte-Zeiger in eine 4-Byte-Variable geschrieben).
- msvcrt fuer 32 Bit: __getmainargs schreibt 4-Byte-Zeiger, argv/environ sind 4-Byte-Felder, _initterm/_initterm_e lesen 4-Byte-Tabellen, _initterm/exit-mit-atexit springen in eine 32-Bit-Sprungleiste (vorher x64-Code). windows32_syscall uebernimmt jetzt eine vom Handler gesetzte Ruecksprungadresse (vorher ging sie verloren: exit() kehrte zurueck, MinGW-Programme liefen ein zweites Mal durch main). Die Sprungleisten-Seiten sind ausfuehrbar.
- w95crt32: wvsprintfA ist stdcall (war cdecl -> Stapel verschoben, Absturz); wvsprintfW neu. Alle anderen 588 Exporte gegen die stdcall-Tabelle geprueft: keine weitere Abweichung.
- Neu: 32-Bit-SEH (userlib/windows_helfer/seh32.c): RaiseException/RtlRaiseException verteilen ueber die fs:[0]-Kette (MSVC __except, C++ catch), RtlUnwind baut die Rahmen bis zum Ziel ab; Thread-Namen-Ausnahme 0x406D1388 wird uebergangen. Vereinfachungen: nur Software-Ausnahmen (Prozessor-Ausnahmen in 32-Bit-Programmen laufen noch nicht durch die Kette), RtlUnwind kehrt immer an die Aufrufstelle zurueck, keine SafeSEH-Pruefung. RtlUnwind ist nicht mehr als Kern-Stub eingetragen (die Hilfs-DLLs liefern es).
- GDI32 CreateICW/CreateICA (Speicher-DC), SetPixelFormat/SwapBuffers melden ehrlich ERROR_NOT_SUPPORTED, DescribePixelFormat/GetPixelFormat 0; WSOCK32 #1141 AcceptEx (FALSE, WSAEOPNOTSUPP), #1142 GetAcceptExSockaddrs.
- Test: wt/net32.exe (getaddrinfo mit Waechter, connect, select, WSASend mit 2 Puffern, WSARecv, WSAPoll, gethostbyname gegen den Testserver), wt/seh32t.exe (Verteilung, Fortsetzen, RtlUnwind).
- Ergebnis Steam.exe: kein Absturz mehr, alle Importe aufgeloest. Der Bootstrapper laeuft bis zum Herunterladen des Manifests (cdn.steamstatic.com) und zeigt in der Testumgebung ohne Internet seinen eigenen Dialog "Steam needs to be online to update". Mit Internet noch nicht getestet (naechster Schritt auf echter Hardware).
- Offen: msvcrt-printf-Familie liest Argumente bei 32-Bit-Programmen noch im x64-Format; msvcrt-Datenexporte _iob/__mb_cur_max fuer 32 Bit fehlen; eigene TEB32 je Thread; TLS-Rueckrufe von 32-Bit-EXEs.

## Steam.exe mit Netz (QEMU, 15.11.2026)
Testaufbau (nur Entwicklung, nicht ausgeliefert): QEMU mit Netz ueber ein Test-Gateway (DNS + TCP 443/80 zum HTTPS-Proxy der
Testumgebung); der Testkern vertraut zusaetzlich der Proxy-Zertifizierungsstelle. Steam lief vorher nur bis
"Steam needs to be online"; jetzt laedt es das Manifest und das komplette Client-Update (229 MB, im Emulator ~1,5 MB/s)
und beginnt mit dem Entpacken. Gefundene und behobene Fehler, die jedes Programm betreffen koennen:
- CRYPT32 (neu: kernel/windows_crypt.c): CertCreateCertificateContext, CertOpenStore (Speicher/System), CertAdd*ToStore,
  CertEnumCertificatesInStore, CertGetCertificateChain (echte Kettenpruefung ueber mbedTLS gegen die eingebaute
  Vertrauensbasis, Zwischenzertifikate aus dem Zusatzspeicher in beliebiger Reihenfolge, TrustStatus-Bits wie Windows),
  CertFreeCertificateChain, CertVerifyCertificateChainPolicy (BASE/SSL inkl. Servername), CertDuplicate*. 32- und
  64-Bit-Layout von CERT_CONTEXT/CERT_INFO/CERT_CHAIN_* (Layout-Beschreibung als Zeichenkette). Sperrlisten gibt es nicht:
  wird eine Sperrpruefung verlangt, steht ehrlich "Sperrstatus unbekannt, offline" in der Kette. Neu in tls.c:
  tls_kette_pruefen().
- GetSystemInfo/GetNativeSystemInfo schrieben fuer 32-Bit-Programme 48 statt 36 Byte (SYSTEM_INFO) -> 12 Byte des
  Aufruferstapels zerstoert (Steam stuerzte direkt nach dem Manifest ab). VirtualQuery: MEMORY_BASIC_INFORMATION32
  (28 statt 48 Byte). SList-Funktionen: 32-Bit-Kopf 8 Byte.
- GetFileInformationByHandle: die Dateigroesse stand in nFileSizeHigh statt nFileSizeLow (betraf auch x64). UCRT-stat()
  lieferte dadurch Unsinn; Steam meldete fuer jede heruntergeladene Datei "missing or incorrect size".
- Eigenes TEB32 je Thread (FS): vorher teilten alle Threads eines 32-Bit-Programms ein TEB - gemeinsame SEH-Kette fs:[0],
  gemeinsames statisches TLS. Jetzt eigenes TEB32 mit Stapelgrenzen, TLS-Feld (Bloecke je Thread) und ClientId; der
  FS-Deskriptor wird je Task gesetzt (elf.c, windows_thread_teb_deskriptor). ClientId (fs:[0x24] / gs:[0x48]) enthaelt
  jetzt die echte Thread-Kennung (vorher fest 101).
- Arena fuer 32-Bit-Programme: endete nicht vor dem Programmbild (0x50000000) -> ein 30-MB-Puffer lag bei 0x4FFD0010 und
  ueberschrieb das Bild. Jetzt Obergrenze = Programmbild; freigegebene grosse Bloecke geben ihren Adressraum zurueck
  (Wiederverwendung, Verschmelzen); grosse Bloecke wachsen bei realloc an Ort und Stelle, wenn sie am Arena-Ende liegen.
  Kern-Kopien in grosse Bloecke bilden die Seiten vorher ab.
- Winsock: WSAIoctl SIO_GET_EXTENSION_FUNCTION_POINTER (AcceptEx, ConnectEx, DisconnectEx, GetAcceptExSockaddrs,
  TransmitFile, WSARecvMsg) - ohne brach Steam mit "PlatformSocketsInit failed (10022)" ab. ConnectEx arbeitet synchron
  (Verbindung + Anfangsdaten, OVERLAPPED sofort fertig, Ereignis gesetzt). SIO_KEEPALIVE_VALS wird angenommen.
- Entpacken: Datei-E/A mit OVERLAPPED beachtet jetzt Offset/OffsetHigh, setzt Internal/InternalHigh und hEvent und reiht
  bei zugeordnetem Abschlussport ein Paket ein. Thread-Handles: das Ende eines Threads signalisiert alle Handles auf ihn
  (auch Kopien aus DuplicateHandle/OpenThread) - vorher wartete Steam beim "Installing update" ewig auf eine Kopie.
  OpenThread ist umgesetzt (vorher immer "Zugriff verweigert").
- Offen: ein Absturz in Steams Profiler-Code (0x5013A003/0x5013A24C, ungueltiger this-Zeiger, einmal mit ASCII-Text
  "dwar" als Zeiger -> Speicher ueberschrieben) trat vor den Struktur-Korrekturen dieser Runde auf; ob er noch vorkommt,
  zeigt der naechste lange Lauf. Steams eigenes Fenster (Fortschritt "Updating Steam") ist im Emulator nicht zu sehen.

## Weitere Programme (GitHub-Releases, QEMU, 15.11.2026)
Getestet mit jq 1.7.1 (32 und 64 Bit, MinGW/UCRT), UPX 4.2.4 (32 Bit, selbst UPX-gepackt), ninja 1.12.1 (MSVC, x64) und fzf
0.56.3 (Go, x64). Vorher lief davon nur ninja; jetzt geben alle fuenf ihre Ausgabe (jq liest und filtert eine JSON-Datei).
Gefundene Luecken, die viele Programme betreffen:
- printf-Familie fuer 32-Bit-Programme: die Pruefung des Argumentbereichs schlug immer fehl (Kern-Stapel) -> keinerlei
  Ausgabe; Argumente werden jetzt dicht gepackt gelesen (int/Zeiger 4 Byte, double/long long 8 Byte), %zu/%p/%I in
  Zeigerbreite. Gilt fuer printf/fprintf/sprintf/snprintf und die v-Varianten.
- msvcrt-Daten fuer 32 Bit: _iob (FILE 32 Byte, stdout = &_iob[1]), __mb_cur_max, _tzname, __winitenv/_wenviron, _wcmdln;
  Datenexporte auch ueber GetProcAddress (UPX loest alles so auf). __p__acmdln/__p__wcmdln/__p__pgmptr.
- __wgetmainargs: argv wird zerlegt (vorher stand die ganze Befehlszeile in argv[0]). UCRT-Breitzeichen: __p___wargv,
  __p__wenviron, _get_initial_wide_environment, _configure_wide_argv, _initialize_wide_environment, __stdio_common_vfwprintf.
- Dateien: _wfopen, clearerr, _stat64/_wstat64/_stati64/_fstat64/_fstati64, _fullpath/_wfullpath, perror, AreFileApisANSI;
  im Helfer _wopen/_wsopen/_dup/_chmod. GetFullPathName schrieb lpFilePart fuer 32 Bit mit 8 Byte.
- DuplicateHandle: 32-Bit-Pseudo-Handles (0xFFFFFFFE = eigener Thread) und 4-Byte-Ergebnis (winpthreads rief sonst abort()).
- 32-Bit-Helfer: AddVectoredExceptionHandler/RemoveVectored*Handler (UPX bricht ohne still ab), _setjmp3/_setjmp/longjmp.
- E/A-Abschlussports (neu: kernel/windows_iocp.c): CreateIoCompletionPort, Post-/GetQueuedCompletionStatus(Ex),
  SetFileCompletionNotificationModes; fertige OVERLAPPED-Vorgaenge zugeordneter Sockets landen als Paket im Port.
  GetOverlappedResult/WSAGetOverlappedResult werten OVERLAPPED aus (vorher immer "unvollstaendig").
- KUSER_SHARED_DATA (neu: kernel/windows_kuser.c): schreibgeschuetzte Seite bei 0x7FFE0000 in jedem Windows-Prozess,
  Uhrzeiten vom Zeitgeber-Interrupt (InterruptTime, SystemTime, TickCount), Windows-Version. Go liest daraus die Uhr.
- Go-Laufzeit: NtWaitForSingleObject, RtlGetNtVersionNumbers, RtlGetCurrentPeb, timeBeginPeriod/timeEndPeriod,
  WSAEnumProtocols (ehrlicher Fehler), VirtualQuery liefert fuer Stapel die Reservierungsbasis ("bad g0 stack").
- Kleinere: GetActiveProcessorCount, GetSystemTimes, Gebietsschema-Funktionen (en-US), AppPolicyGetProcessTermination-
  Method, AddDllDirectory, GetTempPath2, Konsolen-Cursor-/Fuellfunktionen (angenommen, das Befehlsfenster ist ein
  Zeilenterminal), PathIsRelativeA, VerifyVersionInfoA. GetProcAddress meldet fehlende Namen auf der seriellen Schnittstelle.
- Offen: Bildpuffer der Konsole lesen, _fstat auf _open-Kennungen des Helfers (getrennte Kennungsbereiche Kern/Helfer).
  (GetThreadContext und benannte Pipes: siehe naechster Abschnitt.)

## Thread-Kontext, Verdraengung, benannte Pipes (QEMU, 16.11.2026)
- Verdraengung von Benutzerprogrammen (kernel/task.c, task_benutzer_verdraengen): bisher gab ein Thread im Benutzermodus
  seinen Kern nur bei Systemaufrufen ab. Eine reine Rechenschleife hielt ihn fuer immer; andere Threads desselben Kerns
  kamen nie dran. Jetzt gibt der Zeitgeber-Interrupt (BSP und Zusatzkerne) einen in Ring 3 unterbrochenen Thread ab -
  derselbe Weg wie ein blockierender Systemaufruf, ohne gehaltene Kernel-Sperre. Gilt fuer Windows- und Linux-Programme;
  "preempt off" in der Eingabeaufforderung schaltet es ab.
- SuspendThread/ResumeThread halten sofort an (Scheduler-Merker, task_anhalten), nicht erst beim naechsten Systemaufruf;
  auch fuer den Hauptthread und GetCurrentThread().
- GetThreadContext/SetThreadContext (kernel/windows_thr.c): Register aus dem Unterbrechungsrahmen oben auf dem Kernstapel
  des Threads, Gleitkomma aus dem FXSAVE-Bereich; CONTEXT im x64- (1232 Byte) und x86-Layout (716 Byte), ContextFlags
  CONTROL/INTEGER/SEGMENTS/FLOATING_POINT bzw. EXTENDED_REGISTERS. SetThreadContext laesst IF und IOPL beim Kern.
- Test: ein Go-1.24-Programm mit zwei Goroutinen in "for { n++ }" und fuenf runtime.GC() (Stop-the-world braucht die
  asynchrone Unterbrechung): 64 Bit "GC 5x ok in 150ms"; 32 Bit siehe unten.
- Go 1.22+ laedt bcryptprimitives.dll (ProcessPrng) - die DLL ist jetzt bekannt; vorher brach jedes neuere Go-Programm mit
  "bcryptprimitives.dll not found" ab. Dazu GetErrorMode, WerGetFlags/WerSetFlags, RaiseFailFastException.
- Letzter Fehler (LastErrorValue) fuer 32-Bit-Programme im TEB32 des Threads (fs:[0x34]); Go liest ihn dort direkt.
  Vorher sah jeder Go-Thread ausser dem Hauptthread 0 ("GetQueuedCompletionStatusEx failed (errno=0)").
- Benannte Pipes (kernel/windows_proc.c, auf den anonymen Pipes aufgebaut): CreateNamedPipeA/W, ConnectNamedPipe (auch
  OVERLAPPED, Abschluss per IOCP), DisconnectNamedPipe, WaitNamedPipeA/W, CreateFile auf \\.\pipe\name, ReadFile/WriteFile,
  bis 16 Pipes gleichzeitig. ninja baut damit: zwei Ziele mit jq als Befehl, Ausgabe "[1/2] JQ a", "[2/2] JQ b".


## Bauen unter Debian 13 (12.11.2026)
- gnu-efi 3.0.15 liegt als feste Kopie in tools/gnu-efi (wie tools/ovmf). Neuere gnu-efi (Debian 13) legen .rodata in einen eigenen Abschnitt; das Boot-Programm startete auf echter Hardware nur mit schwarzem Bildschirm. Die objcopy-Zeilen nehmen .rodata zusaetzlich mit. "make EFI_EIGEN=0" baut mit der System-Version.
- GCC 14 behandelt fehlende Deklarationen als Fehler: Makefile setzt -Wno-error=implicit-function-declaration u. a.; browser.c ohne strncpy.
- Makefile ergaenzt /usr/sbin und /sbin im Pfad (sfdisk, mkfs.fat). scripts/setup-toolchain.sh: dosfstools, fdisk, sbsigntool.

## GUI-Test mit echten Installern (QEMU, 16.11.2026)
Ablauf wie ein Nutzer: Installer im Explorer doppelklicken, Seiten mit der Maus durchklicken, Programm danach starten.
- SteamSetup.exe (NSIS, 32 Bit): laeuft bis "Fertig stellen", startet Steam. Behoben:
  - Fenstertext war auf 128 Zeichen begrenzt (Absaetze abgeschnitten: "...folder. Cli"); jetzt 1024 (windows_gui.h, Hilfs-DLL).
  - Gruppenrahmen (BS_GROUPBOX) und Rahmen-STATICs loeschten ihr Inneres und verdeckten die Felder darin (Verzeichnisfeld,
    "Durchsuchen"). Sie sind jetzt durchsichtig wie unter Windows.
  - Fenster-Handles wurden sofort wiederverwendet: NSIS zerstoert die alte Seite ueber ihr gemerktes Handle und traf die gerade
    erzeugte neue (Sprachseite leer). Handles tragen jetzt eine Generation (Bits 20..30, windows_gui.c hw_g/wnd_von).
  - Zerstoerte/versteckte Kindfenster hinterliessen ihr Bild (alte Seite schien durch): das oberste Fenster wird neu gezeichnet.
  - GetDiskFreeSpaceEx meldete fest 8 GB frei; jetzt der echte Wert von C:.
- Steam.exe (Bootstrapper): Fenster "Updating Steam / Extracting package" erscheint jetzt. Behoben: SetWindowPos mit
  SWP_SHOWWINDOW setzte nur einen Merker, ohne das Fenster im Fenstermanager anzulegen; NULL_BRUSH aus WM_CTLCOLORSTATIC wurde
  schwarz gemalt statt durchsichtig; WM_SETTEXT per SendMessageA an ein Unicode-Fenster wurde als UTF-16 gelesen (Titel "??m").
  Neu: UpdateLayeredWindow(Indirect), GetLayeredWindowAttributes (Bild mit Alpha ueber dem Fensterhintergrund, ohne echte
  Durchsicht auf den Desktop).
- EndDialog weckt die Nachrichtenschleife (WM_NULL) wie Windows.
- Nachtest 17.11.: Installer auf Deutsch bis "Fertigstellen", danach "Steam wird aktualisiert ..." mit fortschreitendem Balken und
  KB-Anzeige (der Download selbst bleibt in der Testumgebung am CDN haengen, s. u.).
- Behoben 17.11.: Das Installer-Fenster schliesst nach "Fertigstellen". Ursache: SendMessage fuehrte die Fensterprozedur im Thread
  des Absenders aus. NSIS schickt das Weiterblaettern aus seinem Installations-Thread; so lief die Seite "Fertigstellen"
  (nsDialogs, eigene Nachrichtenschleife) im falschen Thread und wartete dort fuer immer. Jetzt wie Windows: gehoert das Fenster
  einem anderen Thread, wird die Nachricht in dessen Warteschlange gestellt und dort in GetMessage/PeekMessage ausgefuehrt
  (Hilfs-DLL gui.c; der Kern heisst w95k_GetMessage/w95k_PeekMessage). Der Absender wartet und arbeitet an ihn gesendete
  Nachrichten ab. Auch das zusaetzliche Befehlsfenster waehrend der Installation ist damit weg.
- Neu fuer Steam: ExpandEnvironmentStringsA, CoInitializeEx, WTSGetActiveConsoleSessionId, RegQueryInfoKeyA, SHDeleteKey,
  RegDeleteTree, psapi (EnumProcesses/-Modules, GetModuleBaseName, GetModuleFileNameEx; nur der eigene Prozess),
  NtQuerySystemInformation (ehrlich "Klasse unbekannt").
- Offen: nicht-lateinische Sprachnamen erscheinen als "????" (Schrift nur Windows-1252); Texte in kleinen Schriften (Tahoma 8,
  Segoe UI 9) werden mit der festen 8x16-Schrift breiter und hoeher und unten/rechts abgeschnitten. In der Testumgebung beantwortet das Steam-CDN parallele
  Downloads ueber den Proxy mit HTTP 503 (auch vom Testrechner direkt) - Steam gibt dann mit "needs to be online" auf; getestet
  wurde deshalb mit einem frueher vollstaendig geladenen Stand.
- Diagnose: oberste Fenster werden mit Klasse und Titel auf die serielle Schnittstelle geschrieben ("[windows] Fenster: ...").
- Claude_Setup.exe (Go, MSIX-Bootstrapper, 64 Bit): Splash-Fenster mit animiertem Logo, Versionsabfrage ueber HTTPS,
  Download des MSIX-Pakets (285 MB) mit Fortschrittsbalken und Prozentanzeige, Selbst-Erhoehung ("runas") mit Warten auf den
  zweiten Prozess. Danach endet es mit einer Fehlermeldung: Installiert wird ueber die Windows-Runtime-Klasse
  Windows.Management.Deployment.PackageManager (MSIX), die Win95OS nicht hat (RoActivateInstance meldet ehrlich
  0x80040154 "Klasse nicht registriert"). Ein vollstaendiges Installieren von Claude ist damit nicht moeglich. Behoben auf dem Weg:
  - Go-Netzwerk: WSASend/WSARecv mit OVERLAPPED meldeten keinen Abschluss an den E/A-Port; Go wartete darauf ewig
    (TLS-Handshake hing nach dem ServerHello, Zeitlimit "context deadline exceeded"). Jetzt kommt ein Paket wie unter Windows.
  - Zertifikatspruefung (Go nutzt CertGetCertificateChain): Speicher mit CERT_STORE_DEFER_CLOSE_UNTIL_LAST_FREE_FLAG wurden bei
    CertCloseStore sofort geleert; Go schliesst ihn vor der Kettenpruefung, die Zwischenzertifikate fehlten ("unknown authority").
    Der Speicher lebt jetzt, bis der letzte Kontext daraus freigegeben ist.
  - ShellExecuteExW gab es nur fuer 32 Bit; jetzt auch 64 Bit, mit Prozess-Handle (SEE_MASK_NOCLOSEPROCESS). Das Verb "runas"
    startet normal (keine Benutzerkontensteuerung).
  - Text: Windows-1252 statt Latin-1 bei WideCharToMultiByte/MultiByteToWideChar und Fenstertexten; die Systemschrift hat jetzt
    Zeichen fuer 0x82..0x9B (Auslassungspunkte, typografische Anfuehrungszeichen, Gedankenstriche, Aufzaehlungspunkt, ...).
    Vorher "heruntergeladen?" statt "heruntergeladen...".
  - MessageBox zaehlt umbrochene Zeilen wie DrawText (letzte Zeile war abgeschnitten).
  - Die Fehlermeldung hatte keinen OK-Knopf: dieselbe Ursache wie beim Steam-Installer (SendMessage im falschen Thread); behoben.
  - "explorer.exe /select,<datei>" (Protokoll zeigen) und "explorer.exe <ordner>" oeffnen den Explorer von Win95OS im Ordner;
    der Aufruf gilt als beendet (Rueckgabe 1 wie explorer.exe).
  - (Stand 16.11.; ueberholt: MSIX-Installation und DirectWrite gibt es inzwischen, siehe "Claude (Electron/Chromium)" unten.)
  - Neu in der Hilfs-DLL: WinHTTP-Proxyabfragen (kein Proxy), GetAdaptersAddresses (leere Liste), DPI-Funktionen (96),
    GetSystemWindowsDirectory, Aktivierungskontexte (ohne Wirkung), Toolhelp-Momentaufnahme (nur der eigene Prozess),
    WinRT-Grundfunktionen (RoInitialize, HSTRING), PackageFamilyNameFromId (wie Windows berechnet), GetCurrentPackage* (kein Paket).
    combase, wintrust, sechost laden als eingebaute DLLs.
  - Offen: Fortschrittstext ist mit der festen 8-Pixel-Schrift breiter als unter Windows und wird rechts abgeschnitten;
    CryptQueryObject (Authenticode-Signatur auslesen) fehlt - Claude Setup ueberspringt dann seine Signaturpruefung.
- Python 3.12 (python-build-standalone, Windows x64): math, json, re, zlib, hashlib, decimal, datetime, Dateien, listdir, sqlite3,
  threading laufen. Behoben: PathCch*, errno aus _wfopen, GetFileType fuer Verzeichnisse, "*.*" passte nicht auf Namen ohne Punkt
  ("No module named encodings"), Konsolen-Eingabepuffer, sprintf mit SIZE_MAX, Dateideskriptoren zwischen Kern und Hilfs-DLL,
  DLL-Suche im Verzeichnis geladener Module, DLLs ohne Relokationen. Offen: subprocess (WinError 6), Sockets ueber 127.0.0.1
  (keine TCP-Schleife im Kern), damit auch asyncio. 32 Bit: FormatMessage schrieb einen 8-Byte-Zeiger (Stapel zerstoert, behoben);
  danach "no codec search functions registered".
- Python tkinter (Tcl/Tk 8.6): Fenster, Label, Eingabefeld, Knopf, Canvas laufen mit Maus und Tastatur. Behoben:
  - ShowWindow schickt WM_SHOWWINDOW und WM_WINDOWPOSCHANGED noch waehrend des Aufrufs (Hilfs-DLL, gui.c; der Kern heisst jetzt
    w95k_ShowWindow). Tk zeigt sein Inhaltsfenster erst darin - vorher blieb das Fenster weiss. Verschieben/Groessenaenderung
    posten WM_WINDOWPOSCHANGED (WINDOWPOS wird beim Abholen gefuellt).
  - MsgWaitForMultipleObjects(Ex) wartet jetzt auch auf die Handles; die Ex-Form las vorher die Weckmaske (0x4FF) als Zeit -
    Tcl blieb nach jeder Eingabe stehen, bis zufaellig eine Nachricht kam (kein Neuzeichnen nach dem Tippen).
  - GetKeyState folgt der Nachrichtenreihe (Maustasten-/Tastenstand zur abgeholten Nachricht), GetAsyncKeyState bleibt der
    Augenblick. Tk sah sonst bei kurzen Klicks keinen gedrueckten Knopf.
  - WindowFromPoint las den Bildschirmpunkt auf jeder Ebene als Client-Koordinate und fand nie ein Fenster (Tk meldete beim
    Klick "Maus hat den Knopf verlassen", der Knopf loeste nicht aus). w95k_ChildList(Desktop) liefert die obersten Fenster.
  - ExtTextOut mit ETO_OPAQUE und leerem Text fuellt das Rechteck (Tk fuellt so Flaechen); ExtCreatePen pruefte die Anzahl statt
    des LOGBRUSH (Linien immer schwarz); CreatePalette gibt die Standardpalette.
  - Neu: GetPaletteEntries & Co. (20 Systemfarben), MapVirtualKey, ToUnicode(Ex), VkKeyScan, GetKeyNameText, SetClassLongPtr,
    ScrollWindowEx (neu zeichnen), GetTextFace, GetTextCharset(Info), TranslateCharsetInfo (1252), Arc/Chord/Pie (aus Strecken),
    Pfad-Funktionen (Linien erscheinen sofort, keine Pfadaufzeichnung), GetRgnBox, RectInRegion, CreateDC, EnumFontFamiliesW,
    strtod/strtof (aus libmingwex; der Kern rechnet ohne FPU), WaitForInputIdle, GetProfilesDirectory, EqualSid.

## Claude (Electron/Chromium) — Stand 19.11.2026
Claude Setup installiert das MSIX-Paket vollstaendig (Windows-Runtime-PackageManager in der Hilfs-DLL, winrt.c: entpackt nach
`%ProgramFiles%\WindowsApps\<Paketname>`) und startet claude.exe ueber `shell:AppsFolder`. claude.exe laeuft inzwischen durch die
Chromium-Grundinitialisierung, Node.js, das Laden von app.asar, die eigene Node-Erweiterung (claude-native-binding.node) und legt
seine ersten (unsichtbaren) Fenster an. Noch KEIN sichtbares Fenster.
- Behoben auf dem Weg (Kern): Handle-Tabelle 96 -> 1024 je Prozess; VirtualAlloc(MEM_COMMIT) setzt den angeforderten Seitenschutz
  (Seiten blieben nach PAGE_NOACCESS schreibgeschuetzt); VirtualAlloc mit Wunschadresse oberhalb des belegten Arena-Teils
  (PartitionAlloc/V8-Pools); PEB->LoaderLock; DuplicateHandle(GetCurrentProcess()) und OpenProcess(eigene PID) geben ein echtes
  Handle (vorher -1, Chromium-CHECK); Befehlszeilen bis 8191 Zeichen (vorher 510; Chromium-Kindprozesse); LoadLibrary mit
  langem Pfad (Name war auf 99 Zeichen gekuerzt); CreateNamedPipeW war von einer alten Attrappe ueberdeckt; NUL ist ein
  Zeichengeraet; Arena ab 0x600000000000 (32 TB).
- Neu in der Hilfs-DLL: DirectWrite mit eigenem TrueType-Rasterer und mitgelieferten Schriften (Liberation, DejaVu unter
  `\WIN95OS\SCHRIFTEN`), ntdll-Dateifunktionen fuer libuv (NtQueryInformationFile & Co., NtCreateFile/NtOpenFile), rund 380
  weitere Funktionen fuer Chromium/Electron (kompat.c, kompat2.c), darunter die verzoegert geladenen.
- Ehrlich: Win95OS hat keine Zugriffslisten. Sicherheitsbeschreibungen (auch aus SDDL-Zeichenketten) haben keine DACL, die
  Chromium-Sandbox schuetzt unter Win95OS NICHT. Seit 20.11. bekommt der Hauptprozess eines Chromium-Programms (erkannt am
  Export IsSandboxedProcess, ohne --type=) automatisch `--no-sandbox` (Kompatibilitaetsanpassung wie die Shims unter Windows,
  siehe unten).
- Neu fuer Hilfsprozesse (Stand 19.11. abends): Handle-Vererbung bei CreateProcess(bInheritHandles) - vererbbare Handles
  (SECURITY_ATTRIBUTES, SetHandleInformation, DuplicateHandle) erscheinen im Kind unter demselben Wert; Ereignisse liegen in
  einer prozessuebergreifenden Tabelle (auch benannt, OpenEvent); gemeinsame Abschnitte (CreateFileMapping ohne Datei) teilen
  dieselben physischen Seiten zwischen Ansichten und Prozessen (vorher Kopien, nur 16 Ansichten); VirtualQuery meldet Ansichten
  als Ganzes; benannte Pipes leben, bis das letzte Server-Handle zu ist; InitializeProcThreadAttributeList schrieb die Groesse
  in den falschen Parameter (Heap-Ueberlauf bei Chromium/crashpad); int3 meldet STATUS_BREAKPOINT; Ausnahmen in Threads mit
  Stapel in der Arena werden zugestellt (vorher wurde der Thread beendet). Der crashpad-Handler startet und verbindet sich.
- Danach behoben: CreateFileMapping las die Groesse aus dem 5./6. statt 4./5. Argument (256 KB wurden zu 256 KB * 2^32 ->
  Chromium meldete Speichermangel 0xE0000008); im ganzen System konnten nur 32 Dateien und 8 Verzeichnisse gleichzeitig offen
  sein (jetzt 512/128 - Caches, leveldb und SQLite von Chromium scheiterten); Abschnitts-Handles tragen ihre Zugriffsrechte
  (DuplicateHandle mit mehr Rechten als die Quelle wird wie unter Windows abgelehnt, MapViewOfFile mit Schreibzugriff auf ein
  schreibgeschuetztes Handle ebenso); DuplicateHandle zwischen Prozessen und DUPLICATE_CLOSE_SOURCE; NtSuspendProcess/
  NtResumeProcess melden ehrlich "nicht vorhanden".
- Danach (Stand 19.11. spaet): im ganzen System waren nur 64 Tasks moeglich (Kern, Leerlauf und JEDER Thread jedes Programms) -
  CreateThread scheiterte, Chromium meldete "Speichermangel"; jetzt 256 Tasks, 128 Threads je Windows-Prozess (Linux-Test:
  120 Threads, Bedingungsvariablen und PI-Futexe laufen). GetFileVersionInfo/VerQueryValue lesen echte Versionsressourcen aus
  der Programmdatei; fuer die eingebauten System-DLLs gibt es eine erzeugte Ressource mit 10.0.19045 (Chromium prueft die
  Windows-Version zwingend). NtQueryObject (Typname, Zugriffsrechte) im Kern - Chromium prueft damit, dass ein vererbtes Handle
  ein Abschnitt ist (vorher starben alle Kindprozesse). VirtualQuery meldet den echten Seitenschutz (vorher immer
  PAGE_READWRITE; PAGE_NOACCESS wird gemerkt, die Seite bleibt aber lesbar - bekannte Einschraenkung).
- Stand: keine Abstuerze mehr in Haupt- und Kindprozessen. Noch kein sichtbares Fenster. Offen:
  - GPU-Prozess: EGL/ANGLE scheitert (ANGLE will Direct3D 11 mit HLSL-Shader-Uebersetzung; der eigene D3D11-Software-Renderer
    kann das nicht). Chromium gibt den GPU-Prozess nach mehreren Versuchen auf.
  - Netzwerkdienst (Kindprozess) wird wiederholt beendet - vermutlich die Mojo-Verbindung (benannte Pipes mit OVERLAPPED-E/A).
- Stand 20.11.2026:
  - Programmbild-Seiten werden zwischen Prozessen geteilt (x64, ab 1 MB): Chromium startet claude.exe (250 MB) fuer jeden
    Kindprozess neu, jeder las das ganze Bild in eigenen Speicher - nach einigen Kindern scheiterte CreateProcess (Fehler 11,
    "GPU process launch failed"). Geteilt werden nur lesbare Abschnitte (ohne Kopfseite, Import-Tabellen, TLS-Index,
    Seiten mit seitenuebergreifenden Relokationen); sie sind schreibgeschuetzt eingeblendet, VirtualProtect auf beschreibbar,
    WriteProcessMemory und Schreiben des Kerns bekommen vorher eine eigene Kopie der Seite.
  - Fensterstationen/Desktops: GetProcessWindowStation lieferte 0, GetUserObjectInformationW scheiterte -> Chromium brach im
    Hauptprozess ab (Sandbox-Desktop). Jetzt "WinSta0"/"Default" und benannte eigene Stationen/Desktops (kompat.c, x64 und x86).
  - Kompatibilitaetsanpassung --no-sandbox (siehe oben): ohne sie scheiterte jeder Kindprozess-Start an
    SBOX_ERROR_CANNOT_CREATE_RESTRICTED_TOKEN (49) - Win95OS hat keine Zugriffstoken.
  - Winsock: WSAEventSelect/WSAEnumNetworkEvents mit echter Ereignisbuchfuehrung (FD_CONNECT/READ/WRITE/CLOSE/ACCEPT), connect
    auf nicht blockierenden Sockets meldet WSAEWOULDBLOCK und den Abschluss ueber FD_CONNECT (vorher sofortiger Erfolg ->
    NOTREACHED, der Netzwerkdienst stuerzte bei jeder Verbindung ab). WSACloseEvent schliesst das Ereignis.
  - Zertifikate: der Systemspeicher "ROOT" enthaelt die Wurzeln der Vertrauensbasis (vorher leer), CertAddStoreToCollection
    und CertFindCertificateInStore (alle, SHA-1/SHA-256, Inhaber/Aussteller, vorhandenes Zertifikat) arbeiten im Kern,
    CertGetEnhancedKeyUsage meldet "keine Einschraenkung" wie Windows. Chromium prueft Zertifikate selbst und nahm die
    Wurzeln vorher nicht an (net_error -202).
  - Dateien tragen ihre Zugriffsrechte (aus dwDesiredAccess, generische Rechte aufgeloest); NtQueryObject meldete fuer jede
    Datei Schreib- und Loeschrechte, DuplicateHandle mit eingeschraenktem Zugriff wird beachtet (Chromium-CHECK im
    Hauptprozess).
  - Kompatibilitaetsanpassung zusaetzlich --disable-gpu und --disable-software-rasterizer: ANGLE (Direct3D 11 mit HLSL) und
    WARP gibt es nicht; vorher startete Chromium den GPU-Prozess rund zehnmal neu (Minuten), jetzt gleich Software-Darstellung.
  - ntdll NtQueryDirectoryFile (Hilfs-DLL): erreichte die Suche ihr Ende in einem Aufruf mit Eintraegen, begann der naechste
    Aufruf wieder von vorn - fs.readdir (libuv) las denselben Ordner endlos. Claude blieb deshalb beim Schreiben seiner
    Einstellungen vor dem Anlegen des Hauptfensters stehen.
  - GetHostNameW (ws2_32) fehlte: os.hostname() in Node meldete ENOSYS.
  - SystemParametersInfo: NONCLIENTMETRICS/Symboltitel-Schrift tragen "Segoe UI" (vorher leer, die A-Fassung schrieb LOGFONTA
    auch fuer die W-Fassung). Chromium suchte sonst die Familie "" bzw. "sans", fand keine und baute Ersatzschriften endlos
    verschachtelt - mit je einem Bildschirm-DC, bis keiner mehr frei war (Chromium beendet sich dann absichtlich).
    DirectWrite kennt "sans" jetzt als Liberation Sans; je Prozess 256 DCs statt 48.
  - Anonyme Pipes: 512 statt 24 im ganzen System (jede benannte Pipe belegt zwei; bei 12 gleichzeitigen scheiterte
    CreateNamedPipe und Chromium beendete sich).
  - Fenster-Handles sind systemweit eindeutig; GetDC auf ein Fenster eines anderen Prozesses zeichnet in dessen Fensterbild
    (Chromium zeichnet bei Software-Darstellung im GPU-Prozess in das Fenster des Hauptprozesses).
  - Stand: das Claude-Fenster erscheint (Titel "Claude", Bedienknoepfe). Anmeldung und Inhalte konnten in der Testumgebung
    nicht geprueft werden (claude.ai ist von dort nicht erreichbar).
- Stand 20.11.2026 (Rufus):
  - Datentraeger fuer Windows-Programme (kernel/windows_geraet.c): \\.\PhysicalDriveN, \\.\X: und Volume-Namen oeffnen,
    ganze Sektoren lesen/schreiben (nur wenn keine Partition des Datentraegers eingehaengt ist - C: bleibt immer geschuetzt),
    DeviceIoControl fuer Geometrie, Partitionstabellen (MBR/GPT lesen und schreiben, CREATE_DISK auch RAW), Sperren/Aushaengen,
    Volume-Ausdehnung, Volume-Suche (FindFirst/NextVolume mit echtem Suchzustand), QueryDosDevice auch fuer Volume-Namen.
  - Geraetebaum fuer SetupDi*/CM_* (Hilfs-DLL geraete.c): Hub -> USB-Geraet (VID/PID) -> USBSTOR-Datentraeger, Schnittstellen-
    pfade oeffnen den Datentraeger. Programme finden USB-Sticks wie unter Windows.
  - Laufwerke D: bis Y: sind fuer Windows-Programme die gleichnamigen Laufwerke von Win95OS (vorher nur C: und Z:);
    GetLogicalDrives/GetDriveType (USB/SD = wechselbar)/GetDiskFreeSpaceEx/GetVolumeInformation (Bezeichnung und Seriennummer
    aus dem FAT32-Bootsektor) je Laufwerk.
  - Signaturen: CryptQueryObject (eingebettete Authenticode-Signatur einer PE-Datei bzw. PKCS#7), CryptMsgGetParam (Signer-Info
    mit Attributen, Zertifikate, Inhalt), CertFindCertificateInStore nach Aussteller+Seriennummer, CertGetNameStringA/W
    (CN, Attribut nach OID, RDN, E-Mail), CryptHashCertificate. Wie Windows nur Lesen, keine Pruefung. Rufus erkennt damit
    "Akeo Consulting" und zeigt keine Warnung "inoffizielle Version" mehr.
  - ImageList_Create/AddMasked/Destroy: die Platzhalter im Kern verdeckten die echte Umsetzung der Hilfs-DLL (Absturz in
    ImageList_ReplaceIcon). Ressourcen von System-DLL-Platzhaltern (shell32 ...) werden nicht mehr gelesen (Absturz).
  - WM_SETFONT/WM_GETFONT merkt sich der Kern je Fenster; statische Texte zeichnen mit dieser Schrift. Knoepfe mit Bildliste
    (BCM_SETIMAGELIST) und Bild (BM_SETIMAGE). RichEdit-Klassen als mehrzeiliges Eingabefeld (ohne Formatierung).
  - ntdll/kernel32/user32/advapi32/shell32/shlwapi/version: rund 80 weitere Funktionen (kompat3.c), u. a. Rtl*Heap,
    NtFsControlFile (ueber DeviceIoControl), GetVolumeInformationByHandleW, GetOverlappedResultEx, SHCreateDirectoryEx,
    RegGetValueA, FindWindowA, GetWindowInfo. Ohne Gegenstueck und deshalb ehrlich "nicht unterstuetzt": WinINet (Rufus meldet
    "keine Internetverbindung"), virtuelle Festplatten (VirtDisk), EFS, Registrierungs-Hives laden.
  - OutputDebugStringW geht wie die A-Fassung auf die serielle Konsole.
  - Zeitgeber eines Fensters (SetTimer mit Fenster) laufen im Thread des Fensters, auch wenn ein anderer Thread sie setzt
    (Rufus: Statuszeile blieb auf "Pruefe auf neue Rufus-Version..." stehen, danach kamen keine Meldungen mehr).
  - SetVolumeMountPoint auf einen belegten Buchstaben meldet ERROR_DIR_NOT_EMPTY wie Windows; Partitionen ohne Buchstaben
    (unformatiert) sind Volumes (Volume-Name, Ausdehnung, Formatieren, Einhaengen); fmifs FormatEx formatiert FAT32 ueber
    mkfs_fat32 (andere Dateisysteme: Rueckmeldung "fehlgeschlagen"). USB-Hub-Griffe beantworten
    IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX(_V2).
  - Stand: Rufus 4.16 startet, findet den USB-Stick, partitioniert (MBR) und formatiert FAT32 ("Nicht startfaehig") bis
    "FERTIG". ISO-Abbilder (startfaehige Sticks) noch nicht getestet; Herunterladen (WinINet) gibt es nicht.
  - Nachtrag 20.11.2026: VID:PID wird angezeigt (z. B. 46F4:0001); Symbolleisten-Knoepfe haben Bilder (Sprache,
    Einstellungen, Protokoll; beim Info-Knopf fehlt im Kreis noch das "i").
  - Stand 26.11.2026 (Rufus, startfaehiger Stick aus ISO): in QEMU geprueft. AUSWAHL oeffnet den Win95OS-Dateidialog
    (GetOpenFileName / IFileOpenDialog), ISO waehlen, START, Warnung bestaetigen -> "FERTIG" nach ~40 s. Am Linux-Rechner:
    MBR, FAT32 (fsck sauber), alle 70 Dateien des ISO bitgleich; der Stick startet per UEFI in das Win95OS-Live-System.
    Behoben dabei:
    - Dateidialog: ein eingetippter vollstaendiger Pfad ("C:\DATEN\Test\test.iso" oder "\...") wurde an den angezeigten
      Ordner angehaengt ("Datei nicht gefunden"); jetzt gilt er wie eingegeben, ein eingetippter Ordner wird angezeigt.
    - Info-Symbol: das "i" (Deckkraft 127) fiel weg, weil die Bildliste Symbole ueber einen Farbschluessel mit Schwelle 128
      zeichnete. ImageList_Draw mischt jetzt die echten ARGB-Pixel (extra2.c), alle Symbole sind dadurch auch glatter.
    - EnableWindow zeichnet das Fenster neu: "Startart"/"AUSWAHL" blieben nach dem Schreiben grau, obwohl freigegeben.
    - GetWindowRect/GetClientRect fuer das Desktop-Fenster (GetDesktopWindow) liefern den Bildschirm: das Info-Fenster
      ("Ueber Rufus") lag vorher ausserhalb des Bildschirms (CenterDialog rechnete mit unbeschriebenem Rechteck).
    - RichEdit EM_SETTEXTEX mit RTF (einfache Umwandlung in Text) - das Info-Fenster zeigt seinen Text.
    Noch offen: Rufus-Symbol im Info-Fenster fehlt; Warnfenster vor dem Schreiben zeigt kein Warnsymbol; RichEdit ohne
    Zeilenumbruch und Formatierung; Beschriftung "Groesse der Zuordnungseinheit" abgeschnitten. Windows-ISOs (NTFS,
    UEFI:NTFS, WIM) nicht getestet.

## Stand 05.12.2026: VS Code fuer Windows (Electron 43, Code.exe 1.149)
Getestet in QEMU (ohne KVM) mit dem offiziellen win32-x64-Archiv auf einer zweiten Platte (GPT, FAT32, per `diskpart` → `assign letter=D`), Start: `run d:\Code.exe --no-sandbox --disable-gpu`.
**Ergebnis:** Das VS-Code-Fenster erscheint auf dem Win95OS-Desktop, die Oberflaeche (Aktivitaetsleiste, Willkommensseite, Chat-Leiste, Titelleiste) wird gezeichnet (Bildschirmfoto VSCode-Windows-Schicht-Fenster.png). Browser-, Netzwerk- und GPU-Prozess laufen.
Behoben:
- Pfad des Programms: ein Programm auf D:..Y: behielt als Modulpfad "Z:\..." (Chromium suchte `Z:\icudtl.dat`). Jetzt behaelt es seinen Laufwerksbuchstaben (C: erscheint weiter als Z:).
- Zusaetze: userenv RegisterGPNotification/UnregisterGPNotification, ntdll LdrLockLoaderLock/LdrUnlockLoaderLock, ole32 CoGetMalloc (E_FAIL), user32 ActivateKeyboardLayout, UCRT `__stdio_common_vsnprintf_s` und `_wsopen_dispatch` (Hilfs-DLL), iphlpapi GetAdaptersAddresses (eine Schleifen-Schnittstelle 127.0.0.1; vorher scheiterte `os.networkInterfaces()`).
- Fehlersuche: fehlgeschlagene CreateFile-Aufrufe stehen mit Pfad auf der seriellen Konsole.
- Hinweis zum Archiv: VS Code legt Dateien in einen Unterordner `<Commit>\` (icudtl.dat, resources ...). Der Test legt dessen Inhalt neben Code.exe (flaches Layout).
Offen: Node-Hilfsprozesse (Agent-Host, Erweiterungshost) beenden sich mit Code 134 (Meldung "Ein gemeinsamer Hintergrundprozess wurde unerwartet beendet"), dadurch keine Erweiterungen (Python); Eingaben im Fenster nicht geprueft (die Oberflaeche reagierte im Test nicht mehr sichtbar; QEMU ohne KVM ist sehr langsam); Zertifikatspruefung (ERR_CERT_AUTHORITY_INVALID, Windows-Zertifikatsspeicher fehlt); NtQueryInformationThread; OLEAUT32-Ordinals 149/150/313; GPU-Prozess meldet "Failed to create shared context" (mit --disable-gpu, Software-Darstellung). Steam.exe und Claude Desktop (Windows): in dieser Runde nicht gestartet.

### Nachtrag 05.12.2026 (spaet): VS Code Fenster vollstaendig, Menues reagieren
- Das VS-Code-Fenster wird vollstaendig gezeichnet; ein Mausklick auf "File" oeffnet das Menue (Bildschirmfoto VSCode-Windows-Datei-Menue.png). Unter QEMU/TCG dauert das Minuten, auf echter Hardware/KVM deutlich weniger.
- IOCP: `PORT_MAX` von 32 auf 256 (Node legt pro uv_loop einen Port an; `uv_loop_init` schlug sonst fehl, Exit-Code 134).
- `windows_seitenfehler`: liefert 1, wenn die Seite schon abgebildet ist; Kernelzugriffe (cs==0x08) in die Windows-Arena werden nicht mehr als Nutzerfehler behandelt.
- `w_wmap_neu`: Seiten aus dem Speicher ueber 4 GB (`pmm_alloc_page_hoch`), ohne Nullung. Der niedrige Pool war sonst erschoepft (Test mit QEMU `-m 6144`).
- Fehlersuche: Ausnahmeausgabe in idt.c zeigt "bt=" (Rueckverfolgung).
- Offen: AgentHost "read ENOTCONN" (Loopback-TCP/WSAENOTCONN), Erweiterungshost, Python, OpenGL (Software), Tastatureingabe im Editor, Zertifikatsspeicher, fs.watch.

### Nachtrag 05.12.2026 (Abend): Loopback-TCP, System32-Programme
- Winsock: Verbindungen zu 127.x.x.x laufen jetzt im Kern (kein Netzwerkgeraet noetig): connect/accept/send/recv/shutdown/close, select/WSAPoll/WSAEventSelect, Puffer 32 KB je Richtung. Test: `LO.EXE` (Server und Client im selben Prozess) meldet LOOPBACK_OK.
- `C:\Windows\System32\whoami.exe` und `icacls.exe`: kleine eingebettete Programme (kernel/windows_systools.c), die VS Code (Agent-Host) beim Start ausfuehrt.
- CreateProcess meldet auf der seriellen Konsole, wenn ein Programm nicht gefunden wird oder kein PE ist.
- VS Code: Willkommensdialog, Chat-Leiste und Hauptfenster erscheinen. Offen: der Agent-Host meldet weiter "read ENOTCONN" beim Start eines Kindprozesses (execFile): CreateProcess gelingt, aber die stdio-Pipe des Elternprogramms wird nicht als lesbar gefuehrt (Verdacht: uv__set_pipe_handle / NtQueryInformationFile fuer Pipes).
- Korrektur (Abend): Die eingebetteten whoami/icacls werden jetzt mit normaler C-Laufzeit gebaut (die -nostdlib-Fassung lehnte der Lader ab). CreateProcess mit libuv-artiger Named-Pipe liefert die Ausgabe des Kindprogramms (Test sp2.exe).
- ntdll `NtQueryInformationFile` Klasse 24 (FilePipeLocalInformation) fuer Pipes: libuv fragt sie beim Oeffnen von Pipes ab; ohne sie blieb die Pipe unlesbar ("read ENOTCONN"). Danach weniger ENOTCONN-Meldungen (32 -> 10 im Testlauf); der Rest stammt von einem spaeteren Kindprozess und ist offen.
- Weiter offen: fs.watch (ENOTSUP), Zertifikatsspeicher (ERR_CERT_AUTHORITY_INVALID), MAC-Adresse/Registry-Schluessel, NtQueryInformationThread, OLEAUT32-Ordinale.

### Nachtrag 05.12.2026 (Nacht): Steam (Windows)
- `SteamSetup.exe` (NSIS) laeuft in der Windows-Schicht: Willkommen, Sprache, Zielordner, Installation, "Steam wurde installiert". Test: `run d:\steamset.exe /D=D:\Steam` (der Zielordner liegt auf D:, weil das Testabbild auf C: nur ca. 39 MB frei hatte). Danach startet `steam.exe` und zeigt das Update-Fenster ("Updating Steam...", Bildschirmfoto Steam-Windows-Update.png).
- Auffaelligkeit: Eingaben per Tastatur in das Zielordner-Feld des Installers kamen im Test nicht an, in einem eigenen Testfenster mit Edit-Feld dagegen schon (Tastentest KB.EXE) - Ursache offen.
- Steam braucht fuer das Update Internet; im Testaufbau (QEMU ohne echte Verbindung) war es nicht erreichbar ("Steam muss ... mit dem Internet verbunden sein"). Die Zertifikatspruefung (CertGetCertificateChain) meldet jetzt die Fehlerbits auf der seriellen Konsole.
- `ReadDirectoryChangesW` (Vereinfachung): ueberlappende Aufrufe gelten als angenommen und bleiben offen, es werden keine Dateiaenderungen gemeldet; fs.watch bricht damit nicht mehr mit ENOTSUP ab. Ohne OVERLAPPED weiter "nicht unterstuetzt".

### Nachtrag 06.12.2026: Pipes, Python, Agent-Host
- Benannte Pipes: der Name `\\?\pipe\...` gilt wie `\\.\pipe\...` (CreateNamedPipe und CreateFile). libuv/Node benutzt diese Schreibweise fuer die stdio-Pipes von Kindprozessen; vorher schlug das Anlegen mit Fehler 123 fehl und Node meldete "read ENOTCONN". Test: SP3.EXE (libuv-artige Pipe + Kindprozess, liest die Ausgabe von whoami.exe).
- `RtlNtStatusToDosError` kennt jetzt die Pipe-Statuscodes (PIPE_BROKEN, PIPE_BUSY, PIPE_NOT_AVAILABLE, PIPE_CLOSING, PIPE_LISTENING u. a.); vorher lieferte sie 317 und Node meldete "read UNKNOWN".
- CRT `_read`: Pipe-Ende (ERROR_BROKEN_PIPE) und Dateiende liefern 0 statt -1; damit lesen Python-`subprocess`-Threads die Ausgabe von Kindprozessen.
- CreateProcess schreibt jedes gestartete Programm auf die serielle Konsole.
- Windows-Python 3.12 (embeddable) laeuft: sqlite3, ctypes, Threads, subprocess, ssl-Kontext, Loopback-Sockets. `opengl32.dll` ist nur ein leerer Stub (keine gl*-Funktionen).
- VS Code (Windows): `read ENOTCONN` = 0; `read UNKNOWN` von 30 auf 4; Agent-Host startet whoami.exe und copilot-runtime.exe. Offen: Fehler im Copilot-Dienst ("this._token.cancel is not a function"), WebGL/OpenGL im Renderer (vk_swiftshader.dll laedt, der GPU-Prozess scheitert beim Anlegen des gemeinsamen Kontexts), Erweiterungen (Marketplace braucht Netz), Tastatureingabe in Dialogen.

## 06.12. (Dialog-Tastatur)
- Ursache fuer fehlende Tastatureingabe in Windows-Dialogen (Steam-Installer, Zielverzeichnis): Gruppenrahmen (BS_GROUPBOX) fingen Mausklicks ab, der Fokus landete auf dem Rahmen statt auf dem Eingabefeld. `tiefstes()` in kernel/windows_gui.c ueberspringt Gruppenrahmen jetzt.
- Serielle Diagnose (nur serieller Anschluss, nicht sichtbar): `[gui] Klick -> Fenster`, `[gui] Taste -> Fenster/Fokus`.
- Test: Klick ins Feld, "xyz" getippt -> erscheint im Feld.

## 06.12. (Abend, Copilot-Dienst)
- copilot-runtime.exe (Node-Programm) rief kernel32!SetThreadErrorMode/GetThreadErrorMode auf, die fehlten -> Start schlug fehl, daher 4x "read UNKNOWN" und folgend "this._token.cancel is not a function" (Folgefehler beim Zwangsstopp des Clients in vscode-jsonrpc). Beide Funktionen in windows_k32.c ergaenzt (TRUE, alter Wert 0).
- Ergebnis: kein "read UNKNOWN", kein _token-Fehler mehr; VS Code zeigt den Willkommensdialog. Offen: OpenGL, Erweiterungen (Netzwerk/Zertifikate).

## 07.12. (OpenGL-Untersuchung, Erweiterungen, Claude Desktop)
- **OpenGL:** ANGLE (libEGL/libGLESv2) + SwiftShader (vk_swiftshader.dll) laufen in der Schicht: Testprogramm erzeugt OpenGL ES 3.1 (Vulkan/SwiftShader), Pbuffer, geteilten Kontext und liest ein gerendertes Pixel korrekt zurueck (255,128,64). Vulkan-Instanz/-Geraet ebenfalls ok. NICHT geloest: Chromiums GPU-Prozess (VS Code) meldet weiter "Failed to create shared context for virtualization"; libEGL wird dort nie geladen (auch mit --use-angle=swiftshader, --enable-unsafe-swiftshader, --in-process-gpu, ohne SkiaGraphite). Der GPU-Prozess laedt dxil/dxcompiler (Dawn) und DXCore fehlt. Die eigentliche Ursache liegt in Chromiums GL-Auswahl, nicht in ANGLE/SwiftShader. opengl32.dll bleibt ein Stub.
- **Erweiterungen:** Netzwerk/TLS/Marketplace-Download funktionieren (Python-urllib und VS-Code-CLI laden ms-python.python samt Abhaengigkeiten). Zertifikatsspeicher: CertGetEnhancedKeyUsage ergaenzt (Python las sonst keine Wurzeln aus ROOT: 0 statt 145). In der Testumgebung scheitert die Pruefung nur am TLS-abfangenden Proxy der Testumgebung. Die Signaturpruefung (vsce-sign.exe, .NET AOT) scheitert: bcrypt!BCryptOpenAlgorithmProvider/ImportKeyPair/VerifySignature, ncrypt!NCryptVerifySignature, CRYPT32 CryptDecodeObject/CertFindExtension/CertCreateCertificateChainEngine u.a. fehlen. Mit "extensions.verifySignature": false installiert die CLI Python, Debugpy, Python-Umgebungen und Pylance (Dateien liegen vollstaendig, der Prozess braucht im Emulator ueber 25 Minuten).
- **Claude Desktop** (aus Claude-Setup-x64.exe extrahiert, laeuft von D:\claude): GetConsoleTitleW/A ergaenzt (vorher Abbruch 0xC0000139). Danach startet die Anwendung ("Starting app 0.14.10"). Offen: Absturz 0x80000003 in LoadLocaleResources (Sprachdatei "de-DE.pak" fehlt, Chromium findet "de.pak" nicht) und in spaeteren Laeufen strlen(NULL) in einer Funktion bei RVA 0x39796B0; Ursache nicht gefunden. Die Registerausgabe der Ausnahmebehandlung (rax/rcx/r14/rdi) steht jetzt im seriellen Log.
- kernel32!SetThreadErrorMode/GetThreadErrorMode (Copilot) siehe oben.

## 07.12. (Signaturpruefung: CNG, FLS je Thread, CRYPT32-Bausteine)
- **CNG (kernel/windows_cng.c, neu):** BCrypt-Hashes (SHA-1/256/384/512), BCryptImportKeyPair (RSAPUBLICBLOB, ECCPUBLICBLOB), BCryptVerifySignature (RSA PKCS#1 v1.5 und PSS, ECDSA P-256/384/521) ueber PSA/mbedTLS; NCrypt-Anbieter-/Schluesselfunktionen gleichen Zuschnitts. Die NCF-Stubs der Hilfs-DLL (kompat2.c) fuer diese Namen sind entfernt, damit sie die Kernel-Funktionen nicht ueberdecken.
- **FLS je Thread:** FlsGetValue/FlsSetValue lagen je Prozess; .NET setzt "Thread" einmal je Thread und brach beim zweiten Thread mit Fail-Fast ab (0xC0000602). Jetzt eigener Wertespeicher je Thread (w_thr.fls, beim ersten Zugriff angelegt), neue Threads sehen 0.
- **GetModuleHandleExW** mit FROM_ADDRESS fand Adressen im Hauptprogramm nicht (nur DLLs) -> jetzt auch das Hauptabbild.
- **Neue/ergaenzte Funktionen:** kernel32 NUMA-/Prozessorgruppen-Stubs, GetEnabledXStateFeatures, Get/SetThreadErrorMode, GetConsoleTitle, CreateMemoryResourceNotification, ntdll!RtlDllShutdownInProgress (FALSE; ein fehlender Export fuehrte zum Sprung nach 0), ole32 CoGetApartmentType (MTA) und CoWaitForMultipleHandles, CRYPT32 CertFindExtension, CertCreateCertificateChainEngine/FreeCertificateChainEngine, CertAddCertificateLinkToStore, CryptFindOIDInfo/CertGetValidUsages (nicht gefunden), CertStrToNameW/CryptFormatObject/CryptImportPublicKeyInfoEx2 (Fehler), CryptQueryObject kann jetzt auch ein einzelnes X.509-Zertifikat aus einem Blob laden.
- **Fehlersuche (nur serielle Ausgabe):** Ringpuffer der letzten 64 Windows-Aufrufe (windows_abi.c, w_api_spur_ausgeben), ausgegeben bei RaiseFailFastException und bei Zugriffsfehlern des Programms.
- **Ergebnis vsce-sign:** liest Paket, Signaturarchiv und Manifest ("ManifestPackageIntegrityPolicy succeeded"), danach Zertifikatspruefung (offen: CryptDecodeObject, Zertifikatskette).
- **Hinweis zum Bauen:** Das Makefile erkennt Aenderungen an windows_abi.h nicht; nach Strukturaenderungen vorher kernel/windows*.o loeschen (sonst Absturz durch uneinheitliche Strukturgroessen).

## 07.12. (Claude Desktop: Fenster sichtbar)
- GetLocaleInfoW(LOCALE_SNAME)/GetUserDefaultLCID melden jetzt wie die uebrigen Locale-Aufrufe en-US (vorher de-DE -> locales/de-DE.pak fehlte -> Abbruch).
- GetConsoleTitleW setzt ERROR_INVALID_HANDLE (ohne Konsole), sonst strlen(NULL) in Claude Desktop.
- CryptFindOIDInfo-Tabelle, Erweiterungs-Parsing in Zertifikaten, wiederverwendbarer Hash (BCryptFinishHash).
- Claude Desktop ohne --disable-software-rasterizer: Hauptfenster erscheint (Rahmen + Fensterknoepfe), Inhalt noch leer (Seite laedt nicht; kein Netz im Test).
- Offen: vsce-sign meldet weiter "Invalid"; Seiteninhalt von Claude Desktop.

## 07.12. (Signaturpruefung vsce-sign: Status OK)
- Ursache "Invalid": CertGetCertificateContextProperty war nur ein Platzhalter der Hilfs-DLL (immer FALSE); .NET sucht den Unterzeichner ueber CERT_KEY_IDENTIFIER_PROP_ID. Jetzt im Kernel: Schluesselkennung (20), SHA-1 (3), SHA-256 (107).
- BCryptGetProperty "KeyStrength" fuer Schluessel, BCryptHash (inkl. HMAC und Pseudo-Handles 0x31/0x41/0x51/0x61).
- Ergebnis: vsce-sign verify -> Primary/Timestamp/Repository-Signatur "OK", Exit code Success. "extensions.verifySignature": false ist nicht mehr noetig.
- Hinweis: CertGetCertificateChain meldet bei Sperrpruefung weiterhin "Sperrstatus unbekannt" (keine Sperrlisten); vsce-sign akzeptiert das.

## 07.12. (OpenGL im VS-Code-GPU-Prozess)
- Ursache des EGL-Fehlers: ANGLE prueft das native Display mit WindowFromDC(GetDC(NULL)) != NULL; die Hilfs-DLL lieferte 0. Jetzt liefert w95_WindowFromDC das Desktop-Fenster fuer gueltige DCs (Naeherung).
- Chromium-Programme bekommen nur noch --no-sandbox --disable-gpu; --disable-software-rasterizer entfaellt, damit der SwiftShader-Rueckfall (vk_swiftshader.dll + vulkan-1.dll) greift.
- Ergebnis: GPU-Prozess laeuft, keine EGL/GLES-Fehler, VS Code rendert vollstaendig (Aktivitaetsleiste, Chat, Willkommensseite). Fehlende eglExportDMABUFImageMESA u.a. sind optionale Erweiterungen.
- Offen: opengl32.dll ist nur ein Platzhalter (natives WGL fuer Nicht-Chromium-Programme), Linux-Schicht.

## 08.12. (MS Teams Installer)
- MSTeamsSetup.exe ist ein verwaltetes .NET-Framework-Programm (mscoree.dll!_CorExeMain, prueft HKLM\SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full). Ohne .NET-Laufzeit (CLR) startet es nicht; ein vorgetaeuschter Registry-Eintrag verschiebt den Fehler nur (Code 0xC0000139). Nicht eingetragen.
- Ergaenzt wurden trotzdem URLDownloadToFileW, PathFileExistsW, LocalFileTimeToFileTime, CoTaskMemRealloc, GetFileVersionInfo(Size)ExW; fehlende Registry-Schluessel werden seriell gemeldet.
- Offen: .NET-CLR fuer Teams-Bootstrapper; Alternativen: Teams im Browser, klassisches Electron-Teams.

## Steam (Windows, 32 Bit) in QEMU, 11.12.2026 – Steam.exe startet, laedt sein Update

Test: SteamSetup.exe /S nach D:\Steam (zweite Platte, per diskpart als D:), dann `run d:\steam\steam.exe`. Behoben:
- **Thread-Start ohne Startfunktion** (`windows_thr.c`, `thread_anlegen`): Startfunktion und Parameter des neuen Threads wurden mit direktem Kernel-Zeiger auf den Stapel (unter 1 GB) geschrieben und kamen als 0 an -> Sprung nach 0 im ersten Steam-Thread. Jetzt ueber `w_wpoke`.
- **Empfangspuffer je Socket 2 KB -> 16 KB** (`windows_sock.c`, `RXGR`): Steam liest nicht blockierend; bei 2 KB je Aufruf blieb der Download sehr langsam, parallele Pakete brachen nach 60 s ohne Daten ab.
- **Zweites Arena-Segment fuer 32-Bit-Programme** (`windows_abi.c`, `w_varreserve`/`arena_ende`): die Arena 0x30000000..0x50000000 (512 MB) reichte fuer Steams Entpackpuffer (~350 MB) nicht, `HeapAlloc` lieferte NULL -> Schreibfehler. Ist das erste Segment voll, geht es hinter dem Programmbild bis 0x7FFE0000 weiter; der Rest des ersten wird als freier Bereich gemerkt.

Stand: Fenster "Updating Steam...", HTTPS-Verbindung zu cdn.steamstatic.com (TLS 1.3 in Steams eigenem OpenSSL), Download des Client-Pakets (~240 MB) vollstaendig. "Extracting package..." laeuft im Emulator (TCG, kein KVM) sehr lange (ueber eine Stunde, reine Rechenzeit); Ende, steamui.dll, Anmeldefenster und Spiele sind NICHT geprueft. Nichts auf echter Hardware getestet.
Hinweis zum Test: In der Test-Umgebung sitzt ein TLS-abfangender Proxy (eigene Wurzel); die Zertifikatskette war deshalb "nicht vertrauenswuerdig". Fuer den Test gab es eine vorlaeufige Ausnahme, sie ist NICHT im Quelltext. Auf einem normalen Netz laeuft die Pruefung gegen die eingebauten Mozilla-Wurzeln (CertGetCertificateChain meldet nur "Sperrliste unbekannt", das Steam toleriert).
Offen: Entpacken zu Ende pruefen (steamui.dll), Anmeldefenster (CEF/Chromium, bins_cef_win32 ~100 MB), Linux-Steam: clone3.
- Nachtrag 12.12.: Neu: WinRT OnlineIdServiceTicketRequest (Anfrage-Objekt), COM GlobalOptions. Teams-Hauptthread bleibt danach in einem Warten auf zwei Ereignisse haengen (Rueckkehr bei ms-teams+0xEC59D9, ueber eine Basisklassen-Weiterleitung in 0xED1FF0 aufgerufen); die Ereignisse werden von keinem Thread gesetzt (kein SetEvent auf diese Handles). Ursache nicht gefunden. Es entsteht daher kein sichtbares Teams-Fenster. Teams schreibt seine Protokollzeilen ueber fwrite; sie liessen sich fuer die Fehlersuche auf die serielle Konsole spiegeln (Fehlersuchcode wieder entfernt).
- Offen: OnlineIdSystemAuthenticator (WinRT) fehlt; Claude Desktop und 32-Bit-Programme nach den Aenderungen nicht getestet.
- Nachtrag 12.12. (2): Neu: WinRT OnlineIdSystemAuthenticator (Ticketanfrage endet mit Dienstverbindungsfehler), WINSPOOL.DRV #203 (Name unbekannt, liefert 0). Getestet in QEMU: 32-Bit-Testprogramm (HALLO32) laeuft korrekt; Claude Desktop (vollstaendiger Electron-Baum) startet und zeigt sein Fenster (Inhalt bleibt leer), stuerzt aber bei jedem Tastendruck ab (Zugriff auf freigegebenen Speicher in claude.exe+0x8014C3E). Derselbe Absturz tritt mit dem Kernel vom 11.12. (vor den Teams-Aenderungen) auf, ist also keine neue Regression. Ursache nicht geklaert. Die zuerst geaeusserte Vermutung (Text Services Framework fehlt) ist nicht belegt: eine ThreadMgr-Klasse (CLSID 529A9E6B-...) wird im Protokoll nie angefordert; die 44-mal angeforderte CLSID 54E211B6-3650-4F75-8334-FA359598E1C5 konnte nicht zugeordnet werden. Der Absturz liegt in Chromiums eigenem Code (ein Zeiger auf ein bereits freigegebenes Objekt). In der Testumgebung scheitert zudem jeder TLS-Aufbau (net_error -202, Zertifikatskette der Sandbox), die Seite bleibt deshalb leer; ob der Absturz damit zusammenhaengt, ist offen.

## 19.12. (OpenGL: natives opengl32.dll)
- `opengl32.dll` ist nicht mehr nur ein Platzhalter: Mesa 25.2.8 (softpipe) als echte DLL, 64 und 32 Bit; Einzelheiten, Grenzen und Tests in OPENGL_STATUS.md. Neu im Kern: `w_sysdll_w` (echte `opengl32.dll` laden, wenn vorhanden; Suchpfad `Z:\WIN95OS\OPENGL\64`), `WindowFromDC` mit echter DC->Fenster-Zuordnung, gdi32-Pixelformatfunktionen ueber die Hilfs-DLL an `opengl32.dll`.
- **.NET 8** (modern, nicht .NET Framework): `dotnet.exe` aus der Microsoft-Laufzeit laeuft, nur 64 Bit; Einzelheiten und Grenzen in DOTNET_STATUS.md. Dafuer neu: IL-only-DLLs per LoadLibrary, wachsende Funktionstabellen und Funktionstabellen-Rueckrufe, Benutzermodus-`RtlLookupFunctionEntry`, XState/CopyContext, `veh_mit`-Regel fuer den Vektor-Ausnahmehandler.
- Offen: 32-Bit-OpenGL (haengt beim ersten Zeichnen im `_aligned_malloc` der 32-Bit-Speicherverwaltung); `_beginthreadex` (32 Bit) liefert als Thread-Exitcode Muell statt des Rueckgabewerts.
