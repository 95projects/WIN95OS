/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "html.h"
#include "css.h"
#include "layout.h"
#include "render.h"
#include "browserbild.h"
#include "js_dom.h"
#include "svg.h"
extern uint64_t fake_ticks;
void* kmalloc(size_t n){return malloc(n);} void kfree(void*p){free(p);}
void console_print(const char*s){fputs(s,stdout);}
void fb_blit_rgb(int32_t a,int32_t b,const uint32_t*c,uint32_t d,uint32_t e){}
void* browserbild_puffer(uint64_t b,uint64_t*s){*s=(b+4095)/4096;return calloc(*s,4096);}
void browserbild_puffer_frei(void*p,uint64_t s){free(p);}
void browserbild_freigeben(struct browser_bild*b){}
static char* lies(const char*p){FILE*f=fopen(p,"rb");if(!f)return 0;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);char*b=malloc(n+1);fread(b,1,n,f);b[n]=0;fclose(f);return b;}
static void styles(struct dom_node*k,char*o){for(;k;k=k->naechstes_geschwister){if(k->typ==DOM_ELEMENT&&!strcmp(k->tag,"style"))for(struct dom_node*t=k->erstes_kind;t;t=t->naechstes_geschwister)if(t->text){strcat(o,t->text);strcat(o,"\n");} styles(k->erstes_kind,o);}}
#include "js_dn.h"
/* wie browser.c br_frame_bauen: srcdoc-Frames als Schattenbaum des iframe (Test-Nachbau; src/data: wird nicht geladen) */
static void frames(struct dom_node*n,int t){for(struct dom_node*c=n->erstes_kind;c;c=c->naechstes_geschwister){if(c->typ!=DOM_ELEMENT)continue;
  const char*sd=!strcmp(c->tag,"iframe")?dom_attribut_holen(c,"srcdoc"):0;
  if(sd){struct dom_node*dd=html_dokument_parsen((char*)sd);struct dom_node*r=dn_schatten_neu(c);for(struct dom_node*k=dd->erstes_kind;k;){struct dom_node*nx=k->naechstes_geschwister;dn_anhaengen(r,k);k=nx;}html_baum_freigeben(dd);dn_attr_set(c,"data-w95frame",getenv("FRAMEURL")?getenv("FRAMEURL"):"http://test/");continue;}
  frames(c,t+1);}}
int main(int argc,char**argv){
  if(argc<4){fprintf(stderr,"usage: in.html out.ppm width [height] [ms]\n");return 1;}
  int W=atoi(argv[3]),H=argc>4?atoi(argv[4]):800,MS=argc>5?atoi(argv[5]):500;
  char*h=lies(argv[1]); if(!h)return 2; if(!getenv("ROH")){int nl=html_utf8_nach_latin1(h,(int)strlen(h)); if(nl>=0)h[nl]=0;}
  {int l=strlen(argv[1]); if(l>4&&!strcmp(argv[1]+l-4,".svg")){            /* SVG-Datei als Bild */
    const char*fe=0; struct browser_bild*b=svg_bild((const uint8_t*)h,strlen(h),atoi(getenv("ZW")?getenv("ZW"):"0"),atoi(getenv("ZH")?getenv("ZH"):"0"),0,&fe);
    if(!b){fprintf(stderr,"Fehler: %s\n",fe?fe:"?");return 3;}
    FILE*o=fopen(argv[2],"wb");fprintf(o,"P6\n%d %d\n255\n",b->w,b->h);for(long i=0;i<(long)b->w*b->h;i++){unsigned c=b->px[i];fputc(c>>16,o);fputc(c>>8,o);fputc(c,o);}fclose(o);return 0;}}
  extern int html_xml_modus; html_xml_modus=getenv("XML")!=0;
  struct dom_node*d=html_dokument_parsen(h);
  html_xml_modus=0;
  frames(d,0);
  /* WF="familie|stil|datei;..." : Schriften vorab registrieren (WPT-Laeufer: Ahem, @font-face aus verlinkten Blaettern) */
  if(getenv("WF")){char*w=strdup(getenv("WF"));for(char*t=w,*nx;t&&*t;t=nx){nx=strchr(t,';');if(nx)*nx++=0;char*a=strchr(t,'|');if(!a)continue;*a=0;char*b=strchr(a+1,'|');if(!b)continue;*b=0;
    FILE*f=fopen(b+1,"rb");if(!f)continue;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);uint8_t*dat=malloc(n);fread(dat,1,n,f);fclose(f);
    int wf_registrieren(const char*,int,int,uint8_t*,uint32_t); wf_registrieren(t,(int)strlen(t),atoi(a+1),dat,(uint32_t)n);}free(w);}
  jsd_start(d,getenv("BASIS")?getenv("BASIS"):"http://test/");
  {char*css0=calloc(1,4<<20); int re=getenv("RELAYOUT")!=0;
   for(int t=0;t<MS/10;t++){
     if(re&&(t==0||jsd_veraendert())){memset(css0,0,4<<20);styles(d,css0);struct css_stylesheet*sh0=css_parsen(css0);layout_ausfuehren_vh(d,W,H,sh0);}   /* Pruefstand: Layout zwischen den Zeitgebern, damit getComputedStyle/Geometrie Werte sehen */
     fake_ticks++; jsd_tick(fake_ticks*10ULL);
     {const char*aid=0;const char*au=jsd_anker(&aid);if(au)fprintf(stderr,"[anker] url=%s id=%s\n",au,aid?aid:"");const char*nv=jsd_navigation();if(nv)fprintf(stderr,"[nav] %s\n",nv);}}
   free(css0);}
  const char*m=jsd_meldungen(); if(m&&m[0]) fprintf(stderr,"--- Konsole ---\n%s---------------\n",m);
  char*css=calloc(1,4<<20); styles(d,css);
  struct css_stylesheet*sh=css_parsen(css);
  layout_ausfuehren_vh(d,W,H,sh);
  uint32_t*px=malloc((size_t)W*H*4);
  if(getenv("FORMTEST")){
    extern int g_test_ctrl,g_test_shift; const char* wg_hook_zw_lesen(void); const char* form_wert_lesen(struct dom_node*); struct dom_node*in=0;
    struct dom_node*st[256];int sp=0;st[sp++]=d;
    while(sp){struct dom_node*n=st[--sp]; if(n->typ==DOM_ELEMENT&&!strcmp(n->tag,"input")&&!in)in=n; for(struct dom_node*k=n->erstes_kind;k&&sp<255;k=k->naechstes_geschwister)st[sp++]=k;}
    if(!in){fprintf(stderr,"FT kein input\n");}
    else{
      form_wert_schreiben(in,"hello world"); form_fokus_setzen(in);
      #define T(c) form_taste(in,(c))
      g_test_ctrl=1; int r=T('a'); g_test_ctrl=0; fprintf(stderr,"FT ctrl+a r=%d\n",r);
      g_test_ctrl=1; r=T('c'); g_test_ctrl=0; fprintf(stderr,"FT ctrl+c r=%d zw=[%s]\n",r,wg_hook_zw_lesen());
      r=T(0x1E); fprintf(stderr,"FT links r=%d (kollabiert zum Anfang)\n",r);
      g_test_shift=1; for(int i=0;i<5;i++)T(0x1F); g_test_shift=0;
      g_test_ctrl=1; T('x'); g_test_ctrl=0; fprintf(stderr,"FT nach shift+5rechts, ctrl+x: wert=[%s] zw=[%s]\n",form_wert_lesen(in),wg_hook_zw_lesen());
      g_test_ctrl=1; T('v'); T('v'); g_test_ctrl=0; fprintf(stderr,"FT 2x ctrl+v: wert=[%s]\n",form_wert_lesen(in));
      T('Z'); fprintf(stderr,"FT tippen: wert=[%s]\n",form_wert_lesen(in));
      g_test_ctrl=1; T('a'); g_test_ctrl=0; T('q'); fprintf(stderr,"FT alles+q: wert=[%s]\n",form_wert_lesen(in));
      T(0x1E); T('\b'); fprintf(stderr,"FT links+bs: wert=[%s]\n",form_wert_lesen(in));
      form_wert_schreiben(in,"ab cd ef"); T(0x02); g_test_ctrl=1; g_test_shift=1; T(0x1E); g_test_ctrl=0; g_test_shift=0; T(0x7F); T('X'); fprintf(stderr,"FT strg+umsch+links, entf: wert=[%s]\n",form_wert_lesen(in));
    }
  }
  if(getenv("SEL")){int x0,y0,x1,y1; sscanf(getenv("SEL"),"%d,%d,%d,%d",&x0,&y0,&x1,&y1);
    struct dom_node*an,*fn; int ai,fi;
    int r1=render_text_stelle(d,x0,y0,&an,&ai), r2=render_text_stelle(d,x1,y1,&fn,&fi);
    fprintf(stderr,"SEL stelle %d %d idx %d %d\n",r1,r2,ai,fi);
    if(r1&&r2){render_auswahl_setzen(d,an,ai,fn,fi); static char t[8192]; int n=render_auswahl_text(d,t,sizeof t); fprintf(stderr,"SEL text(%d): [%s]\n",n,t);}
    if(getenv("SELALL")){ if(render_auswahl_alles(d,&an,&ai,&fn,&fi)){render_auswahl_setzen(d,an,ai,fn,fi); static char t2[8192]; render_auswahl_text(d,t2,sizeof t2); fprintf(stderr,"ALLES: [%s]\n",t2);} }
  }
  render_in_puffer(d,px,0,0,W,H);
  FILE*o=fopen(argv[2],"wb");fprintf(o,"P6\n%d %d\n255\n",W,H);for(long i=0;i<(long)W*H;i++){unsigned c=px[i];fputc(c>>16,o);fputc(c>>8,o);fputc(c,o);}fclose(o);
  jsd_ende();
  return 0;}
