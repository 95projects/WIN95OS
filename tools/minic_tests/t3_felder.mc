int a[10];
for (int i = 0; i < 10; i++) a[i] = i * i;
print(a);
int b[] = {5, 3, 9, 1, 7};
void sortiere(int x[]) {
    int n = len(x);
    for (int i = 0; i < n - 1; i++)
        for (int j = 0; j < n - 1 - i; j++)
            if (x[j] > x[j + 1]) { int t = x[j]; x[j] = x[j + 1]; x[j + 1] = t; }
}
sortiere(b);
print(b, len(b));
string w[] = {"Zebra", "Apfel", "Mango"};
for (int i = 0; i < 3; i++) for (int j = 0; j < 2; j++) if (w[j] > w[j + 1]) { string t = w[j]; w[j] = w[j + 1]; w[j + 1] = t; }
print(w);
a[3] += 100; a[4]++; a[5] *= 2;
print(a[3], a[4], a[5]);
float f[3]; f[1] = 2; print(f);
var v[2]; v[0] = "x"; v[1] = 4.5; print(v);
// Primzahlen (Sieb)
int N = 50; int sieb[51];
for (int i = 2; i <= N; i++) sieb[i] = 1;
for (int i = 2; i * i <= N; i++) if (sieb[i]) for (int j = i * i; j <= N; j += i) sieb[j] = 0;
for (int i = 2; i <= N; i++) if (sieb[i]) write(i, " ");
print();
