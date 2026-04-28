#pragma once

#include <cstddef>
#include <memory>
#include <new>
#include <utility>

struct BaseControl {
  enum class Switch { Destroyer, Deleter };

  size_t shared_count{1};
  size_t weak_count{0};
  void (*impl)(Switch, BaseControl*);
};

template <typename U, typename Del = std::default_delete<U>,
          typename Alloc = std::allocator<U>>
struct BlockRegular : BaseControl {
  U* ptr;
  [[no_unique_address]] Del deleter;
  [[no_unique_address]] Alloc alloc;
  using AllocTraits = std::allocator_traits<Alloc>;

  BlockRegular(U* pointer, Del del = Del(), Alloc allocator = Alloc())
      : ptr(pointer), deleter(std::move(del)), alloc(std::move(allocator)) {
    BaseControl::impl = &helper;
  }

  static void destroy(BaseControl* block) {
    using This = BlockRegular<U, Del, Alloc>;
    This* ptr = reinterpret_cast<This*>(block);
    ptr->deleter(ptr->ptr);
  }

  static void deler(BaseControl* block) {
    using This = BlockRegular<U, Del, Alloc>;
    This* ptr = reinterpret_cast<This*>(block);
    using BlockAlloc =
        typename std::allocator_traits<Alloc>::template rebind_alloc<This>;
    using BlockAllocTraits = std::allocator_traits<BlockAlloc>;
    BlockAlloc local_allocator = ptr->alloc;
    BlockAllocTraits::destroy(local_allocator, ptr);
    BlockAllocTraits::deallocate(local_allocator, ptr, 1);
  }

  static void helper(Switch num, BaseControl* block) {
    int point = static_cast<int>(num);
    if (point == 0) {
      destroy(block);
    } else {
      deler(block);
    }
  }
};

struct Tag {};

template <typename U, typename Alloc = std::allocator<U>>
struct BlockShared : BaseControl {
  alignas(U) std::byte buffer[sizeof(U)];
  [[no_unique_address]] Alloc alloc;

  U* get_ptr() { return std::launder(reinterpret_cast<U*>(buffer)); }

  using AllocTraits = std::allocator_traits<Alloc>;

  template <typename... Args>
  BlockShared([[maybe_unused]] Tag trash, Alloc allocator, Args&&... args)
      : alloc(std::move(allocator)) {
    AllocTraits::construct(alloc, get_ptr(), std::forward<Args>(args)...);
    BaseControl::impl = &helper;
  }

  template <typename... Args>
  BlockShared(Args&&... args) {
    std::allocator<U> alloc;
    AllocTraits::construct(alloc, get_ptr(), std::forward<Args>(args)...);
    BaseControl::impl = &helper;
  }

  static void destroy(BaseControl* block) {
    using This = BlockShared<U, Alloc>;
    This* ptr = reinterpret_cast<This*>(block);
    AllocTraits::destroy(ptr->alloc, ptr->get_ptr());
  }

  static void deler(BaseControl* block) {
    using This = BlockShared<U, Alloc>;
    This* ptr = reinterpret_cast<This*>(block);
    using BlockAlloc =
        typename std::allocator_traits<Alloc>::template rebind_alloc<This>;
    using BlockAllocTraits = std::allocator_traits<BlockAlloc>;
    BlockAlloc local_allocator = ptr->alloc;
    std::destroy_at(ptr);
    BlockAllocTraits::deallocate(local_allocator, ptr, 1);
  }

  static void helper(Switch num, BaseControl* block) {
    int point = static_cast<int>(num);
    if (point == 0) {
      destroy(block);
    } else {
      deler(block);
    }
  }
};

template <typename T>
class SharedPtr {
 private:
  T* ptr_ = nullptr;
  BaseControl* block_ = nullptr;

  void destroy() {
    if (block_ == nullptr) {
      return;
    }
    --block_->shared_count;
    if (block_->shared_count == 0) {
      block_->impl(BaseControl::Switch::Destroyer, block_);
      if (block_->weak_count == 0) {
        block_->impl(BaseControl::Switch::Deleter, block_);
        ;
      }
    }
    ptr_ = nullptr;
    block_ = nullptr;
  }

  template <typename Allocator, typename... Args>
  void help_create(Allocator&& alloc, Args&&... args) {
    using Traits = std::allocator_traits<Allocator>;
    auto* data = Traits::allocate(alloc, 1);
    try {
      Traits::construct(alloc, data, std::forward<Args>(args)...);
    } catch (...) {
      Traits::deallocate(alloc, data, 1);
      throw;
    }
    block_ = data;
    ptr_ = data->ptr;
  }

 public:
  template <typename>
  friend class SharedPtr;

  template <typename>
  friend class WeakPtr;

  template <typename Type, typename... Args>
  friend SharedPtr<Type> MakeShared(Args&&...);
  template <typename Type, typename Allocator, typename... Args>
  friend SharedPtr<Type> AllocateShared(Allocator, Args&&...);

  SharedPtr() = default;

  SharedPtr(std::nullptr_t) {}

  SharedPtr(T* ptr) {
    std::allocator<BlockRegular<T>> alloc;
    help_create(std::move(alloc), ptr);
  }

  template <typename Del>
  SharedPtr(T* ptr, Del deleter) {
    std::allocator<BlockRegular<T, Del>> alloc;
    help_create(std::move(alloc), ptr, std::move(deleter));
  }

  template <typename Del, typename Alloc>
  SharedPtr(T* ptr, Del deleter, Alloc allocator) {
    using BlockAlloc = typename std::allocator_traits<
        Alloc>::template rebind_alloc<BlockRegular<T, Del, Alloc>>;
    BlockAlloc alloc(allocator);
    help_create(std::move(alloc), ptr, std::move(deleter),
                std::move(allocator));
  }

  template <typename U>
    requires std::convertible_to<U*, T*>
  SharedPtr(SharedPtr<U>&& oth) noexcept
      : ptr_(std::exchange(oth.ptr_, nullptr)),
        block_(std::exchange(oth.block_, nullptr)) {}

  SharedPtr(SharedPtr&& oth) noexcept
      : ptr_(std::exchange(oth.ptr_, nullptr)),
        block_(std::exchange(oth.block_, nullptr)) {}

  template <typename U>
    requires std::convertible_to<U*, T*>
  SharedPtr(const SharedPtr<U>& other)
      : ptr_(other.ptr_), block_(other.block_) {
    if (block_ != nullptr) {
      ++block_->shared_count;
    }
  }

  SharedPtr(const SharedPtr& other) : ptr_(other.ptr_), block_(other.block_) {
    if (block_ != nullptr) {
      ++block_->shared_count;
    }
  }

  SharedPtr& operator=(const SharedPtr& other) {
    if (this != &other) {
      destroy();
      ptr_ = other.ptr_;
      block_ = other.block_;
      if (block_ != nullptr) {
        ++block_->shared_count;
      }
    }
    return *this;
  }

  template <typename U>
    requires std::convertible_to<U*, T*>
  SharedPtr& operator=(const SharedPtr<U>& other) {
    destroy();
    ptr_ = other.ptr_;
    block_ = other.block_;
    if (block_ != nullptr) {
      ++block_->shared_count;
    }
    return *this;
  }

  SharedPtr& operator=(SharedPtr&& other) noexcept {
    if (this != &other) {
      destroy();
      ptr_ = std::exchange(other.ptr_, nullptr);
      block_ = std::exchange(other.block_, nullptr);
    }
    return *this;
  }

  template <typename U>
    requires std::convertible_to<U*, T*>
  SharedPtr& operator=(SharedPtr<U>&& other) noexcept {
    destroy();
    ptr_ = std::exchange(other.ptr_, nullptr);
    block_ = std::exchange(other.block_, nullptr);
    return *this;
  }

  ~SharedPtr() { destroy(); }

  size_t use_count() const {
    return block_ == nullptr ? 0 : block_->shared_count;
  }

  operator bool() const { return ptr_ != nullptr; }

  void reset() { destroy(); }

  T* get() const { return ptr_; }
  T& operator*() const { return *ptr_; }
  T* operator->() const { return ptr_; }
};

template <typename T, typename... Args>
SharedPtr<T> MakeShared(Args&&... args) {
  SharedPtr<T> ans;
  using Block = BlockShared<T>;
  using BlockAlloc = std::allocator<Block>;
  BlockAlloc alloc;
  using Traits = std::allocator_traits<BlockAlloc>;
  auto* data = Traits::allocate(alloc, 1);
  try {
    Traits::construct(alloc, data, std::forward<Args>(args)...);
  } catch (...) {
    Traits::deallocate(alloc, data, 1);
    throw;
  }
  ans.block_ = data;
  ans.ptr_ = data->get_ptr();
  return ans;
}

template <typename T, typename Alloc, typename... Args>
SharedPtr<T> AllocateShared(Alloc allocator, Args&&... args) {
  using Block = BlockShared<T, Alloc>;
  using BlockAlloc =
      typename std::allocator_traits<Alloc>::template rebind_alloc<Block>;
  BlockAlloc alloc(allocator);
  SharedPtr<T> ans;
  using Traits = std::allocator_traits<BlockAlloc>;
  auto* data = Traits::allocate(alloc, 1);
  try {
    std::construct_at(data, Tag{}, allocator, std::forward<Args>(args)...);
  } catch (...) {
    Traits::deallocate(alloc, data, 1);
    throw;
  }
  ans.block_ = data;
  ans.ptr_ = data->get_ptr();
  return ans;
}

template <typename T>
class WeakPtr {
 private:
  T* ptr_ = nullptr;
  BaseControl* block_ = nullptr;

  void destroy() {
    if (block_ == nullptr) {
      return;
    }
    --block_->weak_count;
    if (block_->weak_count == 0 && block_->shared_count == 0) {
      block_->impl(BaseControl::Switch::Deleter, block_);
      ;
    }
    ptr_ = nullptr;
    block_ = nullptr;
  }

 public:
  template <typename>
  friend class WeakPtr;

  template <typename>
  friend class SharedPtr;

  WeakPtr() = default;
  ~WeakPtr() { destroy(); }

  template <typename U>
    requires std::convertible_to<U*, T*>
  WeakPtr(WeakPtr<U>&& oth) noexcept
      : ptr_(std::exchange(oth.ptr_, nullptr)),
        block_(std::exchange(oth.block_, nullptr)) {}

  WeakPtr(WeakPtr&& oth) noexcept
      : ptr_(std::exchange(oth.ptr_, nullptr)),
        block_(std::exchange(oth.block_, nullptr)) {}

  template <typename U>
    requires std::convertible_to<U*, T*>
  WeakPtr(const WeakPtr<U>& other) : ptr_(other.ptr_), block_(other.block_) {
    if (block_ != nullptr) {
      ++block_->weak_count;
    }
  }

  WeakPtr(const WeakPtr& other) : ptr_(other.ptr_), block_(other.block_) {
    if (block_ != nullptr) {
      ++block_->weak_count;
    }
  }

  template <typename U>
    requires std::convertible_to<U*, T*>
  WeakPtr(const SharedPtr<U>& other) : ptr_(other.ptr_), block_(other.block_) {
    if (block_ != nullptr) {
      ++block_->weak_count;
    }
  }

  bool expired() const {
    return block_ == nullptr || block_->shared_count == 0;
  }

  SharedPtr<T> lock() const {
    // if nullptr or shared_cnt == 0 => UB
    ++block_->shared_count;
    SharedPtr<T> ans;
    ans.block_ = block_;
    ans.ptr_ = ptr_;
    return ans;
  }

  WeakPtr& operator=(const WeakPtr& other) {
    if (this != &other) {
      destroy();
      ptr_ = other.ptr_;
      block_ = other.block_;
      if (block_ != nullptr) {
        ++block_->weak_count;
      }
    }
    return *this;
  }

  template <typename U>
    requires std::convertible_to<U*, T*>
  WeakPtr& operator=(const WeakPtr<U>& other) {
    destroy();
    ptr_ = other.ptr_;
    block_ = other.block_;
    if (block_ != nullptr) {
      ++block_->weak_count;
    }
    return *this;
  }

  WeakPtr& operator=(WeakPtr&& other) noexcept {
    if (this != &other) {
      destroy();
      ptr_ = std::exchange(other.ptr_, nullptr);
      block_ = std::exchange(other.block_, nullptr);
    }
    return *this;
  }

  template <typename U>
    requires std::convertible_to<U*, T*>
  WeakPtr& operator=(WeakPtr<U>&& other) noexcept {
    destroy();
    ptr_ = std::exchange(other.ptr_, nullptr);
    block_ = std::exchange(other.block_, nullptr);
    return *this;
  }

  template <typename U>
    requires std::convertible_to<U*, T*>
  WeakPtr& operator=(const SharedPtr<U>& other) {
    ptr_ = other.ptr_;
    block_ = other.block_;
    if (block_ != nullptr) {
      ++block_->weak_count;
    }
  }

  operator bool() const { return !expired(); }
};