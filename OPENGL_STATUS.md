# OpenGL (Stand 19.12.2026)

**Nachtrag 19.12. (spaeter):** Der 32-Bit-Haenger ist behoben, die 32-Bit-DLLs liegen jetzt in `opengl/win32/` und auf dem Medium unter `C:\WIN95OS\OPENGL\32`. Ursache: Heap-Seiten von 32-Bit-Programmen konnten durch einen Kernzugriff als "nicht ausfuehrbar" angelegt werden; Mesa legt per `VirtualAlloc` Code an und springt hinein, der Seitenfehlerbehandler wiederholte den Befehlsabruf endlos. Jetzt werden solche Seiten bei einem Befehlsabruf in 32-Bit-Programmen ausfuehrbar (`windows_seitenfehler`). Geprueft in QEMU: Fenster, Pixelformat, Kontext, `glClear`, Dreieck mit `glBegin/glEnd`, `glReadPixels` (26,51,128), `glGetError` 0. Der Abschnitt "nur 64 Bit" weiter unten ist damit ueberholt; 32-Bit-Mehrfenster, Spiele usw. sind nicht geprueft.

## Windows-Schicht: natives OpenGL (`opengl32.dll`) — nur 64 Bit

**Vorher:** `opengl32.dll` war ein leerer Platzhalter im Kern. Nur Chromium-Programme bekamen OpenGL, ueber ANGLE + SwiftShader (siehe WINDOWS_STATUS.md, 07.12.). Normale OpenGL-Programme (GLUT, SDL, GLFW, Qt, Spiele, CAD) fanden keine `gl*`-Funktionen.

**Jetzt:** Mesa 25.2.8 als echte Windows-DLL, mit dem Software-Renderer **softpipe** (kein LLVM noetig):
- `C:\WIN95OS\OPENGL\64\opengl32.dll` und `libgallium_wgl.dll` (zusammen etwa 15 MB), Quelle im Quellbaum: `opengl/win64/`, Bauanleitung: `tools/opengl/mesa_bauen.sh`, Lizenz: `lizenzen/MESA-MIT.TXT`.
- Der Lader nimmt eine echte `opengl32.dll`, wenn eine vorliegt (Programmordner, aktueller Ordner, `C:\Windows\System32` der privaten Welt, sonst die mitgelieferte). Ohne Datei bleibt der alte Platzhalter (`w_sysdll_w` in `windows_mod.c`).
- gdi32-Pixelformatfunktionen (`ChoosePixelFormat`, `DescribePixelFormat`, `SetPixelFormat`, `GetPixelFormat`, `SwapBuffers`) leiten wie unter Windows an die geladene `opengl32.dll` weiter (Hilfs-DLL, `extra2.c`); ohne echte DLL melden sie "nicht unterstuetzt" wie zuvor.
- `WindowFromDC` liefert jetzt das echte Fenster des DC (vorher immer das Desktop-Fenster; Mesa haengt sein Framebuffer-Objekt an dieses Fenster).
- Neu in der C-Laufzeit/Benutzeroberflaeche: `EnumDisplaySettingsA/ExA`, `_vscprintf`, `_aligned_realloc`, `_set_error_mode`, `wcsftime`.

**In QEMU geprueft (Testprogramm: Fenster, Pixelformat, `wglCreateContext`, Dreieck mit `glBegin/glEnd`, `glReadPixels`, `SwapBuffers`):**
- `GL_VENDOR=Mesa`, `GL_RENDERER=softpipe`, `GL_VERSION=3.3 (Compatibility Profile) Mesa 25.2.8`
- Das farbige, rotierende Dreieck erscheint im Fenster; `glGetError` = 0; der Loeschpixel stimmt bis auf Rundung (26,51,128 statt 25,51,127).
- GDI-Zeichnen (`StretchDIBits`, `Rectangle`) auf demselben Fensterkontext zusammen mit OpenGL funktioniert.
- Geschwindigkeit: 30 Bilder (384x300) in 3,6 s — in QEMU ohne Beschleunigung, die Zahl sagt wenig ueber echte Hardware. Das erste Zeichnen dauert im Emulator lange (Shader-Erzeugung).

**Grenzen (ehrlich):**
- **Nur 64-Bit-Programme.** Die 32-Bit-DLLs (gleiche Quelle) laden und melden OpenGL 3.3, aber der erste Zeichenaufruf haengt: das Programm blockiert in der 32-Bit-Speicherverwaltung der Windows-Schicht (letzter sichtbarer Aufruf `_aligned_malloc`, danach kein weiterer Aufruf). Ursache nicht gefunden; die 32-Bit-DLLs werden darum nicht ausgeliefert.
- **Software-Rendering, sehr langsam.** softpipe ist der Referenz-Renderer von Mesa, kein schneller. Ältere/einfache OpenGL-Programme und Werkzeuge gehen, moderne Spiele nicht flüssig. llvmpipe (schneller) braucht LLVM fuer Windows, das hier nicht vorliegt.
- Keine GPU-Beschleunigung, kein Vulkan, kein OpenGL ES und kein EGL in dieser DLL (nur WGL). Chromium nutzt weiter seinen eigenen ANGLE/SwiftShader-Weg.
- Nicht geprueft: Mehrfensterbetrieb, `wglShareLists`, Pbuffer, Vollbild, Erweiterungen wie `WGL_ARB_create_context`, grosse Programme (Spiele, Qt).
- Nur in QEMU, nicht auf echter Hardware.

## Linux-Schicht: OpenGL/Vulkan (unveraendert, siehe LINUX_STATUS.md)

Mesa 25.2 llvmpipe (OpenGL) und lavapipe (Vulkan) liegen seit Stufe 16/17 im Linux-Abbild und laufen ueber `wlkomp` (Wayland) bzw. Xwayland. Das ist das Linux-Gegenstueck zur Windows-DLL oben; ebenfalls reines Software-Rendering. Neu geprueft am 19.12.2026: siehe unten.

**Linux-Pruefung (19.12.2026, QEMU):** `glxgears` ueber Xwayland und `wlkomp` startet im Linux-Fenster und zeigt die drei drehenden Zahnraeder (Mesa llvmpipe). Es wurde dafuer kein neuer Code noetig; die Pruefung bestaetigt nur, dass der bestehende Stand nach den Ton-Aenderungen (libasound) weiter laeuft. Das Starten dauert im Emulator mehrere Minuten, die Bildrate ist niedrig (siehe LINUX_STATUS.md, Stufe 16).
