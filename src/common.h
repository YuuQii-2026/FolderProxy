#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <vector>
#include <filesystem>
#include <stdexcept>
#include <yaml-cpp/yaml.h>
namespace fs = std::filesystem;
inline constexpr wchar_t ServiceName[] = L"FolderProxy";
inline constexpr wchar_t TunName[] = L"FolderProxyTUN";
std::string Utf8(const std::wstring& s);
std::wstring Wide(const std::string& s);
std::wstring ErrorText(DWORD code);
void Check(DWORD result, const char* action);
fs::path ExeDir();
fs::path ExePath();
fs::path DataDir();
bool IsAdmin();
std::string ReadFile(const fs::path& path);
void WriteFile(const fs::path& path, const std::string& content);
void WriteSecret(const fs::path& path, const std::string& content);
std::string ReadSecret(const fs::path& path);
void SecureDirectory(const fs::path& path);
std::string Download(const std::wstring& url);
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
struct Settings {
    LanLink lan;
    std::string subscription, selected;
    std::string defaultAction{"direct"}; // Action for flows that match no policy.
    bool connectionLogging{};
    bool ipv6Enabled{};
    std::vector<std::string> fakeIpExclusions{"localhost.weixin.qq.com"};
    struct Source {
        std::string id, name, kind, location, body; // kind: https or file; body is the encrypted cached snapshot.
    };
    std::vector<Source> sources;
    std::vector<std::string> folders, suffixes, keywords;
    struct Policy {
        std::string name;
        std::string action; // block, proxy, direct
        std::string node; // Empty keeps the profile default for migrated policies.
        std::vector<std::string> folders, suffixes, keywords, ips;
    };
    std::vector<Policy> policies;
};
Settings ReadSettings(const fs::path& dir);
Settings ParseSettings(const YAML::Node& root);
std::string MergeSources(const std::vector<Settings::Source>& sources);
std::string ResolveSources(Settings& settings, const fs::path& dir, bool refresh);
std::string SourceNodeKey(const Settings::Source& source, const std::string& name);
std::wstring NodeLabel(const Settings& settings, const std::string& key);
bool ManageSources(HWND owner, Settings& settings, HFONT font, int dpi);
bool PhysicalIpv6Available();
std::string PhysicalEgressInterface();
void SaveSettings(const fs::path& dir, const Settings& settings);
std::vector<std::string> NodeNames(const std::string& subscription);
std::string MakeConfig(const Settings& s, const std::string& subscription);
std::vector<std::string> NormalizeFakeIpExclusions(const std::vector<std::string>& values);
LanLink CompileProfile(const fs::path& dir, bool refresh);
void ValidateConfig(const fs::path& dir, const std::string& config);
void SelfTest();
void GuardInstall(const fs::path& core);
void GuardSetTun(UINT64 luid);
void GuardRemove();
bool GuardPresent();
std::string GuardReport();
UINT64 TunLuid();
void RunService();
void InstallService(const fs::path& sourceProfile);
void PrepareServiceUpdate();
void RemoveService();
void RestartService();
std::wstring ServiceState();
int Gui(HINSTANCE instance, const fs::path& preview = {});
