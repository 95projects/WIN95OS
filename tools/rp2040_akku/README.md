# Win95OS Akku-Firmware fuer den RP2040 (Stufe 4)

Zweck: Der Akkustand eines Eigenbau-Geraets mit **Waveshare UPS Module 3S** (INA219) kommt ueber den RP2040 zu Win95OS.
Der RP2040 liest den INA219 und schickt jede Sekunde eine Textzeile ueber USB (CDC-ACM, Hersteller-ID 2E8A):

    W95AKKU 1 <Spannung in mV> <Strom in mA>

Strom mit Vorzeichen: positiv = laedt, negativ = entlaedt. Win95OS (kernel/akku.c, kernel/akku_rp.h) erkennt das Geraet an der
Hersteller-ID 2E8A und an einer gueltigen Zeile. Ohne gueltige Zeile innerhalb von etwa 6 Sekunden wird der Platz wieder freigegeben.

## Stand: UNGETESTET

Die Firmware wurde **weder gebaut noch auf einem RP2040 oder dem UPS-Modul ausprobiert**. Die Werte `AKKU_I2C_PORT`, `AKKU_PIN_SDA/SCL`,
`AKKU_INA219_ADRESSE`, `AKKU_SHUNT_MILLIOHM`, `AKKU_STROM_VORZEICHEN` sind in `akku.c` als "UNGEPRUEFT" markiert und per `-D...` aenderbar.
Die Pins GP26 bis GP28 werden nicht benutzt. Die Zeilenpruefung und die Spannungskennlinie in Win95OS sind am PC getestet
(`tools/akku_rp_test.c`).

## Bauen (mit dem offiziellen Pico SDK)

Das SDK liegt nicht in diesem Repository. Bezug: <https://github.com/raspberrypi/pico-sdk>, Version **2.3.1** (Tag `2.3.1`) ist der Bezug, auf
den sich diese Beschreibung bezieht; andere Versionen sind nicht ausprobiert. Das SDK steht unter BSD-3-Clause.

    export PICO_SDK_PATH=/pfad/zum/pico-sdk
    mkdir build && cd build && cmake .. && make      # ergibt win95os_akku.uf2

Wird eine fertige `.uf2` weitergegeben, muss der BSD-3-Clause-Text des SDK mitgeliefert werden (lizenzen/ und Eintrag in HERKUNFT.md).
In dieser Auslieferung ist **keine .uf2** enthalten.

## Hinweise zur Hardware (nicht von Win95OS geprueft)

- Das UPS Module 3S liefert je nach Ladung etwa 9 bis 12,6 V; der LattePanda IOTA nimmt 10 bis 15 V an. Bei fast leerem Akku kann die
  Spannung also unter die Eingangsgrenze des IOTA fallen. Win95OS schaltet nie selbst aus.
- Win95OS steuert weder das Laden noch den Schutz der Zellen. Der Eigenbau mit Li-Ion-Zellen geschieht auf eigene Gefahr. Die Anzeige in
  Win95OS ist eine **Schaetzung** aus der Spannung (keine Messung der Ladung), und es gibt keinen Tiefentladeschutz durch Win95OS.
