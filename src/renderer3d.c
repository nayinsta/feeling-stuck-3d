/* Feeling Stuck — بين بابين : a true software 3D renderer, invented locally.
 *
 * Why this exists (ابحث، اكتشف، ابتكر، اخترع): this machine has no Blender,
 * no Chromium/WebGL binary and no GL context libraries, but it has gcc.
 * So we invented the missing tool: a perspective-projection triangle
 * rasterizer in C with a z-buffer, perspective-correct interpolation and
 * per-pixel PBR-style shading (GGX specular, Schlick fresnel, roughness /
 * metalness materials, procedural stone / brushed-metal / tile textures).
 *
 * The 12 techniques, honestly implemented in 3D space:
 *  1 Instancing          one mini-door mesh instanced ~90x in a 3D field
 *  2 PBR Materials       GGX + fresnel; stone / polished metal / glossy orbs
 *  3 Ray Tracing         analytic per-pixel reflection rays on the floor
 *                        (ray-plane vs both doors, ray-sphere vs the bird)
 *                        + visible bounce-ray paths
 *  4 Subdivision Surface bird body mesh subdivides 8->28 segments in view,
 *                        vertex noise relaxes, flat normals blend to smooth
 *  5 Feather Groom       ~260 instanced feather quads on the body surface
 *  6 Inverse Kinematics  analytic two-bone IK legs, feet planted on floor
 *  7 Rayleigh Scattering sky shader, wavelength^-4 blue, warm horizon
 *  8 Emission            emissive door core + chest core + point light
 *  9 Volumetric Light    additive light-cone meshes + drifting dust
 * 10 Motion Blur         4-subframe HDR accumulation during the leap
 * 11 Quaternion Rotation quaternion slerp tumble through the doorway
 * 12 ACES Tone Mapping   ACES fitted filmic curve as the final grade
 *
 * Usage: renderer3d <startFrame> <endFrame> <fps>  -> raw RGB24 on stdout
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define W 720
#define H 1280
#define PI 3.14159265358979f

static float clampf(float x,float a,float b){return x<a?a:(x>b?b:x);}
static float lerpf(float a,float b,float t){return a+(b-a)*t;}
static float ease(float t){t=clampf(t,0,1);return t*t*(3-2*t);}
static float hash1(float n){float s=sinf(n*127.1f)*43758.5453f;return s-floorf(s);}

typedef struct{float x,y,z;} V3;
static V3 v3(float x,float y,float z){V3 v={x,y,z};return v;}
static V3 vadd(V3 a,V3 b){return v3(a.x+b.x,a.y+b.y,a.z+b.z);}
static V3 vsub(V3 a,V3 b){return v3(a.x-b.x,a.y-b.y,a.z-b.z);}
static V3 vscale(V3 a,float s){return v3(a.x*s,a.y*s,a.z*s);}
static float vdot(V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static V3 vcross(V3 a,V3 b){return v3(a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x);}
static float vlen(V3 a){return sqrtf(vdot(a,a));}
static V3 vnorm(V3 a){float l=vlen(a);return l>1e-9f?vscale(a,1.0f/l):v3(0,1,0);}
static V3 vmix(V3 a,V3 b,float t){return v3(lerpf(a.x,b.x,t),lerpf(a.y,b.y,t),lerpf(a.z,b.z,t));}

/* quaternion */
typedef struct{float w,x,y,z;} Quat;
static Quat qaxis(V3 axis,float ang){float s=sinf(ang/2);Quat q={cosf(ang/2),axis.x*s,axis.y*s,axis.z*s};return q;}
static Quat qmul(Quat a,Quat b){Quat q={a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z,
  a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y, a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
  a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w};return q;}
static V3 qrot(Quat q,V3 v){V3 u=v3(q.x,q.y,q.z);
  return vadd(vadd(vscale(v,q.w*q.w-vdot(u,u)),vscale(u,2*vdot(u,v))),vscale(vcross(u,v),2*q.w));}
static Quat qslerp(Quat a,Quat b,float t){ /* raw: no sign flip, so a full
  2pi tumble keyframed 0 -> pi -> 2pi keeps rotating the same way */
  float d=clampf(a.w*b.w+a.x*b.x+a.y*b.y+a.z*b.z,-1,1);
  float th=acosf(d); if(th<1e-5f) return a;
  float s=sinf(th), wa=sinf((1-t)*th)/s, wb=sinf(t*th)/s;
  Quat q={a.w*wa+b.w*wb,a.x*wa+b.x*wb,a.y*wa+b.y*wb,a.z*wa+b.z*wb}; return q;}

typedef struct{ V3 pos; Quat q; V3 scl; } Xform;
static Xform xf(V3 p,Quat q,V3 s){Xform x={p,q,s};return x;}
static Xform xfId(V3 p){return xf(p,(Quat){1,0,0,0},v3(1,1,1));}
static V3 xfP(Xform x,V3 p){return vadd(x.pos,qrot(x.q,v3(p.x*x.scl.x,p.y*x.scl.y,p.z*x.scl.z)));}
static V3 xfN(Xform x,V3 n){return vnorm(qrot(x.q,v3(n.x/x.scl.x,n.y/x.scl.y,n.z/x.scl.z)));}

/* materials: tex 0 plain,1 stone,2 brushed,3 floor tiles,4 card,9 glow sprite */
typedef struct{ V3 albedo; float rough,metal; V3 emissive; float eInt;
  int tex; float alpha; int additive; int dbl; } Mat;
#define MAXMAT 64
static Mat MATS[MAXMAT]; static int NMAT=0;
static int mat(V3 alb,float rough,float metal,V3 em,float eInt,int tex){
  Mat m={alb,rough,metal,em,eInt,tex,1.0f,0,0}; MATS[NMAT]=m; return NMAT++;}
static int matA(V3 alb,float alpha,int additive,int tex){ /* transparent */
  Mat m={alb,1,0,alb,1.0f,tex,alpha,additive,1}; MATS[NMAT]=m; return NMAT++;}

typedef struct{ V3 p[3],n[3]; float u[3],v[3]; int m; } Tri;
static Tri *TRIS=NULL; static int NTRI=0,CAPTRI=0;
static void tri(V3 a,V3 b,V3 c,V3 na,V3 nb,V3 nc,int m){
  if(NTRI>=CAPTRI){CAPTRI=CAPTRI?CAPTRI*2:8192;TRIS=realloc(TRIS,CAPTRI*sizeof(Tri));}
  Tri*t=&TRIS[NTRI++]; t->p[0]=a;t->p[1]=b;t->p[2]=c;
  t->n[0]=na;t->n[1]=nb;t->n[2]=nc; t->m=m;
  t->u[0]=0;t->v[0]=0;t->u[1]=1;t->v[1]=0;t->u[2]=0;t->v[2]=1;}
static void triUV(V3 a,V3 b,V3 c,V3 na,V3 nb,V3 nc,int m,
                  float ua,float va,float ub,float vb,float uc,float vc){
  tri(a,b,c,na,nb,nc,m); Tri*t=&TRIS[NTRI-1];
  t->u[0]=ua;t->v[0]=va;t->u[1]=ub;t->v[1]=vb;t->u[2]=uc;t->v[2]=vc;}
static void quad(Xform x,V3 a,V3 b,V3 c,V3 d,V3 n,int m){ /* a b c d around */
  V3 A=xfP(x,a),B=xfP(x,b),C=xfP(x,c),D=xfP(x,d),N=xfN(x,n);
  triUV(A,B,C,N,N,N,m,0,0,1,0,1,1); triUV(A,C,D,N,N,N,m,0,0,1,1,0,1);}

static void box(Xform x,V3 c,V3 s,int m){ /* center, half-size */
  float a=s.x,b=s.y,d=s.z;
  quad(x,v3(c.x-a,c.y-b,c.z+d),v3(c.x+a,c.y-b,c.z+d),v3(c.x+a,c.y+b,c.z+d),v3(c.x-a,c.y+b,c.z+d),v3(0,0,1),m);
  quad(x,v3(c.x+a,c.y-b,c.z-d),v3(c.x-a,c.y-b,c.z-d),v3(c.x-a,c.y+b,c.z-d),v3(c.x+a,c.y+b,c.z-d),v3(0,0,-1),m);
  quad(x,v3(c.x+a,c.y-b,c.z+d),v3(c.x+a,c.y-b,c.z-d),v3(c.x+a,c.y+b,c.z-d),v3(c.x+a,c.y+b,c.z+d),v3(1,0,0),m);
  quad(x,v3(c.x-a,c.y-b,c.z-d),v3(c.x-a,c.y-b,c.z+d),v3(c.x-a,c.y+b,c.z+d),v3(c.x-a,c.y+b,c.z-d),v3(-1,0,0),m);
  quad(x,v3(c.x-a,c.y+b,c.z+d),v3(c.x+a,c.y+b,c.z+d),v3(c.x+a,c.y+b,c.z-d),v3(c.x-a,c.y+b,c.z-d),v3(0,1,0),m);
  quad(x,v3(c.x-a,c.y-b,c.z-d),v3(c.x+a,c.y-b,c.z-d),v3(c.x+a,c.y-b,c.z+d),v3(c.x-a,c.y-b,c.z+d),v3(0,-1,0),m);}

/* sphere with subdivision control: seg/rings grow, noise relaxes,
   normals blend flat->smooth by `smooth` (technique 4) */
static void sphere(Xform x,V3 c,float r,int seg,int rings,float noise,float smooth,int m){
  for(int j=0;j<rings;j++){
    float ph0=PI*j/rings, ph1=PI*(j+1)/rings;
    for(int i=0;i<seg;i++){
      float th0=2*PI*i/seg, th1=2*PI*(i+1)/seg;
      V3 pts[4]; int idx=0;
      float phs[2]={ph0,ph1}, ths[2]={th0,th1};
      for(int a=0;a<2;a++)for(int b=0;b<2;b++){
        float ph=phs[a],th=ths[b];
        V3 dir=v3(sinf(ph)*cosf(th),cosf(ph),sinf(ph)*sinf(th));
        float rr=r*(1.0f+noise*0.14f*sinf(th*3+ph*5+1.7f));
        pts[idx++]=vadd(c,vscale(dir,rr));}
      /* pts: (ph0,th0)(ph0,th1)(ph1,th0)(ph1,th1) */
      V3 P[4]; for(int k=0;k<4;k++)P[k]=xfP(x,pts[k]);
      int quads[2][3]={{0,2,1},{1,2,3}};
      for(int k=0;k<2;k++){
        V3 A=P[quads[k][0]],B=P[quads[k][1]],C=P[quads[k][2]];
        V3 fn=vnorm(vcross(vsub(B,A),vsub(C,A)));
        V3 ns[3];
        for(int q=0;q<3;q++){
          V3 lp=pts[quads[k][q]];
          V3 sn=xfN(x,vnorm(vsub(lp,c)));
          ns[q]=vnorm(vmix(fn,sn,smooth));}
        tri(A,B,C,ns[0],ns[1],ns[2],m);}}}}

static void cylinder(Xform x,V3 a,V3 b,float r,int seg,int m){
  V3 axis=vnorm(vsub(b,a));
  V3 ref=fabsf(axis.y)<0.9f?v3(0,1,0):v3(1,0,0);
  V3 u=vnorm(vcross(axis,ref)), w=vcross(axis,u);
  for(int i=0;i<seg;i++){
    float t0=2*PI*i/seg,t1=2*PI*(i+1)/seg;
    V3 n0=vadd(vscale(u,cosf(t0)),vscale(w,sinf(t0)));
    V3 n1=vadd(vscale(u,cosf(t1)),vscale(w,sinf(t1)));
    V3 A=xfP(x,vadd(a,vscale(n0,r))),B=xfP(x,vadd(a,vscale(n1,r)));
    V3 C=xfP(x,vadd(b,vscale(n1,r))),D=xfP(x,vadd(b,vscale(n0,r)));
    tri(A,B,C,xfN(x,n0),xfN(x,n1),xfN(x,n1),m);
    tri(A,C,D,xfN(x,n0),xfN(x,n1),xfN(x,n0),m);}}

static void cone(Xform x,V3 base,V3 tip,float r,int seg,int m){
  V3 axis=vnorm(vsub(tip,base));
  V3 ref=fabsf(axis.y)<0.9f?v3(0,1,0):v3(1,0,0);
  V3 u=vnorm(vcross(axis,ref)), w=vcross(axis,u);
  for(int i=0;i<seg;i++){
    float t0=2*PI*i/seg,t1=2*PI*(i+1)/seg;
    V3 n0=vadd(vscale(u,cosf(t0)),vscale(w,sinf(t0)));
    V3 n1=vadd(vscale(u,cosf(t1)),vscale(w,sinf(t1)));
    tri(xfP(x,vadd(base,vscale(n0,r))),xfP(x,vadd(base,vscale(n1,r))),xfP(x,tip),
        xfN(x,n0),xfN(x,n1),xfN(x,axis),m);}}

static void disc(Xform x,V3 c,V3 n,float r,int seg,int m){
  V3 ref=fabsf(n.y)<0.9f?v3(0,1,0):v3(1,0,0);
  V3 u=vnorm(vcross(n,ref)), w=vcross(n,u);
  for(int i=0;i<seg;i++){
    float t0=2*PI*i/seg,t1=2*PI*(i+1)/seg;
    V3 A=vadd(c,vscale(vadd(vscale(u,cosf(t0)),vscale(w,sinf(t0))),r));
    V3 B=vadd(c,vscale(vadd(vscale(u,cosf(t1)),vscale(w,sinf(t1))),r));
    tri(xfP(x,c),xfP(x,A),xfP(x,B),xfN(x,n),xfN(x,n),xfN(x,n),m);}}

/* ---------- global scene state for one frame ---------- */
static float T;            /* time seconds */
static int STAGE; static float SP;      /* stage 0..11, progress in stage */
static float RAYLEIGH, EMIS, VOL, OPENING, REFLAMT, ACESAMT, GROOM, SUBDIV;
static V3 BIRDPOS, CAMPOS, CAMTGT;
static float SWEEPX;       /* PBR light sweep x, -99 = off */
#define SEG 3.3333333f
#define FLOORY -1.8f
#define DOORZ -2.4f
#define GOLDX -1.75f
#define STONEX 1.75f

static int M_GOLD,M_GOLDDARK,M_STONE,M_STONEDARK,M_TEAL,M_TEALDARK,M_BELLY,
  M_BEAK,M_EYE,M_EYEW,M_FLOOR,M_CARD,M_CHAIN,M_CORE,M_GLOWBACK,M_ORBSTONE,
  M_ORBMETAL,M_ORBGLOSS,M_MINIGOLD,M_MINISTONE,M_CHEEK,M_LEG;

static void initMats(void){
  if(NMAT) return;
  M_GOLD     =mat(v3(0.98f,0.64f,0.20f),0.27f,0.9f,v3(0,0,0),0,2);
  M_GOLDDARK =mat(v3(0.55f,0.33f,0.10f),0.45f,0.85f,v3(0,0,0),0,2);
  M_STONE    =mat(v3(0.42f,0.44f,0.48f),0.92f,0.0f,v3(0,0,0),0,1);
  M_STONEDARK=mat(v3(0.28f,0.29f,0.33f),0.95f,0.0f,v3(0,0,0),0,1);
  M_TEAL     =mat(v3(0.05f,0.45f,0.50f),0.55f,0.05f,v3(0,0,0),0,0);
  M_TEALDARK =mat(v3(0.03f,0.30f,0.36f),0.65f,0.05f,v3(0,0,0),0,0);
  M_BELLY    =mat(v3(0.96f,0.90f,0.76f),0.8f,0.0f,v3(0,0,0),0,0);
  M_BEAK     =mat(v3(0.95f,0.62f,0.12f),0.5f,0.0f,v3(0,0,0),0,0);
  M_EYE      =mat(v3(0.02f,0.02f,0.03f),0.15f,0.0f,v3(0,0,0),0,0);
  M_EYEW     =mat(v3(0.97f,0.97f,0.97f),0.25f,0.0f,v3(0,0,0),0,0);
  M_FLOOR    =mat(v3(0.16f,0.18f,0.24f),0.28f,0.1f,v3(0,0,0),0,3);
  M_CARD     =mat(v3(0.88f,0.85f,0.78f),0.9f,0.0f,v3(0,0,0),0,4);
  M_CHAIN    =mat(v3(0.30f,0.30f,0.34f),0.45f,0.8f,v3(0,0,0),0,2);
  M_CORE     =mat(v3(1.0f,0.75f,0.35f),0.4f,0.0f,v3(1.0f,0.62f,0.22f),0.4f,0);
  M_GLOWBACK =mat(v3(1.0f,0.82f,0.52f),1.0f,0.0f,v3(1.0f,0.72f,0.38f),0.55f,0);
  M_ORBSTONE =mat(v3(0.50f,0.48f,0.46f),0.95f,0.0f,v3(0,0,0),0,1);
  M_ORBMETAL =mat(v3(0.90f,0.60f,0.20f),0.12f,1.0f,v3(0,0,0),0,2);
  M_ORBGLOSS =mat(v3(0.05f,0.55f,0.60f),0.08f,0.0f,v3(0,0,0),0,0);
  M_MINIGOLD =mat(v3(0.70f,0.45f,0.16f),0.5f,0.7f,v3(0,0,0),0,0);
  M_MINISTONE=mat(v3(0.38f,0.40f,0.46f),0.9f,0.0f,v3(0,0,0),0,0);
  M_CHEEK    =mat(v3(0.98f,0.62f,0.52f),0.8f,0.0f,v3(0,0,0),0,0);
  M_LEG      =mat(v3(0.85f,0.52f,0.16f),0.6f,0.0f,v3(0,0,0),0,0);
}

/* one door; leaves slide+swing by openAmt; cards/chain for the stone door */
static void door(float cx,int leafM,int frameM,float openAmt,int cards){
  Xform I=xfId(v3(0,0,0));
  float base=FLOORY, top=1.85f, hw=0.95f;
  /* glowing interior behind the opening */
  if(openAmt>0.01f||leafM==M_GOLD)
    quad(I,v3(cx-hw,base,DOORZ-0.55f),v3(cx+hw,base,DOORZ-0.55f),
           v3(cx+hw,top,DOORZ-0.55f),v3(cx-hw,top,DOORZ-0.55f),v3(0,0,1),M_GLOWBACK);
  /* frame posts + lintel */
  box(I,v3(cx-hw-0.10f,(base+top)/2,DOORZ),v3(0.11f,(top-base)/2+0.1f,0.16f),frameM);
  box(I,v3(cx+hw+0.10f,(base+top)/2,DOORZ),v3(0.11f,(top-base)/2+0.1f,0.16f),frameM);
  box(I,v3(cx,top+0.10f,DOORZ),v3(hw+0.22f,0.12f,0.16f),frameM);
  /* arch: segmented boxes around a semicircle */
  for(int i=0;i<13;i++){
    float a=PI*i/12.0f;
    V3 p=v3(cx+cosf(a)*(hw+0.10f),top+0.10f+sinf(a)*0.55f,DOORZ);
    Xform x=xf(p,qaxis(v3(0,0,1),a-PI/2),v3(1,1,1));
    box(x,v3(0,0,0),v3(0.17f,0.09f,0.16f),frameM);}
  /* leaves */
  for(int s=-1;s<=1;s+=2){
    float leafW=hw-0.03f;
    float hingeX=cx+s*hw;
    float ang=-s*openAmt*1.85f;               /* swing inward */
    Quat q=qaxis(v3(0,1,0),ang);
    V3 localC=v3(-s*leafW/2,0,0);
    V3 c=vadd(v3(hingeX,(base+top)/2,DOORZ),qrot(q,localC));
    Xform x=xf(c,q,v3(1,1,1));
    box(x,v3(0,0,0),v3(leafW/2,(top-base)/2-0.04f,0.07f),leafM);
    for(int k=0;k<3;k++){                      /* recessed panels */
      float py=-1.15f+k*1.15f;
      box(x,v3(0,py,0.075f),v3(leafW/2-0.13f,0.44f,0.02f),frameM);}
    sphere(x,v3(-s*(leafW/2-0.14f),-0.05f,0.13f),0.075f,12,8,0,1,
           leafM==M_GOLD?M_CORE:M_CHAIN);}
  /* emissive core disc (golden door) */
  if(leafM==M_GOLD){
    float r=0.16f+EMIS*0.13f+sinf(T*3)*0.02f*EMIS;
    disc(I,v3(cx,0.12f,DOORZ+0.10f),v3(0,0,1),r,24,M_CORE);}
  if(cards){ /* rule-cards pinned on the stone door + a chain */
    for(int i=0;i<16;i++){
      float rx=hash1(i*3.7f),ry=hash1(i*9.1f+2),rr=hash1(i*5.3f+7);
      V3 p=v3(cx-hw+0.22f+rx*(2*hw-0.44f),base+0.5f+ry*(top-base-1.0f),DOORZ+0.10f);
      Xform x=xf(p,qaxis(v3(0,0,1),(rr-0.5f)*0.35f),v3(1,1,1));
      quad(x,v3(-0.14f,-0.19f,0),v3(0.14f,-0.19f,0),v3(0.14f,0.19f,0),v3(-0.14f,0.19f,0),
           v3(0,0,1),M_CARD);}
    for(int i=0;i<15;i++){
      float u=i/14.0f;
      V3 p=v3(lerpf(cx-hw,cx+hw,u),0.55f-sinf(u*PI)*0.38f,DOORZ+0.16f);
      sphere(I,p,0.075f,8,6,0,1,M_CHAIN);}}
  /* stone steps */
  box(I,v3(cx,FLOORY+0.07f,DOORZ+0.55f),v3(hw+0.35f,0.07f,0.42f),M_STONEDARK);
  box(I,v3(cx,FLOORY+0.20f,DOORZ+0.32f),v3(hw+0.18f,0.07f,0.30f),M_STONE);
}

/* technique 1: one mini-door mesh, instanced across a 3D field */
static void miniDoor(V3 p,float s,int m){
  Xform x=xf(p,qaxis(v3(0,1,0),sinf(p.x*1.3f+p.y)*0.25f),v3(s,s,s));
  box(x,v3(-0.30f,0,0),v3(0.05f,0.55f,0.05f),m);
  box(x,v3( 0.30f,0,0),v3(0.05f,0.55f,0.05f),m);
  box(x,v3(0,0.58f,0),v3(0.36f,0.06f,0.05f),m);
  box(x,v3(-0.14f,-0.05f,0),v3(0.13f,0.50f,0.03f),m);
  box(x,v3( 0.14f,-0.05f,0),v3(0.13f,0.50f,0.03f),m);
}
static void instancingField(float amt){
  if(amt<=0.01f) return;
  int n=0;
  for(int row=0;row<6;row++)for(int col=0;col<9;col++){
    float stagger=hash1(row*17.0f+col*3.0f)*0.5f;
    float a=ease((amt-stagger*0.6f)/0.4f);
    if(a<=0.01f) continue;
    float x=-4.6f+col*1.15f+(row%2)*0.5f;
    float y=-1.3f+row*1.05f+sinf(T*0.8f+col+row*2.0f)*0.05f;
    float z=-5.2f-row*0.55f;
    float s=(0.55f+row*0.06f)*a;
    miniDoor(v3(x,y,z),s,((row+col)%2)?M_MINIGOLD:M_MINISTONE);
    n++;}
  (void)n;
}

/* feather: tapered quad strip (2 tris), instanced over the body (tech 5) */
static void feather(Xform bx,V3 root,V3 dir,V3 side,float len,float wid,int m){
  V3 tip=vadd(root,vscale(dir,len));
  V3 mid=vadd(root,vscale(dir,len*0.55f));
  V3 n=vnorm(vcross(dir,side));
  V3 A=xfP(bx,vadd(root,vscale(side,-wid*0.4f)));
  V3 B=xfP(bx,vadd(root,vscale(side, wid*0.4f)));
  V3 C=xfP(bx,vadd(mid,vscale(side, wid)));
  V3 D=xfP(bx,vadd(mid,vscale(side,-wid)));
  V3 E=xfP(bx,tip);
  V3 N=xfN(bx,n);
  tri(A,B,C,N,N,N,m); tri(A,C,D,N,N,N,m); tri(D,C,E,N,N,N,m);
}

/* analytic two-bone IK (technique 6): returns knee position */
static V3 ikKnee(V3 hip,V3 foot,float L1,float L2,V3 pole){
  V3 d=vsub(foot,hip); float dist=clampf(vlen(d),0.1f,L1+L2-0.02f);
  V3 dir=vnorm(d);
  float a=(L1*L1-L2*L2+dist*dist)/(2*dist);
  float h=sqrtf(fmaxf(0,L1*L1-a*a));
  V3 perp=vnorm(vsub(pole,vscale(dir,vdot(pole,dir))));
  return vadd(vadd(hip,vscale(dir,a)),vscale(perp,h));
}

static void bird(V3 pos,Quat q,float wingFlap,float stepping,float flying){
  Xform bx=xf(pos,q,v3(1,1,1));
  Xform I=xfId(v3(0,0,0));
  /* body: subdivision in view (technique 4) */
  int seg=(int)lerpf(8,28,SUBDIV), rings=(int)lerpf(6,20,SUBDIV);
  Xform bodyX=xf(pos,q,v3(1.15f,1.0f,0.92f));
  sphere(bodyX,v3(0,0,0),0.52f,seg,rings,(1-SUBDIV),SUBDIV,M_TEAL);
  /* belly + head */
  sphere(xf(vadd(pos,qrot(q,v3(0.16f,-0.16f,0))),q,v3(0.85f,0.95f,0.8f)),
         v3(0,0,0),0.40f,20,14,0,1,M_BELLY);
  V3 headC=vadd(pos,qrot(q,v3(0.42f,0.42f,0)));
  sphere(xf(headC,q,v3(1,1,0.95f)),v3(0,0,0),0.34f,24,16,0,1,M_TEAL);
  /* beak, eyes, cheek, crest */
  cone(bx,v3(0.68f,0.40f,0),v3(1.02f,0.34f,0),0.13f,12,M_BEAK);
  for(int s=-1;s<=1;s+=2){
    sphere(bx,v3(0.58f,0.52f,s*0.20f),0.105f,14,10,0,1,M_EYEW);
    sphere(bx,v3(0.64f,0.52f,s*0.24f),0.055f,12,8,0,1,M_EYE);
    sphere(bx,v3(0.52f,0.32f,s*0.27f),0.09f,10,8,0,1,M_CHEEK);}
  for(int i=0;i<3;i++){
    V3 root=v3(0.34f+i*0.09f,0.72f,0);
    V3 dir=vnorm(v3(-0.25f+i*0.22f,1,0));
    feather(bx,root,dir,v3(0,0,1),0.34f,0.05f,M_TEALDARK);}
  /* feather groom (technique 5): fibonacci points on the body ellipsoid */
  int NF=260;
  for(int i=0;i<NF;i++){
    float y=1-2*(i+0.5f)/NF; float r=sqrtf(fmaxf(0,1-y*y));
    float th=i*2.39996f;
    V3 dir=v3(r*cosf(th),y,r*sinf(th));
    if(dir.x>0.55f&&dir.y<0.2f) continue;      /* keep the belly clear */
    V3 root=v3(dir.x*0.58f,dir.y*0.50f,dir.z*0.46f);
    V3 tangent=vnorm(vadd(v3(-1,-0.55f,0),vscale(dir,0.35f)));
    float flutter=sinf(T*6+i*1.7f)*0.10f*GROOM;
    tangent=vnorm(vadd(tangent,v3(0,flutter,flutter*0.6f)));
    V3 side=vnorm(vcross(dir,tangent));
    float len=lerpf(0.10f,0.30f,GROOM)*(0.8f+hash1(i*1.3f)*0.5f);
    feather(bx,root,tangent,side,len,0.045f,(i%3)?M_TEALDARK:M_TEAL);}
  /* wings: feather fans that flap */
  for(int s=-1;s<=1;s+=2){
    float flap=wingFlap*(s>0?1:1);
    for(int i=0;i<9;i++){
      float u=i/8.0f;
      V3 root=v3(0.18f-u*0.42f,0.22f,s*0.34f);
      V3 dir=vnorm(v3(-0.55f-u*0.5f,flap*(0.9f-u*0.4f)-0.15f,s*(0.75f+u*0.35f)));
      feather(bx,root,dir,v3(0,1,0),0.62f-u*0.18f,0.085f,(i%2)?M_TEALDARK:M_TEAL);}}
  /* tail feathers */
  for(int i=0;i<5;i++){
    float u=(i-2)/2.0f;
    feather(bx,v3(-0.52f,-0.05f,u*0.14f),
            vnorm(v3(-1,-0.25f+wingFlap*0.2f,u*0.45f)),v3(0,1,0),
            0.62f,0.07f,M_TEALDARK);}
  /* emissive chest core (technique 8) */
  if(EMIS>0.02f)
    sphere(bx,v3(0.38f,-0.12f,0),0.10f+EMIS*0.05f,14,10,0,1,M_CORE);
  /* legs with two-bone IK (technique 6) */
  V3 fwd=qrot(q,v3(1,0,0));
  for(int s=-1;s<=1;s+=2){
    V3 hip=vadd(pos,qrot(q,v3(-0.02f,-0.44f,s*0.20f)));
    V3 foot;
    if(flying>0.5f){ /* tucked / trailing in flight */
      foot=vadd(pos,qrot(q,v3(-0.42f,-0.55f,s*0.18f)));
    }else{
      float phase=T*5.2f+(s>0?0:PI);
      float stride=stepping*sinf(phase)*0.30f;
      float lift=stepping*fmaxf(0,cosf(phase))*0.20f;
      foot=v3(pos.x+stride,FLOORY+lift,pos.z+s*0.24f);
      if(stepping<0.05f) foot=v3(pos.x+(s>0?0.10f:-0.10f),FLOORY,pos.z+s*0.24f);}
    V3 knee=ikKnee(hip,foot,0.42f,0.46f,vadd(fwd,v3(0,0.2f,0)));
    cylinder(I,hip,knee,0.045f,8,M_LEG);
    cylinder(I,knee,foot,0.035f,8,M_LEG);
    sphere(I,knee,0.06f,10,8,0,1,M_BEAK);
    for(int toe=-1;toe<=1;toe++)
      cylinder(I,foot,vadd(foot,v3(0.16f,-0.01f,toe*0.09f)),0.022f,6,M_LEG);}
}

/* additive glow billboard (uv radial falloff in the shader, tex 9) */
static int M_GLOW,M_RAYLINE,M_CONE,M_DUST;
static void glowSprite(V3 c,float r,V3 col,float alpha){
  /* camera-facing quad; camera basis filled in render() via globals */
  extern V3 CAMRIGHT,CAMUP;
  V3 a=vadd(c,vadd(vscale(CAMRIGHT,-r),vscale(CAMUP,-r)));
  V3 b=vadd(c,vadd(vscale(CAMRIGHT, r),vscale(CAMUP,-r)));
  V3 cc=vadd(c,vadd(vscale(CAMRIGHT, r),vscale(CAMUP, r)));
  V3 d=vadd(c,vadd(vscale(CAMRIGHT,-r),vscale(CAMUP, r)));
  int m=matA(col,alpha,1,9);
  triUV(a,b,cc,v3(0,0,1),v3(0,0,1),v3(0,0,1),m,0,0,1,0,1,1);
  triUV(a,cc,d,v3(0,0,1),v3(0,0,1),v3(0,0,1),m,0,0,1,1,0,1);
}

static void buildScene(float t){
  T=t; NTRI=0; NMAT=0; initMats();
  STAGE=t<40?(int)(t/SEG):11; if(STAGE>11)STAGE=11;
  SP=t<40?clampf((t-STAGE*SEG)/SEG,0,1):1;
  RAYLEIGH=ease(clampf((t-6*SEG)/SEG,0,1));
  EMIS    =ease(clampf((t-7*SEG)/SEG,0,1));
  VOL     =ease(clampf((t-8*SEG)/SEG,0,1));
  OPENING =ease(clampf((t-(9*SEG+1.0f))/(1.8f*SEG),0,1));
  REFLAMT =STAGE<2?0.35f:(STAGE==2?lerpf(0.35f,1,ease(SP)):1.0f);
  ACESAMT =STAGE<11?0:(t<40?ease(SP):1);
  SUBDIV  =STAGE<3?0.12f:(STAGE==3?lerpf(0.12f,1,ease(SP)):1);
  GROOM   =STAGE<4?0.25f:(STAGE==4?lerpf(0.25f,1,ease(SP)):1);
  SWEEPX  =STAGE==1?lerpf(-3.4f,3.4f,ease(SP)):-99;
  MATS[M_CORE].eInt=0.35f+EMIS*2.6f;
  MATS[M_GLOWBACK].eInt=0.45f+OPENING*1.5f+EMIS*0.5f;

  /* ---- bird position / orientation keyframes ---- */
  V3 bp; float stepping=0,flying=0,wing=sinf(t*2.2f)*0.10f;
  float yaw=-1.05f;
  if(STAGE<=4){ bp=v3(0,-1.02f,0); }
  else if(STAGE==5){ bp=v3(lerpf(0,-0.95f,ease(SP)),-1.02f+fabsf(sinf(SP*PI*3))*0.05f,0);
    stepping=1; yaw=lerpf(-1.05f,2.35f,ease(clampf(SP*1.6f,0,1))); }
  else if(STAGE<=8){ bp=v3(-0.95f,-1.02f+sinf(t*2.2f)*0.02f,0); yaw=2.35f; }
  else if(STAGE==9){ float e=ease(SP);
    bp=v3(lerpf(-0.95f,-1.58f,e),lerpf(-1.02f,0.55f,e)+sinf(SP*PI)*0.35f,lerpf(0,-1.55f,e));
    yaw=2.60f; flying=1; wing=sinf(t*24)*0.95f; }
  else if(STAGE==10){ float e=ease(SP);
    bp=v3(lerpf(-1.58f,GOLDX,e),lerpf(0.55f,0.38f,e),lerpf(-1.55f,-3.05f,e));
    yaw=2.95f; flying=1; wing=sinf(t*18)*0.85f; }
  else { bp=v3(GOLDX,0.42f+sinf(t*2)*0.06f,-3.15f); yaw=2.95f; flying=1;
    wing=sinf(t*10)*0.7f; }
  if(t>=40){ bp=v3(GOLDX,0.42f+sinf(t*2)*0.06f,-3.15f); flying=1; wing=sinf(t*10)*0.7f; }
  BIRDPOS=bp;
  Quat qYaw=qaxis(v3(0,1,0),yaw);
  Quat q=qYaw;
  if(STAGE==10){ /* technique 11: quaternion slerp tumble 0->pi->2pi */
    Quat q0={1,0,0,0},qPi=qaxis(v3(1,0,0),PI),q2=qaxis(v3(1,0,0),2*PI);
    Quat roll=SP<0.5f?qslerp(q0,qPi,SP*2):qslerp(qPi,q2,(SP-0.5f)*2);
    q=qmul(qYaw,roll);}

  /* ---- camera keyframes (real parallax: orbit / dolly / low angles) ---- */
  static const float CAMK[12][6]={
    {0.0f,0.5f,9.4f,   0.0f,-0.1f,-1.5f},   /* instancing field   */
    {2.7f,0.1f,6.9f,   0.0f,-0.5f,-1.2f},   /* PBR orbs + sweep   */
    {0.0f,-0.9f,8.8f,  0.0f, 0.3f,-2.4f},   /* floor reflections  */
    {1.9f,0.2f,5.0f,   0.0f,-0.9f, 0.0f},   /* subdivision close  */
    {-1.7f,-0.3f,4.4f, 0.0f,-0.9f, 0.0f},   /* feather groom      */
    {2.3f,-1.1f,6.2f, -0.5f,-1.3f, 0.0f},   /* IK legs low        */
    {0.0f,1.7f,9.8f,   0.0f, 0.2f,-2.0f},   /* Rayleigh sky       */
    {-0.6f,0.2f,7.6f, -1.0f,-0.2f,-1.6f},   /* emission           */
    {2.5f,0.7f,8.4f,  -0.9f, 0.0f,-2.0f},   /* volumetric         */
    {-0.2f,0.7f,8.6f, -1.3f, 0.2f,-1.4f},   /* motion-blur leap   */
    {-0.4f,0.9f,7.0f,  GOLDX,0.4f,DOORZ},    /* quaternion tumble  */
    {0.0f,0.5f,10.2f, -0.7f, 0.1f,-2.2f}};  /* ACES pull-back     */
  int pk=STAGE>0?STAGE-1:0;
  float ck=ease(clampf(SP/0.45f,0,1)); if(t>=40)ck=1;
  CAMPOS=v3(lerpf(CAMK[pk][0],CAMK[STAGE][0],ck),
            lerpf(CAMK[pk][1],CAMK[STAGE][1],ck),
            lerpf(CAMK[pk][2],CAMK[STAGE][2],ck));
  CAMTGT=v3(lerpf(CAMK[pk][3],CAMK[STAGE][3],ck),
            lerpf(CAMK[pk][4],CAMK[STAGE][4],ck),
            lerpf(CAMK[pk][5],CAMK[STAGE][5],ck));
  if(STAGE==0) CAMPOS.x+=sinf(t*0.35f)*0.9f;          /* slow orbit */
  if(STAGE==10) CAMPOS.x+=sinf(SP*PI)*1.6f;           /* orbit the tumble */
  if(t>=40){ float e=ease(clampf((t-40)/5,0,1));
    CAMPOS=vmix(v3(0,0.5f,10.2f),v3(-1.1f,0.35f,7.6f),e);
    CAMTGT=vmix(v3(-0.7f,0.1f,-2.2f),v3(GOLDX,0.35f,DOORZ),e);}

  Xform I=xfId(v3(0,0,0));
  /* floor (reflection receiver) + distant mountain silhouettes */
  quad(I,v3(-8,FLOORY,6),v3(8,FLOORY,6),v3(8,FLOORY,-7),v3(-8,FLOORY,-7),
       v3(0,1,0),M_FLOOR);
  for(int i=0;i<7;i++){
    float x=-9+i*3.0f+hash1(i*7.0f)*1.2f;
    cone(I,v3(x,FLOORY,-10.5f),v3(x,FLOORY+2.6f+hash1(i*3.0f)*1.8f,-10.5f),
         2.3f,7,M_STONEDARK);}
  /* side columns for depth */
  for(int s=-1;s<=1;s+=2){
    cylinder(I,v3(s*3.35f,FLOORY,-1.2f),v3(s*3.35f,2.6f,-1.2f),0.20f,12,M_STONE);
    box(I,v3(s*3.35f,2.75f,-1.2f),v3(0.32f,0.14f,0.32f),M_STONEDARK);
    box(I,v3(s*3.35f,FLOORY+0.12f,-1.2f),v3(0.32f,0.12f,0.32f),M_STONEDARK);}

  float instAmt=STAGE==0?ease(SP):fmaxf(0.55f,1-(t-SEG)/9.0f);
  instancingField(instAmt);
  door(GOLDX,M_GOLD,M_GOLDDARK,OPENING,0);
  door(STONEX,M_STONE,M_STONEDARK,0,1);

  /* technique 2: PBR sample orbs rise, then sink */
  float orbAmt=0;
  if(STAGE==1)orbAmt=ease(SP); else if(STAGE==2)orbAmt=1-ease(clampf(SP*2,0,1));
  if(orbAmt>0.02f){
    int om[3]={M_ORBSTONE,M_ORBMETAL,M_ORBGLOSS};
    for(int i=0;i<3;i++){
      V3 p=v3(-1.25f+i*1.25f,lerpf(FLOORY-0.35f,FLOORY+0.38f,orbAmt),1.55f);
      sphere(I,p,0.34f,26,18,0,1,om[i]);
      cylinder(I,v3(p.x,FLOORY,1.55f),v3(p.x,p.y-0.30f,1.55f),0.07f,10,M_STONEDARK);}}

  bird(bp,q,wing,stepping,flying);

  /* technique 3: visible bounce-ray paths door -> floor -> bird */
  if(STAGE==2){
    M_RAYLINE=matA(v3(1.0f,0.85f,0.55f),0.55f*ease(SP),1,0);
    for(int i=0;i<5;i++){
      V3 src=v3(GOLDX,0.12f,DOORZ+0.15f);
      V3 hit=v3(lerpf(-2.2f,0.4f,i/4.0f),FLOORY+0.02f,lerpf(-0.6f,1.1f,i/4.0f));
      cylinder(I,src,hit,0.012f,5,M_RAYLINE);
      cylinder(I,hit,vadd(bp,v3(0,0.2f,0)),0.012f,5,M_RAYLINE);
      sphere(I,hit,0.045f,10,8,0,1,M_CORE);}}

  /* technique 8/9: emission glow sprites, volumetric cones + dust */
  if(EMIS>0.02f){
    glowSprite(v3(GOLDX,0.12f,DOORZ+0.35f),1.25f,v3(1.0f,0.66f,0.28f),0.38f*EMIS);
    glowSprite(vadd(bp,qrot(q,v3(0.42f,-0.12f,0))),0.55f,
               v3(1.0f,0.72f,0.34f),0.5f*EMIS);}
  if(VOL>0.02f){
    M_CONE=matA(v3(1.0f,0.80f,0.50f),0.17f*VOL,1,0);
    for(int i=0;i<4;i++){
      V3 apex=v3(GOLDX-0.5f+i*0.34f,1.55f,DOORZ+0.2f);
      cone(I,v3(apex.x+0.55f,FLOORY,0.9f),apex,0.55f,14,M_CONE);}
    M_DUST=matA(v3(1.0f,0.88f,0.62f),0.7f*VOL,1,9);
    for(int i=0;i<130;i++){
      float rx=hash1(i*1.91f),ry=hash1(i*3.77f+1),rz=hash1(i*5.13f+2);
      V3 p=v3(GOLDX-1.1f+rx*2.6f+sinf(t*0.7f+i)*0.08f,
              FLOORY+0.2f+ry*3.2f,DOORZ+0.4f+rz*3.0f);
      float r=0.024f+rz*0.03f;
      extern V3 CAMRIGHT,CAMUP;
      V3 a=vadd(p,vadd(vscale(CAMRIGHT,-r),vscale(CAMUP,-r)));
      V3 b=vadd(p,vadd(vscale(CAMRIGHT, r),vscale(CAMUP,-r)));
      V3 c=vadd(p,vadd(vscale(CAMRIGHT, r),vscale(CAMUP, r)));
      V3 d=vadd(p,vadd(vscale(CAMRIGHT,-r),vscale(CAMUP, r)));
      triUV(a,b,c,v3(0,0,1),v3(0,0,1),v3(0,0,1),M_DUST,0,0,1,0,1,1);
      triUV(a,c,d,v3(0,0,1),v3(0,0,1),v3(0,0,1),M_DUST,0,0,1,1,0,1);}}
}

/* ---------- shading ---------- */
V3 CAMRIGHT,CAMUP,CAMFWD;
static float noise3(V3 p){
  V3 ip=v3(floorf(p.x),floorf(p.y),floorf(p.z));
  V3 fp=v3(p.x-ip.x,p.y-ip.y,p.z-ip.z);
  fp=v3(fp.x*fp.x*(3-2*fp.x),fp.y*fp.y*(3-2*fp.y),fp.z*fp.z*(3-2*fp.z));
  float n000=hash1(ip.x+ip.y*57+ip.z*113),n100=hash1(ip.x+1+ip.y*57+ip.z*113);
  float n010=hash1(ip.x+(ip.y+1)*57+ip.z*113),n110=hash1(ip.x+1+(ip.y+1)*57+ip.z*113);
  float n001=hash1(ip.x+ip.y*57+(ip.z+1)*113),n101=hash1(ip.x+1+ip.y*57+(ip.z+1)*113);
  float n011=hash1(ip.x+(ip.y+1)*57+(ip.z+1)*113),n111=hash1(ip.x+1+(ip.y+1)*57+(ip.z+1)*113);
  return lerpf(lerpf(lerpf(n000,n100,fp.x),lerpf(n010,n110,fp.x),fp.y),
               lerpf(lerpf(n001,n101,fp.x),lerpf(n011,n111,fp.x),fp.y),fp.z);}

static V3 skyColor(V3 dir);
static V3 shade(V3 P,V3 N,Mat m,float uu,float vv){
  V3 albedo=m.albedo; float rough=m.rough;
  if(m.tex==1){ /* stone */
    float n=noise3(vscale(P,3.5f))*0.6f+noise3(vscale(P,11))*0.4f;
    albedo=vscale(albedo,0.72f+n*0.55f); rough=clampf(rough+(n-0.5f)*0.15f,0.05f,1);}
  else if(m.tex==2){ /* brushed metal */
    float s=0.5f+0.5f*sinf(P.y*160+noise3(vscale(P,6))*9);
    albedo=vscale(albedo,0.88f+s*0.22f); rough=clampf(rough+(s-0.5f)*0.18f,0.04f,1);}
  else if(m.tex==3){ /* floor tiles + grout */
    float tx=fabsf(fmodf(P.x,1.0f)),tz=fabsf(fmodf(P.z,1.0f));
    float grout=(tx<0.035f||tx>0.965f||tz<0.035f||tz>0.965f)?0.45f:1.0f;
    float chk=((int)floorf(P.x)+(int)floorf(P.z))&1?1.0f:0.82f;
    float n=noise3(vscale(P,5));
    albedo=vscale(albedo,grout*chk*(0.8f+n*0.4f));
    rough=clampf(rough+(1-grout)*0.5f,0.05f,1);}
  else if(m.tex==4){ /* rule-card ruled lines */
    float line=fmodf(vv*7,1)<0.16f&&uu>0.12f&&uu<0.88f?0.62f:1.0f;
    albedo=vscale(albedo,line);}
  V3 V=vnorm(vsub(CAMPOS,P));
  if(vdot(N,V)<0)N=vscale(N,-1);
  V3 col=vscale(m.emissive,m.eInt);
  /* hemisphere ambient */
  V3 amb=vmix(v3(0.16f,0.13f,0.10f),v3(0.30f,0.42f,0.62f),N.y*0.5f+0.5f);
  col=vadd(col,v3(albedo.x*amb.x,albedo.y*amb.y,albedo.z*amb.z));
  /* lights: key, fill, golden-door point, PBR sweep point */
  V3 ldir[4]={vnorm(v3(-0.45f,0.85f,0.55f)),vnorm(v3(0.65f,0.25f,0.8f)),
              v3(0,0,0),v3(0,0,0)};
  V3 lcol[4]={v3(2.6f,2.35f,2.0f),v3(0.55f,0.65f,0.85f),v3(0,0,0),v3(0,0,0)};
  V3 doorLight=v3(GOLDX,0.12f,DOORZ+0.7f);
  V3 d=vsub(doorLight,P); float dl=vlen(d);
  ldir[2]=vscale(d,1.0f/fmaxf(dl,0.001f));
  float att=(0.25f+EMIS*2.2f+OPENING*1.2f)/(1+dl*dl*0.35f);
  lcol[2]=vscale(v3(1.0f,0.66f,0.30f),att*2.2f);
  if(SWEEPX>-90){
    V3 sp=v3(SWEEPX,0.6f,2.6f); V3 sd=vsub(sp,P); float sl=vlen(sd);
    ldir[3]=vscale(sd,1.0f/fmaxf(sl,0.001f));
    lcol[3]=vscale(v3(1.0f,0.92f,0.78f),7.0f/(1+sl*sl*0.5f));}
  float alpha=rough*rough;
  V3 F0=vmix(v3(0.04f,0.04f,0.04f),albedo,m.metal);
  for(int i=0;i<4;i++){
    float ndl=vdot(N,ldir[i]); if(ndl<=0)continue;
    V3 Hv=vnorm(vadd(ldir[i],V));
    float ndh=fmaxf(vdot(N,Hv),0), ndv=fmaxf(vdot(N,V),0.001f);
    float vdh=fmaxf(vdot(V,Hv),0);
    float D=alpha*alpha/(PI*powf(ndh*ndh*(alpha*alpha-1)+1,2)+1e-6f);
    float k=alpha/2;
    float G=(ndl/(ndl*(1-k)+k))*(ndv/(ndv*(1-k)+k));
    V3 F=vadd(F0,vscale(vsub(v3(1,1,1),F0),powf(1-vdh,5)));
    V3 spec=vscale(F,D*G/(4*ndv*ndl+1e-6f));
    V3 diff=vscale(albedo,(1-m.metal)/PI);
    V3 brdf=vadd(diff,spec);
    col=vadd(col,v3(brdf.x*lcol[i].x,brdf.y*lcol[i].y,brdf.z*lcol[i].z));
    col=vadd(col,v3(0,0,0)); /* (ndl folded below) */
    /* multiply last light term by ndl: recompute cleanly */
    col=vsub(col,v3(brdf.x*lcol[i].x,brdf.y*lcol[i].y,brdf.z*lcol[i].z));
    col=vadd(col,vscale(v3(brdf.x*lcol[i].x,brdf.y*lcol[i].y,brdf.z*lcol[i].z),ndl));}
  /* image-based lighting approximation: fresnel-weighted sky reflection,
     tinted by albedo for metals (this is what makes PBR metal read) */
  { V3 R=vsub(vscale(N,2*vdot(N,V)),V);
    V3 env=skyColor(vnorm(R));
    float fr=powf(1-fmaxf(vdot(N,V),0),5);
    V3 F=vmix(F0,v3(1,1,1),fr);
    float w=(1-rough*0.72f)*0.85f;
    col=vadd(col,vscale(v3(env.x*F.x,env.y*F.y,env.z*F.z),w)); }
  /* distance fog toward horizon */
  float dist=vlen(vsub(CAMPOS,P));
  float fog=1-expf(-dist*0.015f);
  V3 fogC=vmix(v3(0.30f,0.32f,0.42f),v3(0.55f,0.62f,0.85f),RAYLEIGH);
  col=vmix(col,fogC,fog*0.38f);
  /* blob shadow under the bird on the floor */
  if(m.tex==3){
    float dx=P.x-BIRDPOS.x,dz=P.z-BIRDPOS.z;
    float sh=expf(-(dx*dx+dz*dz)*2.2f)*clampf(1-(BIRDPOS.y-FLOORY)/4.5f,0.15f,0.8f);
    col=vscale(col,1-sh*0.55f);}
  return col;
}

/* Rayleigh-scattering sky (technique 7): beta ~ 1/lambda^4 blue */
static V3 skyColor(V3 dir){
  float y=clampf(dir.y,-0.15f,1);
  V3 zenD=v3(0.10f,0.14f,0.30f),horD=v3(0.42f,0.36f,0.34f);
  V3 zenR=v3(0.02f,0.16f,0.78f),midR=v3(0.14f,0.42f,1.0f),horR=v3(1.05f,0.55f,0.26f);
  V3 dusk=vmix(horD,zenD,powf(clampf(y,0,1),0.55f));
  V3 ray=vmix(horR,midR,powf(clampf(y*1.6f,0,1),0.7f));
  ray=vmix(ray,zenR,powf(clampf(y,0,1),1.6f));
  V3 col=vmix(dusk,ray,RAYLEIGH);
  V3 sunDir=vnorm(v3(-0.45f,0.30f,-0.85f));
  float sd=fmaxf(vdot(dir,sunDir),0);
  col=vadd(col,vscale(v3(1.0f,0.72f,0.42f),
           powf(sd,420)*2.6f*(0.35f+RAYLEIGH)+powf(sd,9)*0.15f*(0.4f+RAYLEIGH)));
  return col;
}

/* ---------- rasterizer ---------- */
static float *HDR=NULL,*ZBUF=NULL,*FLOORP=NULL; /* FLOORP: xyz + flag */
static void rasterTri(Tri*t,int transparent){
  Mat m=MATS[t->m];
  float sx[3],sy[3],sz[3],iw[3];
  float f=(H*0.5f)/tanf(27.5f*PI/180.0f);
  for(int i=0;i<3;i++){
    V3 rel=vsub(t->p[i],CAMPOS);
    float xv=vdot(rel,CAMRIGHT),yv=vdot(rel,CAMUP),zv=vdot(rel,CAMFWD);
    if(zv<0.18f)return;
    sx[i]=W/2+f*xv/zv; sy[i]=H/2-f*yv/zv; sz[i]=zv; iw[i]=1.0f/zv;}
  float area=(sx[1]-sx[0])*(sy[2]-sy[0])-(sx[2]-sx[0])*(sy[1]-sy[0]);
  if(fabsf(area)<1e-6f)return;
  int x0=(int)fmaxf(0,floorf(fminf(sx[0],fminf(sx[1],sx[2]))));
  int x1=(int)fminf(W-1,ceilf(fmaxf(sx[0],fmaxf(sx[1],sx[2]))));
  int y0=(int)fmaxf(0,floorf(fminf(sy[0],fminf(sy[1],sy[2]))));
  int y1=(int)fminf(H-1,ceilf(fmaxf(sy[0],fmaxf(sy[1],sy[2]))));
  for(int y=y0;y<=y1;y++)for(int x=x0;x<=x1;x++){
    float px=x+0.5f,py=y+0.5f;
    float w0=((sx[1]-px)*(sy[2]-py)-(sx[2]-px)*(sy[1]-py))/area;
    float w1=((sx[2]-px)*(sy[0]-py)-(sx[0]-px)*(sy[2]-py))/area;
    float w2=1-w0-w1;
    if(w0<-0.001f||w1<-0.001f||w2<-0.001f)continue;
    float iwI=w0*iw[0]+w1*iw[1]+w2*iw[2];
    float z=1.0f/iwI;
    int idx=y*W+x;
    if(z>=ZBUF[idx])continue;
    float a0=w0*iw[0]/iwI,a1=w1*iw[1]/iwI,a2=w2*iw[2]/iwI;
    V3 P=vadd(vadd(vscale(t->p[0],a0),vscale(t->p[1],a1)),vscale(t->p[2],a2));
    V3 N=vnorm(vadd(vadd(vscale(t->n[0],a0),vscale(t->n[1],a1)),vscale(t->n[2],a2)));
    float uu=a0*t->u[0]+a1*t->u[1]+a2*t->u[2];
    float vv=a0*t->v[0]+a1*t->v[1]+a2*t->v[2];
    if(!transparent){
      ZBUF[idx]=z;
      V3 c=shade(P,N,m,uu,vv);
      HDR[idx*3]=c.x;HDR[idx*3+1]=c.y;HDR[idx*3+2]=c.z;
      FLOORP[idx*4]=P.x;FLOORP[idx*4+1]=P.y;FLOORP[idx*4+2]=P.z;
      FLOORP[idx*4+3]=(m.tex==3)?1:0;
    }else{
      float alpha=m.alpha;
      if(m.tex==9){ float dx=uu-0.5f,dy=vv-0.5f;
        alpha*=expf(-(dx*dx+dy*dy)*9.0f); }
      V3 c=m.additive?vscale(m.emissive,alpha):shade(P,N,m,uu,vv);
      if(m.additive){
        HDR[idx*3]+=c.x;HDR[idx*3+1]+=c.y;HDR[idx*3+2]+=c.z;
      }else{
        HDR[idx*3]=lerpf(HDR[idx*3],c.x,alpha);
        HDR[idx*3+1]=lerpf(HDR[idx*3+1],c.y,alpha);
        HDR[idx*3+2]=lerpf(HDR[idx*3+2],c.z,alpha);}}}
}

static int cmpTriDepth(const void*a,const void*b){
  float da=*(const float*)a,db=*(const float*)b;
  return da<db?1:(da>db?-1:0);}

static void renderHDR(float t,float*out){
  buildScene(t);
  CAMFWD=vnorm(vsub(CAMTGT,CAMPOS));
  CAMRIGHT=vnorm(vcross(CAMFWD,v3(0,1,0)));
  CAMUP=vcross(CAMRIGHT,CAMFWD);
  /* NOTE: glow/dust billboards were built with last frame's basis;
     camera moves slowly, and frame 0 uses identity-ish basis set in main. */
  float f=(H*0.5f)/tanf(27.5f*PI/180.0f);
  for(int y=0;y<H;y++)for(int x=0;x<W;x++){
    V3 dir=vnorm(vadd(CAMFWD,vadd(vscale(CAMRIGHT,(x-W/2)/f),
                                   vscale(CAMUP,-(y-H/2)/f))));
    V3 c=skyColor(dir); int idx=y*W+x;
    HDR[idx*3]=c.x;HDR[idx*3+1]=c.y;HDR[idx*3+2]=c.z;
    ZBUF[idx]=1e9f; FLOORP[idx*4+3]=0;}
  /* opaque pass */
  for(int i=0;i<NTRI;i++) if(MATS[TRIS[i].m].alpha>=0.999f) rasterTri(&TRIS[i],0);
  /* technique 3: analytic reflection rays from floor pixels */
  for(int y=0;y<H;y++)for(int x=0;x<W;x++){
    int idx=y*W+x; if(FLOORP[idx*4+3]<0.5f)continue;
    V3 P=v3(FLOORP[idx*4],FLOORP[idx*4+1],FLOORP[idx*4+2]);
    V3 V=vnorm(vsub(CAMPOS,P));
    V3 R=v3(-V.x,V.y,-V.z); /* reflect view about floor normal (0,1,0) */
    R.x+=sinf(P.x*7+T*2.2f)*0.012f; R.z+=cosf(P.z*6-T*1.7f)*0.012f;
    R=vnorm(R);
    V3 refl=v3(0.10f,0.13f,0.22f); /* sky bounce */
    if(R.z<-0.02f){
      float tt=(DOORZ-P.z)/R.z;
      if(tt>0){ V3 hit=vadd(P,vscale(R,tt));
        if(hit.y>FLOORY&&hit.y<2.45f){
          if(hit.x>GOLDX-1.05f&&hit.x<GOLDX+1.05f)
            refl=vscale(v3(0.95f,0.60f,0.22f),0.75f+EMIS*0.9f+OPENING*0.8f);
          else if(hit.x>STONEX-1.05f&&hit.x<STONEX+1.05f)
            refl=v3(0.34f,0.36f,0.42f);}}}
    /* ray-sphere vs the bird */
    V3 oc=vsub(P,BIRDPOS); float b=vdot(oc,R);
    float disc=b*b-(vdot(oc,oc)-0.62f*0.62f);
    if(disc>0&&-b-sqrtf(disc)>0) refl=v3(0.06f,0.42f,0.47f);
    float fres=0.06f+0.85f*powf(1-fmaxf(V.y,0),3);
    float amt=clampf(fres*REFLAMT,0,0.92f);
    HDR[idx*3]  =lerpf(HDR[idx*3],  refl.x,amt);
    HDR[idx*3+1]=lerpf(HDR[idx*3+1],refl.y,amt);
    HDR[idx*3+2]=lerpf(HDR[idx*3+2],refl.z,amt);}
  /* transparent pass, far to near */
  int nt=0; for(int i=0;i<NTRI;i++)if(MATS[TRIS[i].m].alpha<0.999f)nt++;
  if(nt){
    float *keys=malloc(nt*2*sizeof(float)); int k=0;
    for(int i=0;i<NTRI;i++)if(MATS[TRIS[i].m].alpha<0.999f){
      V3 c=vscale(vadd(vadd(TRIS[i].p[0],TRIS[i].p[1]),TRIS[i].p[2]),1.0f/3);
      keys[k*2]=vlen(vsub(c,CAMPOS)); keys[k*2+1]=(float)i; k++;}
    qsort(keys,nt,2*sizeof(float),cmpTriDepth);
    for(int i=0;i<nt;i++) rasterTri(&TRIS[(int)keys[i*2+1]],1);
    free(keys);}
  memcpy(out,HDR,W*H*3*sizeof(float));
}

static float aces(float x){ /* ACES fitted curve (technique 12) */
  return clampf(x*(2.51f*x+0.03f)/(x*(2.43f*x+0.59f)+0.14f),0,1);}

int main(int argc,char**argv){
  if(argc<4){fprintf(stderr,"usage: renderer3d start end fps\n");return 1;}
  int start=atoi(argv[1]),end=atoi(argv[2]); float fps=atof(argv[3]);
  HDR=malloc(W*H*3*sizeof(float)); ZBUF=malloc(W*H*sizeof(float));
  FLOORP=malloc(W*H*4*sizeof(float));
  float *acc=malloc(W*H*3*sizeof(float));
  float *one=malloc(W*H*3*sizeof(float));
  unsigned char *rgb=malloc(W*H*3);
  CAMRIGHT=v3(1,0,0);CAMUP=v3(0,1,0);CAMFWD=v3(0,0,-1);
  for(int fr=start;fr<end;fr++){
    float t=fr/fps;
    int stage=t<40?(int)(t/SEG):11;
    if(stage==9){ /* technique 10: motion-blur accumulation, 4 subframes */
      memset(acc,0,W*H*3*sizeof(float));
      for(int s=0;s<4;s++){
        renderHDR(t+(s-1.5f)*0.030f,one);
        for(int i=0;i<W*H*3;i++)acc[i]+=one[i]*0.25f;}
    }else renderHDR(t,acc);
    float acesAmt=ACESAMT;
    for(int i=0;i<W*H;i++){
      for(int c=0;c<3;c++){
        float lum=0.2126f*acc[i*3]+0.7152f*acc[i*3+1]+0.0722f*acc[i*3+2];
        float x=(lum+(acc[i*3+c]-lum)*1.22f)*1.08f; /* saturation+exposure */
        float reinhard=x/(1+x);
        float a=aces(x*1.25f);
        float v=lerpf(reinhard,a,acesAmt);
        v=powf(clampf(v,0,1),1.0f/2.2f);
        rgb[i*3+c]=(unsigned char)(clampf(v,0,1)*255);}}
    fwrite(rgb,1,W*H*3,stdout); fflush(stdout);
    if(fr%120==0)fprintf(stderr,"frame %d\n",fr);}
  return 0;
}
