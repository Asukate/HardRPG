#pragma once
#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>

namespace canvas2d {

// A block of bytes whose allocation can fail quietly. Asking "is there room?"
// first and then resizing a vector closed games: the other picture worker took
// the room in between, and a failed operator new ends the program on the Vita.
class Bytes {
public:
    Bytes() = default;
    Bytes(const Bytes &) = delete;
    Bytes &operator=(const Bytes &) = delete;
    Bytes(Bytes &&o) noexcept { swap(o); }
    void swap(Bytes &o) { std::swap(p_, o.p_); std::swap(n_, o.n_); }
    ~Bytes() { reset(); }
    bool alloc(size_t n) {
        reset();
        p_ = static_cast<uint8_t *>(::operator new(n, std::nothrow));
        n_ = p_ ? n : 0;
        return p_ != nullptr;
    }
    void reset() { ::operator delete(p_); p_ = nullptr; n_ = 0; }
    uint8_t *data() { return p_; }
    size_t size() const { return n_; }
    bool empty() const { return n_ == 0; }

private:
    uint8_t *p_ = nullptr;
    size_t n_ = 0;
};

}  // namespace canvas2d
