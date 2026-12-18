// Exact win/loss solver for 2-player Chain Reaction, same rules as index.html.
// Build: gcc -O3 -march=native -o solve tools/solve.c
// Usage: ./solve SIZE [log2 of hash-table entries, default 26 = 1 GB]
// 4x4 result: first player wins (centre opening), ~3.5e8 nodes, ~3.5 min.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

static int S, N;
static int nb[64][4], nbc[64];
static int8_t own[64]; static uint8_t dts[64];

// undo log
static int logIdx[1<<20]; static int8_t logOwn[1<<20]; static uint8_t logDots[1<<20];
static int logTop = 0;
static int touched[64]; static int stamp[64]; static int stampGen = 0;

static long long nodes = 0, cascCap = 0;

static inline void save(int i){ logIdx[logTop]=i; logOwn[logTop]=own[i]; logDots[logTop]=dts[i]; logTop++; }
static void undo(int mark){ while(logTop>mark){ logTop--; own[logIdx[logTop]]=logOwn[logTop]; dts[logIdx[logTop]]=logDots[logTop]; } }

// Apply move; returns 1 ok, 0 illegal (cascade never settles and nobody eliminated)
// Round semantics identical to the original full-board rescan.
static int apply(int p, int idx){
  int opp=0; for(int i=0;i<N;i++) if(own[i]==1-p) opp++;
  save(idx);
  if (own[idx] < 0) { own[idx]=p; dts[idx]=3; } else dts[idx]++;
  if (dts[idx] < 4) return 1;
  int wave[64], wn = 0, cand[64*5], cn;
  wave[wn++] = idx;
  int rounds = 0;
  while (wn) {
    if (++rounds > 20000) {
      cascCap++;
      int a0=0,a1=0; for(int i=0;i<N;i++){ if(own[i]==0)a0++; else if(own[i]==1)a1++; }
      return (a0==0||a1==0);
    }
    // sort wave ascending (small)
    for (int i=1;i<wn;i++){ int v=wave[i],j=i-1; while(j>=0&&wave[j]>v){wave[j+1]=wave[j];j--;} wave[j+1]=v; }
    cn = 0;
    for (int k=0;k<wn;k++){
      int e = wave[k]; save(e);
      int o = own[e];
      int c = nbc[e];
      int d = dts[e] - c;
      if (d <= 0) { dts[e]=0; own[e]=-1; } else dts[e]=d;
      cand[cn++] = e;
      for (int j=0;j<c;j++){ int q=nb[e][j]; save(q); if(own[q]==1-p) opp--; own[q]=o; dts[q]++; cand[cn++]=q; }
      if (opp==0) return 2; // opponent wiped out: game over, mover wins (cascade state irrelevant)
    }
    stampGen++; wn = 0;
    for (int k=0;k<cn;k++){ int q=cand[k]; if (stamp[q]!=stampGen){ stamp[q]=stampGen; if (dts[q]>=4) wave[wn++]=q; } }
  }
  return 1;
}

// ---- transposition table: exact keys (mover-relative), value = mover wins?
typedef struct { uint64_t a, b; } Ent; // b bit 63 = used, bit 62 = win
static Ent *tt; static uint64_t ttMask; static long long ttStored = 0;
static inline void key(int p, uint64_t *ka, uint64_t *kb){
  uint64_t a=0,b=0;
  for (int i=0;i<N;i++){
    int s = own[i]<0 ? 0 : (own[i]==p ? dts[i] : 3+dts[i]);
    if (i<21) a |= (uint64_t)s << (3*i); else b |= (uint64_t)s << (3*(i-21));
  }
  *ka=a; *kb=b;
}
static inline uint64_t mix(uint64_t a, uint64_t b){ uint64_t h=a*0x9E3779B97F4A7C15ULL ^ (b+0x632BE59BD9B4E019ULL); h^=h>>31; h*=0xBF58476D1CE4E5B9ULL; h^=h>>29; return h; }
static int ttProbe(uint64_t a, uint64_t b){
  uint64_t h = mix(a,b) & ttMask;
  for (int k=0;k<8;k++){ Ent *e=&tt[(h+k)&ttMask]; if(!(e->b>>63)) return -1; if(e->a==a && (e->b&((1ULL<<62)-1))==b) return (e->b>>62)&1; }
  return -1;
}
static void ttStore(uint64_t a, uint64_t b, int win){
  uint64_t h = mix(a,b) & ttMask;
  for (int k=0;k<8;k++){ Ent *e=&tt[(h+k)&ttMask]; if(!(e->b>>63)){ e->a=a; e->b=b|(1ULL<<63)|((uint64_t)win<<62); ttStored++; return; } }
  // replace first slot (always-replace)
  Ent *e=&tt[h]; e->a=a; e->b=b|(1ULL<<63)|((uint64_t)win<<62);
}

static int count(int p){ int c=0; for(int i=0;i<N;i++) if(own[i]==p) c++; return c; }

// returns 1 if player p (to move) wins
static int win(int p){
  nodes++;
  if ((nodes & ((1<<24)-1)) == 0) { fprintf(stderr, "  nodes=%lld tt=%lld cap=%lld\n", nodes, ttStored, cascCap); }
  int q = 1-p;
  uint64_t ka,kb; key(p,&ka,&kb);
  int t = ttProbe(ka,kb); if (t>=0) return t;
  int mv[64], sc[64], m=0;
  for (int i=0;i<N;i++) if (own[i]==p) mv[m++]=i;
  int oppBefore = count(q);
  // pass 1: apply each, detect immediate win, score others
  int legal[64]; int nl=0;
  for (int k=0;k<m;k++){
    int mark=logTop;
    int ok = apply(p, mv[k]);
    if (!ok) { undo(mark); continue; }
    int oc = ok==2 ? 0 : count(q);
    if (oc==0) { undo(mark); ttStore(ka,kb,1); return 1; }
    // static eval after the move (mover's view): material + danger from opponent 3s next to us
    int e=0;
    for(int i=0;i<N;i++){
      if(own[i]==p){ e+=8+dts[i]; for(int j=0;j<nbc[i];j++){int u=nb[i][j]; if(own[u]==q&&dts[u]==3){ e-= (dts[i]==3?2:6); break;} } }
      else if(own[i]==q){ e-=8+dts[i]; }
    }
    undo(mark);
    legal[nl]=mv[k]; sc[nl]=e; nl++;
  }
  // order by score desc
  for (int i=1;i<nl;i++){ int v=legal[i],s=sc[i],j=i-1; while(j>=0&&sc[j]<s){legal[j+1]=legal[j];sc[j+1]=sc[j];j--;} legal[j+1]=v; sc[j+1]=s; }
  int res = 0;
  for (int k=0;k<nl;k++){
    int mark=logTop;
    apply(p, legal[k]);
    int w = win(q);
    undo(mark);
    if (!w) { res=1; break; }
  }
  ttStore(ka,kb,res);
  return res;
}

static int blocked(int idx){
  int r=idx/S,c=idx%S;
  for(int dr=-2;dr<=2;dr++)for(int dc=-2;dc<=2;dc++){
    if(!dr&&!dc)continue; int nr=r+dr,nc=c+dc; if(nr<0||nr>=S||nc<0||nc>=S)continue;
    int card=(dr==0||dc==0), dist=abs(dr)+abs(dc);
    if(card&&dist<=2&&own[nr*S+nc]>=0)return 1;
    if(!card&&abs(dr)<=1&&abs(dc)<=1&&own[nr*S+nc]>=0)return 1;
  }
  return 0;
}
static int symT(int t,int idx){ int r=idx/S,c=idx%S,s=S;
  switch(t){case 0:return r*s+c;case 1:return c*s+(s-1-r);case 2:return (s-1-r)*s+(s-1-c);case 3:return (s-1-c)*s+r;
  case 4:return r*s+(s-1-c);case 5:return (s-1-r)*s+c;case 6:return c*s+r;default:return (s-1-c)*s+(s-1-r);} }

static char *alg(int idx, char *buf){ sprintf(buf,"%c%d",'a'+idx%S, S-idx/S); return buf; }

int main(int argc,char**argv){
  S = argc>1?atoi(argv[1]):4; N=S*S;
  int tl = argc>2?atoi(argv[2]):26;
  tt = calloc((size_t)1<<tl, sizeof(Ent)); ttMask=((uint64_t)1<<tl)-1;
  for(int r=0;r<S;r++)for(int c=0;c<S;c++){int i=r*S+c,k=0; if(r>0)nb[i][k++]=i-S; if(r<S-1)nb[i][k++]=i+S; if(c>0)nb[i][k++]=i-1; if(c<S-1)nb[i][k++]=i+1; nbc[i]=k;}
  for(int i=0;i<N;i++){own[i]=-1;dts[i]=0;}
  int p1wins = 0; char b1[8],b2[8];
  clock_t t0=clock();
  for (int a=0;a<N;a++){
    int canon=1; for(int t=1;t<8;t++) if(symT(t,a)<a) canon=0;
    if(!canon) continue;
    own[a]=0; dts[a]=3;
    int allWin=1, nreplies=0;
    for (int b=0;b<N;b++){
      if(own[b]>=0||blocked(b)) continue;
      // skip replies equivalent under the stabilizer of a
      int skip=0; for(int t=1;t<8;t++) if(symT(t,a)==a && symT(t,b)<b) skip=1;
      if(skip) continue;
      nreplies++;
      own[b]=1; dts[b]=3;
      long long n0=nodes;
      int w = win(0);
      printf("  1.%s %s -> %s  (%lld nodes, %.1fs)\n", alg(a,b1), alg(b,b2), w?"P1 wins":"P2 wins", nodes-n0, (double)(clock()-t0)/CLOCKS_PER_SEC);
      fflush(stdout);
      own[b]=-1; dts[b]=0;
      if(!w){ allWin=0; break; }
    }
    own[a]=-1; dts[a]=0;
    printf("First move %s: %s (replies checked: %d)\n", alg(a,b1), nreplies==0?"no legal reply?": (allWin?"P1 WINS":"P2 refutes"), nreplies);
    fflush(stdout);
    if (allWin && nreplies>0) p1wins=1;
  }
  printf("RESULT %dx%d: %s  nodes=%lld capHits=%lld time=%.1fs\n", S,S, p1wins?"first player wins":"second player wins", nodes, cascCap, (double)(clock()-t0)/CLOCKS_PER_SEC);
}
