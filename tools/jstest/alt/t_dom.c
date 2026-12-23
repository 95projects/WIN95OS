/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "../../kernel/html.h"
#include "js_dom.h"
unsigned long long g_ticks = 0;
struct dom_node* form_fokus = 0;
void form_fokus_setzen(struct dom_node* n) { form_fokus = n; }
static const char* tg(struct dom_node* n, const char* a) { return dom_attribut_holen(n, a); }
int form_ist_feld(struct dom_node* n) { return n->typ == DOM_ELEMENT && (!strcmp(n->tag, "input") || !strcmp(n->tag, "textarea") || !strcmp(n->tag, "select") || !strcmp(n->tag, "button")); }
int form_ist_steuerelement(struct dom_node* n) { return form_ist_feld(n); }
int form_ist_absenden(struct dom_node* n) { return n->typ == DOM_ELEMENT && (!strcmp(n->tag, "button") || (!strcmp(n->tag, "input") && tg(n, "type") && !strcmp(tg(n, "type"), "submit"))); }
static char wert[16][100]; static struct dom_node* wn[16]; static int chk[16];
static int slot(struct dom_node* n) { for (int i = 0; i < 16; i++) if (wn[i] == n) return i; for (int i = 0; i < 16; i++) if (!wn[i]) { wn[i] = n; const char* v = tg(n, "value"); strcpy(wert[i], v ? v : ""); return i; } return 0; }
const char* form_wert_lesen(struct dom_node* n) { if (!form_ist_feld(n)) return 0; return wert[slot(n)]; }
int form_wert_schreiben(struct dom_node* n, const char* v) { if (!form_ist_feld(n)) return 0; strcpy(wert[slot(n)], v); return 1; }
int form_haken_lesen(struct dom_node* n) { return chk[slot(n)]; }
void form_haken_schreiben(struct dom_node* n, int v) { chk[slot(n)] = v; }
int form_auswahl_lesen(struct dom_node* n) { return 0; }
void form_auswahl_schreiben(struct dom_node* n, int i) {}

static int fails = 0;
static void txt(struct dom_node* n, char* out) { for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) { if (k->typ == DOM_TEXT && k->text) strcat(out, k->text); else txt(k, out); } }
static struct dom_node* byid(struct dom_node* n, const char* id) { for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) { if (k->typ == DOM_ELEMENT) { const char* v = tg(k, "id"); if (v && !strcmp(v, id)) return k; } struct dom_node* r = byid(k, id); if (r) return r; } return 0; }
static void pruefe(const char* name, const char* ist, const char* soll) { if (strcmp(ist, soll)) { printf("FAIL %s\n  erwartet: [%s]\n  erhalten: [%s]\n", name, soll, ist); fails++; } }

int main(void) {
    const char* html =
      "<html><head><title>T</title></head><body><div id=a class='x y'>Hallo <b id=b>Welt</b></div><ul id=l><li>1</li><li class=k>2</li></ul>"
      "<input id=i type=text value=start><button id=btn onclick=\"document.getElementById('a').textContent='geklickt'; return false;\">Klick</button>"
      "<form id=f><input id=s type=submit></form><noscript>aus</noscript>"
      "<script>"
      " var a=document.getElementById('a'); a.setAttribute('data-x','5'); console.log(a.className, a.getAttribute('data-x'), a.firstChild.nodeName, a.children.length);"
      " var li=document.querySelectorAll('li'); console.log(li.length, document.querySelector('li.k').textContent, document.querySelectorAll('ul > li').length);"
      " var n=document.createElement('p'); n.id='neu'; n.textContent='erzeugt'; document.body.appendChild(n); console.log(document.getElementById('neu').tagName);"
      " document.getElementById('i').value='gesetzt'; console.log(document.getElementById('i').value);"
      " a.style.color='red'; a.style.backgroundColor='blue'; console.log(a.getAttribute('style'));"
      " a.classList.add('z'); a.classList.remove('x'); console.log(a.className, a.classList.contains('z'));"
      " document.getElementById('l').innerHTML='<li>neu1</li><li>neu2</li>'; console.log(document.querySelectorAll('li').length);"
      " document.addEventListener('click', function(e){ console.log('doc-click', e.target.id); });"
      " document.getElementById('b').addEventListener('click', function(e){ console.log('b-click', e.type); e.preventDefault(); });"
      " setTimeout(function(){ document.getElementById('a').innerHTML='<i>timer</i>'; }, 50);"
      " console.log(new Date().getFullYear(), new Date().toLocaleTimeString(), typeof localStorage.getItem, location.href);"
      " console.log(document.title, a.parentNode.tagName, a.nextElementSibling.id, JSON.stringify(a.dataset));"
      " foo.bar();"
      "</script></body></html>";
    jsd_start(0, "x");
    struct dom_node* d = html_parsen(html);
    jsd_start(d, "http://example.org/pfad/seite.htm?q=1#h");
    printf("--- Meldungen:\n%s--- Fehler: %d\n", jsd_meldungen(), jsd_fehler_anzahl());
    const char* m = jsd_meldungen();
    if (!strstr(m, "z y data-x") && !strstr(m, "y z")) { }
    printf("veraendert=%d\n", jsd_veraendert());
    char t[200] = ""; txt(byid(d, "a"), t); printf("a-Text: [%s]\n", t);
    struct dom_node* b = byid(d, "b");
    int v = jsd_ereignis(b, "click", 0); printf("click b verhindert=%d\n", v);
    struct dom_node* btn = byid(d, "btn"); v = jsd_ereignis(btn, "click", 0); printf("click btn verhindert=%d\n", v);
    t[0] = 0; txt(byid(d, "a"), t); printf("a-Text nach btn: [%s]\n", t);
    g_ticks = 10; jsd_tick(g_ticks * 10); t[0] = 0; txt(byid(d, "a"), t); printf("a-Text nach Timer: [%s]\n", t);
    printf("Meldungen am Ende:\n%s", jsd_meldungen());
    jsd_ende(); html_baum_freigeben(d);
    return fails;
}
