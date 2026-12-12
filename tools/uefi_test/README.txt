Host-Test fuer die UEFI-Firmware der VM
  gcc -O1 -w -I../../userlib -o efit efit.c
  Secure Boot: sb/test_sb.sh (erzeugt Schluessel und Testprogramme, prueft Signaturen und beglaubigte Variablen); efit_sb.c = efit.c mit NV=datei (NVRAM) und SBK=datei (Schluesseldatei)
  ./efit <Mio-Befehle> [disk.img|-] [cd.iso]       Umgebung: DBG=1 (Dienstaufrufe + Text auf die serielle Ausgabe), CMD='...' (LoadOptions), KEYS=<Mio> (Enter), PPM=bild.ppm (Bildspeicher), RAMMB
  hello.c: x86_64-w64-mingw32-gcc -ffreestanding -fno-stack-protector -nostdlib -mno-red-zone -O1 -shared -Wl,--subsystem,10 -Wl,-e,efi_main -Wl,--image-base,0x400000 -o hello.efi hello.c
  Platte: GPT mit FAT32-ESP (sfdisk, mkfs.fat, mcopy, dd), CD: xorriso -as mkisofs -e efiboot.img -no-emul-boot ...
  Linux-EFI-Stub: Kern als \EFI\BOOT\BOOTX64.EFI, CMD='console=ttyS0 earlyprintk=serial,ttyS0 initrd=\initrd.gz'
  GRUB: grub-mkstandalone -O x86_64-efi -o grubx64.efi "boot/grub/grub.cfg=grub.cfg"

Weitere Tests (Meilenstein 3):
  tools/vmpc_ide_test.c  - IDE/ATAPI, Busmaster-DMA, 8237 und Diskettencontroller ueber die Port-Schnittstelle
  tools/vmpc_smp_test.c  - zweiter Kern: nasm -f bin tools/vmpc_smp_boot.asm -o smp.bin; ./smp_test smp.bin 1
  tools/vmcpu_dbg_test.c - Debug-Register: nasm -f bin tools/vmcpu_dbg_test.asm -o vmcpu_dbg_test.bin
  tools/vmcpu_diff.c     - Klasse sse4 vergleicht SSE3-SSE4.2 mit der Rechner-CPU
