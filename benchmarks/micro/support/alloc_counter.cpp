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

// Identifies the current memory measurement run. Each allocation's header records the
// run it was counted in, or 0 if it wasn't counted, so that freeing memory reduces the
// live total only if that memory was allocated during the same run.
static std::atomic<uint64_t> s_generation{0};

// Totals across every thread. Relaxed ordering is enough, as long as each benchmark
// waits for the SDK threads to finish their work before its loop ends, e.g. by calling
// Core::Stop(), which joins them.
static std::atomic<uint64_t> s_alloc_count{0};
static std::atomic<uint64_t> s_alloc_bytes{0};
static std::atomic<int64_t> s_live_bytes{0};
static std::atomic<int64_t> s_peak_live_bytes{0};

// Every allocation is prefixed with a header that records its size, so that freeing it
// can update the live total. The header occupies the end of a prefix that keeps the
// caller's bytes aligned: 16 bytes for ordinary allocations, or the requested alignment
// for over-aligned ones, if that's larger.
//
//   raw (from malloc)                         user (returned to the caller)
//   |                                         |
//   v                                         v
//   +-----------------+-----------------------+---------------------------+
//   | padding         | AllocHeader (16)      | size bytes                |
//   +-----------------+-----------------------+---------------------------+
//   |<------------- prefix_size ------------->|
//
// e.g. operator new(24, std::align_val_t{64}) allocates 88 bytes at a 64-byte boundary,
// with 48 bytes of padding, the header at offset 48, and user bytes at offset 64. A
// plain operator new(24) allocates 40 bytes, with no padding.
struct AllocHeader {
  uint64_t size;
  uint64_t generation;
};
static constexpr size_t MIN_PREFIX_SIZE = sizeof(AllocHeader);
static_assert(
    MIN_PREFIX_SIZE % alignof(std::max_align_t) == 0,
    "The header must preserve malloc's alignment"
);

static size_t prefix_size_for(size_t alignment) {
  return alignment > MIN_PREFIX_SIZE ? alignment : MIN_PREFIX_SIZE;
}

static AllocHeader* header_of(void* user) {
  return reinterpret_cast<AllocHeader*>(static_cast<char*>(user) - sizeof(AllocHeader));
}

// Records an allocation in the totals, if counting is enabled, and returns the
// generation to store in its header
static uint64_t record_allocation(size_t size) noexcept {
  if (!s_counting.load(std::memory_order_relaxed)) {
    return 0;
  }
  s_alloc_count.fetch_add(1, std::memory_order_relaxed);
  s_alloc_bytes.fetch_add(size, std::memory_order_relaxed);

  // Raise the peak if this allocation brings the live total above it
  const auto signed_size = static_cast<int64_t>(size);
  const int64_t live =
      s_live_bytes.fetch_add(signed_size, std::memory_order_relaxed) + signed_size;
  int64_t peak = s_peak_live_bytes.load(std::memory_order_relaxed);
  while (live > peak && !s_peak_live_bytes.compare_exchange_weak(
                            peak, live, std::memory_order_relaxed
                        )) {
  }
  return s_generation.load(std::memory_order_relaxed);
}

static void record_free(void* user) noexcept {
  const AllocHeader* header = header_of(user);
  if (header->generation == 0 || !s_counting.load(std::memory_order_relaxed) ||
      header->generation != s_generation.load(std::memory_order_relaxed)) {
    return;
  }
  s_live_bytes.fetch_sub(static_cast<int64_t>(header->size), std::memory_order_relaxed);
}

// Writes the header in front of the caller's bytes and returns a pointer to them
static void* finish_alloc(void* raw, size_t prefix_size, size_t size) noexcept {
  void* user = static_cast<char*>(raw) + prefix_size;
  AllocHeader* header = header_of(user);
  header->size = size;
  header->generation = record_allocation(size);
  return user;
}

// Reports a failed allocation the way the caller's form of operator new requires:
// nothrow forms return null, and the others throw
static void* fail_alloc(bool nothrow) {
  if (nothrow) {
    return nullptr;
  }
  throw std::bad_alloc();
}

static void* counted_alloc(size_t size, bool nothrow) {
  const size_t prefix_size = prefix_size_for(0);

  // Adding the prefix would overflow, so no allocation can hold the request
  if (size > SIZE_MAX - prefix_size) {
    return fail_alloc(nothrow);
  }
  void* raw = std::malloc(prefix_size + size);

  // Allocation failed; report it to the caller
  if (raw == nullptr) {
    return fail_alloc(nothrow);
  }
  return finish_alloc(raw, prefix_size, size);
}

static void* counted_aligned_alloc(size_t size, std::align_val_t align, bool nothrow) {
  const auto alignment = static_cast<size_t>(align);
  const size_t prefix_size = prefix_size_for(alignment);

  // Adding the prefix would overflow, so no allocation can hold the request
  if (size > SIZE_MAX - prefix_size) {
    return fail_alloc(nothrow);
  }
  const size_t request_size = prefix_size + size;
#ifdef _MSC_VER
  // MSVC's CRT has no aligned_alloc, and its _aligned_malloc must be paired with
  // _aligned_free, which counted_aligned_free calls
  void* raw = _aligned_malloc(request_size, alignment);
#else
  // posix_memalign, unlike aligned_alloc, doesn't require the size to be a multiple of
  // the alignment, and its result may be passed to free
  void* raw = nullptr;
  if (posix_memalign(&raw, alignment, request_size) != 0) {
    raw = nullptr;
  }
#endif

  // Allocation failed; report it to the caller
  if (raw == nullptr) {
    return fail_alloc(nothrow);
  }
  return finish_alloc(raw, prefix_size, size);
}

static void counted_free(void* user) noexcept {
  // delete nullptr is a no-op
  if (user == nullptr) {
    return;
  }
  record_free(user);
  std::free(static_cast<char*>(user) - prefix_size_for(0));
}

static void counted_aligned_free(void* user, std::align_val_t align) noexcept {
  // delete nullptr is a no-op
  if (user == nullptr) {
    return;
  }
  record_free(user);
  void* raw = static_cast<char*>(user) - prefix_size_for(static_cast<size_t>(align));
#ifdef _MSC_VER
  _aligned_free(raw);
#else
  std::free(raw);
#endif
}

namespace datadog::bench {

void AllocCountingMemoryManager::Start() {
  s_alloc_count.store(0, std::memory_order_relaxed);
  s_alloc_bytes.store(0, std::memory_order_relaxed);
  s_live_bytes.store(0, std::memory_order_relaxed);
  s_peak_live_bytes.store(0, std::memory_order_relaxed);
  s_generation.fetch_add(1, std::memory_order_relaxed);
  s_counting.store(true, std::memory_order_relaxed);
}

void AllocCountingMemoryManager::Stop(Result& result) {
  s_counting.store(false, std::memory_order_relaxed);
  result.num_allocs =
      static_cast<int64_t>(s_alloc_count.load(std::memory_order_relaxed));
  result.total_allocated_bytes =
      static_cast<int64_t>(s_alloc_bytes.load(std::memory_order_relaxed));
  result.max_bytes_used = s_peak_live_bytes.load(std::memory_order_relaxed);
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

void operator delete(void* ptr, std::align_val_t align) noexcept {
  counted_aligned_free(ptr, align);
}

void operator delete[](void* ptr, std::align_val_t align) noexcept {
  counted_aligned_free(ptr, align);
}

void operator delete(void* ptr, size_t, std::align_val_t align) noexcept {
  counted_aligned_free(ptr, align);
}

void operator delete[](void* ptr, size_t, std::align_val_t align) noexcept {
  counted_aligned_free(ptr, align);
}

void operator delete(
    void* ptr, std::align_val_t align, const std::nothrow_t&
) noexcept {
  counted_aligned_free(ptr, align);
}

void operator delete[](
    void* ptr, std::align_val_t align, const std::nothrow_t&
) noexcept {
  counted_aligned_free(ptr, align);
}
