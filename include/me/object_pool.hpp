#pragma once
// Fixed-type object pool with a free list.
//
// Why: every resting order needs a node. Calling new/delete per order puts the
// general-purpose allocator on the hot path (locks/size-class lookups, poor
// locality). The pool allocates objects in large chunks once and recycles them
// through a LIFO free list, so allocate/release are O(1) pointer pushes/pops and
// recently freed (cache-warm) nodes are reused first.
//
// Pointers stay valid until released: chunks are never moved or freed while the
// pool is alive. That stability is what lets the book keep raw Order* in its
// hash index and intrusive lists.

#include <cstddef>
#include <memory>
#include <vector>

namespace me {

template <typename T, std::size_t ChunkSize = 4096>
class ObjectPool {
 public:
  ObjectPool() = default;
  explicit ObjectPool(std::size_t initial_capacity) { reserve(initial_capacity); }

  ObjectPool(const ObjectPool&) = delete;
  ObjectPool& operator=(const ObjectPool&) = delete;
  ObjectPool(ObjectPool&&) noexcept = default;
  ObjectPool& operator=(ObjectPool&&) noexcept = default;

  // Returns a default-initialised-or-recycled slot. Caller must fully assign it.
  [[nodiscard]] T* allocate() {
    if (free_.empty()) grow();
    T* p = free_.back();
    free_.pop_back();
    return p;
  }

  void release(T* p) noexcept { free_.push_back(p); }  // capacity reserved in grow()

  void reserve(std::size_t n) {
    while (capacity() < n) grow();
  }

  [[nodiscard]] std::size_t capacity() const noexcept { return chunks_.size() * ChunkSize; }

 private:
  void grow() {
    chunks_.push_back(std::make_unique<T[]>(ChunkSize));
    T* base = chunks_.back().get();
    // Reserve free-list capacity for every slot ever created so release()
    // never reallocates (keeps it noexcept and allocation-free).
    free_.reserve(capacity());
    for (std::size_t i = ChunkSize; i-- > 0;) free_.push_back(base + i);
  }

  std::vector<std::unique_ptr<T[]>> chunks_;
  std::vector<T*> free_;
};

}  // namespace me
