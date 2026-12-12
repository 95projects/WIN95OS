int n = 0;
while (true) { n++; if (n == 3) continue; if (n > 6) break; write(n, " "); }
print();
for (int i = 0; i < 3; i++) { for (int j = 0; j < 3; j++) { if (j == 2) break; write(i, j, " "); } }
print();
if (n > 5) print("gross"); else print("klein");
if (n < 5) print("a"); else if (n < 10) print("b"); else print("c");
int tot = 0;
for (int i = 0; i < 5; i++) { int sq = i * i; tot += sq; }
print(tot);
{ int lokal = 3; print(lokal); }
{ int lokal = 4; print(lokal); }
int cnt = 0; for (;;) { cnt++; if (cnt >= 4) break; } print(cnt);
print(0x1F, 'A', 1e3);
