/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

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
class SharedDisplacementPage {
  class PageSharingInfo final : public ImplicitSharingInfo {
    float (*data_)[3];

   public:
    explicit PageSharingInfo(float (*data)[3]) : data_(data) {}

   private:
    void delete_self_with_data() override
    {
      MEM_delete(data_);
      delete this;
    }
  };

  float (*data_)[3] = nullptr;
  const ImplicitSharingInfo *info_ = nullptr;
  int64_t size_ = 0;

  static bool valid_size(const int64_t size)
  {
    return size > 0 && uint64_t(size) <=
                           uint64_t(std::numeric_limits<size_t>::max() / sizeof(float[3])) &&
           size <= std::numeric_limits<int64_t>::max() / int64_t(sizeof(float[3]));
  }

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

 public:
  SharedDisplacementPage() = default;
  ~SharedDisplacementPage()
  {
    implicit_sharing::free_shared_data(&data_, &info_);
  }

  SharedDisplacementPage(const SharedDisplacementPage &other) : size_(other.size_)
  {
    implicit_sharing::copy_shared_pointer(other.data_, other.info_, &data_, &info_);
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
    std::swap(data_, other.data_);
    std::swap(info_, other.info_);
    std::swap(size_, other.size_);
  }

  /* Only for an exclusively owned MEM_new_array* allocation. On any failure
   * the caller retains ownership. On success it loses its raw owning pointer.
   * Do not use for legacy MDisps until its allocator and transfers are audited. */
  bool adopt(float (*&data)[3], const int64_t size)
  {
    if (data_ || !data || !valid_size(size) ||
        MEM_allocN_len(data) < size_t(size) * sizeof(float[3])) {
      return false;
    }
    auto *info = new (std::nothrow) PageSharingInfo(data);
    if (!info) {
      return false;
    }
    data_ = std::exchange(data, nullptr);
    size_ = size;
    info_ = info;
    return true;
  }

  static SharedDisplacementPage zeroed(const int64_t size)
  {
    return allocate(size, true);
  }

  static SharedDisplacementPage copy_of(const float (*source)[3], const int64_t size)
  {
    if (!source) {
      return {};
    }
    auto copy = allocate(size, false);
    if (copy.data_) {
      std::memcpy(copy.data_, source, size_t(size) * sizeof(float[3]));
    }
    return copy;
  }

  const float (*data() const)[3]
  {
    return data_;
  }

  int64_t size() const
  {
    return size_;
  }

  bool is_exclusive() const
  {
    return info_ && info_->is_mutable();
  }

  /* Allocate and initialize the replacement before retiring the old reference.
   * A null result on a nonempty page means failure; the old owner is unchanged. */
  float (*ensure_mutable())[3]
  {
    if (!data_) {
      return nullptr;
    }
    if (!is_exclusive()) {
      auto replacement = copy_of(data_, size_);
      if (!replacement.data_) {
        return nullptr;
      }
      swap(replacement);
    }
    info_->tag_ensured_mutable();
    return data_;
  }
};

}  // namespace blender::bke::multires_layers
