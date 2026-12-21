/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <utility>
#include "BLI_implicit_sharing.hh"
#include "MEM_guardedalloc.h"

namespace blender::bke::multires_layers {

/* Isolated M05-V00 primitive. No production integration.
 * The caller serializes access to each descriptor, including copy acquisition
 * versus mutation. A mutable pointer must not escape that exclusive interval.
 * Separate immutable owners may read concurrently. */
class SharedDisplacementPage {
  float (*data_)[3] = nullptr;
  const ImplicitSharingInfo *info_ = nullptr;
  int64_t size_ = 0;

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

  /* Allocate an independent zeroed page; absent pages remain absent. */
  static SharedDisplacementPage zeroed(const int64_t size)
  {
    SharedDisplacementPage page;
    if (size <= 0) {
      return page;
    }
    auto *data = MEM_new_array_zeroed<float[3]>(size, "M05 V00 displacement");
    if (!data) {
      return page;
    }
    try {
      page.info_ = implicit_sharing::info_for_mem_free(data);
    }
    catch (...) {
      MEM_delete(data);
      throw;
    }
    page.data_ = data;
    page.size_ = size;
    return page;
  }

  const float (*data() const)[3]
  {
    return data_;
  }

  int64_t size() const
  {
    return size_;
  }

  /* Null does not materialize. Caller must hold the exclusive write boundary. */
  float (*ensure_mutable())[3]
  {
    if (data_) {
      implicit_sharing::make_trivial_data_mutable(&data_, &info_, size_);
    }
    return data_;
  }
};

}  // namespace blender::bke::multires_layers
