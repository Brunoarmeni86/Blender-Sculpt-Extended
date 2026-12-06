/* SPDX-License-Identifier: GPL-2.0-or-later */
/* XP01-B1/B2: standalone synthetic benchmark; no native authority. */
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <unordered_map>
#include <vector>
using U = uint64_t;
constexpr U N = 300000000, P = 4096;
using Page = std::array<U, P / 64>;
struct Tree {
  std::map<U, Page> d;
  Page *get(U p) { return &d.try_emplace(p, Page{}).first->second; }
};
struct Hash {
  std::unordered_map<U, Page> d;
  Page *get(U p) { return &d.try_emplace(p, Page{}).first->second; }
};
struct Radix {
  using Block = std::array<std::unique_ptr<Page>, 256>;
  std::unordered_map<U, std::unique_ptr<Block>> d;
  Page *get(U p) {
    auto &b = d[p / 256];
    if (!b) b = std::make_unique<Block>();
    auto &s = (*b)[p % 256];
    if (!s) s = std::make_unique<Page>();
    return s.get();
  }
};
static U low(U n) { return n == 64 ? ~U(0) : (U(1) << n) - 1; }
static U bits(U n) { return __builtin_popcountll(n); }
static void check(bool ok) { if (!ok) std::abort(); }
struct Range { U a, b; }; // half-open

template<class Directory> struct Journal {
  Directory d;
  U size, last = ~U(0), count = 0, pages = 0, limit;
  Page *cached = nullptr;
  bool valid = true;
  Journal(U n, U cap) : size(n), limit(cap) {}
  // Budget is a page-payload limit, not a process memory cap.
  bool range(U a, U b) {
    if (!valid || a > b || b > size) { valid = false; return false; }
    while (a < b) {
      U p = a / P;
      if (p != last) {
        // Directory lookups can allocate; count only newly touched pages.
        if (seen.find(p) == seen.end()) {
          if (pages >= limit) { valid = false; return false; }
          try { seen.emplace(p, true); } catch (...) { valid = false; return false; }
          ++pages;
        }
        try { cached = d.get(p); } catch (...) { valid = false; return false; }
        last = p;
      }
      U end = std::min(b, a + P - a % P);
      while (a < end) {
        U offset = a % 64, n = std::min(end - a, 64 - offset);
        U &w = (*cached)[(a % P) / 64];
        U mask = low(n) << offset;
        count += bits(mask & ~w);
        w |= mask;
        a += n;
      }
    }
    return true;
  }
  std::unordered_map<U, bool> seen; // common accounting overhead in all variants
};
struct Dense {
  std::vector<U> words;
  U count = 0;
  explicit Dense(U size) : words((size + 63) / 64) {}
  bool range(U a, U b) {
    while (a < b) {
      U offset = a % 64, n = std::min(b - a, 64 - offset);
      U mask = low(n) << offset, &w = words[a / 64];
      count += bits(mask & ~w); w |= mask; a += n;
    }
    return true;
  }
};
static U expected(std::vector<Range> v) {
  std::sort(v.begin(), v.end(), [](Range a, Range b){ return a.a < b.a; });
  U n = 0, end = 0;
  for (auto r : v) { if (r.b > end) { n += r.b - std::max(end, r.a); end = r.b; } }
  return n;
}
template<class D> void correctness() {
  Journal<D> j(10001, 3);
  std::vector<Range> r{{0,1},{63,65},{4095,4097},{8000,10001},{64,9000},{10001,10001}};
  Dense ref(10001);
  for (auto x : r) { check(j.range(x.a,x.b)); ref.range(x.a,x.b); }
  check(j.count == expected(r) && j.count == ref.count);
  for (U p = 0; p < 3; ++p) {
    auto *page = j.d.get(p);
    for (U i = 0; i < P/64; ++i) {
      U k = p*(P/64)+i;
      check((*page)[i] == (k < ref.words.size() ? ref.words[k] : 0));
    }
  }
  Journal<D> limited(N,1);
  check(limited.range(0,1) && !limited.range(P,P+1) && !limited.valid);
  check(limited.count == 1 && !limited.range(1,2));
  Journal<D> invalid(N,2);
  check(!invalid.range(N,N+1) && invalid.count == 0);
}
using Clock = std::chrono::steady_clock;
template<class J, class Factory> void bench(const char *name, const std::vector<Range>& r, Factory make) {
  std::vector<double> t;
  U want = expected(r);
  for (int rep=0; rep<11; ++rep) {
    auto start=Clock::now();
    { J j=make(); for (auto x:r) check(j.range(x.a,x.b)); check(j.count==want); }
    auto end=Clock::now();
    t.push_back(std::chrono::duration<double,std::micro>(end-start).count());
  }
  std::sort(t.begin(),t.end());
  std::cout << name << ',' << t[5] << ',' << t[10] << '\n';
}
int main() {
  correctness<Tree>(); correctness<Hash>(); correctness<Radix>();
  std::cout << "correctness: PASS\n";
  std::mt19937_64 rng(42);
  std::vector<Range> local, scattered, stamps, broad{{0,3000000}}, full{{0,N}};
  for(U i=0;i<16384;++i) local.push_back({8192+i,8193+i});
  for(int i=0;i<8192;++i) {U a=rng()%N; scattered.push_back({a,a+1});}
  for(int i=0;i<256;++i) {U a=200000+rng()%65536; stamps.push_back({a,a+512});}
  std::vector<Range> contiguous{{8192,24576}};
  std::cout << "workload,variant,median_us,max_us\n";
  for(auto item : {std::pair{"local_scalar",&local}, {"local_range",&contiguous}, {"scattered",&scattered}, {"overlap",&stamps}, {"broad_3M",&broad}, {"full_300M",&full}}) {
    auto run=[&](auto tag, const char* name){ using D=decltype(tag); std::cout<<item.first<<','; bench<Journal<D>>(name,*item.second,[]{return Journal<D>(N,(N+P-1)/P);}); };
    run(Tree{},"tree"); run(Hash{},"hash"); run(Radix{},"radix");
    std::cout<<item.first<<','; bench<Dense>("dense",*item.second,[]{return Dense(N);});
  }
}
