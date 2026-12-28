#pragma once

#include <cstdint>
#include <vector>

namespace Fluggegecheimen::Geom
{
    // Key -> number, in one block of memory. Breaking looks up tens of thousands of points in one frame; std::unordered_map
    // allocates for each of them.
    template <class Key, class Hash>
    class FlatMap
    {
    public:
        static constexpr std::uint32_t kNone = 0xFFFFFFFFu;

        explicit FlatMap(std::size_t expected)
        {
            std::size_t size = 16;
            while (size < expected * 2) {
                size *= 2;
            }
            slots_.resize(size);
        }

        // The place for the value of this key; kNone in it if the key is new
        [[nodiscard]] std::uint32_t& operator[](const Key& key)
        {
            if ((used_ + 1) * 4 > slots_.size() * 3) {
                Grow();
            }
            Slot& s = slots_[Find(key)];
            if (!s.used) {
                s.used = true;
                s.key = key;
                ++used_;
            }
            return s.value;
        }

        // Null if the key is not there
        [[nodiscard]] std::uint32_t* Lookup(const Key& key)
        {
            Slot& s = slots_[Find(key)];
            return s.used ? &s.value : nullptr;
        }

        [[nodiscard]] std::size_t Size() const { return used_; }

    private:
        struct Slot
        {
            Key           key{};
            std::uint32_t value{ kNone };
            bool          used{ false };
        };

        std::size_t Find(const Key& key) const
        {
            const std::size_t mask = slots_.size() - 1;
            std::uint64_t     h = Hash{}(key);
            h ^= h >> 32;
            h *= 0x9E3779B97F4A7C15ull;
            std::size_t i = static_cast<std::size_t>(h >> 32) & mask;
            while (slots_[i].used && !(slots_[i].key == key)) {
                i = (i + 1) & mask;
            }
            return i;
        }

        void Grow()
        {
            std::vector<Slot> old(slots_.size() * 2);
            old.swap(slots_);
            for (auto& s : old) {
                if (s.used) {
                    slots_[Find(s.key)] = s;
                }
            }
        }

        std::vector<Slot> slots_;
        std::size_t       used_{ 0 };
    };

    struct NumberHash
    {
        std::uint64_t operator()(std::uint64_t v) const noexcept { return v; }
    };
}
