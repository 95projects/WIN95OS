# Tests der JavaScript-Anbindung

- `t_num.c` — jsnum (x87-Gleitkomma, Zahl<->Text) gegen die C-Bibliothek des Hosts, Zufallstests. Bauen: `gcc -O2 -DJS_HOST -I../../kernel t_num.c ../../kernel/jsnum.c -lm`.
- `vorspann/` — `kernel/qjs_prelude.js` auf dem Host gegen ein Schein-DOM: `sh tools/jstest/vorspann/lauf.sh`.
- `alt/` — die fruehere selbstgeschriebene Mini-Engine (`js.c`, `js_dom.c`) samt ihrer Tests; nicht mehr Teil des Kernels.
- In QEMU: Shell-Befehl `js <Ausdruck>` (Selbsttest der Engine) und Testseiten im Browser (siehe BROWSER_STATUS.md, Nachtrag 8).
