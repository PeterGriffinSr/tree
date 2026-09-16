#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include <deque>
#include <limits>
#include <string>
#include <string_view>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace tree {

struct NameId {
    uint32_t index = std::numeric_limits<uint32_t>::max();

    [[nodiscard]] constexpr bool valid() const noexcept {
        return index != std::numeric_limits<uint32_t>::max();
    }

    explicit constexpr operator bool() const noexcept {
        return valid();
    }

    friend constexpr bool operator==(NameId, NameId) = default;
};

struct NameIdHash {
    [[nodiscard]] size_t operator()(NameId id) const noexcept {
        return std::hash<uint32_t>{}(id.index);
    }
};

class NameInterner {
public:
    NameInterner() = default;
    ~NameInterner() = default;

    NameInterner(const NameInterner& other) {
        for (const std::string& name : other.names_) {
            intern(name);
        }
    }

    NameInterner& operator=(const NameInterner& other) {
        if (this == &other) {
            return *this;
        }

        NameInterner copy(other);
        swap(copy);
        return *this;
    }

    NameInterner(NameInterner&& other) noexcept
        : names_(std::move(other.names_))
        , lookup_(std::move(other.lookup_)) {
        rebuild_lookup();
    }

    NameInterner& operator=(NameInterner&& other) noexcept {
        if (this == &other) {
            return *this;
        }

        names_ = std::move(other.names_);
        lookup_ = std::move(other.lookup_);
        rebuild_lookup();
        return *this;
    }

    NameId intern(std::string_view name) {
        if (const auto it = lookup_.find(name); it != lookup_.end()) {
            return it->second;
        }

        if (names_.size() >= std::numeric_limits<uint32_t>::max()) {
            throw std::length_error("NameInterner exceeds uint32_t range");
        }

        names_.emplace_back(name);
        const NameId id{static_cast<uint32_t>(names_.size() - 1)};
        lookup_.emplace(names_.back(), id);
        return id;
    }

    [[nodiscard]] std::string_view get(NameId id) const noexcept {
        return id.valid() && id.index < names_.size() ? names_[id.index] : std::string_view{};
    }

    [[nodiscard]] size_t size() const noexcept {
        return names_.size();
    }

    void swap(NameInterner& other) noexcept {
        names_.swap(other.names_);
        lookup_.swap(other.lookup_);
    }

private:
    void rebuild_lookup() {
        lookup_.clear();
        lookup_.reserve(names_.size());
        for (size_t i = 0; i < names_.size(); ++i) {
            lookup_.emplace(names_[i], NameId{static_cast<uint32_t>(i)});
        }
    }

    std::deque<std::string> names_;
    std::unordered_map<std::string_view, NameId> lookup_;
};

}  // namespace tree
