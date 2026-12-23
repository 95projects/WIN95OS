# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import sys,time
sys.path.insert(0,"/tmp")
from qmon import cmd
def move(dx,dy):
    # in kleinen Schritten (PS/2 relativ)
    while dx or dy:
        sx=max(-60,min(60,dx)); sy=max(-60,min(60,dy))
        cmd(f"mouse_move {sx} {sy}",0.05); dx-=sx; dy-=sy
def click():
    cmd("mouse_button 1",0.15); cmd("mouse_button 0",0.2)
def shot(name):
    cmd(f"screendump {name}.ppm",0.6)
    from PIL import Image; Image.open(f"{name}.ppm").save(f"{name}.png")
def goto(x,y):
    move(-1300,-1000); time.sleep(0.15); move(x,y); time.sleep(0.25)
def klick_auf(x,y,pause=1.0):
    goto(x,y); click(); time.sleep(pause)
def tasten(*ks):
    for k in ks: cmd(f"sendkey {k}",0.12)
def zum_desktop():
    # wartet auf Startauswahl, waehlt Live-System ohne Anmeldung
    import os
    for _ in range(90):
        if os.path.exists("serial.log") and b"Live-Medium erkannt" in open("serial.log","rb").read(): break
        time.sleep(1)
    time.sleep(6)
    klick_auf(590,456,6)           # Live-System ausprobieren
    klick_auf(460,352,1)           # ohne Anmeldung
    klick_auf(629,474,8)           # Weiter
def menue(pfad_y_prog=530, y_sys=63, dx=200, dy=88):
    klick_auf(30,753,1); klick_auf(70,pfad_y_prog,1)
    move(160,0); time.sleep(0.3); move(0,y_sys); time.sleep(0.4); click(); time.sleep(1)
    move(dx,0); time.sleep(0.3); move(0,dy); time.sleep(0.4); click(); time.sleep(3)
def tippe(text):
    # Das System nutzt ein deutsches Layout (QWERTZ); sendkey nennt US-Tastenpositionen.
    m={" ":"spc",".":"dot",",":"comma","\n":"ret","-":"slash",":":"shift-dot","/":"shift-7","?":"shift-minus","=":"shift-0","_":"shift-slash","&":"shift-6",";":"shift-comma"}
    for ch in text:
        if ch in m: k=m[ch]
        elif ch.isalpha():
            c=ch.lower(); c={"y":"z","z":"y"}.get(c,c); k=("shift-" if ch.isupper() else "")+c
        elif ch.isdigit(): k=ch
        else: k=None
        if k: cmd(f"sendkey {k}",0.1)
def browser_oeffnen():
    klick_auf(30,753,1); klick_auf(70,530,1)
    move(160,0); time.sleep(0.3); move(0,195); time.sleep(0.5); click(); time.sleep(5)
def url(u, warte=30):
    klick_auf(430,73,1)
    for _ in range(60): cmd("sendkey backspace",0.02)
    tippe(u+"\n"); time.sleep(warte)
