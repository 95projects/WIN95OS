Linux-Gast testen (Host-Rechner, ohne Win95OS):
  1. Kern holen:   apt-get download linux-image-6.8.0-147-generic; dpkg-deb -x ... k   (vmlinuz = bzImage)
  2. busybox-static holen, ein Verzeichnis rd/ mit bin/busybox, init (siehe init.sh) bauen, mkcpio.py -> initrd.gz
  3. Plattenabbild:  mke2fs -q -t ext4 -d verzeichnis disk.img 64M     (AHCI-Treiber ahci.ko/libahci.ko aus linux-modules in rd/lib)
  4. gcc -O2 -msse2 -I../../userlib -o lxt lxt.c
  5. ./lxt vmlinuz initrd.gz "console=ttyS0 nokaslr" 4500 disk.img     (4500 = Millionen Befehle)
Umgebungsvariablen: DUMPVGA=1 (Textbildschirm ausgeben), DISKOUT=datei (Platte zurueckschreiben), KEYS=<Mio Befehle> (Testtasten), TRACE=1.
