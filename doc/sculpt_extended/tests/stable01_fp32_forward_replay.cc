/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Offline only: replay float32 forward inputs, without changing stored payloads. */
#include "BKE_multires_fp32_compensated.hh"
#include <array>
#include <cassert>
#include <cfenv>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

using namespace blender::bke::multires_fp32_compensated;
using V = std::array<float, 3>;
using M = std::array<V, 3>;
struct Term { float strength; V payload; };
struct Result { V composed{}, displacement{}, position{}; };
enum class Mode { Legacy, FmaStack, FmaAll, Compensated };

static bool finite3(const V &v)
{
  for (float x : v) if (!std::isfinite(x)) return false;
  return true;
}

static bool replay(const V &base, const V &limit, const M &basis,
                   const std::vector<Term> &terms, Mode mode, Result &out)
{
  Result r;
  r.composed = base;
  if (!finite3(base) || !finite3(limit)) return false;
  for (const V &column : basis) if (!finite3(column)) return false;
  for (const auto &t : terms)
    if (!finite3(t.payload) || !std::isfinite(t.strength)) return false;
  for (int a = 0; a < 3; ++a) {
    if (mode == Mode::Compensated) {
      Pair acc{base[a], 0.0f};
      for (const auto &t : terms)
        if (!add_product(acc, t.payload[a], t.strength)) return false;
      r.composed[a] = acc.hi + acc.lo;
    }
    else {
      for (const auto &t : terms) {
        if (mode == Mode::Legacy)
          r.composed[a] += t.payload[a] * t.strength;
        else
          r.composed[a] = std::fma(t.payload[a], t.strength, r.composed[a]);
      }
    }
  }
  for (int a = 0; a < 3; ++a) {
    if (mode == Mode::Compensated) {
      Pair acc{};
      for (int k = 0; k < 3; ++k)
        if (!add_product(acc, r.composed[k], basis[k][a])) return false;
      r.displacement[a] = acc.hi + acc.lo;
      if (!add(acc, limit[a])) return false;
      r.position[a] = acc.hi + acc.lo;
    }
    else {
      float d = 0.0f;
      for (int k = 0; k < 3; ++k) {
        if (mode == Mode::FmaAll) d = std::fma(r.composed[k], basis[k][a], d);
        else d += r.composed[k] * basis[k][a];
      }
      r.displacement[a] = d;
      r.position[a] = limit[a] + d;
    }
  }
  if (!finite3(r.composed) || !finite3(r.displacement) || !finite3(r.position))
    return false;
  out = r;
  return true;
}

static uint32_t bits(float v)
{
  uint32_t b;
  std::memcpy(&b, &v, sizeof(b));
  return b;
}

static bool read_float(float &v)
{
  uint32_t b;
  if (!(std::cin >> std::hex >> b)) return false;
  std::memcpy(&v, &b, sizeof(v));
  return true;
}

static bool read_vec(V &v)
{
  for (float &x : v) if (!read_float(x)) return false;
  return true;
}

static void print_vec(const V &v)
{
  for (float x : v) std::cout << ' ' << std::hex << std::setw(8)
                               << std::setfill('0') << bits(x);
}

static void self_test()
{
  const V zero{};
  const M identity{{V{1,0,0}, V{0,1,0}, V{0,0,1}}};
  const std::vector<Term> cancel{{1,{0x1p24f,0,0}}, {1,{1,0,0}},
                                  {1,{-0x1p24f,0,0}}};
  Result legacy, fma, compensated;
  assert(replay(zero, zero, identity, cancel, Mode::Legacy, legacy));
  assert(replay(zero, zero, identity, cancel, Mode::FmaAll, fma));
  assert(replay(zero, zero, identity, cancel, Mode::Compensated, compensated));
  assert(legacy.position[0] == 0 && fma.position[0] == 0);
  assert(compensated.position[0] == 1);
  const std::vector<Term> product{{1.0f-0x1p-23f,{1.0f+0x1p-23f,0,0}}};
  assert(replay(V{-1,0,0}, zero, identity, product, Mode::Legacy, legacy));
  assert(replay(V{-1,0,0}, zero, identity, product, Mode::FmaStack, fma));
  assert(replay(V{-1,0,0}, zero, identity, product, Mode::Compensated, compensated));
  assert(legacy.position[0] == 0 && fma.position[0] == -0x1p-46f);
  assert(bits(fma.position[0]) == bits(compensated.position[0]));
  assert(!replay(zero, zero, identity, {{1,{std::numeric_limits<float>::infinity(),0,0}}},
                 Mode::Compensated, compensated));
  std::cout << "FP32_FORWARD_SELFTEST PASS\n";
}

int main(int argc, char **argv)
{
  if (std::fegetround() != FE_TONEAREST) return 2;
  if (argc == 2 && std::string(argv[1]) == "--self-test") {
    self_test();
    return 0;
  }
  if (argc != 1) return 2;
  int count;
  while (std::cin >> std::dec >> count) {
    if (count < 1 || count > 64) return 2;
    V base, limit;
    M basis;
    std::vector<Term> terms(size_t(count), Term{});
    if (!read_vec(base) || !read_vec(limit)) return 2;
    for (V &column : basis) if (!read_vec(column)) return 2;
    for (auto &t : terms)
      if (!read_float(t.strength) || !read_vec(t.payload)) return 2;
    for (Mode mode : {Mode::Legacy, Mode::FmaStack, Mode::FmaAll, Mode::Compensated}) {
      Result r;
      const bool valid = replay(base, limit, basis, terms, mode, r);
      std::cout << (valid ? "OK" : "REFUSED");
      if (valid) { print_vec(r.composed); print_vec(r.displacement); print_vec(r.position); }
      std::cout << '\n';
    }
  }
  return std::cin.eof() ? 0 : 2;
}
