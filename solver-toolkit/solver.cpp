// solver.cpp -- balanced k-way graph partitioning: minimise sum of weights of
// edges whose endpoints share a part, |part| <= CAP.  (max-k-cut form)
// Portfolio: exact steepest 1-move/1-swap descent + adaptive perturbation
// (breakout/ILS), destroy-and-repair LNS, GPX-style crossover over a shared
// diverse pool, randomised greedy restarts.  Multi-threaded, no dependencies.
//
// Input edges: text file, one "u v w" per line (0-based). Duplicate pairs are
// summed.  Solution: whitespace-separated part id per node.
// Usage: ./solver --edges edges.txt --n 700 --k 10 --cap 72 --seconds 300
//                 [--seed-file sol.txt] [--out prefix] [--threads 4] [--rng 1]
//                 [--scratch]   (ignore seed file even if given: from-zero run)
#include <bits/stdc++.h>
using namespace std;

// ---------- fast RNG (xoshiro256**) ----------
struct Rng {
  uint64_t s[4];
  static uint64_t splitmix(uint64_t &x) {
    uint64_t z = (x += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
  }
  explicit Rng(uint64_t seed) { uint64_t x = seed; for (auto &v : s) v = splitmix(x); }
  static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
  uint64_t next() {
    uint64_t r = rotl(s[1] * 5, 7) * 9, t = s[1] << 17;
    s[2] ^= s[0]; s[3] ^= s[1]; s[1] ^= s[2]; s[0] ^= s[3]; s[2] ^= t;
    s[3] = rotl(s[3], 45); return r;
  }
  int below(int n) { return (int)(((__uint128_t)next() * (uint64_t)n) >> 64); }
  double uni() { return (next() >> 11) * (1.0 / 9007199254740992.0); }
  bool chance(double p) { return uni() < p; }
};

// ---------- instance ----------
int N, K, CAP;
vector<int> adjStart, adjTo, adjW;          // flat adjacency
vector<array<int,3>> edges;
vector<short> Wmat;                          // N x N, only if N <= 3000
inline int Wgt(int u, int v) { return Wmat.empty() ? 0 : Wmat[(size_t)u * N + v]; }
vector<int> wdeg;

chrono::steady_clock::time_point T0;
double elapsed() { return chrono::duration<double>(chrono::steady_clock::now() - T0).count(); }
atomic<bool> stopFlag{false};
string outPrefix;
atomic<int> globalBest{INT_MAX};
mutex bestMtx;
vector<int> globalBestAssign;

void publishBest(int tid, int score, const vector<int> &assign) {
  if (score >= globalBest.load(memory_order_relaxed)) return;
  lock_guard<mutex> lk(bestMtx);
  if (score >= globalBest.load()) return;
  globalBest.store(score); globalBestAssign = assign;
  { ofstream f(outPrefix + "best.txt");
    for (int i = 0; i < N; i++) f << assign[i] << (i + 1 == N ? '\n' : ' '); }
  { ofstream g(outPrefix + "best_score.txt"); g << score << "\n"; }
  cerr << "[" << fixed << setprecision(1) << elapsed() << "s] t" << tid
       << " NEW BEST " << score << "\n";
}

// ---------- shared diverse pool (for crossover) ----------
struct PoolEntry { int score; vector<int> a; };
mutex poolMtx; vector<PoolEntry> pool;
double overlapFrac(const vector<int> &a, const vector<int> &b) {
  // greedy label alignment (good enough for diversity test)
  static thread_local int M[64][64];
  for (int i = 0; i < K; i++) for (int j = 0; j < K; j++) M[i][j] = 0;
  for (int i = 0; i < N; i++) M[a[i]][b[i]]++;
  int tot = 0; bool usedR[64] = {}, usedC[64] = {};
  for (int it = 0; it < K; it++) {
    int bi = -1, bj = -1, bv = -1;
    for (int i = 0; i < K; i++) if (!usedR[i])
      for (int j = 0; j < K; j++) if (!usedC[j] && M[i][j] > bv) { bv = M[i][j]; bi = i; bj = j; }
    usedR[bi] = usedC[bj] = true; tot += bv;
  }
  return (double)tot / N;
}
void poolAdd(int score, const vector<int> &a) {
  if (score > globalBest.load(memory_order_relaxed) + 70) return;
  lock_guard<mutex> lk(poolMtx);
  for (auto &e : pool) if (overlapFrac(e.a, a) > 0.92) {
    if (score < e.score) { e.score = score; e.a = a; } return;
  }
  if ((int)pool.size() < 48) { pool.push_back({score, a}); return; }
  auto worst = max_element(pool.begin(), pool.end(),
                           [](const PoolEntry &x, const PoolEntry &y){ return x.score < y.score; });
  if (score < worst->score) *worst = {score, a};
}
bool poolPick(Rng &rng, vector<int> &a, vector<int> &b) {
  lock_guard<mutex> lk(poolMtx);
  if (pool.size() < 2) return false;
  int i = rng.below(pool.size()), j = rng.below(pool.size());
  if (i == j) j = (j + 1) % pool.size();
  a = pool[i].a; b = pool[j].a; return true;
}

// ---------- state ----------
struct State {
  vector<int> part, sz, posInPart;
  vector<vector<int>> members;
  vector<int> cnt;                    // N x K: weight from u to part t
  int score = 0;
  State() : part(N), sz(K), posInPart(N), members(K), cnt((size_t)N * K) {}
  inline int C(int u, int t) const { return cnt[(size_t)u * K + t]; }
  inline int &C(int u, int t) { return cnt[(size_t)u * K + t]; }
  void rebuildMembers() {
    for (auto &m : members) m.clear();
    fill(sz.begin(), sz.end(), 0);
    for (int i = 0; i < N; i++) if (part[i] >= 0) {
      posInPart[i] = (int)members[part[i]].size();
      members[part[i]].push_back(i); sz[part[i]]++;
    }
  }
  void init(const vector<int> &a) {
    part = a; fill(cnt.begin(), cnt.end(), 0); score = 0;
    for (auto &e : edges) {
      int u = e[0], v = e[1], w = e[2];
      C(u, part[v]) += w; C(v, part[u]) += w;
      if (part[u] == part[v]) score += w;
    }
    rebuildMembers();
  }
  vector<int> assign() const { return part; }
  // move u to t (assumes sz[t] < CAP or caller checked), updates cnt/score/members
  void moveNode(int u, int t) {
    int p = part[u]; if (p == t) return;
    score += C(u, t) - C(u, p);
    for (int i = adjStart[u]; i < adjStart[u + 1]; i++) {
      int x = adjTo[i], w = adjW[i]; C(x, p) -= w; C(x, t) += w;
    }
    // remove from members[p] (swap-with-last), append to members[t]
    int idx = posInPart[u], last = members[p].back();
    members[p][idx] = last; posInPart[last] = idx; members[p].pop_back();
    posInPart[u] = (int)members[t].size(); members[t].push_back(u);
    sz[p]--; sz[t]++; part[u] = t;
  }
  inline int swapDelta(int u, int v) const {
    int p = part[u], t = part[v];
    return (C(u, t) - C(u, p)) + (C(v, p) - C(v, t)) - 2 * Wgt(u, v);
  }
  void swapNodes(int u, int v) {
    int p = part[u], t = part[v]; if (p == t) return;
    score += swapDelta(u, v);
    for (int i = adjStart[u]; i < adjStart[u + 1]; i++) { int x = adjTo[i], w = adjW[i]; C(x, p) -= w; C(x, t) += w; }
    for (int i = adjStart[v]; i < adjStart[v + 1]; i++) { int x = adjTo[i], w = adjW[i]; C(x, t) -= w; C(x, p) += w; }
    int iu = posInPart[u], iv = posInPart[v];
    members[p][iu] = v; members[t][iv] = u; posInPart[u] = iv; posInPart[v] = iu;
    part[u] = t; part[v] = p;
  }
  int bestTarget(int u) const {  // min-cnt part != own
    int p = part[u], bt = -1, bv = INT_MAX;
    for (int t = 0; t < K; t++) if (t != p && C(u, t) < bv) { bv = C(u, t); bt = t; }
    return bt;
  }
};

// ---------- steepest descent: improving/sideways moves+swaps, tabu on return ----------
// Candidate scan: every conflict node u, its 2 cheapest target parts, all members
// of those parts as swap partners, plus all feasible moves.  Randomised choice
// among near-best candidates (within slack) for basin diversity.
int descent(State &s, Rng &rng, int sidewaysBudget, int slack) {
  vector<int> tabuUntil((size_t)N * K, -1);
  struct Cand { int delta, u, v; };  // v<0: move u->-v-1 ; else swap u,v
  vector<Cand> cands; cands.reserve(256);
  int iter = 0, sideways = 0;
  vector<int> order(N); iota(order.begin(), order.end(), 0);
  while (!stopFlag.load(memory_order_relaxed)) {
    iter++;
    int bestDelta = INT_MAX; cands.clear();
    // randomised scan order is unnecessary; candidate tie-breaking is random
    for (int u = 0; u < N; u++) {
      int p = s.part[u], own = s.C(u, p);
      if (own == 0 && rng.below(4)) continue;      // mostly conflict nodes
      // two cheapest targets
      int t1 = -1, t2 = -1, v1 = INT_MAX, v2 = INT_MAX;
      for (int t = 0; t < K; t++) if (t != p) {
        int c = s.C(u, t);
        if (c < v1) { v2 = v1; t2 = t1; v1 = c; t1 = t; }
        else if (c < v2) { v2 = c; t2 = t; }
      }
      for (int ti = 0; ti < 2; ti++) {
        int t = ti == 0 ? t1 : t2; if (t < 0) continue;
        if (s.sz[t] < CAP) {
          int d = s.C(u, t) - own;
          if (d <= 0 && iter >= tabuUntil[(size_t)u * K + t]) {
            if (d < bestDelta) { bestDelta = d; cands.clear(); }
            if (d <= bestDelta + slack && (int)cands.size() < 512) cands.push_back({d, u, -t - 1});
          }
        }
        for (int v : s.members[t]) {
          if (v == u) continue;
          int d = s.swapDelta(u, v);
          if (d > 0) continue;
          if (iter < tabuUntil[(size_t)u * K + t] && d >= 0) continue;
          if (d < bestDelta) { bestDelta = d; cands.clear(); }
          if (d <= bestDelta + slack && (int)cands.size() < 512) cands.push_back({d, u, v});
        }
      }
    }
    if (cands.empty() || bestDelta > 0) break;
    if (bestDelta == 0 && ++sideways > sidewaysBudget) break;
    // keep only candidates within slack of true best, pick random
    int m = 0;
    for (auto &c : cands) if (c.delta <= bestDelta + slack) cands[m++] = c;
    Cand c = cands[rng.below(m)];
    int p = s.part[c.u];
    if (c.v < 0) {
      int t = -c.v - 1;
      tabuUntil[(size_t)c.u * K + p] = iter + 15 + rng.below(25);
      s.moveNode(c.u, t);
    } else {
      int t = s.part[c.v];
      tabuUntil[(size_t)c.u * K + p] = iter + 15 + rng.below(25);
      tabuUntil[(size_t)c.v * K + t] = iter + 15 + rng.below(25);
      s.swapNodes(c.u, c.v);
    }
  }
  return s.score;
}

// ---------- steepest tabu walk (main engine) ----------
// Each iteration applies the globally best move (full N x K scan, may worsen)
// or a sampled swap if better, with tabu tenure on returning to the old part
// and aspiration on improving the walk best.  Pure descent stalls in poor
// 1-swap local optima (finale: greedy+descent ~1280); this walk reaches ~850.
// Moves let part sizes drift below CAP, which swaps alone cannot.
// Leaves s at the best assignment seen; returns its score.
int tabuWalk(State &s, Rng &rng, int maxIter, int patience) {
  vector<int> tabuUntil((size_t)N * K, -1);
  vector<int> freq((size_t)N * K, 0);
  int bestScore = s.score; vector<int> bestAssign = s.assign();
  int lastImprove = 0;
  for (int iter = 1; iter <= maxIter; iter++) {
    if ((iter & 511) == 0 && stopFlag.load(memory_order_relaxed)) break;
    if (iter - lastImprove > patience) break;
    double lambda = (iter - lastImprove > patience / 2) ? 0.02 : 0.0;  // diversify late
    int bu = -1, bt = -1, bv = -1, bdelta = 1000000000; double brank = 1e18; bool bmove = true;
    // full scan: best move per node
    for (int u = 0; u < N; u++) {
      int p = s.part[u], own = s.C(u, p);
      if (own == 0) continue;
      for (int t = 0; t < K; t++) {
        if (t == p || s.sz[t] >= CAP) continue;
        int d = s.C(u, t) - own;
        if (d > bdelta + 2) continue;
        if (iter < tabuUntil[(size_t)u * K + t] && s.score + d >= bestScore) continue;
        double rank = d + lambda * freq[(size_t)u * K + t];
        if (rank < brank - 1e-9 || (rank < brank + 1e-9 && rng.below(4) == 0)) {
          brank = rank; bdelta = d; bu = u; bt = t; bv = -1; bmove = true; }
      }
    }
    // sampled swaps (needed when all cheap parts are full)
    for (int ci = 0; ci < 40; ci++) {
      int u = rng.below(N);
      if (s.C(u, s.part[u]) == 0) continue;
      int p = s.part[u];
      int t = rng.chance(0.7) ? s.bestTarget(u) : rng.below(K);
      if (t == p || s.members[t].empty()) continue;
      int v = s.members[t][rng.below((int)s.members[t].size())];
      int d = s.swapDelta(u, v);
      if (d > bdelta + 2) continue;
      if ((iter < tabuUntil[(size_t)u * K + t] || iter < tabuUntil[(size_t)v * K + p]) &&
          s.score + d >= bestScore) continue;
      double rank = d + lambda * freq[(size_t)u * K + t];
      if (rank < brank) { brank = rank; bdelta = d; bu = u; bt = t; bv = v; bmove = false; }
    }
    if (bu < 0) break;
    int p = s.part[bu];
    int tenure = 30 + rng.below(60);
    tabuUntil[(size_t)bu * K + p] = iter + tenure;
    freq[(size_t)bu * K + bt]++;
    if (bmove) s.moveNode(bu, bt);
    else {
      tabuUntil[(size_t)bv * K + bt] = iter + tenure;
      freq[(size_t)bv * K + p]++;
      s.swapNodes(bu, bv);
    }
    if (s.score < bestScore) {
      bestScore = s.score; bestAssign = s.assign(); lastImprove = iter;
    }
  }
  s.init(bestAssign);
  return bestScore;
}

// ---------- randomised greedy construction ----------
vector<int> greedy(Rng &rng, double noise) {
  vector<int> a(N, -1), order(N); iota(order.begin(), order.end(), 0);
  vector<double> key(N);
  for (int i = 0; i < N; i++) key[i] = wdeg[i] + rng.uni() * noise;
  sort(order.begin(), order.end(), [&](int x, int y){ return key[x] > key[y]; });
  vector<int> sz(K, 0), c((size_t)N * K, 0);
  for (int u : order) {
    int bt = -1; double bv = 1e18;
    for (int t = 0; t < K; t++) if (sz[t] < CAP) {
      double v = c[(size_t)u * K + t] + rng.uni() * 6.0 + sz[t] * 0.03;
      if (v < bv) { bv = v; bt = t; }
    }
    a[u] = bt; sz[bt]++;
    for (int i = adjStart[u]; i < adjStart[u + 1]; i++) c[(size_t)adjTo[i] * K + bt] += adjW[i];
  }
  return a;
}

// ---------- perturbations ----------
// k guided swaps: conflict node -> cheapest part, best-of-m partner there.
void perturbSwaps(State &s, Rng &rng, int k) {
  for (int i = 0; i < k; i++) {
    int u = -1;
    for (int tries = 0; tries < 12; tries++) {
      int x = rng.below(N);
      if (s.C(x, s.part[x]) > 0) { u = x; break; }
      u = x;
    }
    int t = rng.chance(0.75) ? s.bestTarget(u) : rng.below(K);
    if (t == s.part[u]) continue;
    if (s.sz[t] < CAP && rng.chance(0.35)) { s.moveNode(u, t); continue; }
    int bv = -1, bd = INT_MAX;
    for (int q = 0; q < 14; q++) {
      int v = s.members[t][rng.below((int)s.members[t].size())];
      int d = s.swapDelta(u, v);
      if (d < bd) { bd = d; bv = v; }
    }
    if (bv >= 0) s.swapNodes(u, bv);
  }
}
// destroy m nodes (conflict-biased) and greedily reinsert with noise (LNS)
void destroyRepair(State &s, Rng &rng, int m, double noise) {
  vector<int> cand(N); iota(cand.begin(), cand.end(), 0);
  vector<double> key(N);
  for (int i = 0; i < N; i++) key[i] = s.C(i, s.part[i]) * 2.0 + rng.uni() * 8.0;
  nth_element(cand.begin(), cand.begin() + m, cand.end(),
              [&](int x, int y){ return key[x] > key[y]; });
  vector<int> removed(cand.begin(), cand.begin() + m);
  for (int u : removed) {
    int p = s.part[u];
    s.score -= s.C(u, p);
    for (int i = adjStart[u]; i < adjStart[u + 1]; i++) s.C(adjTo[i], p) -= adjW[i];
    s.sz[p]--; s.part[u] = -1;
  }
  // reinsert: heaviest first, cheapest feasible part + noise
  sort(removed.begin(), removed.end(), [&](int x, int y){ return wdeg[x] > wdeg[y]; });
  for (int u : removed) {
    int bt = -1; double bv = 1e18;
    for (int t = 0; t < K; t++) if (s.sz[t] < CAP) {
      double v = s.C(u, t) + rng.uni() * noise;
      if (v < bv) { bv = v; bt = t; }
    }
    s.score += s.C(u, bt); s.part[u] = bt; s.sz[bt]++;
    for (int i = adjStart[u]; i < adjStart[u + 1]; i++) s.C(adjTo[i], bt) += adjW[i];
  }
  s.rebuildMembers();
}

// ---------- GPX-style crossover ----------
vector<int> crossover(Rng &rng, const vector<int> &A, const vector<int> &B) {
  vector<int> child(N, -1), sz(K, 0);
  vector<vector<int>> partsA(K), partsB(K);
  for (int i = 0; i < N; i++) { partsA[A[i]].push_back(i); partsB[B[i]].push_back(i); }
  vector<char> usedA(K, 0), usedB(K, 0);
  for (int slot = 0; slot < K; slot++) {
    bool fromA = (slot % 2 == 0);
    auto &parts = fromA ? partsA : partsB;
    auto &used = fromA ? usedA : usedB;
    int bestPart = -1, bestCnt = -1;
    for (int p = 0; p < K; p++) if (!used[p]) {
      int c = 0; for (int u : parts[p]) if (child[u] < 0) c++;
      if (c > bestCnt) { bestCnt = c; bestPart = p; }
    }
    used[bestPart] = 1;
    for (int u : parts[bestPart])
      if (child[u] < 0 && sz[slot] < CAP) { child[u] = slot; sz[slot]++; }
  }
  // leftovers: greedy by current cnt
  vector<int> c((size_t)N * K, 0);
  for (int i = 0; i < N; i++) if (child[i] >= 0)
    for (int j = adjStart[i]; j < adjStart[i + 1]; j++) c[(size_t)adjTo[j] * K + child[i]] += adjW[j];
  vector<int> left;
  for (int i = 0; i < N; i++) if (child[i] < 0) left.push_back(i);
  sort(left.begin(), left.end(), [&](int x, int y){ return wdeg[x] > wdeg[y]; });
  for (int u : left) {
    int bt = -1; double bv = 1e18;
    for (int t = 0; t < K; t++) if (sz[t] < CAP) {
      double v = c[(size_t)u * K + t] + rng.uni() * 3.0;
      if (v < bv) { bv = v; bt = t; }
    }
    child[u] = bt; sz[bt]++;
    for (int j = adjStart[u]; j < adjStart[u + 1]; j++) c[(size_t)adjTo[j] * K + bt] += adjW[j];
  }
  return child;
}


// ---------- guided simulated annealing (deep search) ----------
// Proposals: conflict-biased node, cheapest/2nd-cheapest target part,
// best-of-m swap partner from member list (no rejection sampling), exp table
// for integer deltas, best assignment captured during the cycle (solver9 lost
// intermediate bests and only polished at cycle end).
chrono::steady_clock::time_point endTime;
atomic<long long> totalProps{0};
int saCycle(State &s, Rng &rng, double seconds, double T0, double T1, vector<int> &bestOut, int style = 0) {
  auto sliceEnd = min(endTime, chrono::steady_clock::now() +
                      chrono::duration_cast<chrono::steady_clock::duration>(
                          chrono::duration<double>(seconds)));
  auto sliceStart = chrono::steady_clock::now();
  int bestScore = s.score; vector<int> bestAssign = s.assign();
  double expTab[64];
  long long props = 0;
  double T = T0;
  for (int d = 0; d < 64; d++) expTab[d] = exp(-d / T);
  while (true) {
    for (int batch = 0; batch < 16384; batch++) {
      props++;
      int u = rng.below(N);
      if (s.C(u, s.part[u]) == 0 && rng.below(4)) continue;
      int p = s.part[u];
      int t;
      double rt = rng.uni();
      if (style == 1) {  // classic: random target, min-of-3 by cnt
        t = rng.below(K); if (t == p) continue;
        for (int q = 0; q < 2; q++) { int t2 = rng.below(K);
          if (t2 != p && s.C(u, t2) < s.C(u, t)) t = t2; }
      } else if (rt < 0.10) { t = rng.below(K); if (t == p) continue; }
      else {
        int t1 = -1, t2 = -1, v1 = INT_MAX, v2 = INT_MAX;
        for (int q = 0; q < K; q++) if (q != p) {
          int c = s.C(u, q);
          if (c < v1) { v2 = v1; t2 = t1; v1 = c; t1 = q; }
          else if (c < v2) { v2 = c; t2 = q; }
        }
        t = rt < 0.65 ? t1 : t2;
      }
      if (s.sz[t] < CAP && (style == 1 || rng.chance(0.35))) {
        int d = s.C(u, t) - s.C(u, p);
        if (d <= 0 || (d < 64 && rng.uni() < expTab[d])) {
          s.moveNode(u, t);
          if (s.score < bestScore) { bestScore = s.score; bestAssign = s.assign(); }
        }
      } else {
        if (s.members[t].empty()) continue;
        int bv = -1, bd = INT_MAX;
        for (int q = 0; q < 6; q++) {
          int v = s.members[t][rng.below((int)s.members[t].size())];
          int d = s.swapDelta(u, v);
          if (d < bd) { bd = d; bv = v; }
        }
        if (bv >= 0 && (bd <= 0 || (bd < 64 && rng.uni() < expTab[bd]))) {
          s.swapNodes(u, bv);
          if (s.score < bestScore) { bestScore = s.score; bestAssign = s.assign(); }
        }
      }
    }
    auto now = chrono::steady_clock::now();
    if (now >= sliceEnd || stopFlag.load(memory_order_relaxed)) break;
    double frac = chrono::duration<double>(now - sliceStart).count() / seconds;
    T = T0 * pow(T1 / T0, min(1.0, frac));
    for (int d = 0; d < 64; d++) expTab[d] = exp(-d / T);
  }
  totalProps += props;
  bestOut = bestAssign;   // s left at SA end state: polishing it explores a new basin
  return bestScore;
}


// ---------- restricted SA on a subproblem (LNS) ----------
// Only nodes in `subset` may move; targets restricted to allowedMask parts
// (or all parts if mask<0).  Swap partners must also be in subset.
// cnt[] already includes edges to fixed outside nodes, so deltas are exact
// global deltas.  Leaves s at end state; bestOut = best seen.
int saRestricted(State &s, Rng &rng, double seconds, double T0, double T1,
                 const vector<int> &subset, int allowedMask, vector<int> &bestOut) {
  vector<char> inSub(N, 0);
  for (int u : subset) inSub[u] = 1;
  auto sliceEnd = min(endTime, chrono::steady_clock::now() +
                      chrono::duration_cast<chrono::steady_clock::duration>(
                          chrono::duration<double>(seconds)));
  auto sliceStart = chrono::steady_clock::now();
  int bestScore = s.score; vector<int> bestAssign = s.assign();
  double expTab[64]; double T = T0;
  for (int d = 0; d < 64; d++) expTab[d] = exp(-d / T);
  vector<int> targets;
  while (true) {
    for (int batch = 0; batch < 16384; batch++) {
      int u = subset[rng.below((int)subset.size())];
      if (s.C(u, s.part[u]) == 0 && rng.below(4)) continue;
      int p = s.part[u];
      // cheapest allowed target != p (scan K, K small)
      int t = -1, bv = INT_MAX, t2 = -1, bv2 = INT_MAX;
      for (int q = 0; q < K; q++) {
        if (q == p) continue;
        if (allowedMask >= 0 && !(allowedMask & (1 << q))) continue;
        int c = s.C(u, q);
        if (c < bv) { bv2 = bv; t2 = t; bv = c; t = q; }
        else if (c < bv2) { bv2 = c; t2 = q; }
      }
      if (t < 0) continue;
      if (t2 >= 0 && rng.chance(0.3)) t = t2;
      if (s.sz[t] < CAP && rng.chance(0.35)) {
        int d = s.C(u, t) - s.C(u, p);
        if (d <= 0 || (d < 64 && rng.uni() < expTab[d])) {
          s.moveNode(u, t);
          if (s.score < bestScore) { bestScore = s.score; bestAssign = s.assign(); }
        }
      } else {
        int bvNode = -1, bd = INT_MAX;
        for (int q = 0; q < 10; q++) {
          if (s.members[t].empty()) break;
          int v = s.members[t][rng.below((int)s.members[t].size())];
          if (!inSub[v]) continue;
          int d = s.swapDelta(u, v);
          if (d < bd) { bd = d; bvNode = v; }
        }
        if (bvNode >= 0 && (bd <= 0 || (bd < 64 && rng.uni() < expTab[bd]))) {
          s.swapNodes(u, bvNode);
          if (s.score < bestScore) { bestScore = s.score; bestAssign = s.assign(); }
        }
      }
    }
    auto now = chrono::steady_clock::now();
    if (now >= sliceEnd || stopFlag.load(memory_order_relaxed)) break;
    double frac = chrono::duration<double>(now - sliceStart).count() / seconds;
    T = T0 * pow(T1 / T0, min(1.0, frac));
    for (int d = 0; d < 64; d++) expTab[d] = exp(-d / T);
  }
  bestOut = bestAssign;
  return bestScore;
}


// ---------- path relinking A -> B ----------
// Align B's labels to A, then repeatedly apply the cheapest move/swap that
// reduces distance to B; track best intermediate.  (GPX crossover is poor for
// anti-community partitions: child raw score ~1485 from 812x816 parents.)
int pathRelink(State &s, Rng &rng, const vector<int> &A, const vector<int> &B) {
  // greedy label alignment B -> A
  int M[64][64] = {};
  for (int i = 0; i < N; i++) M[A[i]][B[i]]++;
  int perm[64]; bool usedR[64] = {}, usedC[64] = {};
  for (int it = 0; it < K; it++) {
    int bi = -1, bj = -1, bv = -1;
    for (int i = 0; i < K; i++) if (!usedR[i])
      for (int j = 0; j < K; j++) if (!usedC[j] && M[i][j] > bv) { bv = M[i][j]; bi = i; bj = j; }
    usedR[bi] = usedC[bj] = true; perm[bj] = bi;
  }
  vector<int> target(N);
  for (int i = 0; i < N; i++) target[i] = perm[B[i]];
  s.init(A);
  int bestScore = s.score; vector<int> bestAssign = A;
  for (int iter = 0; iter < 3 * N; iter++) {
    int bu = -1, bv = -1, bt = -1, bd = INT_MAX; bool bmove = false;
    for (int u = 0; u < N; u++) {
      int t = target[u], p = s.part[u];
      if (t == p) continue;
      if (s.sz[t] < CAP) {
        int d = s.C(u, t) - s.C(u, p);
        if (d < bd || (d == bd && rng.below(4) == 0)) { bd = d; bu = u; bt = t; bv = -1; bmove = true; }
      }
      for (int v : s.members[t]) {
        if (target[v] == s.part[v]) continue;   // only move diff nodes
        int d = s.swapDelta(u, v);
        if (d < bd || (d == bd && rng.below(8) == 0)) { bd = d; bu = u; bt = t; bv = v; bmove = false; }
      }
    }
    if (bu < 0) break;
    if (bmove) s.moveNode(bu, bt); else s.swapNodes(bu, bv);
    if (s.score < bestScore) { bestScore = s.score; bestAssign = s.assign(); }
    if (stopFlag.load(memory_order_relaxed)) break;
  }
  s.init(bestAssign);
  return bestScore;
}

// ---------- worker ----------
vector<int> seedAssign; bool haveSeed = false;
struct Stats { long long cycles = 0, descents = 0; int localBest = INT_MAX; };
vector<Stats> stats;

int polish(State &s, Rng &rng, int maxIter, int patience) {
  int best = INT_MAX;
  for (int round = 0; round < 4; round++) {
    tabuWalk(s, rng, maxIter, patience);
    int sc = descent(s, rng, 6, 0);
    if (sc >= best - 1 && round > 0) { if (sc < best) best = sc; break; }
    best = sc;
    if (stopFlag.load(memory_order_relaxed)) break;
  }
  return best;
}
void worker(int tid, uint64_t rngSeed) {
  Rng rng(rngSeed);
  State s;
  // initial solution
  vector<int> start;
  if (haveSeed && tid < 3) start = seedAssign;
  else start = greedy(rng, 60 + tid * 40);
  if (haveSeed && tid == 1) { s.init(start); perturbSwaps(s, rng, 25); start = s.assign(); }
  if (haveSeed && tid == 2) { s.init(start); destroyRepair(s, rng, 120, 6); start = s.assign(); }
  s.init(start);
  int cur = polish(s, rng, 200000, 5000);
  vector<int> elite = s.assign(); int eliteScore = cur;
  vector<int> curAssign = elite; int curScore = cur;
  publishBest(tid, cur, elite); poolAdd(cur, elite);
  cerr << "[" << fixed << setprecision(1) << elapsed() << "s] t" << tid
       << " initial local opt " << cur << "\n";
  int sinceImprove = 0;
  long long cycle = 0;
  while (!stopFlag.load(memory_order_relaxed)) {
    cycle++;
    double r = rng.uni();
    int mode;  // 0 perturb, 1 LNS, 2 crossover, 3 fresh, 4 SA cycle
    if (tid == 0)      mode = r < 0.70 ? 6 : (r < 0.85 ? 5 : 2);
    else if (tid == 1) mode = r < 0.60 ? 6 : (r < 0.75 ? 4 : (r < 0.90 ? 5 : 2));
    else if (tid == 2) mode = r < 0.50 ? 6 : (r < 0.75 ? 2 : 5);
    else               mode = r < 0.50 ? 6 : (r < 0.65 ? 3 : (r < 0.85 ? 2 : 5));
    if (sinceImprove > 60 && mode != 2 && mode != 4) mode = 2;
    vector<int> base;
    if (mode == 3) {
      base = greedy(rng, 40 + rng.below(160));
      s.init(base);
    } else if (mode == 2) {
      vector<int> pa, pb;
      if (poolPick(rng, pa, pb)) {
        if (rng.chance(0.5)) swap(pa, pb);
        pathRelink(s, rng, pa, pb);
      } else { s.init(elite); perturbSwaps(s, rng, 30); }
    } else {
      // base: usually elite, sometimes walk from current (threshold acceptance)
      bool fromElite = rng.chance(0.75) || curScore > eliteScore + 25;
      s.init(fromElite ? elite : curAssign);
      int strength = 2 + (int)(sinceImprove / 25);
      if (mode == 0) {
        int k = min(70, strength + rng.below(8));
        perturbSwaps(s, rng, k);
      } else {
        int m = min(260, 25 + strength * 4 + rng.below(50));
        destroyRepair(s, rng, m, 2.0 + rng.uni() * 8.0);
      }
    }
    int sc;
    if (mode == 5) {
      bool fromElite = rng.chance(0.85) || curScore > eliteScore + 25;
      s.init(fromElite ? elite : curAssign);
      vector<int> subset; int mask = -1;
      double kind = rng.uni();
      if (kind < 0.45) {           // 3 parts re-split
        int a = rng.below(K), b = rng.below(K), c = rng.below(K);
        if (b == a) b = (b + 1) % K; if (c == a || c == b) c = (c + 2) % K;
        mask = (1 << a) | (1 << b) | (1 << c);
        for (int t : {a, b, c}) for (int u : s.members[t]) subset.push_back(u);
      } else if (kind < 0.65) {    // 2 parts re-split
        int a = rng.below(K), b = rng.below(K); if (b == a) b = (b + 1) % K;
        mask = (1 << a) | (1 << b);
        for (int t : {a, b}) for (int u : s.members[t]) subset.push_back(u);
      } else {                     // conflict-biased subset, any target
        vector<int> cand(N); iota(cand.begin(), cand.end(), 0);
        vector<double> key(N);
        for (int i = 0; i < N; i++) key[i] = s.C(i, s.part[i]) * 2.0 + rng.uni() * 10.0;
        int m = 130 + rng.below(90);
        nth_element(cand.begin(), cand.begin() + m, cand.end(),
                    [&](int x, int y){ return key[x] > key[y]; });
        subset.assign(cand.begin(), cand.begin() + m);
      }
      vector<int> saBestAssign;
      int saBest = saRestricted(s, rng, 3.0, 1.3, 0.03, subset, mask, saBestAssign);
      publishBest(tid, saBest, saBestAssign);
      sc = polish(s, rng, 120000, 2000);
      if (saBest < sc && saBest < eliteScore) {
        s.init(saBestAssign);
        sc = polish(s, rng, 120000, 2000);
      }
    } else if (mode == 6) {  // long classic SA cycle (proven escape, fast proposals)
      s.init(elite);
      static const double sliceT[4] = {25.0, 35.0, 45.0, 30.0};
      static const double t0T[4] = {1.2, 2.0, 2.6, 3.3};
      vector<int> saBestAssign;
      int saBest = saCycle(s, rng, sliceT[tid % 4], t0T[tid % 4], 0.03, saBestAssign, 1);
      publishBest(tid, saBest, saBestAssign);
      sc = polish(s, rng, 120000, 3500);
      if (saBest < sc && saBest < eliteScore) {
        s.init(saBestAssign);
        sc = polish(s, rng, 120000, 3500);
      }
    } else if (mode == 4) {
      bool fromElite = rng.chance(0.8) || curScore > eliteScore + 25;
      s.init(fromElite ? elite : curAssign);
      double slice = tid == 0 ? 9.0 : (tid == 1 ? 7.0 : 5.0);
      double T0 = tid == 0 ? 1.6 : (tid == 1 ? 2.6 : 2.0);
      if (sinceImprove > 8) T0 *= 1.5;
      vector<int> saBestAssign;
      int saBest = saCycle(s, rng, slice, T0, 0.04, saBestAssign);
      publishBest(tid, saBest, saBestAssign);
      sc = polish(s, rng, 120000, 2200);
      if (saBest < sc && saBest < eliteScore) {
        s.init(saBestAssign);
        sc = polish(s, rng, 120000, 2200);
      }
    } else {
      sc = polish(s, rng, 120000, 2200);
    }
    stats[tid].descents++;
    curAssign = s.assign(); curScore = sc;
    if (sc < eliteScore) {
      eliteScore = sc; elite = curAssign; sinceImprove = 0;
      publishBest(tid, sc, elite);
    } else sinceImprove++;
    if (sc <= eliteScore + 45) poolAdd(sc, curAssign);
    if (sinceImprove > 120) {  // hard restart, keep elite in pool
      poolAdd(eliteScore, elite);
      s.init(greedy(rng, 80 + rng.below(120)));
      curScore = polish(s, rng, 200000, 5000);
      curAssign = s.assign();
      if (curScore < eliteScore) { eliteScore = curScore; elite = curAssign; publishBest(tid, curScore, elite); }
      sinceImprove = 0;
    }
  }
  stats[tid].cycles = cycle; stats[tid].localBest = eliteScore;
}

int main(int argc, char **argv) {
  string edgesFile, seedFile; int seconds = 60, threads = 4; uint64_t rngSeed = 1;
  bool scratch = false;
  N = K = CAP = 0; outPrefix = "";
  for (int i = 1; i < argc; i++) {
    string a = argv[i];
    auto val = [&]() { return string(argv[++i]); };
    if (a == "--edges") edgesFile = val();
    else if (a == "--n") N = stoi(val());
    else if (a == "--k") K = stoi(val());
    else if (a == "--cap") CAP = stoi(val());
    else if (a == "--seconds") seconds = stoi(val());
    else if (a == "--threads") threads = stoi(val());
    else if (a == "--rng") rngSeed = stoull(val());
    else if (a == "--seed-file") seedFile = val();
    else if (a == "--out") outPrefix = val();
    else if (a == "--scratch") scratch = true;
    else { cerr << "unknown arg " << a << "\n"; return 2; }
  }
  if (edgesFile.empty() || N <= 0 || K <= 0 || CAP <= 0 || K * CAP < N) {
    cerr << "need --edges --n --k --cap with k*cap>=n\n"; return 2;
  }
  T0 = chrono::steady_clock::now();
  { // read edges, sum duplicates
    ifstream f(edgesFile); if (!f) { cerr << "cannot open " << edgesFile << "\n"; return 2; }
    map<pair<int,int>,int> mp; int u, v, w;
    while (f >> u >> v >> w) {
      if (u == v) continue;
      if (u > v) swap(u, v);
      mp[{u, v}] += w;
    }
    for (auto &kv : mp) edges.push_back({kv.first.first, kv.first.second, kv.second});
  }
  adjStart.assign(N + 1, 0); wdeg.assign(N, 0);
  for (auto &e : edges) { adjStart[e[0] + 1]++; adjStart[e[1] + 1]++; wdeg[e[0]] += e[2]; wdeg[e[1]] += e[2]; }
  for (int i = 0; i < N; i++) adjStart[i + 1] += adjStart[i];
  adjTo.resize(adjStart[N]); adjW.resize(adjStart[N]);
  vector<int> fillPos = adjStart;
  for (auto &e : edges) {
    adjTo[fillPos[e[0]]] = e[1]; adjW[fillPos[e[0]]++] = e[2];
    adjTo[fillPos[e[1]]] = e[0]; adjW[fillPos[e[1]]++] = e[2];
  }
  if (N <= 3000) {
    Wmat.assign((size_t)N * N, 0);
    for (auto &e : edges) Wmat[(size_t)e[0] * N + e[1]] = Wmat[(size_t)e[1] * N + e[0]] = (short)e[2];
  }
  cerr << "n=" << N << " k=" << K << " cap=" << CAP << " edges=" << edges.size()
       << " threads=" << threads << " seconds=" << seconds << (scratch ? " SCRATCH" : "") << "\n";
  if (!seedFile.empty() && !scratch) {
    ifstream f(seedFile); int x;
    while (f >> x) seedAssign.push_back(x);
    if ((int)seedAssign.size() != N) { cerr << "seed size " << seedAssign.size() << " != n\n"; return 2; }
    haveSeed = true;
    State ss; ss.init(seedAssign);
    cerr << "seed score " << ss.score << "\n";
    publishBest(-1, ss.score, seedAssign);
    poolAdd(ss.score, seedAssign);
  }
  endTime = T0 + chrono::seconds(seconds);
  stats.assign(threads, Stats());
  vector<thread> th;
  for (int i = 0; i < threads; i++)
    th.emplace_back(worker, i, rngSeed * 1000003ULL + i * 987643ULL + 12345);
  this_thread::sleep_for(chrono::seconds(seconds));
  stopFlag.store(true);
  for (auto &t : th) t.join();
  long long totDesc = 0;
  for (int i = 0; i < threads; i++) {
    totDesc += stats[i].descents;
    cerr << "t" << i << " cycles=" << stats[i].cycles << " localBest=" << stats[i].localBest << "\n";
  }
  cerr << "FINAL " << globalBest.load() << " descents=" << totDesc << " saProps=" << totalProps.load()
       << " elapsed=" << fixed << setprecision(1) << elapsed() << "s\n";
  cout << globalBest.load() << "\n";
  return 0;
}
