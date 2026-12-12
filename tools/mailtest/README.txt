Host-Tests fuer userlib/maillib.h (Linux, gcc, python3):
  python3 gen_mime.py            # erzeugt eml/ (Testnachrichten) und cases.json
  gcc -O1 -fsanitize=address,undefined -o t_mime t_mime.c && ./t_mime > out.json; python3 cmp_mime.py   # MIME-Dekodierung gegen Python-email
  python3 imap_server.py 14300 & python3 smtp_server.py 14250 &   # Test-Server (Klartext; Benutzer user@x.de, Kennwort geheim/geheimä)
  gcc -o t_net t_net.c && ./t_net       # IMAP + SMTP + Nachricht bauen
  t_fuzz.c / fz_mime.py                 # Fuzzing
  tlsproxy.py: TLS-Vorsatz fuer die Test-Server (993/465, selbst signiertes Zertifikat k.pem/c.pem per openssl erzeugen) fuer den QEMU-Test von EMAIL.ELF (Host = 10.0.2.2)
Pfade in den Dateien zeigen teils auf /tmp/mt - bei Bedarf anpassen.
  python3 stproxy.py   # STARTTLS-Proxy (143->14300 IMAP, 587->14250 SMTP); c.pem/k.pem = selbst erzeugtes Zertifikat
