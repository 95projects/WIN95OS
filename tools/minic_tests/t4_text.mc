string s = "Das ist ein Test";
print(len(s), find(s, "ist"), find(s, "xyz"), substr(s, 4, 3), substr(s, 100, 5) == "");
print(chr(65) + chr(66), ord("a"), lower("ABC"), upper("abc"));
print(num("42") + 1, num("3.5") * 2, isnum("12"), isnum("abc"), isnum("1e3"), num("  7 "));
string r = "";
for (int i = 0; i < 5; i++) r += str(i) + ";";
print(r);
// Speicher / Muellsammler: viele Texte
int summe = 0;
for (int i = 0; i < 200000; i++) { string t = "Zeile " + str(i); summe += len(t); }
print(summe);
// Felder im Muell
int total = 0;
for (int i = 0; i < 3000; i++) { int tmp[100]; tmp[99] = i; total += tmp[99]; }
print(total);
string lang = "x";
for (int i = 0; i < 10; i++) lang = lang + lang;
print(len(lang));
print(str(1.0), str(0.1 + 0.2), 1e20, 2.5e-3, 100000000.0);
