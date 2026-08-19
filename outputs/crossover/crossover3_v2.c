/* Crossover sweep v2 — log-cost model with an un-eliminable pointer-chase charge.
   Fixes the v1 portability bug where Apple Clang collapsed the synthetic charge loop. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

static double now(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
  return ts.tv_sec+1e-9*ts.tv_nsec; }
static unsigned long long rs=0x243F6A8885A308D3ULL;
static unsigned long long rnd(void){ rs^=rs<<13; rs^=rs>>7; rs^=rs<<17; return rs; }

/* ---- pointer-chase charge: L random-memory hops per charged op ---- */
static int *ring; static int RING; static int cursor; static long long checksum;
static void ring_init(int sz){ RING=sz; ring=malloc(sz*sizeof(int));
  for(int i=0;i<sz;i++) ring[i]=i;
  for(int i=sz-1;i>0;i--){ int j=rnd()%(i+1); int t=ring[i]; ring[i]=ring[j]; ring[j]=t; }
  cursor=0; checksum=0; }
static inline void charge(int L){ int c=cursor;
  for(int j=0;j<L;j++) c=ring[c];
  cursor=c; checksum+=c; }

double run_rebuild(int n, int w, long long *ops){
  int *live=malloc(n*sizeof(int)); char *alive=malloc(n); int *keep=malloc(n*sizeof(int));
  memset(alive,1,n); for(int i=0;i<n;i++) live[i]=i;
  int cnt=n; long long o=0; double t0=now();
  while(cnt>0){
    for(int i=0;i<cnt;i++){ int a=live[i]; o++;
      int c=(a>=w && alive[a-w])?a-w:a; keep[i]=(c!=a); }
    int k=0;
    for(int i=0;i<cnt;i++){ if(keep[i]) live[k++]=live[i]; else alive[live[i]]=0; }
    cnt=k;
  }
  *ops=o; double t=now()-t0; free(live);free(alive);free(keep); return t;
}

double run_forest(int n, int w, int L, long long *ops){
  char *alive=malloc(n);
  int *front=malloc((w+1)*sizeof(int)), *next=malloc((w+1)*sizeof(int));
  memset(alive,1,n); long long o=0; double t0=now();
  for(int a=0;a<n;a++){ o++; if(a<w) alive[a]=0; }
  int fcnt=0;
  for(int a=w;a<2*w && a<n;a++) front[fcnt++]=a;
  while(fcnt>0){
    int ncnt=0;
    for(int i=0;i<fcnt;i++){ int a=front[i]; o++;
      if(L) charge(L);
      alive[a]=0;
      if(a+w<n) next[ncnt++]=a+w; }
    int *tmp=front; front=next; next=tmp; fcnt=ncnt;
  }
  *ops=o; double t=now()-t0; free(alive);free(front);free(next); return t;
}

static double timed_r(int n,int w,long long*o){ double tot=0;int r=0;
  do{ tot+=run_rebuild(n,w,o); r++; }while(tot<0.15&&r<20000); return tot/r; }
static double timed_f(int n,int w,int L,long long*o){ double tot=0;int r=0;
  do{ tot+=run_forest(n,w,L,o); r++; }while(tot<0.15&&r<20000); return tot/r; }

int main(void){
  int n=1<<17, L=17;
  ring_init(n);
  long long o1,o2;
  /* elision guard: charged vs uncharged forest at the same w must differ clearly */
  double f0=timed_f(n,64,0,&o2), fL=timed_f(n,64,L,&o2);
  if(fL < 1.5*f0){ printf("WARNING: charge appears optimized away (fL/f0=%.2f) - results invalid\n", fL/f0); }
  printf("calibration: uncharged forest %.4f ms, charged %.4f ms (x%.1f), per-hop ~%.2f ns\n",
         1e3*f0, 1e3*fL, fL/f0, 1e9*(fL-f0)/((double)o2*L));
  double cr = timed_r(n,64,&o1)/o1;
  double cfL = fL/o2;
  /* exact model: reb(w)=cr*(nR - wR(R-1)/2), R=ceil(n/w); for(w)=cfL*(2n-w) */
  double wm=-1;
  for(int w=2;w<n;w++){
    long long R=(n+w-1)/w;
    double reb=cr*((double)n*R-(double)w*R*(R-1)/2.0);
    double fo=cfL*(2.0*(double)n-(double)w);
    if(reb<=fo){ wm=w; break; } }
  printf("n=%d L=%d  c_r=%.3e  c_fL=%.3e (ratio %.1f)  exact-model w* = %.0f (w*/n=%.4f)\n\n",
         n,L,cr,cfL,cfL/cr,wm,wm/n);
  /* adaptive sweep: 15 log-spaced points around the model prediction, clamped */
  double lo=wm/4, hi=wm*4; if(lo<8) lo=8; if(hi>n/2) hi=n/2;
  printf("%8s %12s %12s %10s\n","w","t_reb(ms)","t_forL(ms)","reb/for");
  double prev_d=0; int prev_w=0; double wobs=-1; int bracket_lo=-1,bracket_hi=-1;
  for(int i=0;i<15;i++){
    int w=(int)(lo*pow(hi/lo,i/14.0));
    double t1=timed_r(n,w,&o1), t2=timed_f(n,w,L,&o2);
    printf("%8d %12.4f %12.4f %10.2f\n", w, 1e3*t1, 1e3*t2, t1/t2);
    double d=t1-t2;
    if(prev_w && prev_d>0 && d<=0 && wobs<0){
      wobs=prev_w*exp((log((double)w/prev_w))*prev_d/(prev_d-d));
      bracket_lo=prev_w; bracket_hi=w; }
    prev_d=d; prev_w=w;
  }
  if(wobs>0)
    printf("\nobserved w* ~ %.0f in [%d,%d] (w*/n=%.4f)   exact-model w* = %.0f (w*/n=%.4f)\n",
           wobs,bracket_lo,bracket_hi,wobs/n,wm,wm/n);
  else
    printf("\nno crossing in sweep range [%d,%d]  (exact-model w* = %.0f)\n",(int)lo,(int)hi,wm);
  fprintf(stderr,"(checksum %lld)\n",checksum);
  return 0;
}
