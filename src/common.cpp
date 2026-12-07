#include "common.h"
#include <shlobj.h>
#include <sddl.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <fstream>
#include <sstream>
#include <mutex>

std::string Utf8(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}
std::wstring Wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (!n && !s.empty()) throw std::runtime_error("Invalid UTF-8");
    std::wstring r(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), r.data(), n);
    return r;
}
std::wstring ErrorText(DWORD code) {
    wchar_t* p = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, (LPWSTR)&p, 0, nullptr);
    std::wstring text = p ? p : L"Windows error";
    if (p) LocalFree(p);
    return text + L" (" + std::to_wstring(code) + L")";
}
void Check(DWORD r, const char* action) {
    if (r != ERROR_SUCCESS) throw std::runtime_error(std::string(action) + ": " + Utf8(ErrorText(r)));
}
fs::path ExeDir() {
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr, path, (DWORD)std::size(path));
    return fs::path(path).parent_path();
}
fs::path ExePath() {
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr, path, (DWORD)std::size(path));
    return fs::path(path);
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
std::string ReadFile(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("Cannot read " + Utf8(path.wstring()));
    return {std::istreambuf_iterator<char>(f), {}};
}
void WriteFile(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    fs::path tmp = path; tmp += L".new";
    { std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      f.write(content.data(), (std::streamsize)content.size());
      if (!f) throw std::runtime_error("Write failed"); }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        Check(GetLastError(), "Atomic replace");
}
void WriteSecret(const fs::path& path, const std::string& text) {
    DATA_BLOB in{(DWORD)text.size(), (BYTE*)text.data()}, out{};
    if (!CryptProtectData(&in, L"FolderProxy", nullptr, nullptr, nullptr,
        CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &out)) Check(GetLastError(), "Protect data");
    std::string data((char*)out.pbData, out.cbData); LocalFree(out.pbData);
    WriteFile(path, data);
}
std::string ReadSecret(const fs::path& path) {
    auto data = ReadFile(path);
    DATA_BLOB in{(DWORD)data.size(), (BYTE*)data.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        Check(GetLastError(), "Unprotect data");
    std::string r((char*)out.pbData, out.cbData); LocalFree(out.pbData); return r;
}
void SecureDirectory(const fs::path& path) {
    fs::create_directories(path);
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &sd, nullptr))
        Check(GetLastError(), "Directory ACL");
    BOOL ok = SetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd);
    LocalFree(sd);
    if (!ok) Check(GetLastError(), "Directory ACL");
}
struct HttpHandle {
    HINTERNET h{};
    ~HttpHandle() { if (h) WinHttpCloseHandle(h); }
    operator HINTERNET() const { return h; }
};
std::string Download(const std::wstring& url) {
    URL_COMPONENTS c{sizeof(c)};
    c.dwHostNameLength = c.dwUrlPathLength = c.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &c) || c.nScheme != INTERNET_SCHEME_HTTPS
        || c.dwUserNameLength || c.dwPasswordLength) throw std::runtime_error("Subscription must be an HTTPS URL");
    std::wstring host(c.lpszHostName, c.dwHostNameLength);
    std::wstring path(c.lpszUrlPath, c.dwUrlPathLength);
    if (c.dwExtraInfoLength) path.append(c.lpszExtraInfo, c.dwExtraInfoLength);
    // After installation downloads are routed through the TUN, like other GUI traffic.
    HttpHandle session{WinHttpOpen(L"FolderProxy/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0)};
    if (!session) Check(GetLastError(), "HTTP session");
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 15000);
    HttpHandle connect{WinHttpConnect(session, host.c_str(), c.nPort, 0)};
    HttpHandle request{WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!request) Check(GetLastError(), "HTTP request");
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects));
    if (!WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr))
        Check(GetLastError(), "Subscription download");
    DWORD status = 0, sz = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
    if (status != 200) throw std::runtime_error("Subscription HTTP " + std::to_string(status));
    std::string body; char buffer[16384]; DWORD read = 0;
    while (true) {
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &read)) Check(GetLastError(), "Read subscription");
        if (!read) break;
        body.append(buffer, read);
        if (body.size() > 8 * 1024 * 1024) throw std::runtime_error("Subscription too large (8 MiB maximum)");
    }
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
