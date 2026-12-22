// Reachable-position counter for 2-player Chain Reaction (same rules as index.html).
//
// Every move adds exactly one dot (an opening placement adds 3), so positions
// split into layers by total dot count: after both openings there are 6 dots,
// and a position with k dots can only lead to positions with k+1 dots. This
// tool generates every REACHABLE position layer by layer, from 6 dots upward,
// merging positions that are rotations/reflections of each other, and writes
// each layer to disk. Those layer files are exactly what a backward
// (retrograde) solve needs: solve the top layer first, then each layer below
// it from the one above.
//
// Memory-bounded: each layer is built in P hash partitions; every partition's
// positions are deduplicated in RAM, then appended to the layer file. If a
// partition doesn't fit, the layer restarts with twice as many partitions.
// Disk use is two layers at a time (use --keep to keep all of them).
//
// Build:  g++ -O3 -march=native -fopenmp -o layers tools/layers.cpp
// Run:    ./layers SIZE [--mem GB] [--threads T] [--dir DIR] [--keep] [--max-layer K]
//         e.g.  ./layers 5 --mem 12 --dir /data/cr5
// Output: DIR/stats.csv (one line per layer) and DIR/layer_KK.bin
//         (records of ceil(3*SIZE*SIZE/8) bytes; partition-major, each
//         partition sorted). Re-running resumes after the last finished layer.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <omp.h>
#include <sys/stat.h>

typedef unsigned __int128 u128;
static int S, N, REC;
static int NB[64][4], NBC[64], SYM[8][64];

struct Board { int8_t own[64]; uint8_t dts[64]; };

static void decode(u128 k, Board &b) {
  for (int i = 0; i < N; i++) {
    int s = (int)((k >> (3 * i)) & 7);
    if (!s) { b.own[i] = -1; b.dts[i] = 0; } else { b.own[i] = (s - 1) / 3; b.dts[i] = (s - 1) % 3 + 1; }
  }
}
// canonical key: minimum over the 8 symmetries of the square
static u128 encode(const Board &b) {
  int st[64];
  for (int i = 0; i < N; i++) st[i] = b.own[i] < 0 ? 0 : 1 + b.own[i] * 3 + (b.dts[i] - 1);
  u128 best = ~(u128)0;
  for (int t = 0; t < 8; t++) {
    u128 k = 0;
    for (int i = 0; i < N; i++) k |= (u128)st[SYM[t][i]] << (3 * i);
    if (k < best) best = k;
  }
  return best;
}
static inline uint64_t mix(u128 k) {
  uint64_t a = (uint64_t)k, c = (uint64_t)(k >> 64);
  uint64_t h = a * 0x9E3779B97F4A7C15ULL ^ (c + 0x632BE59BD9B4E019ULL);
  h ^= h >> 31; h *= 0xBF58476D1CE4E5B9ULL; h ^= h >> 29;
  return h;
}

// Same rule as the page: each round, every cell with 4+ dots bursts (in index
// order), giving one dot to each neighbour and taking it over. Stops as soon
// as the opponent has no cells (game over). Returns 0 = illegal (never
// settles, opponent still alive), 1 = ok, 2 = mover wins.
static int apply(Board &b, int p, int idx) {
  int q = 1 - p;
  if (b.own[idx] < 0) { b.own[idx] = p; b.dts[idx] = 3; } else b.dts[idx]++;
  if (b.dts[idx] < 4) return 1;
  int opp = 0;
  for (int i = 0; i < N; i++) if (b.own[i] == q) opp++;
  int wave[64], wn = 1, cand[64 * 5], seen[64] = {0}, gen = 0;
  wave[0] = idx;
  for (int rounds = 1; wn; rounds++) {
    if (rounds > 20000) return opp == 0 ? 2 : 0;
    std::sort(wave, wave + wn);
    int cn = 0;
    for (int k = 0; k < wn; k++) {
      int e = wave[k], o = b.own[e], c = NBC[e], d = b.dts[e] - c;
      if (d <= 0) { b.dts[e] = 0; b.own[e] = -1; } else b.dts[e] = d;
      cand[cn++] = e;
      for (int j = 0; j < c; j++) {
        int t = NB[e][j];
        if (b.own[t] == q) opp--;
        b.own[t] = o; b.dts[t]++;
        cand[cn++] = t;
      }
    }
    if (opp == 0) return 2;
    gen++; wn = 0;
    for (int k = 0; k < cn; k++) { int t = cand[k]; if (seen[t] != gen) { seen[t] = gen; if (b.dts[t] >= 4) wave[wn++] = t; } }
  }
  return 1;
}
static bool blocked(const Board &b, int idx) {
  int r = idx / S, c = idx % S;
  for (int dr = -2; dr <= 2; dr++) for (int dc = -2; dc <= 2; dc++) {
    if (!dr && !dc) continue;
    int nr = r + dr, nc = c + dc;
    if (nr < 0 || nr >= S || nc < 0 || nc >= S) continue;
    bool card = (dr == 0 || dc == 0);
    if (card && abs(dr) + abs(dc) <= 2 && b.own[nr * S + nc] >= 0) return true;
    if (!card && abs(dr) <= 1 && abs(dc) <= 1 && b.own[nr * S + nc] >= 0) return true;
  }
  return false;
}

static void putRec(unsigned char *p, u128 k) { for (int i = 0; i < REC; i++) p[i] = (unsigned char)(k >> (8 * i)); }
static u128 getRec(const unsigned char *p) { u128 k = 0; for (int i = 0; i < REC; i++) k |= (u128)p[i] << (8 * i); return k; }

static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static std::string layerPath(const std::string &dir, int k) { char b[64]; snprintf(b, sizeof b, "/layer_%02d.bin", k); return dir + b; }

// sort + dedupe a thread buffer in place; returns new size
static size_t compact(u128 *a, size_t n) {
  std::sort(a, a + n);
  return (size_t)(std::unique(a, a + n) - a);
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s SIZE [--mem GB] [--threads T] [--dir DIR] [--keep] [--max-layer K]\n", argv[0]); return 1; }
  S = atoi(argv[1]); N = S * S; REC = (3 * N + 7) / 8;
  if (S < 3 || S > 6) { fprintf(stderr, "SIZE must be 3..6 (keys are 128-bit)\n"); return 1; }
  double memGB = 8; int threads = omp_get_max_threads(); std::string dir = "."; bool keep = false; int maxLayer = 3 * N;
  for (int i = 2; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--mem" && i + 1 < argc) memGB = atof(argv[++i]);
    else if (a == "--threads" && i + 1 < argc) threads = atoi(argv[++i]);
    else if (a == "--dir" && i + 1 < argc) dir = argv[++i];
    else if (a == "--keep") keep = true;
    else if (a == "--max-layer" && i + 1 < argc) maxLayer = atoi(argv[++i]);
  }
  omp_set_num_threads(threads);
  mkdir(dir.c_str(), 0755);
  for (int r = 0; r < S; r++) for (int c = 0; c < S; c++) {
    int i = r * S + c, k = 0, s = S;
    if (r > 0) NB[i][k++] = i - S;
    if (r < S - 1) NB[i][k++] = i + S;
    if (c > 0) NB[i][k++] = i - 1;
    if (c < S - 1) NB[i][k++] = i + 1;
    NBC[i] = k;
    int m[8] = { r*s+c, c*s+(s-1-r), (s-1-r)*s+(s-1-c), (s-1-c)*s+r, r*s+(s-1-c), (s-1-r)*s+c, c*s+r, (s-1-c)*s+(s-1-r) };
    for (int t = 0; t < 8; t++) SYM[t][i] = m[t];
  }

  // Resume: find the last layer recorded in stats.csv whose file exists.
  std::string statsPath = dir + "/stats.csv";
  int startK = 6; long long prevCount = 0; int prevP = 1;
  {
    FILE *f = fopen(statsPath.c_str(), "r");
    char line[512];
    if (f) {
      while (fgets(line, sizeof line, f)) {
        int k, P; long long cnt;
        if (sscanf(line, "%d,%lld,%*[^,],%d", &k, &cnt, &P) == 3) {
          struct stat st;
          if (stat(layerPath(dir, k).c_str(), &st) == 0 && (long long)st.st_size == cnt * REC) { startK = k; prevCount = cnt; prevP = P; }
        }
      }
      fclose(f);
    }
  }
  FILE *stats;
  if (prevCount == 0) {
    // layer 6: every legal pair of opening placements
    std::vector<u128> v;
    for (int a = 0; a < N; a++) {
      Board b; memset(b.own, -1, sizeof b.own); memset(b.dts, 0, sizeof b.dts);
      b.own[a] = 0; b.dts[a] = 3;
      for (int c = 0; c < N; c++) {
        if (b.own[c] >= 0 || blocked(b, c)) continue;
        b.own[c] = 1; b.dts[c] = 3; v.push_back(encode(b)); b.own[c] = -1; b.dts[c] = 0;
      }
    }
    std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end());
    FILE *f = fopen(layerPath(dir, 6).c_str(), "wb");
    std::vector<unsigned char> buf(REC);
    for (u128 k : v) { putRec(buf.data(), k); fwrite(buf.data(), 1, REC, f); }
    fclose(f);
    stats = fopen(statsPath.c_str(), "w");
    fprintf(stats, "layer,positions,wins_reached,partitions,seconds,bytes\n");
    fprintf(stats, "6,%zu,0,1,0,%zu\n", v.size(), v.size() * (size_t)REC);
    fflush(stats);
    printf("layer  6: %zu positions\n", v.size());
    prevCount = (long long)v.size(); startK = 6;
  } else {
    stats = fopen(statsPath.c_str(), "a");
    printf("resuming after layer %d (%lld positions)\n", startK, prevCount);
  }

  size_t capTotal = (size_t)(memGB * 1e9 / sizeof(u128));
  size_t capThread = capTotal / threads;
  std::vector<u128 *> tb(threads);
  for (int t = 0; t < threads; t++) {
    tb[t] = (u128 *)malloc(capThread * sizeof(u128));
    if (!tb[t]) { fprintf(stderr, "out of memory: lower --mem\n"); return 1; }
  }
  const size_t CHUNK = 1 << 20; // parents read per batch
  std::vector<unsigned char> inbuf(CHUNK * REC);

  int P = prevP;
  for (int k = startK; k < maxLayer; k++) {
    int mover = (k - 6) % 2; // player 0 moves first after both placements
    double t0 = now();
    // start from a partition count that should fit, judged by the last layer's growth
    {
      double est = (double)prevCount * (getenv("LAYERS_EST") ? atof(getenv("LAYERS_EST")) : 2.5); // expected next layer size
      int need = (int)(est / (capTotal * 0.5)) + 1;       // keep partitions ~half of RAM
      while (P < need) P *= 2;
    }
    std::string inPath = layerPath(dir, k), outPath = layerPath(dir, k + 1);
    long long total = 0, winsReached = 0;
    bool restart;
    do {
      restart = false; total = 0; winsReached = 0;
      FILE *out = fopen(outPath.c_str(), "wb");
      for (int part = 0; part < P && !restart; part++) {
        std::vector<size_t> fill(threads, 0);
        std::atomic<bool> overflow(false);
        std::atomic<long long> wins(0);
        FILE *in = fopen(inPath.c_str(), "rb");
        size_t got;
        while (!overflow && (got = fread(inbuf.data(), REC, CHUNK, in)) > 0) {
          #pragma omp parallel
          {
            int t = omp_get_thread_num();
            u128 *buf = tb[t]; size_t n = fill[t]; long long w = 0;
            #pragma omp for schedule(dynamic, 4096)
            for (size_t i = 0; i < got; i++) {
              if (overflow) continue;
              Board pb; decode(getRec(&inbuf[i * REC]), pb);
              for (int m = 0; m < N; m++) {
                if (pb.own[m] != mover) continue;
                Board cb = pb;
                int r = apply(cb, mover, m);
                if (r == 2) { if (part == 0) w++; continue; }
                if (r == 0) continue;
                u128 key = encode(cb);
                if (P > 1 && (int)(mix(key) % (uint64_t)P) != part) continue;
                if (n == capThread) {
                  n = compact(buf, n);
                  if (n > capThread * 3 / 4) { overflow = true; break; }
                }
                buf[n++] = key;
              }
            }
            fill[t] = n; wins += w;
          }
        }
        fclose(in);
        if (overflow) { restart = true; break; }
        // dedupe each thread buffer, then merge them (dropping cross-thread duplicates)
        #pragma omp parallel for
        for (int t = 0; t < threads; t++) fill[t] = compact(tb[t], fill[t]);
        std::vector<size_t> pos(threads, 0);
        std::vector<unsigned char> ob((size_t)REC * 65536); size_t on = 0;
        u128 last = 0; bool have = false;
        while (true) {
          int bi = -1; u128 bv = 0;
          for (int t = 0; t < threads; t++) if (pos[t] < fill[t] && (bi < 0 || tb[t][pos[t]] < bv)) { bi = t; bv = tb[t][pos[t]]; }
          if (bi < 0) break;
          pos[bi]++;
          if (have && bv == last) continue;
          last = bv; have = true; total++;
          putRec(&ob[on * REC], bv); on++;
          if (on == 65536) { fwrite(ob.data(), REC, on, out); on = 0; }
        }
        if (on) fwrite(ob.data(), REC, on, out);
        winsReached += wins;
      }
      fclose(out);
      if (restart) {
        P *= 2;
        printf("  layer %d: partition didn't fit in memory, retrying with %d partitions\n", k + 1, P);
        fflush(stdout);
      }
    } while (restart);
    double secs = now() - t0;
    fprintf(stats, "%d,%lld,%lld,%d,%.0f,%lld\n", k + 1, total, winsReached, P, secs, total * (long long)REC);
    fflush(stats);
    printf("layer %2d: %lld positions  (%.2fx previous, %lld game-ending moves, %d partition%s, %.0fs)\n",
           k + 1, total, prevCount ? (double)total / prevCount : 0.0, winsReached, P, P > 1 ? "s" : "", secs);
    fflush(stdout);
    if (!keep) remove(inPath.c_str());
    if (total == 0) break;
    // shrink partitions again if this layer is shrinking
    if (P > 1 && total < prevCount / 2) P = std::max(1, P / 2);
    prevCount = total;
  }
  printf("done\n");
  return 0;
}
