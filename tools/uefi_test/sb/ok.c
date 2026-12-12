typedef unsigned short W; struct TO { unsigned long long r; unsigned long long (*out)(struct TO*, W*); };
struct ST { unsigned char h[24]; W* v; unsigned d[2]; unsigned long long a; void* b; unsigned long long c; struct TO* cout; };
unsigned long long efi_main(void* i, struct ST* st) { st->cout->out(st->cout, L"HALLO AUS GELADENEM PROGRAMM\r\n"); return 0; }
