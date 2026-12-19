#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sub {
using Value = std::optional<uint64_t>;
struct Usage {
    Value upload, download, total, expire, remaining;
    bool dateOnly{}; // A date-only notice does not specify a time of day.
    bool operator==(const Usage& other) const {
        return upload == other.upload && download == other.download && total == other.total
            && expire == other.expire && remaining == other.remaining && dateOnly == other.dateOnly;
    }
    Value Used() const;
    Value Left() const;
    void FillMissing(const Usage& hints);
};
Usage ParseHeader(std::string_view text);
Usage CommentUsage(std::string_view body);
// True only for a complete provider notice, not a substring of a node name.
bool ReadNotice(std::string_view name, Usage& usage);
std::wstring Bytes(uint64_t bytes);
std::wstring Date(uint64_t seconds, bool withTime = false);
std::wstring ExpiryLabel(Value expire, uint64_t now);
uint64_t Now();

inline constexpr unsigned MinMinutes = 5, MaxMinutes = 30 * 24 * 60;
bool ValidInterval(unsigned minutes);
std::wstring Interval(unsigned minutes);
struct Retry {
    unsigned failures{};
    uint64_t after{};
    void Failed(unsigned minutes, uint64_t now);
};
// Returns 0 for disabled schedules. A missing successful timestamp is due now.
uint64_t Next(uint64_t updatedAt, unsigned minutes, const Retry& retry, uint64_t now);
void Test();
}
