/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Standalone C++17 reader for little-endian REDO-CORR01 XYZ dumps.
 * Build with cl /std:c++17 /O2 /EHsc redo_corr01_hash.cc
 * stdin: selected grid indices, whitespace separated. stdout: excluded selected hashes.
 */
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

int main(int argc, char **argv)
{
  try {
    if (argc != 4) {
      throw std::runtime_error("expected path, grid count, grid area");
    }
    const auto parse = [](const std::string &s) {
      size_t end = 0;
      if (s.empty() || s[0] == '-') {
        throw std::runtime_error("invalid extent");
      }
      const auto n = std::stoull(s, &end);
      if (end != s.size() || n == 0) {
        throw std::runtime_error("invalid extent");
      }
      return n;
    };
    const uint64_t grids = parse(argv[2]), area = parse(argv[3]);
    if (grids > 2147483647ULL || area > 67125249ULL ||
        area > uint64_t(std::numeric_limits<std::streamsize>::max()) / 12 ||
        grids > uint64_t(std::numeric_limits<std::streamoff>::max()) / (area * 12)) {
      throw std::runtime_error("extent overflow");
    }
    std::ifstream in(argv[1], std::ios::binary | std::ios::ate);
    const uint64_t bytes = area * 12;
    if (!in || in.tellg() != std::streamoff(grids * bytes)) {
      throw std::runtime_error("invalid dump extent");
    }
    in.seekg(0);
    std::vector<bool> selected(size_t(grids), false);
    uint64_t index, count = 0;
    while (std::cin >> index) {
      if (index >= grids || selected[size_t(index)]) {
        throw std::runtime_error("invalid selected grid");
      }
      selected[size_t(index)] = true;
      ++count;
    }
    if (!std::cin.eof() || count == 0) {
      throw std::runtime_error("invalid region input");
    }
    std::vector<unsigned char> buffer(65536);
    uint64_t hashes[2] = {14695981039346656037ULL, 14695981039346656037ULL};
    for (uint64_t g = 0; g < grids; ++g) {
      auto &h = hashes[selected[size_t(g)] ? 1 : 0];
      for (uint64_t remaining = bytes; remaining;) {
        const size_t n = remaining < buffer.size() ? size_t(remaining) : buffer.size();
        if (!in.read(reinterpret_cast<char *>(buffer.data()), std::streamsize(n))) {
          throw std::runtime_error("short read");
        }
        for (size_t j = 0; j < n; ++j) {
          h = (h ^ buffer[j]) * 1099511628211ULL;
        }
        remaining -= n;
      }
    }
    std::cout << hashes[0] << ' ' << hashes[1] << '\n';
    return 0;
  }
  catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
