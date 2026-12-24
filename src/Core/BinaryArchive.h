#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Native binary data for versioned, disposable caches, not a portable asset format.
// A schema visits the same fields in both directions. Only fixed-layout values use raw IO.
template <bool Reading> class BinaryArchive
{
  public:
    static constexpr bool reading = Reading;
    explicit BinaryArchive(std::string_view input)
        requires(Reading)
        : input_(input)
    {
    }
    explicit BinaryArchive(std::string& output)
        requires(!Reading)
        : output_(&output)
    {
    }

    template <typename... T> void operator()(T&... values) { (value(values), ...); }

    template <typename T, typename Visit> void sequence(std::vector<T>& items, Visit visit)
    {
        const auto n = count(items.size());
        if constexpr (Reading)
        {
            charge(n, sizeof(T));
            items.resize(n);
        }
        for (auto& item : items)
            visit(item);
    }

    template <typename T, typename Visit> void optional(std::optional<T>& item, Visit visit)
    {
        bool present = item.has_value();
        value(present);
        if constexpr (Reading)
        {
            if (present)
                item.emplace();
            else
                item.reset();
        }
        if (present)
            visit(*item);
    }

    void reserve(size_t extra)
        requires(!Reading)
    {
        output_->reserve(output_->size() + extra);
    }

    void append(const void* data, size_t size)
        requires(!Reading)
    {
        if (size)
            output_->append(static_cast<const char*>(data), size);
    }

    std::string_view take(size_t size)
        requires(Reading)
    {
        if (size > input_.size())
            throw std::runtime_error("Truncated binary data");
        const auto bytes = input_.substr(0, size);
        input_.remove_prefix(size);
        return bytes;
    }

    bool finished() const
        requires(Reading)
    {
        return input_.empty();
    }

  private:
    template <typename T> void value(T& item)
    {
        static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
        if constexpr (Reading)
            std::memcpy(&item, take(sizeof(T)).data(), sizeof(T));
        else
            append(&item, sizeof(T));
    }

    void value(bool& item)
    {
        uint8_t b = item;
        value(b);
        if (b > 1)
            throw std::runtime_error("Invalid binary flag");
        if constexpr (Reading)
            item = b != 0;
    }

    uint32_t count(size_t length)
    {
        if (length > UINT32_MAX)
            throw std::length_error("Binary array too large");
        auto n = static_cast<uint32_t>(length);
        value(n);
        if constexpr (Reading)
            if (n > input_.size())
                throw std::runtime_error("Invalid binary count");
        return n;
    }

    void charge(size_t n, size_t stride)
    {
        if (n > remaining_ / stride)
            throw std::length_error("Binary allocation limit exceeded");
        remaining_ -= n * stride;
    }

    template <typename T> void value(std::optional<T>& item)
    {
        optional(item,
                 [this](T& data)
                 {
                     value(data);
                 });
    }

    void value(std::string& text)
    {
        const auto n = count(text.size());
        if constexpr (Reading)
        {
            charge(n, 1);
            text.assign(take(n));
        }
        else
            append(text.data(), n);
    }

    template <typename T> void value(std::vector<T>& items)
    {
        static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
        const auto n = count(items.size());
        if constexpr (Reading)
        {
            charge(n, sizeof(T));
            const auto bytes = take(n * sizeof(T));
            items.resize(n);
            if (n)
                std::memcpy(items.data(), bytes.data(), bytes.size());
        }
        else
            append(items.data(), n * sizeof(T));
    }

    std::string_view input_;
    std::string* output_ = nullptr;
    size_t remaining_ = 2ull << 30;
};

using BinaryReader = BinaryArchive<true>;
using BinaryWriter = BinaryArchive<false>;
