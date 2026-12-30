#!/usr/bin/env python3
"""A Plane whose bitmap is stored as a crop or in bands shows the same pixels as
one stored whole and drawn with texture repeat (issue 87). Runs the production
PlanePrivate::drawPieces against a software rasterizer, nearest sampling."""
from pathlib import Path
import subprocess, tempfile
ROOT = Path(__file__).resolve().parent.parent
source = (ROOT / 'src/display/plane.cpp').read_text()
start = source.index('static float fwrap'); fwrap = source[start:source.index('\n}\n', start) + 3]
start = source.index('\tvoid drawPieces('); draw = source[start:source.index('\n\t}\n', start) + 4]
code = r'''
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
struct Vec2i { int x=0,y=0; Vec2i(){} Vec2i(int x,int y):x(x),y(y){} };
struct IntRect { int x=0,y=0,w=0,h=0; IntRect(){} IntRect(int x,int y,int w,int h):x(x),y(y),w(w),h(h){} };
struct FloatRect { float x=0,y=0,w=0,h=0; FloatRect(){} FloatRect(float x,float y,float w,float h):x(x),y(y),w(w),h(h){} FloatRect(const IntRect&r):x(r.x),y(r.y),w(r.w),h(r.h){} };
struct ShaderBase {};
struct SVertex { FloatRect tex,pos; };
struct Quad { static void setTexPosRect(SVertex *v,const FloatRect &t,const FloatRect &p){v->tex=t;v->pos=p;} };
struct Piece { IntRect stored; int top,bottom; };
struct Bitmap { int W,H; std::vector<int> px; std::vector<Piece> pieces; int bound=-1;
 int width()const{return W;} int height()const{return H;} int imagePieceCount()const{return pieces.size();}
 void imagePiece(int i,IntRect &s,Vec2i &o)const{const Piece&p=pieces[i];s=IntRect(p.stored.x,p.top,p.stored.w,p.bottom-p.top);o=Vec2i(p.stored.x,p.stored.y);}
 void bindImagePiece(ShaderBase&,int i){bound=i;} };
static Bitmap *current; static std::vector<int> screen; static int hits[544*960]; static const int SW=960,SH=544;
struct SimpleQuadArray { std::vector<SVertex> vertices; void resize(size_t n){vertices.assign(n*4,SVertex());} void commit(){}
 void draw(size_t i,int){ const SVertex &v=vertices[i*4]; const Piece &p=current->pieces[current->bound];
  for(int y=0;y<SH;++y)for(int x=0;x<SW;++x){ float cx=x+.5f,cy=y+.5f;
   if(cx<v.pos.x||cy<v.pos.y||cx>=v.pos.x+v.pos.w||cy>=v.pos.y+v.pos.h)continue;
   float u=v.tex.x+(cx-v.pos.x)/v.pos.w*v.tex.w,w=v.tex.y+(cy-v.pos.y)/v.pos.h*v.tex.h;
   int tx=std::min(std::max(int(std::floor(u)),0),p.stored.w-1),ty=std::min(std::max(int(std::floor(w)),0),p.stored.h-1);
   ++hits[y*SW+x]; screen[y*SW+x]=current->px[size_t(p.stored.y+ty)*current->W+p.stored.x+tx]; } } };
''' + fwrap + r'''
struct Geometry { IntRect rect; Vec2i orig; };
struct PlanePrivate { SimpleQuadArray pieceQuads; Bitmap *bitmap; int ox,oy; float zoomX,zoomY; Geometry sceneGeo;
''' + draw + r'''
};
int main(){
 std::srand(5); long compared=0,edges=0; int cases=0;
 for(int shape=0;shape<4;++shape){
  Bitmap b; b.W=shape==3?200:1200; b.H=shape==3?150:700; b.px.assign(size_t(b.W)*b.H,0);
  int L=shape==0?0:40,R=shape==0?b.W:b.W-50,T=shape==0?0:30,B=shape==0?b.H:b.H-20; /* 0 is the background */
  for(int y=T;y<B;++y)for(int x=L;x<R;++x)b.px[size_t(y)*b.W+x]=1+(x*31+y*17)%9973;
  if(shape==1||shape==3) b.pieces.push_back(Piece{IntRect(L,T,R-L,B-T),T,B}); /* a crop */
  else for(int y=0;y<b.H;y+=128){ int e=std::min(y+128,b.H); int t=std::max(y-1,0),q=std::min(e+1,b.H);
   b.pieces.push_back(Piece{IntRect(L,t,R-L,q-t),y,e}); } /* bands with a shared row each side */
  for(int k=0;k<14;++k){ ++cases;
   PlanePrivate p; p.bitmap=&b; p.ox=std::rand()%5000-2500; p.oy=std::rand()%5000-2500;
   static const float zoom[]={1,1,1,2,.5f,1.37f}; p.zoomX=zoom[k%6]; p.zoomY=zoom[(k/2)%6];
   p.sceneGeo.rect=k%3?IntRect(0,0,SW,SH):IntRect(100,50,640,416); p.sceneGeo.orig=Vec2i(k%4*7,k%5*3);
   screen.assign(SW*SH,0); std::fill(hits,hits+SW*SH,0); current=&b; ShaderBase s; p.drawPieces(s);
   const IntRect &r=p.sceneGeo.rect;
   for(int y=0;y<SH;++y)for(int x=0;x<SW;++x){
    int want=0; bool near=false;
    if(x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h){
     double u=(p.sceneGeo.orig.x+p.ox+(x-r.x)+.5)/p.zoomX,v=(p.sceneGeo.orig.y+p.oy+(y-r.y)+.5)/p.zoomY;
     near=std::fabs(u-std::round(u))<.004||std::fabs(v-std::round(v))<.004; /* on a texel border: either one */
     long ui=long(std::floor(u))%b.W,vi=long(std::floor(v))%b.H; if(ui<0)ui+=b.W; if(vi<0)vi+=b.H; want=b.px[vi*b.W+ui]; }
    if(near){++edges;continue;}
    if(screen[y*SW+x]!=want||hits[y*SW+x]>1){std::printf("shape %d case %d at %d,%d: %d instead of %d, drawn %d times\n",shape,k,x,y,screen[y*SW+x],want,hits[y*SW+x]);return 1;}
    ++compared; } } }
 std::printf("PASS: %d planes drawn in pieces match texture repeat, %ld pixels (%ld on texel borders skipped)\n",cases,compared,edges);
}
'''
with tempfile.TemporaryDirectory(prefix='hardrpg-plane-pieces-') as name:
    path = Path(name); (path / 'check.cpp').write_text(code)
    subprocess.run(['c++', '-std=c++17', '-O2', '-fsanitize=address,undefined', str(path / 'check.cpp'), '-o', str(path / 'check')], check=True)
    subprocess.run([str(path / 'check')], check=True)
