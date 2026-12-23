// Copyright (C) <2026> FrameDAG
//
// SPDX-License-Identifier: Apache-2.0

#ifndef FRAMEDAG_COMMON_CLI_PARSE_H_
#define FRAMEDAG_COMMON_CLI_PARSE_H_

#include <charconv>
#include <optional>
#include <string_view>
#include <system_error>

namespace framedag_common {

// Parses an entire string_view into an integral value without exceptions or locale dependence.
template <typename T>
[[nodiscard]] std::optional<T> parseNumber(std::string_view text) noexcept
{
    if (text.empty()) {
        return std::nullopt;
    }
    T value{};
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

} // namespace framedag_common

#endif // FRAMEDAG_COMMON_CLI_PARSE_H_
