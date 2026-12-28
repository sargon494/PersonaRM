#pragma once

// Save states of the Native runtime (docs/CTR_RUNTIME.md, "Save states"). Each component has one function that
// walks its state both ways: with a StateIo writing, it appends the fields to bytes; with one reading, it sets them
// from those bytes in the same order. Saving and loading are the same code, so they cannot drift apart; a field
// added to a component must be added to its function (src/ctr/state.cpp) and kStateVersion bumped.

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace personarm::ctr {

class Runtime;

class StateIo {
public:
    /// Writes to `out`.
    explicit StateIo(std::vector<uint8_t>* out) : out_(out) {}
    /// Reads `size` bytes from `data`; past their end it reads zeros and Ok() turns false.
    StateIo(const uint8_t* data, size_t size) : at_(data), end_(data + size) {}

    bool Loading() const { return out_ == nullptr; }
    bool Ok() const { return ok_; }
    size_t Left() const { return size_t(end_ - at_); }
    void Fail() { ok_ = false; }

    void Bytes(void* p, size_t n) {
        if (out_) {
            const auto* b = static_cast<const uint8_t*>(p);
            out_->insert(out_->end(), b, b + n);
        } else if (!ok_ || Left() < n) {
            ok_ = false;
            std::memset(p, 0, n);
        } else {
            std::memcpy(p, at_, n);
            at_ += n;
        }
    }
    template <typename... T> void All(T&... v) { ((*this)(v), ...); }

    /// Plain values as their bytes (pointers among them are the caller's to set again after loading); anything else
    /// through its Serialize(StateIo&, T&), found next to its type.
    template <typename T> void operator()(T& v) {
        if constexpr (std::is_trivially_copyable_v<T>) Bytes(&v, sizeof v);
        else Serialize(*this, v);
    }
    template <typename T, size_t N> void operator()(T (&a)[N]) {
        if constexpr (std::is_trivially_copyable_v<T>) Bytes(a, sizeof a);
        else for (T& e : a) (*this)(e);
    }
    template <typename T, size_t N> void operator()(std::array<T, N>& a) {
        if constexpr (std::is_trivially_copyable_v<T>) Bytes(a.data(), sizeof a);
        else for (T& e : a) (*this)(e);
    }
    template <typename A, typename B> void operator()(std::pair<A, B>& p) { All(p.first, p.second); }
    void operator()(std::string& s) {
        uint64_t n = s.size();
        if (Count(n)) s.resize(size_t(n));
        if (n) Bytes(&s[0], size_t(n));
    }
    template <typename T> void operator()(std::vector<T>& v) {
        uint64_t n = v.size();
        if (Count(n)) v.resize(size_t(n));
        if constexpr (std::is_trivially_copyable_v<T>) { if (!v.empty()) Bytes(v.data(), v.size() * sizeof(T)); }
        else for (T& e : v) (*this)(e);
    }
    template <typename K, typename V> void operator()(std::map<K, V>& m) {
        uint64_t n = m.size();
        if (!Loading()) {
            (*this)(n);
            for (auto& [key, value] : m) { K k = key; (*this)(k); (*this)(value); }
            return;
        }
        Count(n);
        m.clear();
        for (uint64_t i = 0; i < n && ok_; ++i) {
            K k{};
            (*this)(k);
            (*this)(m[k]);
        }
    }
    template <typename T> void operator()(std::unique_ptr<T>& p) {
        if (Loading()) p = std::make_unique<T>();
        (*this)(*p);
    }
    template <typename T> void operator()(std::shared_ptr<T>& p) {
        bool has = p != nullptr;
        (*this)(has);
        if (Loading()) p = has ? std::make_shared<T>() : nullptr;
        if (has) (*this)(*p);
    }

    /// The folder host paths under it are kept relative to (a run's --save-dir), so a state follows its folder.
    std::string root;
    void Path(std::string& p) {
        const char kRelative = '\x01';
        std::string s = !Loading() && !root.empty() && p.rfind(root, 0) == 0 ? kRelative + p.substr(root.size()) : p;
        (*this)(s);
        if (Loading()) p = !s.empty() && s[0] == kRelative ? root + s.substr(1) : s;
    }

private:
    // a count: written as it is, or read and checked against the bytes left (each element takes one at least)
    bool Count(uint64_t& n) {
        (*this)(n);
        if (Loading() && n > Left()) ok_ = false, n = 0;
        return Loading();
    }
    std::vector<uint8_t>* out_ = nullptr;
    const uint8_t* at_ = nullptr;
    const uint8_t* end_ = nullptr;
    bool ok_ = true;
};

/// The whole machine as a file's bytes, at a frame's end (docs/CTR_RUNTIME.md, "Save states").
std::vector<uint8_t> SaveState(Runtime& rt);
/// Puts a state back; false with a message, the runtime untouched, for a state of another game, another version of
/// it, another PersonaRM, or a damaged one.
bool LoadState(Runtime& rt, const std::vector<uint8_t>& state, std::string* err);
/// SaveState in two halves, for the autosave: the machine into `out` (its memory kept) at a frame's end, and the
/// checksum, which another thread can do before writing.
void CaptureState(Runtime& rt, std::vector<uint8_t>& out);
void SealState(std::vector<uint8_t>& state);
bool WriteStateFile(const std::vector<uint8_t>& state, const std::string& path, std::string* err);
/// The same with a file, written whole or not at all.
bool SaveStateFile(Runtime& rt, const std::string& path, std::string* err);
bool LoadStateFile(Runtime& rt, const std::string& path, std::string* err);

} // namespace personarm::ctr
