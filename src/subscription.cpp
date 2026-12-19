#include "subscription.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <ctime>
#include <cwchar>
#include <iterator>
#include <stdexcept>

namespace sub {
namespace {
using Text = std::string_view;
constexpr uint64_t LastDate = 32503679999ULL; // 2999-12-31 UTC, within the Windows CRT range.
Text Trim(Text value) {
    constexpr auto blanks = " \t\r\n";
    auto start = value.find_first_not_of(blanks);
    if (start == Text::npos) return {};
    return value.substr(start, value.find_last_not_of(blanks) - start + 1);
}
bool Equal(Text a, Text lower) {
    if (a.size() != lower.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        auto c = a[i];
        if ((c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) != lower[i]) return false;
    }
    return true;
}
Value Number(Text text) {
    if (text.empty()) return {};
    uint64_t value{};
    auto r = std::from_chars(text.data(), text.data() + text.size(), value);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size()) return {};
    return value;
}
Value SizeHint(Text text) {
    if (text.empty() || text.front() < '0' || text.front() > '9') return {};
    if (text == "0") return 0;
    double value{};
    const char* end = text.data() + text.size();
    auto r = std::from_chars(text.data(), end, value, std::chars_format::fixed);
    if (r.ec != std::errc{}) return {};
    auto unit = Trim(Text(r.ptr, end - r.ptr));
    constexpr Text units[]{"b", "kb", "mb", "gb", "tb", "pb", "eb"};
    constexpr Text binary[]{"b", "kib", "mib", "gib", "tib", "pib", "eib"};
    for (unsigned i = 0; i < std::size(units); ++i) {
        if (Equal(unit, units[i]) || Equal(unit, binary[i]) || (i && Equal(unit, units[i].substr(0, 1)))) {
            value = std::ldexp(value, (int)i * 10);
            if (value >= 0 && value < 0x1p64) return (uint64_t)value;
            break;
        }
    }
    return {};
}
Value DateHint(Text text) {
    if (text == "长期有效" || text == "永久有效" || text == "永不过期" || Equal(text, "never")) return 0;
    if ((text.size() != 10 && text.size() != 16 && text.size() != 19)
        || (text[4] != '-' && text[4] != '/') || text[7] != text[4]) return {};
    auto part = [text](size_t pos, size_t len) { return (int)Number(text.substr(pos, len)).value_or(99999); };
    std::tm local{};
    local.tm_year = part(0, 4) - 1900;
    local.tm_mon = part(5, 2) - 1;
    local.tm_mday = part(8, 2);
    if (text.size() > 10) {
        if (text[10] != ' ' || text[13] != ':' || (text.size() == 19 && text[16] != ':')) return {};
        local.tm_hour = part(11, 2); local.tm_min = part(14, 2);
        if (text.size() == 19) local.tm_sec = part(17, 2);
    }
    if (local.tm_year < 70 || local.tm_year > 1099 || local.tm_mon < 0 || local.tm_mon > 11
        || local.tm_mday < 1 || local.tm_mday > 31 || local.tm_hour > 23 || local.tm_min > 59 || local.tm_sec > 59) return {};
    local.tm_isdst = -1;
    int day = local.tm_mday;
    auto stamp = std::mktime(&local);
    if (stamp <= 0 || local.tm_mday != day) return {};
    return (uint64_t)stamp;
}
}

Value Usage::Used() const {
    if (!upload || !download) return {};
    return *upload > UINT64_MAX - *download ? UINT64_MAX : *upload + *download;
}
Value Usage::Left() const {
    auto used = Used();
    if (total && *total && used) return *used < *total ? *total - *used : 0;
    return remaining;
}
void Usage::FillMissing(const Usage& hints) {
    if (!upload) upload = hints.upload;
    if (!download) download = hints.download;
    if (!total) total = hints.total;
    if (!expire) { expire = hints.expire; dateOnly = hints.dateOnly; }
    if (!remaining) remaining = hints.remaining;
}
Usage ParseHeader(Text text) {
    Usage result;
    while (!text.empty()) {
        auto split = text.find_first_of(";,");
        auto field = text.substr(0, split);
        text = split == Text::npos ? Text{} : text.substr(split + 1);
        auto eq = field.find('=');
        if (eq == Text::npos) continue;
        auto key = Trim(field.substr(0, eq));
        auto value = Number(Trim(field.substr(eq + 1)));
        if (!value) continue;
        if (Equal(key, "upload")) result.upload = value;
        else if (Equal(key, "download")) result.download = value;
        else if (Equal(key, "total")) result.total = value;
        else if (Equal(key, "remaining")) result.remaining = value;
        else if (Equal(key, "expire")) {
            if (*value >= 1000000000000ULL) *value /= 1000; // Some panels send milliseconds.
            if (*value <= LastDate) result.expire = value;
        }
    }
    return result;
}
Usage CommentUsage(Text body) {
    if (body.substr(0, 3) == "\xEF\xBB\xBF") body.remove_prefix(3);
    body = body.substr(0, 8192);
    while (!body.empty()) {
        auto end = body.find('\n');
        auto line = Trim(body.substr(0, end));
        body = end == Text::npos ? Text{} : body.substr(end + 1);
        if (line.empty() || line.front() != '#') continue;
        line = Trim(line.substr(1));
        auto sep = line.find(':');
        if (sep != Text::npos && Equal(Trim(line.substr(0, sep)), "subscription-userinfo"))
            return ParseHeader(line.substr(sep + 1));
    }
    return {};
}
bool ReadNotice(Text name, Usage& usage) {
    if (name.size() > 160) return false;
    auto plain = name.find(':'), wide = name.find("：");
    const auto sep = std::min(plain, wide);
    if (sep == Text::npos) return false;
    auto key = Trim(name.substr(0, sep));
    auto value = Trim(name.substr(sep + (sep == wide ? 3 : 1)));
    for (Text icon : {"📊", "📅", "⏳", "⌛", "📆", "🔋", "🔄", "💡", "⏰", "🚀"}) {
        if (key.substr(0, icon.size()) == icon) { key = Trim(key.substr(icon.size())); break; }
    }
    if (key == "剩余流量" || key == "流量剩余" || key == "可用流量" || Equal(key, "traffic left") || Equal(key, "remaining traffic")) {
        if (auto bytes = SizeHint(value)) {
            if (!usage.remaining) usage.remaining = bytes;
            return true;
        }
    } else if (key == "套餐到期" || key == "到期时间" || key == "套餐到期时间" || key == "过期时间"
               || Equal(key, "expire date") || Equal(key, "expires")) {
        if (auto stamp = DateHint(value)) {
            if (!usage.expire) { usage.expire = stamp; usage.dateOnly = value.size() == 10; }
            return true;
        }
    } else if (key == "距离下次重置剩余" || key == "下次重置剩余") {
        auto days = value.find("天");
        return days != Text::npos && days + 3 == value.size() && Number(Trim(value.substr(0, days))).has_value();
    }
    return false;
}

std::wstring Bytes(uint64_t bytes) {
    constexpr const wchar_t* units[]{L"B", L"KiB", L"MiB", L"GiB", L"TiB", L"PiB", L"EiB"};
    unsigned i = 0;
    double amount = (double)bytes;
    while (amount >= 1024 && i + 1 < std::size(units)) { ++i; amount /= 1024; }
    wchar_t buf[32]{};
    swprintf_s(buf, L"%.*f", i == 0 ? 0 : amount >= 100 ? 1 : 2, amount);
    std::wstring result(buf);
    if (i) {
        while (result.back() == L'0') result.pop_back();
        if (result.back() == L'.') result.pop_back();
    }
    return result + L" " + units[i];
}
std::wstring Date(uint64_t seconds, bool withTime) {
    if (!seconds || seconds > LastDate) return L"—";
    std::time_t value = (std::time_t)seconds;
    std::tm local{};
    if (localtime_s(&local, &value) != 0) return L"—";
    wchar_t buf[32]{};
    std::wcsftime(buf, std::size(buf), withTime ? L"%Y-%m-%d %H:%M" : L"%Y-%m-%d", &local);
    return buf;
}
std::wstring ExpiryLabel(Value expire, uint64_t now) {
    if (!expire) return L"未提供";
    if (!*expire) return L"无固定到期日";
    if (*expire <= now) return L"已到期";
    auto left = *expire - now;
    if (left < 3600) return L"不足 1 小时";
    if (left < 86400) return L"剩余 " + std::to_wstring(left / 3600) + L" 小时";
    return L"剩余 " + std::to_wstring(left / 86400) + L" 天";
}
uint64_t Now() {
    return (uint64_t)std::max<std::time_t>(1, std::time(nullptr));
}
bool ValidInterval(unsigned minutes) {
    return !minutes || (minutes >= MinMinutes && minutes <= MaxMinutes);
}
std::wstring Interval(unsigned minutes) {
    if (!minutes) return L"关闭";
    if (minutes % 1440 == 0) return std::to_wstring(minutes / 1440) + L" 天";
    if (minutes % 60 == 0) return std::to_wstring(minutes / 60) + L" 小时";
    return std::to_wstring(minutes) + L" 分钟";
}
void Retry::Failed(unsigned minutes, uint64_t now) {
    failures = std::min(failures + 1, 5u);
    auto delay = std::min(5u << (failures - 1), 60u);
    after = now + std::min(delay, minutes ? minutes : 60u) * 60ULL;
}
uint64_t Next(uint64_t updatedAt, unsigned minutes, const Retry& retry, uint64_t now) {
    if (!minutes || !ValidInterval(minutes)) return 0;
    const uint64_t step = minutes * 60ULL;
    if (retry.after) return retry.after > now + step ? now : retry.after;
    return !updatedAt || updatedAt > now ? now : updatedAt + step;
}
void Test() {
    auto u = ParseHeader(" Download = 90;ignored=42; EXPire=1893456000000;upload=10; TOTAL=120 ");
    if (u.Used() != 100 || u.Left() != 20 || u.expire != 1893456000 || Bytes(1536) != L"1.5 KiB"
        || Bytes(0) != L"0 B" || Bytes(1ULL << 40) != L"1 TiB" || Bytes(UINT64_MAX) != L"16 EiB")
        throw std::runtime_error("Subscription quota arithmetic or byte formatting failed");
    auto zero = ParseHeader("upload=0;download=0;total=0;expire=0");
    auto invalid = ParseHeader("upload=-1;download=2x;total=18446744073709551616;expire=999999999999");
    auto huge = ParseHeader("upload=18446744073709551615;download=1;total=500");
    if (zero.Left() || zero.Used() != 0 || zero.expire != 0 || invalid.upload || invalid.download || invalid.total
        || invalid.expire || huge.Left() != 0 || huge.Used() != UINT64_MAX || ParseHeader("total=99;download=2").Left()
        || ExpiryLabel({}, 12) != L"未提供" || ExpiryLabel(12, 12) != L"已到期"
        || ExpiryLabel(86455, 55) != L"剩余 1 天" || ExpiryLabel(56, 55) != L"不足 1 小时")
        throw std::runtime_error("Subscription missing/zero/overflow distinctions failed");
    auto hints = CommentUsage("# hi\n # Subscription-Userinfo: upload=0;download=1;total=3\r\n");
    Usage notices;
    if (hints.Left() != 2 || !ReadNotice("📊 剩余流量：1.25 GB", notices) || notices.Left() != 1342177280
        || ReadNotice("日本 / 剩余流量：20 GB", notices) || ReadNotice("套餐到期：2030-02-29", notices)
        || !ReadNotice("套餐到期：2032-02-29 23:00", notices) || Date(notices.expire.value_or(0), true) != L"2032-02-29 23:00"
        || ReadNotice("剩余流量：10GB 香港", notices) || !ReadNotice("距离下次重置剩余：15 天", notices))
        throw std::runtime_error("Subscription time or provider notice parsing failed");
    u.FillMissing(notices);
    if (u.Left() != 20 || u.expire != 1893456000) throw std::runtime_error("HTTP metadata must take priority");
    Retry retry;
    if (Next(123, 0, retry, 124) != 0 || Next(0, 10, retry, 123) != 123 || Next(123, 5, retry, 123) != 423
        || Next(123, 60, retry, 123) != 3723 || Next(456, 5, retry, 200) != 200
        || ValidInterval(4) || !ValidInterval(5) || !ValidInterval(43200) || ValidInterval(43201))
        throw std::runtime_error("Subscription scheduling boundaries failed");
    for (unsigned delay : {300u, 600u, 1200u, 2400u, 3600u, 3600u}) {
        retry.Failed(120, 4000);
        if (Next(1, 120, retry, 4000) != 4000 + delay || Next(1, 0, retry, 4000))
            throw std::runtime_error("Subscription retry scheduling failed");
    }
    retry.Failed(5, 4000);
    if (retry.after != 4300) throw std::runtime_error("Retry delay exceeded the configured interval");
}
}
