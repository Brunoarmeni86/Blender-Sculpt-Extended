/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <algorithm>
#include <functional>
#include <vector>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <utility>
#include "BLI_implicit_sharing.hh"
#include "MEM_guardedalloc.h"

namespace blender::bke::multires_layers {

/* M05 resident page owner. Each descriptor must be externally serialized.
 * Separate immutable owners may read concurrently. Mutable addresses must not
 * escape the exclusive interval. Never adopt a borrowed or C-style allocation. */
namespace resident_high { class NativeHighDirectory; }

class SharedDisplacementPage {
  friend class resident_high::NativeHighDirectory;
  class PageSharingInfo final : public ImplicitSharingInfo {
   public:
    float (*data)[3];
    const int64_t size;

    PageSharingInfo(float (*data)[3], const int64_t size) : data(data), size(size) {}

   private:
    void delete_self_with_data() override
    {
      delete_data_only();
      delete this;
    }

    void delete_data_only() override
    {
      MEM_delete(data);
      data = nullptr;
    }
  };

  /* Compact token: the payload address and extent live once in the control block. */
  const PageSharingInfo *info_ = nullptr;

 public:
  static constexpr size_t sharing_info_size_for_audit()
  {
    return sizeof(PageSharingInfo);
  }

  static bool valid_size(const int64_t size)
  {
    return size > 0 && uint64_t(size) <=
                           uint64_t(std::numeric_limits<size_t>::max() / sizeof(float[3])) &&
           size <= std::numeric_limits<int64_t>::max() / int64_t(sizeof(float[3]));
  }

 private:
  static SharedDisplacementPage allocate(const int64_t size, const bool zero)
  {
    SharedDisplacementPage page;
    if (!valid_size(size)) {
      return page;
    }
    auto *data = zero ? MEM_new_array_zeroed<float[3]>(size, "M05 displacement") :
                        MEM_new_array_uninitialized<float[3]>(size, "M05 displacement");
    if (data && !page.adopt(data, size)) {
      MEM_delete(data);
    }
    return page;
  }

  /* Two-phase adoption for a trusted, exclusively owned legacy directory.
   * During preparation no payload is attached, so failure retires only the
   * empty control blocks. The friend commits only after every slot is ready. */
  bool prepare_adoption(const int64_t size)
  {
    if (info_ || !valid_size(size)) {
      return false;
    }
    info_ = new (std::nothrow) PageSharingInfo(nullptr, size);
    return info_ != nullptr;
  }

  void commit_adoption(float (*&data)[3]) noexcept
  {
    BLI_assert(info_ && !info_->data && data);
    const_cast<PageSharingInfo *>(info_)->data = std::exchange(data, nullptr);
  }

 public:
  SharedDisplacementPage() = default;
  ~SharedDisplacementPage()
  {
    if (info_) {
      info_->remove_user_and_delete_if_last();
    }
  }

  SharedDisplacementPage(const SharedDisplacementPage &other) noexcept : info_(other.info_)
  {
    if (info_) {
      info_->add_user();
    }
  }

  SharedDisplacementPage(SharedDisplacementPage &&other) noexcept
  {
    swap(other);
  }

  SharedDisplacementPage &operator=(SharedDisplacementPage other) noexcept
  {
    swap(other);
    return *this;
  }

  void swap(SharedDisplacementPage &other) noexcept
  {
    std::swap(info_, other.info_);
  }

  /* Only for an exclusively owned MEM_new_array* allocation. On any failure
   * the caller retains ownership. On success it loses its raw owning pointer.
   * Do not use for legacy MDisps until its allocator and transfers are audited. */
  bool adopt(float (*&data)[3], const int64_t size)
  {
    if (info_ || !data || !valid_size(size) ||
        MEM_allocN_len(data) < size_t(size) * sizeof(float[3])) {
      return false;
    }
    auto *info = new (std::nothrow) PageSharingInfo(data, size);
    if (!info) {
      return false;
    }
    data = nullptr;
    info_ = info;
    return true;
  }

  static SharedDisplacementPage zeroed(const int64_t size)
  {
    return allocate(size, true);
  }

  /* For a complete overwrite under an exclusive boundary. Every byte must be
   * initialized before any read or publication to another owner. */
  static SharedDisplacementPage uninitialized_for_overwrite(const int64_t size)
  {
    return allocate(size, false);
  }

  static SharedDisplacementPage copy_of(const float (*source)[3], const int64_t size)
  {
    if (!source) {
      return {};
    }
    auto copy = allocate(size, false);
    if (copy.info_) {
      std::memcpy(copy.info_->data, source, size_t(size) * sizeof(float[3]));
    }
    return copy;
  }

  /* For known typed MEM allocations: preserve trailing capacity as well as
   * logical samples. General copy_of also accepts external buffers and must
   * not query their allocator metadata. */
  static SharedDisplacementPage copy_allocation(const float (*source)[3], const int64_t size)
  {
    SharedDisplacementPage copy;
    if (!source || !valid_size(size) ||
        MEM_allocN_len(source) < size_t(size) * sizeof(float[3])) {
      return copy;
    }
    auto *raw = static_cast<float (*)[3]>(MEM_dupalloc(source));
    if (raw && !copy.adopt(raw, size)) {
      MEM_delete(raw);
    }
    return copy;
  }

  const float (*data() const)[3]
  {
    return info_ ? info_->data : nullptr;
  }

  int64_t size() const
  {
    return info_ ? info_->size : 0;
  }

  bool is_exclusive() const
  {
    return info_ && info_->is_mutable();
  }

  /* No allocation on this path. Caller serializes owner acquisition until
   * the returned pointer is no longer in use. */
  float (*exclusive_mutable() noexcept)[3]
  {
    if (!is_exclusive()) {
      return nullptr;
    }
    info_->tag_ensured_mutable();
    return info_->data;
  }

  /* Allocate and initialize the replacement before retiring the old reference.
   * A null result on a nonempty page means failure; the old owner is unchanged. */
  float (*ensure_mutable())[3]
  {
    if (!info_) {
      return nullptr;
    }
    if (!is_exclusive()) {
      auto replacement = copy_allocation(data(), size());
      if (!replacement.info_) {
        return nullptr;
      }
      swap(replacement);
    }
    return exclusive_mutable();
  }
};

/* Non-owning index; retained page tokens must outlive every lookup. */
class RetainedHighAddressIndex {
  using Address = const float (*)[3];
  std::vector<Address> addresses_;

 public:
  void reserve(size_t count) { addresses_.reserve(count); }
  void add(const SharedDisplacementPage &page)
  {
    if (page.data()) {
      addresses_.push_back(page.data());
    }
  }
  void finalize()
  {
    std::sort(addresses_.begin(), addresses_.end(), std::less<Address>{});
    addresses_.erase(std::unique(addresses_.begin(), addresses_.end()), addresses_.end());
  }
  bool unlink(float (*&slot)[3]) const noexcept
  {
    if (slot && std::binary_search(addresses_.begin(), addresses_.end(),
                                   static_cast<Address>(slot), std::less<Address>{})) {
      slot = nullptr;
      return true;
    }
    return false;
  }
};

}  // namespace blender::bke::multires_layers
