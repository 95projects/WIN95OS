// Grundlagen
int a = 7;
float b = 2.5;
string s = "Hallo";
print(a + 3, a * b, a / 2, a % 4, -a);
print(s + " Welt", len(s), s[1], upper(s));
print(7 / 2, 7.0 / 2, 1 + 2 * 3, (1 + 2) * 3);
print(1 < 2, 2 < 1, 3 == 3, "a" == "a", "a" < "b", 1 != 1);
int i = 0;
while (i < 3) { write(i, ","); i++; }
print();
for (int k = 10; k > 7; k -= 1) write(k, " ");
print();
print(true && false, true || false, !true, 5 && 7);
print("x" + 5, 5 + "x", "pi=" + 3.5);
print(toint(3.9), tofloat(2), floor(-2.5), ceil(2.1), round(2.5), abs(-4), abs(-4.5));
print(min(3, 5), max(3, 5), min(2.5, 1), max(1, 1.5));
print(sqrt(16), pow(2, 10), 10 / 4.0);
