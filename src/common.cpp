#include "common.h"
#include <shlobj.h>
#include <sddl.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <fstream>
#include <sstream>
#include <mutex>
#include <algorithm>
#include <memory>

std::string Utf8(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}
static std::wstring Decode(const std::string& s, DWORD flags) {
    if (s.empty()) return {};
    if (s.size() > INT_MAX) throw std::runtime_error("Text too large");
    int n = MultiByteToWideChar(CP_UTF8, flags, s.data(), (int)s.size(), nullptr, 0);
    if (!n) throw std::runtime_error("Invalid UTF-8");
    std::wstring r(n, L'\0');
    if (MultiByteToWideChar(CP_UTF8, flags, s.data(), (int)s.size(), r.data(), n) != n)
        throw std::runtime_error("Cannot decode UTF-8");
    return r;
}
std::wstring Wide(const std::string& s) { return Decode(s, MB_ERR_INVALID_CHARS); }
// A concurrently written log can end mid-codepoint. Never relax config decoding.
std::wstring DisplayText(const std::string& s) { return Decode(s, 0); }
std::wstring ErrorText(DWORD code) {
    wchar_t* p = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, (LPWSTR)&p, 0, nullptr);
    std::wstring text = p ? p : L"Windows error";
    if (p) LocalFree(p);
    return text + L" (" + std::to_wstring(code) + L")";
}
[[noreturn]] void WinError(DWORD r, const char* action) {
    throw std::runtime_error(std::string(action) + ": " + Utf8(ErrorText(r)));
}
void Check(DWORD r, const char* action) { if (r != ERROR_SUCCESS) WinError(r, action); }
fs::path ExeDir() { return ExePath().parent_path(); }
fs::path ExePath() {
    std::wstring path(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
    if (!length || length >= path.size()) WinError(GetLastError(), "Read program path");
    path.resize(length);
    return path;
}
fs::path DataDir() {
    PWSTR p = nullptr;
    Check(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &p), "ProgramData");
    fs::path r = fs::path(p) / L"FolderProxy";
    CoTaskMemFree(p);
    return r;
}
bool IsAdmin() {
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID sid = nullptr; BOOL admin = FALSE;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
        0, 0, 0, 0, 0, 0, &sid)) { CheckTokenMembership(nullptr, sid, &admin); FreeSid(sid); }
    return !!admin;
}
std::string ReadFile(const fs::path& path, size_t limit) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("Cannot read " + Utf8(path.wstring()));
    const std::streamoff length = f.tellg();
    if (length < 0 || static_cast<uint64_t>(length) > limit)
        throw std::runtime_error("File too large or unreadable: " + Utf8(path.wstring()));
    std::string data(static_cast<size_t>(length), '\0');
    if (!f.seekg(0) || !f.read(data.data(), length) || f.peek() != EOF || f.bad())
        throw std::runtime_error("Incomplete read or file changed: " + Utf8(path.wstring()));
    return data;
}
static std::wstring TempName() {
    GUID id{};
    Check(CoCreateGuid(&id), "Create temporary name");
    wchar_t name[40]{};
    if (!StringFromGUID2(id, name, static_cast<int>(std::size(name)))) throw std::runtime_error("Invalid GUID");
    return std::wstring(L".fp-") + name;
}
TempDirectory::TempDirectory(const fs::path& parent) {
    if (!parent.empty()) fs::create_directories(parent);
    dir = fs::absolute(parent / TempName());
    if (!fs::create_directory(dir)) throw std::runtime_error("Cannot create private staging directory");
}
TempDirectory::~TempDirectory() {
    if (!dir.empty()) { std::error_code ec; fs::remove_all(dir, ec); }
}
void WriteFile(const fs::path& path, const std::string& content) {
    const auto parent = path.parent_path();
    if (!parent.empty()) fs::create_directories(parent);
    auto tmp = parent / (TempName() + L".tmp");
    HANDLE raw = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (raw == INVALID_HANDLE_VALUE) WinError(GetLastError(), "Create temporary file");
    try {
        {
            WinHandle out(raw);
            for (size_t pos = 0; pos < content.size();) {
                DWORD count = 0, bytes = static_cast<DWORD>(std::min<size_t>(content.size() - pos, 1024 * 1024));
                if (!::WriteFile(out.get(), content.data() + pos, bytes, &count, nullptr))
                    WinError(GetLastError(), "Write temporary file");
                if (!count) throw std::runtime_error("Short file write");
                pos += count;
            }
            if (!FlushFileBuffers(out.get())) WinError(GetLastError(), "Flush temporary file");
        }
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            WinError(GetLastError(), "Atomic replace");
    } catch (...) { DeleteFileW(tmp.c_str()); throw; }
}
void FileUpdate::Add(const wchar_t* name) {
    const auto& dir = stage.path();
    Item item{dir / name, dir.parent_path() / name, dir / (std::wstring(name) + L".previous")};
    if (!fs::is_regular_file(item.staged)) throw std::runtime_error("Missing staged file");
    item.existed = fs::exists(item.target);
    if (item.existed && !CopyFileW(item.target.c_str(), item.backup.c_str(), TRUE))
        WinError(GetLastError(), "Back up original file");
    files.push_back(std::move(item));
}
void FileUpdate::Apply() {
    while (applied < files.size()) {
        const auto& f = files[applied];
        if (!MoveFileExW(f.staged.c_str(), f.target.c_str(), MOVEFILE_WRITE_THROUGH | (f.existed ? MOVEFILE_REPLACE_EXISTING : 0))) {
            auto error = GetLastError();
            Rollback();
            WinError(error, "Apply staged file");
        }
        ++applied;
    }
}
void FileUpdate::Rollback() {
    if (stage.path().empty()) throw std::runtime_error("Previous file rollback did not complete");
    DWORD error{};
    while (applied) {
        const auto& f = files[--applied];
        BOOL ok = f.existed
            ? MoveFileExW(f.backup.c_str(), f.target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)
            : DeleteFileW(f.target.c_str());
        if (!ok && !error) error = GetLastError();
    }
    if (error) {
        auto backup = stage.path();
        stage.Keep();
        throw std::runtime_error("Rollback failed; originals retained in " + Utf8(backup.wstring()) + ": " + Utf8(ErrorText(error)));
    }
}
FileUpdate::~FileUpdate() {
    try { Rollback(); } catch (...) { stage.Keep(); }
}
void WriteSecret(const fs::path& path, const std::string& text) {
    if (text.size() > MAXDWORD) throw std::runtime_error("Encrypted profile too large");
    DATA_BLOB in{(DWORD)text.size(), (BYTE*)text.data()}, out{};
    if (!CryptProtectData(&in, L"FolderProxy", nullptr, nullptr, nullptr,
        CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &out)) WinError(GetLastError(), "Protect data");
    std::unique_ptr<void, decltype(&LocalFree)> buffer(out.pbData, LocalFree);
    WriteFile(path, std::string((char*)out.pbData, out.cbData));
}
std::string ReadSecret(const fs::path& path) {
    auto data = ReadFile(path, MAXDWORD);
    DATA_BLOB in{(DWORD)data.size(), (BYTE*)data.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        WinError(GetLastError(), "Unprotect data");
    std::unique_ptr<void, decltype(&LocalFree)> buffer(out.pbData, LocalFree);
    std::string r((char*)out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    return r;
}
void SecureDirectory(const fs::path& path) {
    fs::create_directories(path);
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &sd, nullptr))
        Check(GetLastError(), "Directory ACL");
    BOOL ok = SetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd);
    auto error = ok ? ERROR_SUCCESS : GetLastError();
    LocalFree(sd);
    Check(error, "Directory ACL");
}
struct HttpHandle {
    HINTERNET h{};
    ~HttpHandle() { if (h) WinHttpCloseHandle(h); }
    operator HINTERNET() const { return h; }
};
struct SubscriptionUrl {
    std::wstring host, path;
    INTERNET_PORT port;
};
static SubscriptionUrl ParseSubscriptionUrl(const std::wstring& url) {
    URL_COMPONENTS c{sizeof(c)};
    c.dwUserNameLength = c.dwPasswordLength = (DWORD)-1;
    c.dwHostNameLength = c.dwUrlPathLength = c.dwExtraInfoLength = (DWORD)-1;
    if (url.empty() || url.size() > 16384 || url.find_first_of(L"\\# \t\r\n") != std::wstring::npos
        || url.find(L'\0') != std::wstring::npos || !WinHttpCrackUrl(url.c_str(), 0, 0, &c)
        || c.nScheme != INTERNET_SCHEME_HTTPS || !c.dwHostNameLength || !c.nPort
        || c.dwUserNameLength || c.dwPasswordLength)
        throw std::runtime_error("请输入有效 HTTPS 订阅地址，不要包含用户名、密码、空格或片段");
    SubscriptionUrl result{std::wstring(c.lpszHostName, c.dwHostNameLength), L"/", c.nPort};
    if (c.dwUrlPathLength) result.path.assign(c.lpszUrlPath, c.dwUrlPathLength);
    if (c.dwExtraInfoLength) result.path.append(c.lpszExtraInfo, c.dwExtraInfoLength);
    return result;
}
std::wstring SubscriptionLabel(const std::string& location) {
    // Both the path and the query can contain a private subscription token.
    try {
        const auto url = ParseSubscriptionUrl(Wide(location));
        auto host = url.host.find(L':') == std::wstring::npos ? url.host : L"[" + url.host + L"]";
        return L"https://" + host + (url.port == INTERNET_DEFAULT_HTTPS_PORT ? L"" : L":" + std::to_wstring(url.port)) + L"/…";
    } catch (const std::exception&) { return L"HTTPS 订阅（地址已隐藏）"; }
}
static std::string ReadSubscriptionResponse(HINTERNET request, sub::Usage* usage);
std::string Download(const std::wstring& url, sub::Usage* usage) {
    auto target = ParseSubscriptionUrl(url);
    // After installation downloads are routed through the TUN, like other GUI traffic.
    HttpHandle session{WinHttpOpen(L"FolderProxy/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0)};
    if (!session) WinError(GetLastError(), "HTTP session");
    if (!WinHttpSetTimeouts(session, 10000, 10000, 15000, 15000)) WinError(GetLastError(), "Set HTTP timeouts");
    HttpHandle connect{WinHttpConnect(session, target.host.c_str(), target.port, 0)};
    if (!connect) WinError(GetLastError(), "Connect to subscription");
    HttpHandle request{WinHttpOpenRequest(connect, L"GET", target.path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!request) WinError(GetLastError(), "HTTP request");
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)))
        WinError(GetLastError(), "Set HTTPS redirect policy");
    if (!WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr))
        Check(GetLastError(), "Subscription download");
    return ReadSubscriptionResponse(request, usage);
}
static std::string ReadSubscriptionResponse(HINTERNET request, sub::Usage* usage) {
    DWORD status = 0, sz = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr))
        WinError(GetLastError(), "Read HTTP status");
    if (status != 200) throw std::runtime_error("Subscription HTTP " + std::to_string(status));
    sub::Usage pending;
    if (usage) {
        // Optional response metadata belongs to this final HTTPS response only.
        wchar_t header[2048]{};
        DWORD bytes = sizeof(header);
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, L"Subscription-Userinfo", header, &bytes, nullptr))
            pending = sub::ParseHeader(Utf8(std::wstring(header, bytes / sizeof(wchar_t))));
    }
    std::string body; char buffer[8192]; DWORD read = 0;
    DWORD expected = 0;
    sz = sizeof(expected);
    bool hasSize = WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &expected, &sz, nullptr) != FALSE;
    if (hasSize) {
        if (expected > SourceLimit) throw std::runtime_error("Subscription too large (8 MiB maximum)");
        body.reserve(expected);
    }
    const auto deadline = GetTickCount64() + 60000;
    while (true) {
        if (GetTickCount64() >= deadline) throw std::runtime_error("Subscription download timed out");
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &read)) Check(GetLastError(), "Read subscription");
        if (!read) break;
        if (body.size() + read > SourceLimit) throw std::runtime_error("Subscription too large (8 MiB maximum)");
        body.append(buffer, read);
    }
    if (hasSize && body.size() != expected) throw std::runtime_error("Subscription download interrupted");
    if (usage) *usage = pending;
    return body;
}
void Log(const std::string& message) {
    static std::mutex m; std::lock_guard lock(m);
    try {
        auto p = DataDir() / L"service.log";
        if (fs::exists(p) && fs::file_size(p) > 1024 * 1024) {
            auto old = p; old += L".old";
            MoveFileExW(p.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
        SYSTEMTIME t{}; GetLocalTime(&t);
        std::ofstream f(p, std::ios::app | std::ios::binary);
        f << t.wYear << '-' << t.wMonth << '-' << t.wDay << ' ' << t.wHour << ':' << t.wMinute << ':' << t.wSecond
          << ' ' << message << '\n';
    } catch (...) {}
}
