/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* GENERIERT von tools/mkintern.py aus intern/*.html -- nicht von Hand aendern */
#include "browserdaten_seiten.h"

static const char seite_berechtigungen[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>Berechtigungen der Websites</title><style>body{font-family:sans-serif;margin:10px;background:#fff;color:#000}h1{font-size:20px;margin:0 0 8px}table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #ccc;padding:3px 6px;text-align:left;font-size:13px}th{background:#eee}a{color:#00e}.g{color:#666}button{margin:2px}input{margin:2px}.nav a{margin-right:12px}</style></head><body><div class=\"nav\"><a href=\"about:einstellungen\">Uebersicht</a><a href=\"about:verlauf\">Verlauf</a><a href=\"about:downloads\">Downloads</a><a href=\"about:favoriten\">Favoriten</a><a href=\"about:berechtigungen\">Berechtigungen</a><a href=\"about:passkeys\">Passkeys</a><a href=\"about:speicher\">Gespeicherte Daten</a></div><h1>Berechtigungen der Websites</h1><p class=\"g\">Hier steht, was Websites duerfen. \"Fragen\" heisst: die Website muss bei der naechsten Anfrage erst fragen. Jede Aenderung gilt sofort.</p>\n"
    "<table id=\"t\"></table>\n"
    "<script>\n"
    "var W=window.__win95;\n"
    "function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/\"/g,'&quot;');}\n"
    "var N={notifications:'Benachrichtigungen',geolocation:'Standort',camera:'Kamera',microphone:'Mikrofon','clipboard-read':'Zwischenablage lesen','clipboard-write':'Zwischenablage schreiben',midi:'MIDI',usb:'USB',serial:'Serielle Anschluesse',hid:'HID-Geraete',bluetooth:'Bluetooth','persistent-storage':'Dauerhafter Speicher','screen-wake-lock':'Bildschirm wachhalten','display-capture':'Bildschirmfreigabe','payment-handler':'Zahlungen','push':'Push-Nachrichten','background-sync':'Hintergrundsynchronisierung','window-management':'Fensterverwaltung','storage-access':'Speicherzugriff','idle-detection':'Inaktivitaet erkennen'};\n"
    "var S={granted:'Erlaubt',denied:'Blockiert',prompt:'Fragen'};\n"
    "function z(){var l=W.berechtigungen(),h='<tr><th>Website</th><th>Berechtigung</th><th>Zustand</th><th></th></tr>';\n"
    "for(var i=0;i<l.length;i++){var e=l[i];h+='<tr><td>'+esc(e.o)+'</td><td>'+esc(N[e.n]||e.n)+'</td><td>'+S[e.s]+'</td><td><button data-a=\"'+i+'\">Erlauben</button><button data-b=\"'+i+'\">Blockieren</button><button data-f=\"'+i+'\">Fragen</button></td></tr>';}\n"
    "if(!l.length)h+='<tr><td colspan=\"4\" class=\"g\">Noch hat keine Website eine Berechtigung angefragt.</td></tr>';\n"
    "document.getElementById('t').innerHTML=h;\n"
    "var b=document.getElementsByTagName('button');for(var k=0;k<b.length;k++){var x=b[k];\n"
    "if(x.getAttribute('data-a')!==null)x.onclick=function(){var e=l[+this.getAttribute('data-a')];W.berechtigungSetzen(e.o,e.n,'granted');z();};\n"
    "if(x.getAttribute('data-b')!==null)x.onclick=function(){var e=l[+this.getAttribute('data-b')];W.berechtigungSetzen(e.o,e.n,'denied');z();};\n"
    "if(x.getAttribute('data-f')!==null)x.onclick=function(){var e=l[+this.getAttribute('data-f')];W.berechtigungSetzen(e.o,e.n,'prompt');z();};}}\n"
    "z();\n"
    "</script>\n"
    "</body></html>\n"
    "";
static const char seite_downloads[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>Downloads</title><style>body{font-family:sans-serif;margin:10px;background:#fff;color:#000}h1{font-size:20px;margin:0 0 8px}table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #ccc;padding:3px 6px;text-align:left;font-size:13px}th{background:#eee}a{color:#00e}.g{color:#666}button{margin:2px}input{margin:2px}.nav a{margin-right:12px}</style></head><body><div class=\"nav\"><a href=\"about:einstellungen\">Uebersicht</a><a href=\"about:verlauf\">Verlauf</a><a href=\"about:downloads\">Downloads</a><a href=\"about:favoriten\">Favoriten</a><a href=\"about:berechtigungen\">Berechtigungen</a><a href=\"about:passkeys\">Passkeys</a><a href=\"about:speicher\">Gespeicherte Daten</a></div><h1>Downloads</h1><p><button id=\"alle\">Liste leeren</button> <span class=\"g\">Die Dateien selbst bleiben erhalten.</span></p>\n"
    "<table id=\"t\"></table>\n"
    "<script>\n"
    "var W=window.__win95;\n"
    "function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/\"/g,'&quot;');}\n"
    "function gr(b){b=+b;return b>=1048576?(b/1048576).toFixed(1)+' MB':b>=1024?(b/1024).toFixed(1)+' KB':b+' B';}\n"
    "function z(){var l=W.downloads(),h='<tr><th>Zeit</th><th>Datei</th><th>Groesse</th><th>Quelle</th><th>Zustand</th><th></th></tr>';\n"
    "for(var i=0;i<l.length;i++){var e=l[i];h+='<tr><td class=\"g\">'+e.zeit+'</td><td>'+esc(e.name)+'<br><span class=\"g\">'+esc(e.pfad)+'</span></td><td>'+gr(e.bytes)+'</td><td><a href=\"'+esc(e.url)+'\">'+esc(e.url.length>50?e.url.slice(0,50)+'...':e.url)+'</a></td><td>'+(e.ok?'fertig':'fehlgeschlagen oder abgebrochen')+'</td><td>'+(e.ok?'<button data-o=\"'+e.i+'\">Oeffnen</button>':'')+'<button data-i=\"'+e.i+'\">Aus Liste</button></td></tr>';}\n"
    "document.getElementById('t').innerHTML=h;\n"
    "var b=document.getElementsByTagName('button');for(var k=0;k<b.length;k++){if(b[k].getAttribute('data-i')!==null)b[k].onclick=function(){W.dlLoeschen(+this.getAttribute('data-i'));z();};if(b[k].getAttribute('data-o')!==null)b[k].onclick=function(){W.dlOeffnen(+this.getAttribute('data-o'));};}}\n"
    "document.getElementById('alle').onclick=function(){W.dlLoeschen(-1);z();};\n"
    "z();\n"
    "</script>\n"
    "</body></html>\n"
    "";
static const char seite_einstellungen[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>Browser-Einstellungen</title><style>body{font-family:sans-serif;margin:10px;background:#fff;color:#000}h1{font-size:20px;margin:0 0 8px}table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #ccc;padding:3px 6px;text-align:left;font-size:13px}th{background:#eee}a{color:#00e}.g{color:#666}button{margin:2px}input{margin:2px}.nav a{margin-right:12px}</style></head><body><div class=\"nav\"><a href=\"about:einstellungen\">Uebersicht</a><a href=\"about:verlauf\">Verlauf</a><a href=\"about:downloads\">Downloads</a><a href=\"about:favoriten\">Favoriten</a><a href=\"about:berechtigungen\">Berechtigungen</a><a href=\"about:passkeys\">Passkeys</a><a href=\"about:speicher\">Gespeicherte Daten</a></div><h1>Browser-Einstellungen</h1><p>Seiten des Browsers (laufen nur lokal, ohne Netzwerk):</p>\n"
    "<ul>\n"
    "<li><a href=\"about:verlauf\">Verlauf</a> &ndash; besuchte Seiten ansehen, durchsuchen, loeschen</li>\n"
    "<li><a href=\"about:downloads\">Downloads</a> &ndash; heruntergeladene Dateien, oeffnen oder aus der Liste nehmen</li>\n"
    "<li><a href=\"about:favoriten\">Favoriten</a> &ndash; ansehen, anordnen, loeschen</li>\n"
    "<li><a href=\"about:berechtigungen\">Berechtigungen</a> &ndash; was Websites duerfen (Benachrichtigungen, Standort, Kamera ...)</li>\n"
    "<li><a href=\"about:passkeys\">Passkeys</a> &ndash; gespeicherte Passkeys ansehen und loeschen</li>\n"
    "<li><a href=\"about:speicher\">Gespeicherte Daten</a> &ndash; Webspeicher, IndexedDB und Dateisystem je Website</li>\n"
    "</ul>\n"
    "</body></html>\n"
    "";
static const char seite_favoriten[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>Favoriten</title><style>body{font-family:sans-serif;margin:10px;background:#fff;color:#000}h1{font-size:20px;margin:0 0 8px}table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #ccc;padding:3px 6px;text-align:left;font-size:13px}th{background:#eee}a{color:#00e}.g{color:#666}button{margin:2px}input{margin:2px}.nav a{margin-right:12px}</style></head><body><div class=\"nav\"><a href=\"about:einstellungen\">Uebersicht</a><a href=\"about:verlauf\">Verlauf</a><a href=\"about:downloads\">Downloads</a><a href=\"about:favoriten\">Favoriten</a><a href=\"about:berechtigungen\">Berechtigungen</a><a href=\"about:passkeys\">Passkeys</a><a href=\"about:speicher\">Gespeicherte Daten</a></div><h1>Favoriten</h1><table id=\"t\"></table>\n"
    "<script>\n"
    "var W=window.__win95;\n"
    "function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/\"/g,'&quot;');}\n"
    "function z(){var l=W.favoriten(),h='<tr><th>Adresse</th><th></th></tr>';\n"
    "for(var i=0;i<l.length;i++){h+='<tr><td><a href=\"'+esc(l[i].url)+'\">'+esc(l[i].url)+'</a></td><td><button data-h=\"'+i+'\">Nach oben</button><button data-r=\"'+i+'\">Nach unten</button><button data-d=\"'+i+'\">Loeschen</button></td></tr>';}\n"
    "if(!l.length)h+='<tr><td colspan=\"2\" class=\"g\">Es sind keine Favoriten gespeichert.</td></tr>';\n"
    "document.getElementById('t').innerHTML=h;\n"
    "var b=document.getElementsByTagName('button');for(var k=0;k<b.length;k++){var x=b[k];\n"
    "if(x.getAttribute('data-d')!==null)x.onclick=function(){W.favLoeschen(+this.getAttribute('data-d'));z();};\n"
    "if(x.getAttribute('data-h')!==null)x.onclick=function(){W.favBewegen(+this.getAttribute('data-h'),-1);z();};\n"
    "if(x.getAttribute('data-r')!==null)x.onclick=function(){W.favBewegen(+this.getAttribute('data-r'),1);z();};}}\n"
    "z();\n"
    "</script>\n"
    "</body></html>\n"
    "";
static const char seite_passkeys[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>Passkeys</title><style>body{font-family:sans-serif;margin:10px;background:#fff;color:#000}h1{font-size:20px;margin:0 0 8px}table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #ccc;padding:3px 6px;text-align:left;font-size:13px}th{background:#eee}a{color:#00e}.g{color:#666}button{margin:2px}input{margin:2px}.nav a{margin-right:12px}</style></head><body><div class=\"nav\"><a href=\"about:einstellungen\">Uebersicht</a><a href=\"about:verlauf\">Verlauf</a><a href=\"about:downloads\">Downloads</a><a href=\"about:favoriten\">Favoriten</a><a href=\"about:berechtigungen\">Berechtigungen</a><a href=\"about:passkeys\">Passkeys</a><a href=\"about:speicher\">Gespeicherte Daten</a></div><h1>Passkeys</h1><p class=\"g\">Passkeys liegen auf diesem Geraet. Beim Loeschen verliert die Website den Zugang mit diesem Passkey; ein Konto bei der Website bleibt bestehen.</p>\n"
    "<table id=\"t\"></table>\n"
    "<script>\n"
    "var W=window.__win95;\n"
    "function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/\"/g,'&quot;');}\n"
    "function z(){var l=W.passkeys(),h='<tr><th>Website</th><th>Konto</th><th>Erstellt</th><th></th></tr>';\n"
    "for(var i=0;i<l.length;i++){var e=l[i];h+='<tr><td>'+esc(e.rp)+'</td><td>'+esc(e.name||'')+(e.anzeige?' ('+esc(e.anzeige)+')':'')+'</td><td class=\"g\">'+esc(e.erstellt||'')+'</td><td><button data-d=\"'+i+'\">Loeschen</button></td></tr>';}\n"
    "if(!l.length)h+='<tr><td colspan=\"4\" class=\"g\">Es sind keine Passkeys gespeichert.</td></tr>';\n"
    "document.getElementById('t').innerHTML=h;\n"
    "var b=document.getElementsByTagName('button');for(var k=0;k<b.length;k++){var x=b[k];if(x.getAttribute('data-d')!==null)x.onclick=function(){var e=l[+this.getAttribute('data-d')];W.passkeyLoeschen(e.id);z();};}}\n"
    "z();\n"
    "</script>\n"
    "</body></html>\n"
    "";
static const char seite_speicher[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>Gespeicherte Daten</title><style>body{font-family:sans-serif;margin:10px;background:#fff;color:#000}h1{font-size:20px;margin:0 0 8px}table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #ccc;padding:3px 6px;text-align:left;font-size:13px}th{background:#eee}a{color:#00e}.g{color:#666}button{margin:2px}input{margin:2px}.nav a{margin-right:12px}</style></head><body><div class=\"nav\"><a href=\"about:einstellungen\">Uebersicht</a><a href=\"about:verlauf\">Verlauf</a><a href=\"about:downloads\">Downloads</a><a href=\"about:favoriten\">Favoriten</a><a href=\"about:berechtigungen\">Berechtigungen</a><a href=\"about:passkeys\">Passkeys</a><a href=\"about:speicher\">Gespeicherte Daten</a></div><h1>Gespeicherte Daten</h1><p class=\"g\">Daten, die Websites auf diesem Geraet ablegen. Das Loeschen gilt sofort; offene Seiten sehen es beim naechsten Zugriff.</p>\n"
    "<table id=\"t\"></table>\n"
    "<script>\n"
    "var W=window.__win95;\n"
    "function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/\"/g,'&quot;');}\n"
    "function gr(b){b=+b;return b>=1048576?(b/1048576).toFixed(1)+' MB':b>=1024?(b/1024).toFixed(1)+' KB':b+' B';}\n"
    "function z(){var l=W.speicher(),h='<tr><th>Website</th><th>Art</th><th>Groesse</th><th></th></tr>';\n"
    "for(var i=0;i<l.length;i++){var e=l[i];h+='<tr><td>'+esc(e.o)+'</td><td>'+esc(e.art)+'</td><td>'+gr(e.bytes)+'</td><td><button data-d=\"'+i+'\">Loeschen</button></td></tr>';}\n"
    "if(!l.length)h+='<tr><td colspan=\"4\" class=\"g\">Es sind keine Daten gespeichert.</td></tr>';\n"
    "document.getElementById('t').innerHTML=h;\n"
    "var b=document.getElementsByTagName('button');for(var k=0;k<b.length;k++){var x=b[k];if(x.getAttribute('data-d')!==null)x.onclick=function(){var e=l[+this.getAttribute('data-d')];W.speicherLoeschen(e.art,e.o);z();};}}\n"
    "z();\n"
    "</script>\n"
    "</body></html>\n"
    "";
static const char seite_verlauf[] =
    "<!doctype html><html><head><meta charset=\"utf-8\"><title>Verlauf</title><style>body{font-family:sans-serif;margin:10px;background:#fff;color:#000}h1{font-size:20px;margin:0 0 8px}table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #ccc;padding:3px 6px;text-align:left;font-size:13px}th{background:#eee}a{color:#00e}.g{color:#666}button{margin:2px}input{margin:2px}.nav a{margin-right:12px}</style></head><body><div class=\"nav\"><a href=\"about:einstellungen\">Uebersicht</a><a href=\"about:verlauf\">Verlauf</a><a href=\"about:downloads\">Downloads</a><a href=\"about:favoriten\">Favoriten</a><a href=\"about:berechtigungen\">Berechtigungen</a><a href=\"about:passkeys\">Passkeys</a><a href=\"about:speicher\">Gespeicherte Daten</a></div><h1>Verlauf</h1><p><input id=\"q\" placeholder=\"Verlauf durchsuchen\" size=\"30\"> <button id=\"alle\">Gesamten Verlauf loeschen</button> <span id=\"s\" class=\"g\"></span></p>\n"
    "<table id=\"t\"></table>\n"
    "<script>\n"
    "var W=window.__win95,armed=false;\n"
    "function z(){var q=document.getElementById('q').value.toLowerCase(),l=W.verlauf(),h='<tr><th>Zeit</th><th>Titel</th><th>Adresse</th><th></th></tr>',n=0;\n"
    "for(var i=0;i<l.length;i++){var e=l[i];if(q&&(e.titel+' '+e.url).toLowerCase().indexOf(q)<0)continue;n++;\n"
    "h+='<tr><td class=\"g\">'+e.zeit+'</td><td>'+esc(e.titel||'(ohne Titel)')+'</td><td><a href=\"'+esc(e.url)+'\">'+esc(e.url)+'</a></td><td><button data-i=\"'+e.i+'\">Loeschen</button></td></tr>';}\n"
    "document.getElementById('t').innerHTML=h;document.getElementById('s').textContent=n+' Eintraege';\n"
    "var b=document.getElementsByTagName('button');for(var k=0;k<b.length;k++){if(b[k].getAttribute('data-i')!==null)b[k].onclick=function(){W.verlaufLoeschen(+this.getAttribute('data-i'));z();};}}\n"
    "function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/\"/g,'&quot;');}\n"
    "document.getElementById('q').oninput=z;\n"
    "document.getElementById('alle').onclick=function(){if(!armed){armed=true;this.textContent='Wirklich alles loeschen? Nochmal klicken';return;}W.verlaufLoeschen(-1);armed=false;this.textContent='Gesamten Verlauf loeschen';z();};\n"
    "z();\n"
    "</script>\n"
    "</body></html>\n"
    "";

const struct bd_seite bd_seiten[] = {
    { "berechtigungen", seite_berechtigungen, sizeof seite_berechtigungen - 1 },
    { "downloads", seite_downloads, sizeof seite_downloads - 1 },
    { "einstellungen", seite_einstellungen, sizeof seite_einstellungen - 1 },
    { "favoriten", seite_favoriten, sizeof seite_favoriten - 1 },
    { "passkeys", seite_passkeys, sizeof seite_passkeys - 1 },
    { "speicher", seite_speicher, sizeof seite_speicher - 1 },
    { "verlauf", seite_verlauf, sizeof seite_verlauf - 1 },
    { 0, 0, 0 }
};
