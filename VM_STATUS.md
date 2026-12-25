# Virtuelle Maschine (VM.PKG) — Stand

Software-PC als installierbares Paket (`paket/vm.inf`, `userprog/vm.c`, Rechenkern in `userlib/vmcpu*.h`, `userlib/vmpc*.h`).
Ein Interpreter, KEINE Hardware-Virtualisierung.

## Aufbau
- `userlib/vmcpu.h`, `vmcpu_exec.h`: x86-Prozessor (80386-Befehlssatz, 16/32-Bit-Operanden und -Adressen, Real Mode).
  `vmcpu_pm.h`: geschuetzter 32-Bit-Modus (GDT/LDT/IDT, Deskriptorpruefungen, Call-/Interrupt-/Trap-/Task-Gates, Ringwechsel mit TSS-Stapel,
  Aufgabenwechsel, E/A-Berechtigungsfeld, V86, Paging 4 KB und 4 MB mit TLB/WP/A/D-Bits, Seitenfehler), Systembefehle (LGDT/LIDT/LLDT/LTR,
  LAR/LSL/VERR/VERW/ARPL, MOV CRn/DRn, LMSW/SMSW, INVLPG, CLTS), 486/Pentium: CMPXCHG, XADD, BSWAP, CPUID, RDTSC, RDMSR/WRMSR (kleine Tabelle), CMPXCHG8B.
  `vmcpu_fpu.h`: x87 (80-Bit, Rechenwerk auf dem x87 des Hosts mit dem Gast-Steuerwort; ungemaskte FPU-Ausnahmen fehlen).
  Geprueft gegen die Hardware-Testvektoren SingleStepTests/80386 (`tools/vmcpu_test.c`, `tools/moo2txt.py`);
  nur nicht definierte Flags und wenige Randfaelle weichen ab.
- `userlib/vmpc.h` (+ `vmpc_geraete.h`, `vmpc_vga.h`, `vmpc_bios.h`, `vmpc_kern.h`): der PC drumherum — PIC 8259, PIT 8253,
  8042 mit PS/2-Tastatur und -Maus (auch IntelliMouse-Kennung), CMOS-Uhr, A20, VGA (Text 80x25/40x25, 13h, 12h, 10h, 0Eh, 0Dh),
  eingebautes BIOS (INT 8/9/10/11/12/13/15/16/19/1A, INT 33h-Maus), Laufwerke aus Abbild-Dateien.
- Host-Tests: `tools/vmcpu_pm_test.asm` + `.c` (nasm-Programm schaltet in den geschuetzten Modus, Paging, Seitenfehler, Ring 3, Interrupt-Gate,
  Call-Gate mit Parameter, #GP bei CLI/IN, Aufgabenwechsel mit IRET, V86 mit #GP-Monitor, LAR, ARPL), `tools/vmcpu_fpu_test.asm` + `.c` (x87).
- `tools/vmpc_test.c` (Host-Test): bootet einen Boot-Sektor (Text ueber INT 10h, Sektor lesen per INT 13h, Zeitgeber, Tastatur).
- `userprog/vm.c`: Fenster, Knopfleiste (`userlib/leiste.h`), Abbild-Dateien, Einstellungen (`VM.TXT` im Datenordner).

## Kann
- DOS, FreeDOS, Boot-Disketten, DOS-Programme/-Spiele im Real Mode (VGA Text, 320x200x256, 640x480x16 ...).
- Disketten 360 KB .. 2,88 MB (.IMA/.IMG/.FLP/.VFD), rohe Festplattenabbilder (.HDD), leere Platten 16/128 MB anlegen; groessere Platten (2/20/40/80 GB) als Platte aus Stuecken (.HDS, siehe unten).
- Boot-Reihenfolge A:->C: oder C:->A:, Pause, Neustart, Strg+Alt+Entf, RAM 1..64 MB.
- Geschwindigkeit: ca. 6 MIPS nachgebildet (der Interpreter schafft auf dem Entwicklungsrechner ~40 MIPS).

## Kann NICHT (ehrlich)
- Die Rechner-Hardware fuer grosse Betriebssysteme fehlt noch: kein IDE-/Diskettencontroller auf Registerebene (nur BIOS-Dienste INT 13h, die auch aus V86 heraus
  funktionieren), kein PCI, kein APIC/IO-APIC/HPET, keine ACPI-Tabellen, kein Maus-Anschluss am 8042 im Gast ausser den vorhandenen Ports. Windows 3.1/95/98 koennten
  ueber BIOS-Dienste im "MS-DOS-Kompatibilitaetsmodus" starten, sind aber nicht erprobt; Windows 2000 und neuer, Linux, OS/2 brauchen mehr.
- 64-Bit-Modus, SSE/SSE2, MMX, Aufgabenwechsel mit 16-Bit-TSS, ungemaskte FPU-Ausnahmen, Debug-Register-Funktion, Maschinenpruefung: nicht vorhanden.
- UEFI-Firmware (z. B. OVMF) laeuft nicht: sie braucht 64-Bit-Modus, SSE, PCI, APIC, fw_cfg-aehnliche Plattform. Es gibt nur das eingebaute BIOS.
- Windows 10/11 sind mit einem Interpreter grundsaetzlich nicht brauchbar.
- Kein Ton, kein Netzwerk, keine CD, kein VESA, keine CGA/Hercules-Modi, Zeiger im Gast: INT 33h zeichnet keinen Zeiger selbst (das Programm zeichnet ihn); der Wirt blendet einen Pfeil ein, solange der Treiber den Zeiger als sichtbar fuehrt.
- Tastatur: US-Belegung im Gast; Tasten werden als kurzer Druck gesendet (kein Halten/Wiederholen im Gast); Umlaute gehen ueber das BIOS-Tastaturpuffer.
- Nicht auf echter Hardware oder mit echten Betriebssystem-Abbildern getestet — nur die Host-Tests oben und der Start im Emulator.

## Naechste Schritte (Plan)
1. [erledigt] Geschuetzter Modus, Paging, V86, Aufgabenwechsel, 486/Pentium-Befehle, FPU.
2. 64-Bit-Modus (EFER, REX, 4-stufiges Paging, SYSCALL/SYSRET, 64-Bit-Gates mit IST), SSE/SSE2.
3. IDE-/AHCI-/Diskettencontroller auf Registerebene, PCI, APIC, CD (El Torito), Netzwerkkarte, Ton, VESA/Bochs-VGA.
4. UEFI-Firmware (OVMF) braucht 2. und 3. und eine QEMU-aehnliche Plattform (fw_cfg, ACPI).
5. Danach "Hyper-V": Hardware-Virtualisierung (Intel VT-x / AMD-V). Laesst sich in der Entwicklungsumgebung nicht testen.

## Stand: 64-Bit-Kern (Long Mode) und SSE/SSE2
- CPU-Kern kann jetzt: Real/Protected/V86, Paging (2-/PAE-/4-Stufen, NX), Long Mode (EFER.LME/LMA, REX, 64-Bit-ALU, IRETQ, SYSCALL/SYSRET/SYSENTER, SWAPGS, TSS64/IST), x87, SSE/SSE2, CMOV, POPCNT, CMPXCHG16B. CPUID meldet Familie 6.
- Geprueft: 386-Testvektoren ohne neue Abweichungen; 120000 Zufallsbefehle gegen die echte Host-CPU (Ganzzahl und SSE): 0 Abweichungen (tools/vmcpu_diff.c, tools/vmcpu_lm_test.*).
- Nicht implementiert: MMX, SSE3 und neuer (0F38/0F3A), unmaskierte FPU-/SIMD-Ausnahmen, AVX.
- Noch fehlend fuer 64-Bit-Gaeste: Plattform (PCI, IDE/AHCI, APIC/IOAPIC, HPET, ACPI, CD/El Torito, VESA/Bochs-VGA, Netz), UEFI-Firmware. Hyper-V/VT-x: nicht testbar in der Sandbox.

## Stand: Linux-64-Bit-Gast und Plattform (Meilenstein 1)
- Ein echter Linux-Kern (getestet: Ubuntu 6.8, bzImage) startet direkt (ohne BIOS/Bootloader) bis zur Konsole. Schaltflaechen im Programm: "Linux-Kern...", "Initrd...", "Initrd leer", "Linux-RAM" (128/256/512 MB), "Linux starten". Die Kommandozeile steht in VM.TXT (Zeile CMD=), Standard: console=tty0 console=ttyS0 nokaslr.
- Neu in der Plattform: serielle Schnittstelle 16550A (COM1), PCI (Mechanismus 1) mit Host-Bruecke, ISA-Bruecke und AHCI-SATA-Steuerung (C: wird als /dev/sda sichtbar, Lesen und Schreiben getestet mit ext4), Local-APIC mit Zeitgeber, IO-APIC (24 Eingaenge, Flanke und Pegel), ACPI-Tabellen (RSDP, XSDT/RSDT, FADT, FACS, MADT, DSDT mit PCI-Wurzel, PS/2, COM1, RTC), ACPI-Zeitgeber, Ausschalten ueber ACPI (S5), Neustart ueber 0xCF9.
- Gastzeit im Linux-Modus: 100 MHz (TSC = Befehlszaehler), der Host schafft derzeit etwa 15-30 Mio Befehle/s; der Start bis zur Konsole braucht rund 1,4 Mrd Befehle.
- Noch nicht: HPET, CD-ROM/ATAPI, USB, Netzwerkkarte, Soundkarte, Bochs-/VESA-Grafik (nur VGA-Text), PS/2-Maus fuer Linux (nur Tastatur getestet), UEFI-Firmware, mehrere Prozessoren, Hardware-Beschleunigung.
- Testwerkzeug fuer den Host: tools/linux_test/ (lxt.c, mkcpio.py, README.txt).

## Stand: CD-Laufwerk und eigene UEFI-Firmware (Meilenstein 2)
- CD: ATAPI-Laufwerk am zweiten AHCI-Anschluss (lw 5, "CD einlegen" nimmt ein ISO-Abbild, nur lesend, Medienwechsel-Meldung). Linux sieht /dev/sr0, Lesen per md5 geprueft.
- UEFI-Firmware (userlib/vmpc_uefi.h, vmpc_uefi_typ.h, vmpc_fs.h): laeuft im Programm selbst, nicht als Gastcode. Jede EFI-Funktion ist ein kleiner Stummel im Gast-RAM (mov al,N / out 0xE9,al / ret); der OUT-Befehl ruft vm_uefi_aufruf() (Microsoft-x64-Aufrufkonvention). Programme laufen im 64-Bit-Modus mit 1:1-Seitentabellen (4 GB). Nach SetVirtualAddressMap/ExitBootServices uebersetzt die Firmware Gastadressen ueber die aktuellen Seitentabellen (Laufzeitdienste im Betriebssystem).
- Dienste: Speicherkarte (Seiten, Pool), Ereignisse/Zeitgeber/Benachrichtigungen, Handles und Protokolle, LoadImage (PE32+, Verschiebungen)/StartImage/Exit, Variablen (nur im Speicher), Zeit, Reset/Ausschalten, Zufallszahlen (RNG), Konfigurationstabellen (ACPI 1.0/2.0, SMBIOS 3.0).
- Protokolle: Textausgabe (CP437-Schrift auf der Grafik), Texteingabe (aus dem 8042), Grafikausgabe GOP (Modi 1024x768, 800x600, 640x480, 1280x720, 1280x1024, 1920x1080; Bildspeicher in den obersten 8 MB des Gast-RAM, wird im Fenster angezeigt), BlockIO/DiskIO fuer C:, Partitionen (GPT/MBR), CD und das El-Torito-EFI-Abbild, SimpleFileSystem (nur Lesen) fuer FAT12/16/32 und ISO 9660, DevicePath, LoadedImage.
- Boot: CD zuerst (El-Torito-EFI-Abbild, dann ISO), danach alle Dateisysteme auf C: mit \EFI\BOOT\BOOTX64.EFI, \EFI\Microsoft\Boot\bootmgfw.efi, \EFI\ubuntu\shimx64.efi, \EFI\ubuntu\grubx64.efi. Nichts gefunden: Meldung, Taste = Neustart.
- Geprueft (Host-Test tools/uefi_test/efit.c): eigenes Test-EFI-Programm (Text, Blt, FAT-Datei lesen, Taste), Ubuntu-Linux 6.8 als EFI-Stub von FAT (initrd=), derselbe Kern ueber GRUB 2.12 (Menue, Kern+Initrd), CD-Boot ueber El Torito und ueber ISO 9660. Linux sieht EFI v2.7, ACPI, SMBIOS, RNG.
- Noch nicht: Schreiben ins Dateisystem (SimpleFileSystem nur lesend; BlockIO-Schreiben auf C: geht), dauerhafte Variablen (NVRAM weg bei Neustart), Secure Boot, TPM 2.0, Netzwerk (SNP/PXE), USB, HII, UEFI-Shell, SMBIOS-Typ 4/17, Windows-Setup (nicht erprobt: Windows braucht SSE3 und neuer, siehe Plan), ISO-Abbilder ueber 2 GB (Datei-Schnittstelle mit 32-Bit-Positionen; FAT32 schafft ohnehin keine Datei ab 4 GB).

## Stand: SSE3-SSE4.2, Debug-Register, mehr CPUID, zweiter Kern, IDE und Diskette (Meilenstein 3)
- SSE3, SSSE3, SSE4.1, SSE4.2, PCLMULQDQ, MOVBE, CRC32, POPCNT (userlib/vmcpu_sse4.h): 0F 38 und 0F 3A vollstaendig, auch pcmpestri/pcmpistri. Geprueft mit tools/vmcpu_diff (Klasse sse4) gegen die Rechner-CPU: keine Abweichungen ausser NaN-Auswahl bei DPPS (Hardware-Sonderfall). Die Umwandlungsbefehle melden ihre Ausnahme-Flags (MXCSR) nur bei -O1 exakt wie die Hardware.
- CPUID: Leaves 0 bis 0xB (Merkmale SSE3/SSSE3/SSE4.1/SSE4.2/PCLMULQDQ/MOVBE/POPCNT/CX16, Cache-Beschreibung, Kern-Topologie, APIC-ID), Markenname "Win95OS Virtual CPU". MONITOR, AES, AVX, Hypervisor-Bit werden nicht gemeldet.
- Debug-Register: DR0-DR3 (Befehls-, Schreib- und Lese/Schreib-Haltepunkte, 1/2/4/8 Byte), DR6/DR7 mit festen Bits, GD, DR4/5-Alias (CR4.DE), Einzelschritt setzt DR6.BS, Wiederaufnahme-Flag RF. E/A-Haltepunkte (RW=2) fehlen noch.
- Zweiter Kern (Schalter "2 Kerne", Feld pc->smp): eigene vm_cpu und eigener Local-APIC, MADT mit zwei Eintraegen, INIT/Start-IPI (Real-Mode-Einsprung), IPIs, IO-APIC-Verteilung nach Ziel-ID. Beide Kerne laufen abwechselnd Befehl fuer Befehl; ein schlafender Kern kostet nichts. Getestet mit tools/vmpc_smp_test.c (Boot-Sektor tools/vmpc_smp_boot.asm: INIT, SIPI, IPI), tools/vmcpu_dbg_test.c (Debug-Register) und mit Linux.
- IDE (userlib/vmpc_ide.h, Schalter "IDE statt AHCI", Feld pc->ide_modus): PIIX3-Funktion 1 mit zwei Kanaelen (0x1F0/0x3F6 IRQ 14, 0x170/0x376 IRQ 15), Master/Slave je Kanal, ATA (IDENTIFY, PIO und Busmaster-DMA, 28/48 Bit und CHS, READ/WRITE MULTIPLE, Native-Max, Diagnose/Reset) und ATAPI (PACKET, PIO in Stuecken und DMA). Primaer: C: und lw 3; sekundaer: CD und lw 4. Test: tools/vmpc_ide_test.c.
- Diskette (userlib/vmpc_fdc.h): 8237-DMA (Kanaele 0-3 mit Seitenregistern) und Controller 82077AA auf Registerebene (Ports 0x3F2-0x3F5/0x3F7, IRQ 6, DMA 2): READ/WRITE DATA, READ ID, FORMAT TRACK, SEEK, RECALIBRATE, SENSE INTERRUPT/DRIVE, SPECIFY, CONFIGURE, LOCK, VERSION, Medienwechsel-Leitung. ACPI-Eintraege PNP0200/PNP0700. Der Zugriff ueber INT 13h bleibt unveraendert.
- Noch nicht: Hardware-Beschleunigung, HPET, E/A-Haltepunkte, mehr als zwei Kerne, Nicht-DMA-Betrieb der Diskette. (Secure Boot und TPM 2.0: siehe Meilenstein 4.)

## Stand: Secure Boot und TPM 2.0 (Meilenstein 4)
- Kryptografie ohne Bibliotheken (userlib/vmcrypto.h): SHA-1, SHA-256, SHA-384, SHA-512, HMAC, RSA-Pruefung nach PKCS#1 v1.5 bis 4096 Bit (Montgomery-Rechnung), DER-Leser, X.509 (RSA), PKCS#7 (SignedData mit und ohne ContentInfo, abgetrennt und eingebettet), Authenticode (PE-Hash, Signaturtabelle, SpcIndirectData). Geprueft gegen openssl (Hashes, HMAC, Signaturen mit RSA 2048/3072/4096 und SHA-1/256/384/512), gegen sbsign (Authenticode-Hash und Signatur) und gegen ein echtes Microsoft-signiertes shim (Kette bis "Microsoft Corporation UEFI CA 2011").
- Secure Boot (userlib/vmpc_sb.h in der UEFI-Firmware): Variablen PK, KEK (Standard-GUID), db, dbx (Image-Security-Database-GUID) als Signaturlisten (X.509, SHA-256-Hash, X.509-SHA-256-Zertifikatshash in dbx); SetupMode, SecureBoot, AuditMode, DeployedMode, SignatureSupport (nur lesbar). Beglaubigte Schreibzugriffe (EFI_VARIABLE_AUTHENTICATION_2 mit PKCS#7): PK im Setup-Modus mit eigener Signatur, KEK mit PK, db/dbx mit KEK oder PK, Anhaengen (APPEND_WRITE), Loeschen des PK (zurueck in den Setup-Modus). LoadImage prueft bei aktivem Secure Boot: Programm-Hash in dbx -> abgelehnt; Signaturkette mit widerrufenem Zertifikat -> abgelehnt; Signatur bis zu einem db-Zertifikat oder Programm-Hash in db -> geladen; sonst EFI_SECURITY_VIOLATION.
- Schluessel: Microsoft-Zertifikate sind nicht eingebaut. "Secure-Boot-Schluessel..." waehlt eine Schluesseldatei (W95SBK01, erzeugt mit tools/sbkeys.py aus Zertifikaten oder Signaturlisten; "sbkeys.py --neu ordner" erzeugt Testschluessel). Sie wird beim UEFI-Start eingetragen, solange noch kein PK im Firmware-Speicher steht. Ohne Datei startet die Firmware im Setup-Modus (SecureBoot=0); das Betriebssystem kann Schluessel selbst eintragen.
- NVRAM: dauerhafte Variablen (Attribut NV) bleiben ueber Neustarts der Maschine und des Programms erhalten (Datei NVRAM.BIN im Datenordner, Host-Puffer pc->nv_buf). "Secure Boot zuruecksetzen" loescht ihn.
- Grenzen Secure Boot: kein Rueckdreh-Schutz ueber die Zeitstempel der Variablen, keine Pruefung von Gueltigkeitsdauer und Zertifikatsverwendung (EKU), nur RSA-Signaturen (kein ECDSA), keine SHA-384/512-Hashlisten in db/dbx, Zeitstempel-Gegensignaturen werden ignoriert. Echte Microsoft-Zertifikate (PK/KEK/db/dbx) muessen aus einer Quelle des Benutzers stammen.
- TPM 2.0 (userlib/vmpc_tpm.h, Schalter "TPM 2.0", Feld pc->tpm_an): FIFO-Schnittstelle (TIS/PTP) im Speicher bei 0xFED40000 mit fuenf Ebenen, ACPI-Tabelle TPM2 (Startmethode 6) und Geraet MSFT0101. Befehle: Startup, Shutdown, SelfTest, IncrementalSelfTest, GetTestResult, GetCapability (Eigenschaften, Algorithmen, Befehle, PCR-Auswahl, Handles), GetRandom, StirRandom, PCR_Read, PCR_Extend, PCR_Event, PCR_Reset, Hash, ReadClock, Clear, ClearControl, HierarchyControl, HierarchyChangeAuth, DictionaryAttack*, SetPrimaryPolicy, PCR_SetAuthValue (Kennwortsitzungen werden angenommen, Werte nicht geprueft). PCR-Baenke SHA-1 und SHA-256, 24 PCRs. Die Firmware hat Startup(CLEAR) schon ausgefuehrt. Zufallszahlen: SHA-256-Zustandsautomat, gespeist vom Host (Zeit und Zaehler) - nicht fuer echte Geheimnisse gedacht.
- Grenzen TPM: keine Schluesselerzeugung (CreatePrimary/Create/Load), kein Signieren/Entschluesseln, keine NV-Indizes, keine Sitzungen mit Pruefung, keine Policy-Befehle, kein RSA/ECC/AES, kein TCG2-Protokoll und kein Messprotokoll in der Firmware (PCRs werden nur vom Gast erweitert), kein dauerhafter Zustand. Windows 11 findet ein TPM 2.0, aber Funktionen, die Schluessel brauchen (Bereitstellung, BitLocker, Windows Hello), gehen damit noch nicht.
- Geprueft: tools/vmpc_tpm_test.c (FIFO-Ablauf wie ein Treiber, PCR-Werte gegen eigene Hashes, Fehlercodes), Host-Test der Firmware mit signierten/unsignierten/manipulierten Programmen und mit efitools-Dateien (tools/uefi_test), Linux-Gast (tpm_tis).

## Stand: Beschleunigung des Interpreters (Meilenstein 5, erster Schritt)
- Gemessen mit einem Linux-6.8-Start (400 Mio Befehle, Host-Lauf): vorher 9,7 MIPS, jetzt 12,9 MIPS (rund +33 %).
- Das Profil (Abtastung der Host-Befehlszeiger) zeigte, dass etwa die Hälfte der Zeit in den Speicherzugriffen lag (vm_pr, vm_phys, vm_fetch, vm_lr_a als eigene Funktionsaufrufe). Die Zugriffe auf RAM sind jetzt inline; Randfälle (Seitenüberschreitung, MMIO, 64-Bit-Zugriffe) laufen weiter über getrennte Langsampfade.
- Prüfsumme (Speicher, Register, EIP, EFLAGS, TSC, CR3) nach 400 Mio Befehlen ist unverändert; die Differenztests gegen den Host-Prozessor (int, sse, all, sse4) und die Protected-Mode-/FPU-/Debug-Tests liefern dieselben Ergebnisse wie zuvor.
- Weiterhin gilt: Windows 10/11 laufen im Interpreter nur sehr langsam (ca. 13 Mio Befehle pro Sekunde). Brauchbare Geschwindigkeit ist erst mit Hardware-Virtualisierung zu erwarten (noch nicht umgesetzt).
- Zweiter Schritt: Befehlsabruf-Schnellpfad (vm_fetch_prep: EIP wird je Befehl einmal ohne Seitenfehler uebersetzt, danach lesen alle Befehlsbytes direkt aus dem RAM-Zeiger; bei TLB-Fehlschlag, MMIO, Seiten-/Limitende faellt der Abruf auf den alten Pfad zurueck) und setjmp aus der Hauptfunktion herausgeloest (vm_schritt_geschuetzt / vm_exc_zustellen). Abwechselnd gemessen gegen die Ausgangsversion: etwa 1,35- bis 1,5-fache Geschwindigkeit (die Messwerte des Rechners schwanken um bis zu 15 %). Pruefsumme unveraendert.
- Weitere Kandidaten: vorab dekodierte Befehlsbloecke (Bloeck-Cache; groesster Hebel, aber ein grosser Umbau), traege Flag-Berechnung.

## Stand: Grosse CD-Abbilder in Stuecken (ISOs ueber 2 GB)
- Dateisystem (FAT32) und Syscall-Schnittstelle haben int32-Positionen, daher bleibt jede einzelne Abbild-Datei unter 2 GB. Grosse ISOs (Windows 10/11: ca. 5-7 GB) werden in Stuecke geteilt: `split -b 2000M -d -a 3 --numeric-suffixes=1 win.iso win.iso.` ergibt win.iso.001, .002, ... (alle gleich gross, nur das letzte kleiner; Groesse des ersten Stuecks ein Vielfaches von 2048).
- "CD einlegen" waehlt die Datei .001; die VM sucht .002, .003 ... (bis 16, also bis ca. 31 GB) im selben Ordner und setzt sie logisch zu einem Laufwerk zusammen. Nur lesend.
- Umsetzung nur in userprog/vm.c (vm_disk_lesen, lw_ein, cd_teile_zu); Kernel unveraendert. Die Dateisystem-Leser der Firmware (ISO 9660, El Torito) rechneten schon in 64 Bit. Getestet: Zufallslesezugriffe ueber Stueckgrenzen in einem Host-Test (0 Fehler); Windows-Setup selbst bleibt unerprobt.

## Stand: Hardware-Virtualisierung - Abfrage (Meilenstein 5, Vorbereitung)
- Neuer Systemaufruf SYS_VIRT_INFO (198), Kernel: kernel/virt.c/.h, Programmseite: virt_info() in userlib/w95lib. Liest CPUID und nur bei Zusage des Prozessors die Faehigkeits-MSRs (Intel: IA32_FEATURE_CONTROL, VMX_BASIC, PROCBASED/SECONDARY, EPT_VPID_CAP; AMD: VM_CR, EFER, CPUID 8000000A). Schaltet nichts ein.
- Knopf "Hardware-Virtualisierung pruefen" in der VM zeigt Zustand (nicht unterstuetzt / BIOS aus / verfuegbar / belegt), EPT/NPT, Unrestricted Guest, VPID/ASID und ob Win95OS selbst unter einem Hypervisor laeuft.
- Auf dem Entwicklungsrechner (ohne VT-x) nur der Pfad "nicht unterstuetzt" geprueft; die MSR-Pfade sind ungetestet und muessen auf echter Hardware (AMD und Intel) bestaetigt werden.
- Naechste Schritte: VMXON/SVME im Kernel mit winzigem Real-Mode-Gast und erstem VM-Exit, dann EPT/NPT, Geraete ueber die vorhandenen Port-/MMIO-Rueckrufe.

## Hardware-Virtualisierung, Stufe 1 (AMD-V) — 25.10.2026
- kernel/svm.c: SVM einschalten, VMCB bauen, 32-Bit-Gast (flach, ohne Paging) mit einer Seite ueber NPT laufen lassen, Austritte IOIO/CPUID/HLT auswerten, SVM wieder ausschalten. Syscall SYS_VIRT_TEST (199), im VM-Programm Knopf "Gast-Test (AMD-V)" (nur bei ausgeschalteter Maschine).
- Geprueft nur im Emulator (QEMU, TCG, -cpu max,+svm): alle drei Austritte, Port-Wert, CPUID-Antwort und Gast-Speicher stimmten. QEMU beachtet die NPT nicht, die NPT-Wirkung ist also NICHT geprueft; auf echter AMD-Hardware noch nicht erprobt.
- Als Naechstes (Stufe 2): Real-Mode-Gast bei niedrigen Adressen ueber NPT, Gast-RAM, Schnittstelle "laufen bis zum naechsten Austritt", Port-/MMIO-Anbindung an die vmpc-Geraete.

## Hardware-Virtualisierung, Stufe 2 (AMD-V) — 25.10.2026
- kernel/hv.c/.h (Systemaufruf SYS_HV = 200): Gast anlegen (RAM aus dem Benutzer-Heap des Programms, ueber NPT als Gast-Adressen 0..RAM; "Loecher" bleiben unabgebildet), "laufen bis zum naechsten Austritt" mit Zustandsuebergabe (hv_zustand), Einspeisen von Unterbrechungen (Ereignis-Einspeisung, Unterbrechungsfenster), FPU-Zustand des Gastes, Wirt-FPU gesichert. Echte Unterbrechungen beenden den Lauf (Zeitscheibe), der Kernel bleibt ausser im Gast mit gesperrten Unterbrechungen.
- userlib/vmhv.h: Programmseite. Jeder Austritt, der Geraete betrifft (Port, MMIO/Bildspeicher A0000-BFFFF, CPUID, MSR, BIOS-Dienststellen F000:E200..), wird EINMAL im vorhandenen Interpreter ausgefuehrt (vm_cpu_schritt) -- mit denselben Geraetemodellen und derselben BIOS-Nachbildung. Zeit: PIT-Takte aus den Systemticks. Schalter "Hardware-Beschleunigung (AMD-V, Test)" in der VM (nur BIOS/DOS-Start, nicht UEFI/Linux, nur ein Kern).
- Kernel-Selbsttest (Knopf "Gast-Test 2"): Gast mit vertauschten Speicherseiten, 32-Bit mit Paging; Port-, Loch-, CPUID-Austritt, Unterbrechungsfenster, Einspeisen ueber IDT, HLT. Im Emulator (QEMU 8.2, TCG) bestanden. QEMU beachtet die NPT bei einem Gast OHNE Paging nicht; deshalb ist der Real-Mode-Pfad (DOS/BIOS) hier NICHT pruefbar und auf echter Hardware noch nicht erprobt.
- Offen: UEFI/Linux unter Hardware (Stufe 3), zweiter Kern, A20-Aus, Debug-Haltepunkte, FPU im Interpreter-Schritt, Intel (VMX/EPT, Stufe 4).

## Hardware-Virtualisierung, Stufe 3 (UEFI + Linux unter AMD-V) — 25.10.2026
- Der Schalter "Hardware-Beschleunigung (AMD-V, Test)" gilt jetzt auch fuer "UEFI starten" und "Linux starten" (weiterhin nur ein Kern, gilt ab dem naechsten Start).
- Die UEFI-Firmware ist Programm-Code: ihre Dienste sind Stummel im Gast-RAM (mov al,n / out 0xE9,al / ret). Der OUT ist ein Austritt; das Programm fuehrt ihn im Interpreter aus, der die Firmware-Dienste (vmpc_uefi.h) wie bisher aufruft. Dafuer war keine Aenderung der Firmware noetig. Nur der VGA-Bereich ist ein Loch; APIC/I-O-APIC/PCI-Fenster liegen ausserhalb des RAMs und gehen ueber Nested-Page-Faults an die Geraetemodelle.
- Neu: feine Uhr. Beim Start wird der Zeitstempelzaehler 50 ms lang gegen die Systemticks geeicht; vor jedem Lauf und vor jedem emulierten Befehl wird die Gast-Zeit (PIT/APIC/HPET) daraus nachgezogen (hoechstens 100 ms am Stueck). Vorher gab es nur 10-ms-Stufen -- zu grob fuer Linux' PIT-Eichung.
- Neu: Die TLB des Interpreters wird nach jedem Lauf geleert (der Gast aendert Seitentabellen/CR3 nativ, ohne dass der Interpreter es sieht).
- Linux: Neustart-Anforderung des Gastes beendet die Maschine wie ohne Hardware.
- NICHT erprobt (weder im Emulator noch auf echter Hardware): UEFI/Linux unter AMD-V. Moegliche Schwachstellen: Zeit/Eichung (Linux), MSR-Last (jeder MSR-Zugriff ist ein Austritt), RDTSC laeuft nativ (Gast sieht echten TSC), PAT des Gastes wird nicht uebernommen.

## Hardware-Virtualisierung, Stufe 4 (Intel VT-x / EPT) — 25.10.2026
- kernel/hv_vmx.inc (von hv.c eingebunden): zweites Backend hinter derselben Schnittstelle (SYS_HV). Erkennung ueber den Hersteller; noetig sind EPT und "Unrestricted Guest" (sonst "nicht moeglich"). Das Programm (vmhv.h) und der Selbsttest ("Gast-Test 2") sind fuer beide Hersteller dieselben: die Austrittsgruende werden auf die AMD-Werte abgebildet (0x72 CPUID, 0x7B Port, 0x400 Gast-Speicher, 0x7C MSR ...).
- Ablauf je Lauf: VMXON, VMCLEAR, VMPTRLD, alle Felder schreiben, VMLAUNCH, lesen, VMCLEAR, VMXOFF (einfach, aber je Austritt einige tausend Takte teurer als AMD).
- Alle Ports und MSRs fuehren zum Austritt; CR0.CD/NW/NE und CR4.VMXE gehoeren dem Wirt (Gast sieht eigene Werte ueber Lese-Schatten); CR8 und Debug-Register fuehren zum Austritt; NMI des Wirts wird mit INT 2 weitergereicht; EPT: 4 Stufen, Speichertyp WB, PAT des Gastes ignoriert; PAE-Gaeste: Verzeichniszeiger aus dem Gast-RAM.
- Meldungen bei Fehlschlag: "Eintritt fehlgeschlagen, Code 0xE000000n" (n: 1 VMXON, 2 VMCLEAR, 3 VMPTRLD, 4 VMWRITE-Fehler [Info = Feldnummer], 5 VMLAUNCH [Info = VM-instruction-error], 6 ungueltiger Gast-Zustand [Code 0x8000xxxx, xxxx = Grund]).
- NICHT erprobt, auch nicht im Emulator (QEMU/TCG kann kein VT-x). Der Code ist nach dem Intel-SDM geschrieben; erste Laeufe auf dem i7-8700 werden mit hoher Wahrscheinlichkeit Meldungen der obigen Art liefern, die dann gezielt behoben werden.

## Gast-RAM bis 8 GB und zwei Kerne unter Hardware-Beschleunigung — 25.10.2026
- RAM: einstellbar 128 MB ... 8192 MB. Bis 3 GB liegt der RAM zusammenhaengend ab 0; darueber bleibt das Fenster 0xC0000000-0xFFFFFFFF frei (APIC, I/O-APIC, AHCI, PCI-Fenster der DSDT), der Rest liegt ab 4 GB. Der Wirtspuffer ist adressgleich zum Gast, das Loch kostet also 1 GB Wirtsspeicher (8 GB Gast = 9 GB Wirt). Heap-Grenze je Programm im Kernel auf 16 GB angehoben. UEFI: Speicherkarte mit Bereich ueber 4 GB, Zuteilung zuerst unter 4 GB; Linux: E820-Bereich ueber 4 GB.
- Zwei Kerne in der Hardware-Beschleunigung: der Kernel fuehrt je Gast-Prozessor eigenen FPU-Zustand und eigene Wiederholung unterbrochener Einspeisungen (Index aus hv_zustand.rsv1). Das Programm fuehrt Kern 0 und Kern 1 (nach Start-IPI) abwechselnd je Runde aus; Austritte, die Geraete betreffen, laufen wie bisher im Interpreter (mit pc->cur = Kernnummer). Beide Kerne teilen sich eine Hardware-Ausfuehrung; Wechsel nur bei Austritt oder Zeittakt (hoechstens 10 ms) -- Windows mit 2 Kernen kann traege wirken.
- NICHT erprobt auf echter Hardware. Selbsttest ("Gast-Test 2") nach der Aenderung nicht erneut im Emulator gelaufen.

## Tastatur- und Mausfehler (Windows 95 Setup) - behoben
- **Umschalt blieb haengen** ("1" wurde zu "!"): der BIOS-Handler (INT 9) verwarf das Byte 0xAA als Selbsttest-Meldung. Es ist aber auch der Code fuer "linke Umschalttaste losgelassen". Jetzt wird es als Loslassen behandelt.
- **Weitergereichte Tastaturtreiber** (DOS-Treiber lesen Port 60h und rufen dann den BIOS-Handler): der Handler verbrauchte das naechste Byte statt desselben; Tasten gingen verloren oder verschoben sich. Das Ausgaberegister des 8042 behaelt jetzt wie in echt den letzten Wert (`kbc_latch`/`kbc_gelesen`).
- **Maus**: INT 15h/C2h (PS/2-Zeigegeraet: Reset, Paketgroesse, Handler setzen, Ein/Aus, Status) ist neu; der Handler wird mit Status/X/Y/Z auf dem Stapel aufgerufen. INT 33h/0Bh (Bewegungszaehler) zaehlte nie, jetzt schon.
- Getestet mit eigenen Test-Bootsektoren am Host (weiterreichender Tastaturtreiber: "1!a"; PS/2-Protokoll; INT 15h/C2h-Handler). **Nicht mit einem echten Windows-95-Setup getestet** - dafuer liegt kein Abbild vor.

## Start von CD im BIOS-Modus (El Torito)
- Vorher startete nur die UEFI-Firmware von der CD; das BIOS kannte nur A: und C:. Jetzt liest das BIOS den El-Torito-Boot-Katalog der eingelegten CD (Startdatensatz in Sektor 17) und nimmt den ersten startbaren x86-Eintrag.
- Unterstuetzt: **Diskettenemulation** (1,2/1,44/2,88 MB; typisch Windows 95/98-CDs: A: ist dann das Abbild auf der CD, nur lesend), **Plattenemulation** (Groesse aus der ersten Partition), **ohne Emulation** (Sektoren laden und anspringen, Startlaufwerk DL=E0h). INT 13h kennt fuer die CD die Erweiterungen (41h/42h/48h, 2048-Byte-Sektoren) und 4Bh (Emulationsstatus).
- Startreihenfolge: Knopf "Startreihenfolge" wechselt zwischen A, C, CD / C, A, CD / CD, C, A (gespeichert als BOOT=A|C|D). Fuer ein Setup von CD die Reihenfolge "CD, C, A" waehlen; nach der Installation wieder umstellen, sonst startet das Setup erneut.
- Die Emulation gilt nur bis zum naechsten Neustart (danach ist A: bzw. C: wieder die eingelegte Datei).
- Getestet am Host mit xorriso-ISOs (Diskettenemulation: Boot-Sektor laeuft, Sektor 2 der emulierten Diskette lesbar; ohne Emulation: Programm startet). **Nicht** mit echten Windows-CDs getestet. Fuer DOS-Treiber, die die CD ansprechen (Windows-95-Setup), "IDE statt AHCI" einschalten - AHCI sehen DOS-Treiber nicht.

## UEFI: Start von CD mit Sektoranzahl 0/1 im El-Torito-Eintrag
- Viele ISO-Programme (z.B. xorriso ohne Zusatzangaben) tragen fuer das EFI-Abbild die Sektoranzahl 0 oder 1 ein. Die Firmware verwarf solche Eintraege, die CD startete nie. Jetzt gilt wie bei EDK2: Anzahl unter 2 = Rest des Datentraegers ab dem Abbild.
- Geprueft am Host (efit): ISO mit nur EFI-Eintrag (Anzahl 0) und ISO mit BIOS-Eintrag plus EFI-Abschnitt; vorher startete erstere nicht, die Platte mit demselben Inhalt schon. Windows-ISOs nicht getestet.


## INT 33h-Maustreiber (Microsoft-kompatibel) und grosse Festplatten

- **INT 33h**: Der Vektor zeigt jetzt auf einen eigenen Einsprung (nicht mehr auf ein blosses IRET); Programme wie Dune II erkennen den Treiber. Dienste: 00h/21h Reset und Status, 01h/02h Zeiger zeigen/verbergen (Zaehler), 03h Position und Tasten, 04h setzen, 05h/06h Tastendruecke/-loslassen, 07h/08h Bereich, 0Bh Bewegungszaehler, 0Ch Ereignisprozedur (Maske: Bewegung, links/rechts/mittel gedrueckt/losgelassen), 0Fh Mickey-Verhaeltnis, 1Ah/1Bh Empfindlichkeit, 24h Version. Die Prozedur wird ueber IRQ12/Vektor 74h aufgerufen, Register bleiben erhalten.
- Der Wirt liefert absolute Positionen; sie werden verhaeltnisgleich in den vom Programm gesetzten Bereich umgerechnet.
- Getestet: Host-Test tools/vmpc_maus_test.c mit Testbootsektor (Erkennung, Reset, Bereich, Ereignisprozedur mit Registererhalt). **Nicht getestet**: echtes Dune II, andere DOS-Spiele.
- **Platten aus Stuecken (.HDS)**: Beschreibung NAME.HDS (Text `W95HDS1` und `SEKTOREN=<Zahl>`) plus Stuecke NAME.HDS.001 ... zu je 256 MB. Ein Stueck entsteht erst beim ersten Schreiben von Nicht-Null-Daten und waechst nur so weit wie geschrieben; fehlende Stuecke und Stellen hinter dem Dateiende lesen sich als Nullen, Nullen hinter dem Ende werden nicht geschrieben. Hoechstens 999 Stuecke (ca. 249 GB). Ein Schreibzugriff weit hinten in einem Stueck fuellt die Luecke davor mit Nullen (bis 256 MB), da das Dateisystem keine Luecken kennt. Rohe .HDD-Abbilder bleiben bei 2 GB.
- Getestet: Host-Test der Stueckschicht (Lesen leer, Nullen, Teilgrenze, weit hinten, Plattenende). **Nicht getestet**: Start und Installation von Windows 7/10 in der VM. Diese brauchen zusaetzlich geschuetzten Modus, Paging und UEFI/BIOS-Erweiterungen, siehe Abschnitte oben; die Plattengroesse allein ist nicht die einzige Huerde.

## 2026-10-30 — INT 33h: Vektor-Waechter (nach VM33.LOG von Dune II)
- VM33.LOG: Vektor33=907A:40D2 (nicht unser Stub F000:E2CC), Aufrufe=0, aux=0, 34 Wirtsereignisse, IRQ12-Zustellungen=0 -> der Gast hat INT 33h auf eigenen Code umgebogen; kein einziger Aufruf erreichte den eingebauten Treiber.
- Gegenmassnahme: im 18,2-Hz-Tick (INT 08h-Stub, vmpc_bios.h) wird der Vektor 33h geprueft und bei Abweichung auf den Stub zurueckgesetzt; die Anzahl der Umbiegungen und der zuletzt gefundene Wert stehen im VM33.LOG (Vektor33Umbiegungen=, zuletzt=). NICHT im Gast getestet (nur Bau).

## Soundkarte (Sound Blaster 16 + OPL3)

Neu in `userlib/vmpc_snd.h` (Tabellen: `vmpc_snd_tab.h`, erzeugt von `tools/vm_snd_tab.py`; Host-Test: `tools/vm_snd_test.c`).
Nicht zu verwechseln mit `vmpc_sb.h` (das ist Secure Boot).

- **Sound Blaster 16** auf Basis 0x220, IRQ 5, DMA 1 (8 Bit) und DMA 5 (16 Bit) -- Standardwerte, per Mixer-Register 0x80/0x81 umstellbar.
  DSP-Version 4.05, Reset, Befehle 0x10 (Direkt), 0x14/0x1C/0x90/0x91 (8 Bit), 0xB0-0xBF/0xC0-0xCF (SB16, 8/16 Bit, mono/stereo, mit Vorzeichen/ohne,
  Einzel/Selbstwiederholung), 0x40/0x41/0x42 (Rate), 0x48 (Blockgroesse), 0x80 (Stille), Pause/Weiter/Auto-Init-Ende (0xD0-0xD6, 0xD9/0xDA),
  Lautsprecher (0xD1/0xD3/0xD8), 0xE0/0xE1/0xE3/0xE4/0xE8, IRQ ausloesen (0xF2/0xF3). Aufnahme liefert Stille.
  Mixer: Master/Voice/FM (SB16-Register 0x30-0x35 und SB-Pro-Register 0x04/0x22/0x26), 0x80/0x81/0x82. Stufen ab 24 = volle Lautstaerke.
- **Zweiter DMA-Controller** (Kanaele 4-7) auf 0xC0-0xDF mit Seitenregistern 0x89/0x8A/0x8B/0x8F; der erste Controller merkt sich jetzt die Basisregister (Auto-Init).
- **OPL3** auf 0x388-0x38B, gespiegelt auf 0x220-0x223 und 0x228/0x229: 18 Kanaele, 36 Operatoren, 8 Wellenformen, 4-Operator-Kanaele,
  Rhythmusmodus, Vibrato/Tremolo, KSL/KSR, Rueckkopplung, Stereo-Panning, beide Zeitgeber (AdLib-Erkennung funktioniert).
- **Zeit**: Die Karte laeuft auf der Gastzeit (`pit_takt`); ein Ausgaberahmen = 24 PIT-Takte = 1/49716 s (OPL-Rate). DSP-Daten werden linear auf diese Rate gebracht.
  Die Rahmen gehen aus `vm.c` (`snd_ausgabe`) mit 49716 Hz Stereo an den Kernel-Mischer (`ton_aus_*`); geoeffnet wird erst, wenn der Gast die Karte anspricht.
- **Grenzen**: kein ADPCM (0x74-0x77), keine ASP/CSP, kein MPU-401/MIDI-UART, keine Aufnahme (nur Stille), kein Ton im Modus "Gast-RAM (64 Bit)" (Hardware-Virtualisierung).
  Der Ausgabestrom bleibt offen, solange die VM laeuft (Stille wird mitgemischt).
- **Getestet** (Host, `tools/vm_snd_test.c`): DSP-Reset/Version, Mixer-Standardwerte, OPL-Timer-Erkennung, 440-Hz-Ton, Ausklang, Rueckkopplung, Rhythmusmodus (laeuft),
  8-Bit-Mono-DMA mit IRQ je Block, 16-Bit-Stereo-DMA ueber Kanal 5. **Nicht getestet**: echte Gast-Programme (Dune II, Windows 95-Treiber), Klangtreue des OPL im Vergleich zum Original.

## Interpreter: Stapellauf (30.10.2026)
- Neu `vm_cpu_laufen()` (vmcpu_exec.h): bis zu 32 Befehle (bis zur naechsten Zeitmarke) mit einem einzigen setjmp. Nur im Normalfall (nicht angehalten, kein zustellbarer Interrupt, keine Haltepunkte, kein TF/RF, kein Interrupt-Schatten, nur ein Kern); sonst der unveraenderte Einzelschritt. `vm_pc_laufen` ruft ihn auf; Zeitmarken, BIOS-Warten (`warte`), Abschalten und Neustart verhalten sich wie vorher (Gerätetests liefern Zeichen fuer Zeichen dieselbe Ausgabe, auch die Tick-Zahl).
- Messung (tools/vmcpu_bench.*, 393 Mio Befehle, Prüfsumme unverändert): rund +9 % (20,8 -> 22,7 MIPS, Schwankung des Rechners bis 15 %; Callgrind: 396 -> 361 Host-Befehle je Gastbefehl).
- Befund zum Block-Cache: Das Profil ist flach (Dekodieren, ModRM, Abruf, Flags je 2-8 %). Der Befehlsabruf liest schon direkt aus dem RAM; ein Cache vorab dekodierter Befehle spart dort nur einen Teil. Ein ModRM-Schnellpfad brachte keinen messbaren Gewinn und wurde nicht uebernommen. Deutlich mehr als etwa 1,5-faches Tempo waere nur mit einem neuen Aufbau (vordekodierte Operationen mit direkten Handlern, Register im Host-Register, traege Flags) oder mit der Hardware-Beschleunigung zu erwarten.
- Schnellweg ohne Praefix (vm_exec): Befehle ohne Praefix ausserhalb des 64-Bit-Modus ueberspringen Praefix-Schleife, Groessenrechnung, 64-Bit- und LOCK-Pruefung. Callgrind: 361 -> 349 Host-Befehle je Gastbefehl (rund 3 %). Geprueft: Messprogramm-Pruefsumme, Differenztest gegen den Host-Prozessor (300000 Befehle int und all, 0 Abweichungen), PM-/FPU-/Debug-/Long-Mode-Tests und Geraetetests Zeichen fuer Zeichen identisch zur Vorversion.

## 2026-10-30 -- VMBIOS.LOG (Fehlersuche Windows-95-Setup: "Insert your Boot Disk or CD-ROM" waehrend des Formatierens)
- Beim Anhalten und Ausschalten schreibt die VM neben VM33.LOG jetzt VMBIOS.LOG (Datenordner des Programms): Zahl der INT-13h-Aufrufe je Funktion (AH), Zustand der Startemulation und die ersten 64 fehlgeschlagenen INT-13h-Aufrufe (AX, CX, DX davor, Status, Laufwerk, Emulation). Nichts davon wird angezeigt.
- Ursache der Meldung ist damit noch NICHT gefunden und NICHT behoben; ohne die Windows-95-CD laesst sich der Ablauf hier nicht nachstellen. NICHT im Gast getestet (nur Bau).

## Tempo waehlbar (25.12.2026, v0.3.2)

- Knopf "Tempo...": 6 MIPS (wie bisher), 12, 25 oder so schnell wie moeglich; gilt sofort fuer den Start mit DOS/BIOS im Interpreter und wird gemerkt. Die Gast-Uhr (PIT) wird an die Befehlszahl angepasst; bei "so schnell wie moeglich" wird alle 200 ms nachgemessen (Schwankungen der Gast-Uhr sind moeglich).
- Die Hauptschleife verschenkt keinen Tick mehr: hat ein Schub den ganzen 10-ms-Takt gebraucht, gibt sie nur die CPU ab, statt bis zum uebernaechsten Takt zu schlafen (auch bei Hardware-Beschleunigung).
- Nicht auf echter Hardware gemessen.

