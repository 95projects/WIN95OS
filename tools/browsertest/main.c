/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include "html.h"
#include "css.h"
#include "layout.h"
#include "render.h"
#include "browserbild.h"
#include "svg.h"
#include "cssanim.h"
extern uint64_t g_ticks;
#include "formular.h"
#include "wfont.h"
void* kmalloc(size_t n){return malloc(n);} void kfree(void*p){free(p);}
void (*bg_hoeflich_haken)(void)=0;
void console_print(const char*s){fputs(s,stdout);}
static uint32_t* g_blit; static long g_blit_n; void fb_blit_rgb(int32_t a,int32_t b,const uint32_t*c,uint32_t d,uint32_t e){ g_blit_n=(long)d*(long)(e); free(g_blit); g_blit=malloc(g_blit_n*4); memcpy(g_blit,c,g_blit_n*4); }
void* browserbild_puffer(uint64_t b,uint64_t*s){*s=(b+4095)/4096;return calloc(*s,4096);}
void browserbild_puffer_frei(void*p,uint64_t s){free(p);}
static void dump(struct dom_node*n,int t){for(;n;n=n->naechstes_geschwister){if(n->typ==DOM_ELEMENT){printf("%*s%s %d,%d %dx%d\n",t*2,"",n->tag,n->x,n->y,n->w,n->h);dump(n->erstes_kind,t+1);}}}
static void bilder(struct dom_node*n){for(;n;n=n->naechstes_geschwister){if(n->typ==DOM_ELEMENT&&!strcmp(n->tag,"img")){struct browser_bild*b=calloc(1,sizeof*b);b->w=120;b->h=80;b->px=malloc(120*80*4);for(int y=0;y<80;y++)for(int x=0;x<120;x++)b->px[y*120+x]=((x/10+y/10)&1)?0xE04040:(x*2<<8|y*3);n->bild=b;n->bild_status=1;}bilder(n->erstes_kind);}}
static void ifr(struct dom_node*n){for(struct dom_node*k=n->erstes_kind;k;k=k->naechstes_geschwister){ifr(k);}
  if(n->typ==DOM_ELEMENT&&!strcmp(n->tag,"iframe")){const char*sd=dom_attribut_holen(n,"srcdoc");if(!sd)return;
    struct dom_node*d=html_dokument_parsen(strdup(sd));struct dom_node*r=calloc(1,sizeof*r);r->typ=DOM_ELEMENT;strcpy(r->tag,"#shadow-root");r->sflag=SF_ROOT;r->shadow=n;n->shadow=r;n->sflag|=SF_HOST;
    struct dom_node*c=d->erstes_kind;r->erstes_kind=c;struct dom_node*l=0;for(;c;c=c->naechstes_geschwister){c->eltern=r;l=c;}r->letztes_kind=l;d->erstes_kind=0;
    struct dom_attribut*a=calloc(1,sizeof*a);a->name=strdup("data-w95frame");a->wert=strdup("1");a->naechstes=n->attribute;n->attribute=a;}}
static void frg(struct dom_node*n){for(struct dom_node*k=n->erstes_kind;k;k=k->naechstes_geschwister){if(k->typ==DOM_TEXT)for(struct text_fragment*f=k->fragmente;f;f=f->naechstes)printf("frag x=%d y=%d w=%d start=%d len=%d '%.*s'\n",f->x,f->y,f->w,f->start,f->len,f->len,k->text+f->start);frg(k);}}
static char* lies(const char*p){FILE*f=fopen(p,"rb");if(!f)return 0;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);char*b=malloc(n+1);fread(b,1,n,f);b[n]=0;fclose(f);return b;}
static void styles(struct dom_node*k,char*o){for(;k;k=k->naechstes_geschwister){if(k->typ==DOM_ELEMENT&&!strcmp(k->tag,"style"))for(struct dom_node*t=k->erstes_kind;t;t=t->naechstes_geschwister)if(t->text){strcat(o,t->text);strcat(o,"\n");} styles(k->erstes_kind,o);}}
static uint32_t vf[160*90];
static const uint32_t* vq(struct dom_node*v,int*w,int*h){for(int y=0;y<90;y++)for(int x=0;x<160;x++)vf[y*160+x]=((x*255/160)<<16)|((y*255/90)<<8)|128;*w=160;*h=90;return vf;}
static int vs(struct dom_node*v,uint32_t*p,uint32_t*d,int*z){*p=3000;*d=10000;*z=atoi(getenv("VZ")?getenv("VZ"):"0");return 1;}
static void hgbilder(struct dom_node*n){
  if(n->typ==DOM_ELEMENT&&n->stil.bg_image&&strstr(n->stil.bg_image,"url(")){
    struct browser_bild*b=calloc(1,sizeof*b);b->w=48;b->h=32;b->px=malloc(48*32*4);
    for(int y=0;y<32;y++)for(int x=0;x<48;x++){int c=((x/8+y/8)&1);b->px[y*48+x]=c?0xE06020:(x<4||y<4?0x203080:0xF0D080);}
    n->bgbild=b;}
  for(struct dom_node*k=n->erstes_kind;k;k=k->naechstes_geschwister)hgbilder(k);
}
static struct dom_node* finde(struct dom_node*n,const char*id){for(;n;n=n->naechstes_geschwister){if(n->typ==DOM_ELEMENT){const char*v=dom_attribut_holen(n,"id");if(v&&!strcmp(v,id))return n;}struct dom_node*r=finde(n->erstes_kind,id);if(r)return r;}return 0;}
static int test_besucht(struct dom_node*a){const char*h=dom_attribut_holen(a,"href");return h&&strstr(h,"/alt");}
int main(int argc,char**argv){
  {const char*wf=getenv("WEBFONT");/* familie:fett:pfad;familie:fett:pfad */
   while(wf&&*wf){char fam[64]={0},pf[512]={0};int fett=0;const char*a=wf;const char*c1=strchr(a,':');if(!c1)break;memcpy(fam,a,c1-a<63?c1-a:63);fett=atoi(c1+1);const char*c2=strchr(c1+1,':');if(!c2)break;const char*e=strchr(c2+1,';');int pl=e?(int)(e-c2-1):(int)strlen(c2+1);memcpy(pf,c2+1,pl<511?pl:511);
     FILE*f=fopen(pf,"rb");if(f){fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);uint8_t*b=kmalloc(n+16);fread(b,1,n,f);fclose(f);printf("webfont %s fett=%d %s -> %d\n",fam,fett,pf,wf_registrieren(fam,(int)strlen(fam),fett,b,(uint32_t)n));}
     wf=e?e+1:0;}}
  if(argc<4){fprintf(stderr,"usage: in.html out.ppm width [height] [scrolly]\n");return 1;}
  int W=atoi(argv[3]),H=argc>4?atoi(argv[4]):800,SY=argc>5?atoi(argv[5]):0;
  char*h=lies(argv[1]); if(!h)return 2;
  if(getenv("SVGT"))svg_zeit_setzen(atoi(getenv("SVGT")));
  if(getenv("VISITED"))css_besucht_fn=test_besucht;
  struct dom_node*d=html_dokument_parsen(h);
  bilder(d);
  char*css=calloc(1,4<<20); if(argc>6){char*e=lies(argv[6]);if(e)strcat(css,e);} styles(d,css);
  struct css_stylesheet*sh=css_parsen(css);
  {const char*zs=getenv("ZUSTAND");   /* Test fuer :hover/:active/:focus: ZUSTAND="hover=id,active=id,focus=id" */
   if(zs){struct dom_node*hv=0,*ac=0,*fk=0;const char*t=zs;while(*t){const char*e=t;while(*e&&*e!='=')e++;const char*v=*e?e+1:e;const char*z=v;while(*z&&*z!=',')z++;char nm[64]={0},id[64]={0};int ln=(int)(e-t),li=(int)(z-v);if(ln>63)ln=63;if(li>63)li=63;memcpy(nm,t,ln);memcpy(id,v,li);struct dom_node*n=finde(d,id);if(!strcmp(nm,"hover"))hv=n;else if(!strcmp(nm,"active"))ac=n;else if(!strcmp(nm,"focus"))fk=n;t=*z?z+1:z;}
     css_zustand_setzen(hv,ac);form_fokus_setzen(fk);}}
  clock_t t0=clock();
  ifr(d);
  int dh=layout_ausfuehren_vh(d,W,H,sh);
  if(getenv("RELAYOUT")){layout_ausfuehren_vh(d,W,H,sh);layout_ausfuehren_vh(d,W/2,H,sh);layout_ausfuehren_vh(d,W,H,sh);}
  {const char*sc=getenv("SCROLLEN");   /* Bildlaufstand eigener Bereiche: SCROLLEN="id:x:y,id:x:y" */
   if(sc){char buf[256];strncpy(buf,sc,255);buf[255]=0;char*p=buf;while(*p){char*e=p;while(*e&&*e!=',')e++;char sv=*e;*e=0;char id[64];int x=0,y=0;char*c1=strchr(p,':');if(c1){*c1=0;strncpy(id,p,63);id[63]=0;sscanf(c1+1,"%d:%d",&x,&y);struct dom_node*n=finde(d,id);if(n){n->scr_x=x;n->scr_y=y;}}if(!sv)break;p=e+1;}}}
  {const char*w=getenv("WHEEL");   /* WHEEL="x,y,dx,dy" (Seitenkoordinaten) */
   if(w){int x,y,dx,dy;sscanf(w,"%d,%d,%d,%d",&x,&y,&dx,&dy);int r=render_scroll_rad(d,x,y,dx,dy);fprintf(stderr,"rad -> %d\n",r);}}
  {const char*w=getenv("LEISTE");  /* LEISTE="x,y": Rollbalken-Treffer */
   if(w){int x,y;sscanf(w,"%d,%d",&x,&y);struct dom_node*n=0;int a=0,t=0;int r=render_scroll_leiste(d,x,y,&n,&a,&t);fprintf(stderr,"leiste -> %d achse %d teil %d id %s\n",r,a,t,n?dom_attribut_holen(n,"id"):"-");
   if(r&&t==3&&getenv("ZIEHEN")){int dp=atoi(getenv("ZIEHEN"));render_scroll_ziehen(n,a,render_scroll_stand_achse(n,a),dp);fprintf(stderr,"gezogen -> stand %d\n",render_scroll_stand_achse(n,a));}}}
  clock_t t1=clock();
  uint32_t*px=malloc((size_t)W*H*4);
  hgbilder(d);
  if(getenv("VIDEO")){render_video_quelle=vq;render_video_status=vs;}
  if(getenv("PARTIAL")){ /* PARTIAL="n": n Zeitschritte (50 ms) der CSS-Animationen; jeweils Teilzeichnen gegen frisches Vollzeichnen vergleichen */
    int n=atoi(getenv("PARTIAL")),bad=0,PSY=getenv("PSY")?atoi(getenv("PSY")):0;double tp=0,tv=0;render_baum(d,0,0,0,PSY,W,H);
    for(int k=1;k<=n;k++){g_ticks+=5;int r=anim_tick(g_ticks*10);int t0=render_statistik_teil();
      if(r&2){layout_ausfuehren_vh(d,W,H,sh);render_ungueltig();}else if(r&16)render_ungueltig();
      struct timespec q0,q1,q2;clock_gettime(CLOCK_MONOTONIC,&q0);render_baum(d,0,0,0,PSY,W,H);clock_gettime(CLOCK_MONOTONIC,&q1);uint32_t*a=malloc(g_blit_n*4);memcpy(a,g_blit,g_blit_n*4);int teil=render_statistik_teil()-t0;
      render_ungueltig();render_baum(d,0,0,0,PSY,W,H);clock_gettime(CLOCK_MONOTONIC,&q2);tp+=(q1.tv_nsec-q0.tv_nsec)/1e6+(q1.tv_sec-q0.tv_sec)*1e3;tv+=(q2.tv_nsec-q1.tv_nsec)/1e6+(q2.tv_sec-q1.tv_sec)*1e3;long diff=0;for(long i=0;i<g_blit_n;i++)if(a[i]!=g_blit[i])diff++;
      if(diff||k%10==0)printf("k=%d r=%d teil=%d diff=%ld\n",k,r,teil,diff);if(diff)bad=1;free(a);}
    int v,st,kp;render_statistik(&v,&st,&kp);printf("voll=%d kopie=%d teil=%d  Teilzeichnen %.2f ms, Vollzeichnen %.2f ms (Mittel je Schritt)\n",v,kp,render_statistik_teil(),tp/n,tv/n);return bad;}
  if(getenv("SHIFT")){ /* SHIFT="y0,y1,y2,...": nacheinander mit Zwischenspeicher zeichnen und jeweils gegen frisches Vollzeichnen vergleichen */
    const char*s=getenv("SHIFT");int bad=0,n=0;
    while(*s){int y=atoi(s);render_baum(d,0,0,0,y,W,H);uint32_t*a=malloc(g_blit_n*4);memcpy(a,g_blit,g_blit_n*4);
      render_ungueltig();render_baum(d,0,0,0,y,W,H);long diff=0;for(long i=0;i<g_blit_n;i++)if(a[i]!=g_blit[i])diff++;
      int v,st,k;render_statistik(&v,&st,&k);printf("y=%d diff=%ld (voll=%d streifen=%d kopie=%d)\n",y,diff,v,st,k);if(diff)bad=1;free(a);n++;
      while(*s&&*s!=',')s++;if(*s==',')s++;
      /* Zwischenspeicher fuer den naechsten Schritt: erneut zeichnen ohne ungueltig (g_blit ist jetzt Vollzeichnung) */
    }
    return bad;}
  if(getenv("BENCH")){int nb=atoi(getenv("BENCH"));struct timespec b0,b1;render_in_puffer(d,px,0,SY,W,H);clock_gettime(CLOCK_MONOTONIC,&b0);
    for(int k=0;k<nb;k++){render_ungueltig();render_in_puffer(d,px,0,SY,W,H);}clock_gettime(CLOCK_MONOTONIC,&b1);
    fprintf(stderr,"BENCH %.2f ms je Vollzeichnen (%d Laeufe)\n",((b1.tv_sec-b0.tv_sec)*1e3+(b1.tv_nsec-b0.tv_nsec)/1e6)/nb,nb);}
  render_in_puffer(d,px,getenv("SX")?atoi(getenv("SX")):0,SY,W,H); fprintf(stderr,"layout_breite %d\n",layout_breite());
  {const char*ev=getenv("SVGEV");   /* SVGEV="t:ereignis:x:y;..." -> svg_ereignis fuer den ersten Inline-<svg>; danach neu zeichnen (SVGT = Endzeit) */
   if(ev){struct dom_node*sv=0;struct dom_node*st[256];int sp=0;st[sp++]=d;while(sp&&!sv){struct dom_node*n=st[--sp];if(n->typ==DOM_ELEMENT&&!strcmp(n->tag,"svg")){sv=n;break;}for(struct dom_node*k=n->erstes_kind;k&&sp<255;k=k->naechstes_geschwister)st[sp++]=k;}
    if(sv){const char*t=ev;while(*t){int tm,x,y;char nm[32];if(sscanf(t,"%d:%31[a-z]:%d:%d",&tm,nm,&x,&y)==4){svg_zeit_setzen(tm);int r=svg_ereignis(sv,nm,x-(sv->x+sv->cox),y-(sv->y+sv->coy));fprintf(stderr,"ereignis %s@%d -> %d\n",nm,tm,r);}while(*t&&*t!=';')t++;if(*t)t++;}
     if(getenv("SVGT"))svg_zeit_setzen(atoi(getenv("SVGT")));render_ungueltig();render_in_puffer(d,px,0,SY,W,H);}}}
  clock_t t2=clock();
  fprintf(stderr,"doc height %d  layout %.1fms paint %.1fms\n",dh,(t1-t0)*1000.0/CLOCKS_PER_SEC,(t2-t1)*1000.0/CLOCKS_PER_SEC);
  {const char*hs=getenv("HIT");if(hs){int hx,hy;sscanf(hs,"%d,%d",&hx,&hy);struct dom_node*l=render_treffer_finden(d,hx,hy+SY);printf("hit(%d,%d): %s\n",hx,hy,l?dom_attribut_holen(l,"href"):"(none)");}}
  if(getenv("DUMP"))dump(d,0);
  if(getenv("FRAG"))frg(d);
  FILE*o=fopen(argv[2],"wb");fprintf(o,"P6\n%d %d\n255\n",W,H);for(long i=0;i<(long)W*H;i++){unsigned c=px[i];fputc(c>>16,o);fputc(c>>8,o);fputc(c,o);}fclose(o);
  return 0;}
void browserbild_freigeben(struct browser_bild*b){}
uint32_t* browserbild_argb(const uint8_t*d,uint32_t n,int*w,int*h,uint64_t*s,const char**f){return 0;}
const uint32_t* cv_pixel(const struct dom_node*n,int*w,int*h){return 0;}
void cv_knoten_frei(struct dom_node*n){}
uint64_t g_ticks; uint64_t timer_get_ticks(void){return g_ticks;}
