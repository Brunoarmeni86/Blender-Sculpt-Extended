/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "BKE_multires_publication_recovery.hh"
#include <filesystem>
#include <fstream>
#include <limits>
#include <system_error>

namespace blender::bke::multires_journal {

/* FNV-1a is an accidental-corruption diagnostic, NOT authentication or
 * proof of equality. Canonical little-endian scalar encoding. */
class RecoveryDigest {
  uint64_t value_ = UINT64_C(14695981039346656037);

 public:
  void bytes(const unsigned char *p, size_t n)
  {
    for (size_t i = 0; i < n; ++i) {
      value_ ^= p[i];
      value_ *= UINT64_C(1099511628211);
    }
  }
  void u64(uint64_t value)
  {
    unsigned char b[8];
    for (int i = 0; i < 8; ++i) b[i] = static_cast<unsigned char>(value >> (8*i));
    bytes(b, 8);
  }
  void f32(float value)
  {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    u64(bits);
  }
  uint64_t value() const { return value_; }
};

/* Evidence-only v1 format. No native addresses. A new directory is
 * atomically reserved by create_directory: refuse an existing destination,
 * including an existing empty directory. Rename only inside that directory
 * after write/close succeeds. Not a power-loss durability guarantee; no
 * fsync. Caller must supply a trusted parent directory. */
inline bool write_recovery_sidecar(const std::filesystem::path &directory,
                                   const RecoveryEvidenceIdentity &id,
                                   const RegionRecoveryEvidence &e)
{
  if (!e.valid() || e.grid_count > 262144 || e.level > 13 ||
      !id.mesh_uid || !id.owner_epoch || !id.view_epoch || !id.window ||
      id.modifier_uid <= 0 || id.storage_revision_before < 0 ||
      id.storage_revision_before == std::numeric_limits<int64_t>::max() ||
      id.storage_revision_acquired != id.storage_revision_before + 1 ||
      (id.proof_flags != 0 && id.proof_flags != 3) ||
      (!id.proof_flags && (id.coarse_digest || id.settings_digest))) {
    return false;
  }
  const int side = (1 << (e.level - 1)) + 1;
  if (e.area != side * side) {
    return false;
  }
  std::error_code ec;
  if (!std::filesystem::create_directory(directory, ec) || ec) {
    return false;
  }
  const auto part = directory / "evidence.bser.part";
  const auto final = directory / "evidence.bser";
  std::ofstream out(part, std::ios::binary | std::ios::trunc);
  if (!out) {
    return false;
  }
  RecoveryDigest checksum;
  auto emit = [&](const unsigned char *bytes, size_t n) {
    checksum.bytes(bytes, n);
    out.write(reinterpret_cast<const char *>(bytes), std::streamsize(n));
  };
  auto u64 = [&](uint64_t value) {
    unsigned char b[8];
    for (int i = 0; i < 8; ++i) b[i] = static_cast<unsigned char>(value >> (8*i));
    emit(b, 8);
  };
  const unsigned char magic[8] = {'B','S','E','R','0','0','0','1'};
  emit(magic, 8);
  for (uint64_t field : {uint64_t(e.grid_count), uint64_t(e.level), uint64_t(e.area),
                         uint64_t(e.grids.size()), id.object_uid, id.mesh_uid,
                         id.owner_epoch, id.view_epoch, id.window, uint64_t(id.modifier_uid),
                         uint64_t(id.storage_revision_before), uint64_t(id.storage_revision_acquired),
                         id.coarse_digest, id.settings_digest, id.proof_flags}) {
    u64(field);
  }
  /* Revalidate selected IDs before serialization. No allocation proportional
   * to native samples; use bounded bitmap on stack (32 KiB). */
  std::array<uint64_t, 4096> seen{};
  for (int grid : e.grids) {
    if (grid < 0 || grid >= e.grid_count ||
        (seen[size_t(grid)/64] & (UINT64_C(1) << (grid%64)))) {
      return false;
    }
    seen[size_t(grid)/64] |= UINT64_C(1) << (grid%64);
    u64(uint64_t(grid));
  }
  const uint64_t samples = uint64_t(e.grids.size()) * uint64_t(e.area);
  unsigned char buffer[12*1024];
  for (const GridTriple *array : {e.original.get(), e.candidate.get()}) {
    size_t used = 0;
    for (uint64_t i = 0; i < samples; ++i) {
      for (int a = 0; a < 3; ++a) {
        const float value = array[i][a];
        if (!std::isfinite(value)) return false;
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        for (int j = 0; j < 4; ++j) buffer[used++] = static_cast<unsigned char>(bits >> (8*j));
      }
      if (used == sizeof(buffer)) {
        emit(buffer, used);
        used = 0;
        if (!out) return false;
      }
    }
    if (used) emit(buffer, used);
  }
  const uint64_t digest = checksum.value();
  unsigned char footer[8];
  for (int i = 0; i < 8; ++i) footer[i] = static_cast<unsigned char>(digest >> (8*i));
  out.write(reinterpret_cast<const char *>(footer), 8);
  out.close();
  if (!out) return false;
  std::filesystem::rename(part, final, ec);
  return !ec;
}

}  // namespace blender::bke::multires_journal
