int fib(int n) {
    if (n < 2) return n;
    return fib(n - 1) + fib(n - 2);
}
int fak(int n) { if (n <= 1) return 1; return n * fak(n - 1); }
void gruss(string name) { print("Hallo, " + name + "!"); }
print(fib(20), fak(10));
gruss("Welt");
print(spaeter(4));
int spaeter(int x) { return x * x; }
int gsum = 0;
void addiere(int x) { gsum += x; }
for (int i = 1; i <= 10; i++) addiere(i);
print(gsum);
float halb(int x) { return x / 2; }
print(halb(7));
