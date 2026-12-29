#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <vector>
#include <filesystem>
#include <stdexcept>
#include <unordered_map>
#include <yaml-cpp/yaml.h>
#include "subscription.h"
namespace fs = std::filesystem;
inline constexpr wchar_t ServiceName[] = L"FolderProxy";
inline constexpr wchar_t TunName[] = L"FolderProxyTUN";
std::string Utf8(const std::wstring& s);
std::wstring Wide(const std::string& s);
std::wstring DisplayText(const std::string& s);
std::wstring ErrorText(DWORD code);
[[noreturn]] void WinError(DWORD code, const char* action);
void Check(DWORD result, const char* action);
class WinHandle {
    HANDLE handle;
public:
    explicit WinHandle(HANDLE h = nullptr) noexcept : handle(h) {}
    WinHandle(const WinHandle&) = delete;
    WinHandle& operator=(const WinHandle&) = delete;
    ~WinHandle() { if (*this) CloseHandle(handle); }
    explicit operator bool() const { return handle && handle != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return handle; }
};
class TempDirectory {
    fs::path dir;
public:
    explicit TempDirectory(const fs::path& parent);
    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;
    ~TempDirectory();
    const fs::path& path() const { return dir; }
    void Keep() { dir.clear(); }
};
// Prepare every file on the target volume before pausing a running service.
class FileUpdate {
    TempDirectory stage;
    struct Item { fs::path staged, target, backup; bool existed{}; };
    std::vector<Item> files;
    size_t applied{};
public:
    explicit FileUpdate(const fs::path& dir) : stage(dir) {}
    ~FileUpdate();
    const fs::path& directory() const { return stage.path(); }
    bool empty() const { return files.empty(); }
    void Add(const wchar_t* name);
    void Apply();
    void Rollback();
    void Commit() noexcept { applied = 0; }
};
fs::path ExeDir();
fs::path ExePath();
fs::path DataDir();
bool IsAdmin();
inline constexpr size_t SourceLimit = 8 * 1024 * 1024;
std::string ReadFile(const fs::path& path, size_t limit = SIZE_MAX);
void WriteFile(const fs::path& path, const std::string& content);
void WriteSecret(const fs::path& path, const std::string& content);
std::string ReadSecret(const fs::path& path);
void SecureDirectory(const fs::path& path);
std::string Download(const std::wstring& url, sub::Usage* usage = nullptr);
std::wstring SubscriptionLabel(const std::string& location);
void Log(const std::string& message);
struct LanLink {
    std::string local, remote;
    bool empty() const { return local.empty() && remote.empty(); }
};
LanLink ParseLanLink(const std::string& text);
UINT64 LanInterface(const LanLink& link);
class LanPermit {
    HANDLE session{};
    UINT64 active{};
    std::string lastError;
public:
    LanPermit() = default;
    LanPermit(const LanPermit&) = delete;
    LanPermit& operator=(const LanPermit&) = delete;
    ~LanPermit();
    void Reset();
    void Refresh(const LanLink& link);
};
void TestLanPermit();
void TestServiceUpdate(const fs::path& scratch);
void TestSubscriptionUpdate(const fs::path& scratch);
struct Settings {
    LanLink lan;
    std::string subscription, selected;
    std::string defaultAction{"direct"}; // Action for flows that match no policy.
    bool connectionLogging{};
    bool ipv6Enabled{};
    std::vector<std::string> fakeIpExclusions{"localhost.weixin.qq.com"};
    struct Source {
        std::string id, name, kind, location, body; // kind: https or file; body is the encrypted cached snapshot.
        unsigned refreshMinutes{}; // 0 is opt-out, including for migrated subscriptions.
        uint64_t updatedAt{};
        sub::Usage usage{}; // Only HTTP fields. Body hints are derived while indexing.
    };
    std::vector<Source> sources;
    std::vector<std::string> folders, suffixes, keywords;
    struct Policy {
        std::string name;
        std::string action; // block, proxy, direct
        std::string node; // Empty keeps the profile default for migrated policies.
        std::vector<std::string> folders, suffixes, keywords, ips;
        std::string front; // "" = node preset, "inherit", "off", or "via:" + stable key
    };
    std::vector<Policy> policies;
    std::unordered_map<std::string, std::string> chains; // UI-selected front node per merged node key.
};
Settings ReadSettings(const fs::path& dir);
Settings ParseSettings(const YAML::Node& root);
std::string MergeSources(const std::vector<Settings::Source>& sources);
std::string ResolveSources(Settings& settings, const fs::path& dir, bool refresh);
std::string SourceNodeKey(const Settings::Source& source, const std::string& name);
using Links = std::unordered_map<std::string, std::string>;
// Returned in physical connection order: first hop ... exit.
std::vector<std::string> ProxyPath(const std::string& exitKey, const std::string& choice,
                                   const std::string& defaultKey, const Links& links);
struct NodeCatalog {
    struct Ref { std::string local, prefix, dialer; };
    std::unordered_map<std::string, Ref> refs;
    Links links;
    void ResolveLinks();
    std::vector<std::string> keys;
    std::vector<size_t> counts;
    std::vector<sub::Usage> hints;
    sub::Usage UsageAt(const std::vector<Settings::Source>& sources, size_t i) const {
        auto info = sources.at(i).usage;
        info.FillMissing(hints.at(i));
        return info;
    }
    std::unordered_map<std::string, std::wstring> labels;
    std::wstring Label(const std::string& key) const;
    // Re-index one changed body in an isolated candidate, never in the live UI.
    void ReplaceSource(size_t slot, const Settings::Source& source);
};
NodeCatalog IndexSources(const std::vector<Settings::Source>& sources);
void FetchSource(Settings::Source& source);
struct SourceRefresh {
    Settings::Source source;
    NodeCatalog catalog;
};
SourceRefresh RefreshSavedSource(const fs::path& profile, const Settings::Source& expected,
                                 NodeCatalog candidate, size_t slot);
bool ManageSources(HWND owner, Settings& settings, const NodeCatalog& catalog, int dpi, bool preview, int selected);
bool PhysicalIpv6Available();
struct Egress {
    std::string interfaceName;
    std::vector<std::string> servers;
    UINT64 luid{};
    bool operator!=(const Egress& other) const {
        return luid != other.luid || interfaceName != other.interfaceName || servers != other.servers;
    }
};
Egress PhysicalEgress();
void SaveSettings(const fs::path& dir, const Settings& settings);
std::vector<std::string> NodeNames(const std::string& subscription);
bool NodeContentChanged(const std::string& next, const std::string& old);
void ValidatePolicy(const Settings::Policy& policy);
// The live config contains only routed nodes. On save, also validate the full
// catalog (when larger) without publishing it as the live plaintext config.
std::string MakeConfig(const Settings& s, const std::string& subscription, const Egress& egress = PhysicalEgress(),
                       std::string* catalogForValidation = nullptr);
std::vector<std::string> NormalizeFakeIpExclusions(const std::vector<std::string>& values);
LanLink CompileProfile(const fs::path& dir, const Egress& egress);
void ValidateConfig(const fs::path& dir, const std::string& config);
void SelfTest(const fs::path& scratch, bool validateCore = false);
void GuardInstall(const fs::path& core);
void GuardSetTun(UINT64 luid);
void GuardRemove();
bool GuardPresent();
std::string GuardReport();
UINT64 TunLuid();
void RunService();
void ApplyProfile(const fs::path& profile, Settings settings, bool refresh, bool install);
void RemoveService();
void RestartService();
std::wstring ServiceState();
