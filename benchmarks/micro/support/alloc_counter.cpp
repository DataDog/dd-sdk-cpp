// Unless explicitly stated otherwise all files in this repository are licensed
// under the Apache License Version 2.0.
//
// This product includes software developed at Datadog (https://www.datadoghq.com/).
// Copyright 2025-Present Datadog, Inc.

#include "micro/support/alloc_counter.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

#ifdef _MSC_VER
#include <malloc.h>
#endif

// Whether allocations are being counted. Google Benchmark measures memory in a run of
// its own, so counting is enabled only between Start() and Stop(): outside that run,
// such as in timed and Callgrind runs, each allocation pays only for an uncontended
// load of this flag, not for updates of totals shared with every other thread.
static std::atomic<bool> s_counting{false};

// Totals across every thread. Relaxed ordering is enough, as long as each benchmark
// waits for the SDK threads to finish their work before its loop ends, e.g. by calling
// Core::Stop(), which joins them.
static std::atomic<uint64_t> s_alloc_count{0};
static std::atomic<uint64_t> s_alloc_bytes{0};

static void record_allocation(size_t size) noexcept {
  if (!s_counting.load(std::memory_order_relaxed)) {
    return;
  }
  s_alloc_count.fetch_add(1, std::memory_order_relaxed);
  s_alloc_bytes.fetch_add(size, std::memory_order_relaxed);
}

static void* counted_alloc(size_t size, bool nothrow) {
  record_allocation(size);

  // operator new(0) must return a unique non-null pointer, but malloc(0) may return
  // null
  void* ptr = std::malloc(size == 0 ? 1 : size);

  // Allocation failed; report it the way the caller's form of operator new requires
  if (ptr == nullptr && !nothrow) {
    throw std::bad_alloc();
  }
  return ptr;
}

static void* counted_aligned_alloc(size_t size, std::align_val_t align, bool nothrow) {
  record_allocation(size);

  const size_t alignment = static_cast<size_t>(align);
  const size_t request_size = size == 0 ? 1 : size;
#ifdef _MSC_VER
  // MSVC's CRT has no aligned_alloc, and its _aligned_malloc must be paired with
  // _aligned_free, which counted_aligned_free calls
  void* ptr = _aligned_malloc(request_size, alignment);
#else
  // posix_memalign, unlike aligned_alloc, doesn't require the size to be a multiple of
  // the alignment, and its result may be passed to free
  void* ptr = nullptr;
  if (posix_memalign(&ptr, alignment, request_size) != 0) {
    ptr = nullptr;
  }
#endif

  // Allocation failed; report it the way the caller's form of operator new requires
  if (ptr == nullptr && !nothrow) {
    throw std::bad_alloc();
  }
  return ptr;
}

static void counted_free(void* ptr) noexcept { std::free(ptr); }

static void counted_aligned_free(void* ptr) noexcept {
#ifdef _MSC_VER
  _aligned_free(ptr);
#else
  std::free(ptr);
#endif
}

namespace datadog::bench {

void AllocCountingMemoryManager::Start() {
  s_alloc_count.store(0, std::memory_order_relaxed);
  s_alloc_bytes.store(0, std::memory_order_relaxed);
  s_counting.store(true, std::memory_order_relaxed);
}

void AllocCountingMemoryManager::Stop(Result& result) {
  s_counting.store(false, std::memory_order_relaxed);
  result.num_allocs =
      static_cast<int64_t>(s_alloc_count.load(std::memory_order_relaxed));
  result.total_allocated_bytes =
      static_cast<int64_t>(s_alloc_bytes.load(std::memory_order_relaxed));
}

}  // namespace datadog::bench

// Replacements for every form of the global allocation and deallocation functions.
// Aligned forms are routed to the aligned allocator, since on Windows the memory it
// returns has to be released with _aligned_free.

void* operator new(size_t size) { return counted_alloc(size, false); }

void* operator new[](size_t size) { return counted_alloc(size, false); }

void* operator new(size_t size, const std::nothrow_t&) noexcept {
  return counted_alloc(size, true);
}

void* operator new[](size_t size, const std::nothrow_t&) noexcept {
  return counted_alloc(size, true);
}

void* operator new(size_t size, std::align_val_t align) {
  return counted_aligned_alloc(size, align, false);
}

void* operator new[](size_t size, std::align_val_t align) {
  return counted_aligned_alloc(size, align, false);
}

void* operator new(
    size_t size, std::align_val_t align, const std::nothrow_t&
) noexcept {
  return counted_aligned_alloc(size, align, true);
}

void* operator new[](
    size_t size, std::align_val_t align, const std::nothrow_t&
) noexcept {
  return counted_aligned_alloc(size, align, true);
}

void operator delete(void* ptr) noexcept { counted_free(ptr); }

void operator delete[](void* ptr) noexcept { counted_free(ptr); }

void operator delete(void* ptr, size_t) noexcept { counted_free(ptr); }

void operator delete[](void* ptr, size_t) noexcept { counted_free(ptr); }

void operator delete(void* ptr, const std::nothrow_t&) noexcept { counted_free(ptr); }

void operator delete[](void* ptr, const std::nothrow_t&) noexcept { counted_free(ptr); }

void operator delete(void* ptr, std::align_val_t) noexcept {
  counted_aligned_free(ptr);
}

void operator delete[](void* ptr, std::align_val_t) noexcept {
  counted_aligned_free(ptr);
}

void operator delete(void* ptr, size_t, std::align_val_t) noexcept {
  counted_aligned_free(ptr);
}

void operator delete[](void* ptr, size_t, std::align_val_t) noexcept {
  counted_aligned_free(ptr);
}

void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
  counted_aligned_free(ptr);
}

void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
  counted_aligned_free(ptr);
}
