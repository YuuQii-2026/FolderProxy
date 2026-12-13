#pragma once
#include "common.h"
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace logview {

enum class Kind { Proxy, Direct, Block, Warn, Error, System };

struct Entry {
    std::wstring time;      // HH:MM:SS
    std::wstring fullTime;  // Full timestamp for detail dialog
    std::wstring proto;     // TCP / UDP / 内核 / 服务 / 警告 / 错误
    std::wstring target;    // host:port or summary
    std::wstring rule;      // Friendly rule description
    std::wstring outbound;  // Friendly outbound or message
    std::wstring raw;       // Original line
    std::wstring searchKey; // Lowercased concatenation for instant filtering
    Kind kind = Kind::System;
    bool isConnection = false;
};

struct FileStamp {
    bool exists = false;
    ULONGLONG size = 0;
    ULONGLONG mtime = 0;
    bool operator==(const FileStamp& o) const {
        return exists == o.exists && size == o.size && mtime == o.mtime;
    }
    bool operator!=(const FileStamp& o) const { return !(*this == o); }
};

inline FileStamp GetStamp(const fs::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return {};
    FileStamp st;
    st.exists = true;
    st.size = ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    st.mtime = ((ULONGLONG)data.ftLastWriteTime.dwHighDateTime << 32) | data.ftLastWriteTime.dwLowDateTime;
    return st;
}

inline std::string ReadTailShared(const fs::path& path, size_t maxBytes = 512 * 1024, ULONGLONG minOffset = 0) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};

    LARGE_INTEGER sz{};
    std::string out;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0) {
        if ((ULONGLONG)sz.QuadPart <= minOffset) {
            CloseHandle(h);
            return {};
        }
        LONGLONG tailStart = sz.QuadPart > (LONGLONG)maxBytes ? (sz.QuadPart - (LONGLONG)maxBytes) : 0;
        LONGLONG start = max<LONGLONG>((LONGLONG)minOffset, tailStart);
        bool trimmedTail = (start > (LONGLONG)minOffset);
        if (start > 0) {
            LARGE_INTEGER pos{}; pos.QuadPart = start;
            SetFilePointerEx(h, pos, nullptr, FILE_BEGIN);
        }
        size_t toRead = (size_t)(sz.QuadPart - start);
        out.resize(toRead);
        DWORD total = 0, got = 0;
        while (total < toRead && ReadFile(h, out.data() + total, (DWORD)(toRead - total), &got, nullptr) && got > 0) {
            total += got;
        }
        out.resize(total);
        // Drop partial first line only when we seeked past minOffset into the middle of a line
        if (trimmedTail) {
            auto nl = out.find('\n');
            if (nl != std::string::npos) out.erase(0, nl + 1);
        }
    }
    CloseHandle(h);
    return out;
}

inline bool TruncateShared(const fs::path& path, std::wstring& errorOut) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND) return true;
        errorOut = ErrorText(err);
        return false;
    }
    LARGE_INTEGER zero{};
    BOOL ok = SetFilePointerEx(h, zero, nullptr, FILE_BEGIN) && SetEndOfFile(h);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);
    if (!ok) errorOut = ErrorText(err);
    return ok != FALSE;
}

inline std::string UnescapeLogfmt(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[i + 1];
            if (n == '"') { out.push_back('"'); ++i; continue; }
            if (n == '\\') { out.push_back('\\'); ++i; continue; }
            if (n == 'n') { out.push_back(' '); ++i; continue; }
            if (n == 't') { out.push_back(' '); ++i; continue; }
        }
        out.push_back(s[i]);
    }
    return out;
}

inline std::string ExtractQuotedValue(const std::string& line, const char* key) {
    std::string prefix = std::string(key) + "=\"";
    auto pos = line.find(prefix);
    if (pos == std::string::npos) return {};
    size_t i = pos + prefix.size();
    std::string raw;
    while (i < line.size()) {
        if (line[i] == '\\' && i + 1 < line.size()) {
            raw.push_back(line[i]);
            raw.push_back(line[i + 1]);
            i += 2;
        } else if (line[i] == '"') {
            break;
        } else {
            raw.push_back(line[i++]);
        }
    }
    return UnescapeLogfmt(raw);
}

inline std::string ExtractTokenValue(const std::string& line, const char* key) {
    std::string prefix = std::string(key) + "=";
    auto pos = line.find(prefix);
    if (pos == std::string::npos) return {};
    size_t i = pos + prefix.size();
    size_t end = line.find(' ', i);
    return line.substr(i, end == std::string::npos ? std::string::npos : end - i);
}

inline std::wstring ToLowerW(std::wstring s) {
    CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

inline std::wstring FriendlyRule(const std::string& rawRule) {
    if (rawRule.empty()) return L"—";
    if (rawRule == "Match") return L"未命中（兜底）";
    auto slash = rawRule.find('/');
    if (slash == std::string::npos) return Wide(rawRule);
    std::string kind = rawRule.substr(0, slash);
    std::string val  = rawRule.substr(slash + 1);
    if (kind == "DomainSuffix") return L"域名后缀: " + Wide(val);
    if (kind == "DomainKeyword") return L"域名关键词: " + Wide(val);
    if (kind == "Domain") return L"精确域名: " + Wide(val);
    if (kind == "ProcessPathRegex" || kind == "ProcessPath") {
        // Strip leading (?i)^ and trailing (?:\\|$) style regex framing for readability
        std::string clean = val;
        if (clean.rfind("(?i)^", 0) == 0) clean.erase(0, 5);
        else if (!clean.empty() && clean.front() == '^') clean.erase(0, 1);
        auto tail = clean.find("(?:");
        if (tail != std::string::npos) clean.erase(tail);
        std::string unesc;
        const std::string meta = "\\.()[]{}+*?^$|";
        for (size_t i = 0; i < clean.size(); ++i) {
            if (clean[i] == '\\' && i + 1 < clean.size() && meta.find(clean[i + 1]) != std::string::npos) {
                unesc.push_back(clean[i + 1]);
                ++i;
            } else {
                unesc.push_back(clean[i]);
            }
        }
        return L"程序目录: " + Wide(unesc);
    }
    if (kind == "IPCIDR" || kind == "IPCIDR6") return L"IP/网段: " + Wide(val);
    if (kind == "DST-PORT" || kind == "DstPort") return L"目标端口: " + Wide(val);
    if (kind == "AND") return L"组合规则: " + Wide(val);
    return Wide(rawRule);
}

inline std::wstring FormatOutbound(const std::string& rawOut, const Settings& settings, Kind& outKind) {
    if (rawOut == "DIRECT") { outKind = Kind::Direct; return L"直连"; }
    if (rawOut == "REJECT" || rawOut == "REJECT-DROP") { outKind = Kind::Block; return L"拦截"; }
    outKind = Kind::Proxy;
    // Mihomo logs proxy chain like "FolderProxy-Only[nodeKey]" or "Policy-1[nodeKey]"
    auto lb = rawOut.find('[');
    auto rb = rawOut.rfind(']');
    if (lb != std::string::npos && rb != std::string::npos && rb > lb + 1) {
        std::string inner = rawOut.substr(lb + 1, rb - lb - 1);
        std::wstring label = NodeLabel(settings, inner);
        if (!label.empty()) return L"代理 · " + label;
    }
    std::wstring label = NodeLabel(settings, rawOut);
    return L"代理 · " + (label.empty() ? Wide(rawOut) : label);
}

inline Entry ParseCoreLine(const std::string& rawLine, const Settings& settings) {
    Entry e;
    e.raw = Wide(rawLine);

    std::string ts = ExtractQuotedValue(rawLine, "time");
    std::string level = ExtractTokenValue(rawLine, "level");
    std::string msg = ExtractQuotedValue(rawLine, "msg");
    if (msg.empty()) msg = rawLine;

    e.fullTime = Wide(ts);
    auto tPos = ts.find('T');
    if (tPos != std::string::npos && tPos + 9 <= ts.size()) {
        e.time = Wide(ts.substr(tPos + 1, 8));
    } else if (ts.size() >= 8) {
        e.time = Wide(ts.substr(0, 8));
    } else {
        e.time = L"—";
    }

    bool isWarn = (level == "warning" || level == "warn");
    bool isErr  = (level == "error" || level == "fatal");

    // Detect [TCP] / [UDP] prefix in msg
    std::string proto;
    std::string body = msg;
    if (body.size() > 6 && body[0] == '[') {
        auto close = body.find(']');
        if (close != std::string::npos && close <= 8) {
            proto = body.substr(1, close - 1);
            size_t rest = close + 1;
            while (rest < body.size() && body[rest] == ' ') ++rest;
            body = body.substr(rest);
        }
    }

    auto arrow = body.find(" --> ");
    if (!proto.empty() && arrow != std::string::npos) {
        e.isConnection = true;
        e.proto = Wide(proto);
        std::string afterArrow = body.substr(arrow + 5);

        // Case 1: "<src> --> <dst> match <rule> using <outbound>"
        auto matchPos = afterArrow.find(" match ");
        auto usingPos = afterArrow.find(" using ");
        if (matchPos != std::string::npos && usingPos != std::string::npos && usingPos > matchPos) {
            e.target = Wide(afterArrow.substr(0, matchPos));
            std::string rawRule = afterArrow.substr(matchPos + 7, usingPos - (matchPos + 7));
            std::string rawOut  = afterArrow.substr(usingPos + 7);
            e.rule = FriendlyRule(rawRule);
            e.outbound = FormatOutbound(rawOut, settings, e.kind);
            if (isErr) e.kind = Kind::Error;
            else if (isWarn && e.kind == Kind::System) e.kind = Kind::Warn;
        }
        // Case 2: "dial <group> (match <rule>) <src> --> <dst> error: <err>"
        else {
            auto errPos = afterArrow.find(" error: ");
            std::string dst = (errPos != std::string::npos) ? afterArrow.substr(0, errPos) : afterArrow;
            std::string errMsg = (errPos != std::string::npos) ? afterArrow.substr(errPos + 8) : "";
            e.target = Wide(dst);

            std::string beforeArrow = body.substr(0, arrow);
            std::string groupName;
            if (beforeArrow.rfind("dial ", 0) == 0) {
                auto sp = beforeArrow.find(' ', 5);
                groupName = beforeArrow.substr(5, sp == std::string::npos ? std::string::npos : sp - 5);
            }
            auto mOpen = beforeArrow.find("(match ");
            if (mOpen != std::string::npos) {
                auto mClose = beforeArrow.find(')', mOpen + 7);
                if (mClose != std::string::npos) {
                    e.rule = FriendlyRule(beforeArrow.substr(mOpen + 7, mClose - (mOpen + 7)));
                }
            }
            if (e.rule.empty()) e.rule = L"—";
            e.kind = isErr ? Kind::Error : Kind::Warn;
            std::wstring prefix = groupName.empty() ? L"连接失败" : (L"失败 · " + Wide(groupName));
            if (!errMsg.empty()) {
                if (errMsg.size() > 72) errMsg = errMsg.substr(0, 72) + "...";
                e.outbound = prefix + L": " + Wide(errMsg);
            } else {
                e.outbound = prefix;
            }
        }
    } else {
        e.isConnection = false;
        e.kind = isErr ? Kind::Error : isWarn ? Kind::Warn : Kind::System;
        e.proto = isErr ? L"错误" : isWarn ? L"警告" : L"内核";
        e.target = L"—";
        e.rule = L"系统消息";
        e.outbound = Wide(msg);
    }

    e.searchKey = ToLowerW(e.time + L" " + e.proto + L" " + e.target + L" " + e.rule + L" " + e.outbound + L" " + e.raw);
    return e;
}

inline Entry ParseServiceLine(const std::string& rawLine) {
    Entry e;
    e.raw = Wide(rawLine);
    e.isConnection = false;
    e.proto = L"服务";
    e.target = L"FolderProxy";
    e.rule = L"服务日志";

    // Format: "YYYY-M-D H:M:S message"
    auto sp1 = rawLine.find(' ');
    auto sp2 = (sp1 != std::string::npos) ? rawLine.find(' ', sp1 + 1) : std::string::npos;
    if (sp1 != std::string::npos && sp2 != std::string::npos) {
        std::string datePart = rawLine.substr(0, sp1);
        std::string timePart = rawLine.substr(sp1 + 1, sp2 - sp1 - 1);
        e.fullTime = Wide(datePart + " " + timePart);
        // Zero-pad H:M:S to HH:MM:SS
        int hh = 0, mm = 0, ss = 0;
        if (sscanf_s(timePart.c_str(), "%d:%d:%d", &hh, &mm, &ss) == 3) {
            wchar_t buf[16]{};
            swprintf_s(buf, L"%02d:%02d:%02d", hh, mm, ss);
            e.time = buf;
        } else {
            e.time = Wide(timePart);
        }
        e.outbound = Wide(rawLine.substr(sp2 + 1));
    } else {
        e.time = L"—";
        e.outbound = Wide(rawLine);
    }

    std::wstring low = ToLowerW(e.outbound);
    if (low.find(L"error") != std::wstring::npos || low.find(L"fail") != std::wstring::npos || low.find(L"失败") != std::wstring::npos) {
        e.kind = Kind::Error;
        e.proto = L"错误";
    } else if (low.find(L"warn") != std::wstring::npos || low.find(L"stop") != std::wstring::npos || low.find(L"exit") != std::wstring::npos) {
        e.kind = Kind::Warn;
        e.proto = L"警告";
    } else {
        e.kind = Kind::System;
    }

    e.searchKey = ToLowerW(e.time + L" " + e.proto + L" " + e.outbound + L" " + e.raw);
    return e;
}

inline std::vector<Entry> LoadEntries(const fs::path& path, bool isServiceLog, const Settings& settings, size_t maxEntries = 800, ULONGLONG minOffset = 0) {
    std::string text = ReadTailShared(path, 512 * 1024, minOffset);
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }

    std::vector<Entry> out;
    size_t count = min(lines.size(), maxEntries);
    out.reserve(count);
    // Reverse order: newest entry first
    for (size_t i = 0; i < count; ++i) {
        const auto& line = lines[lines.size() - 1 - i];
        out.push_back(isServiceLog ? ParseServiceLine(line) : ParseCoreLine(line, settings));
    }
    return out;
}

} // namespace logview
