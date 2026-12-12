32-Bit-Windows-Testprogramm (PE32, ohne CRT). Bauen:
  i686-w64-mingw32-gcc -O1 -nostdlib -nostartfiles -e _start@0 -o hallo32.exe hallo32.c -lkernel32 -Wl,--subsystem,console
Erwartete Ausgabe unter Win95OS (run \Programme\HALLO32.EXE): "Hallo aus 32-Bit-Windows!", Befehlszeile, "Heap ok", Exit-Code 7.
