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
struct Settings {
    std::string subscription, selected;
    std::vector<std::string> folders, suffixes, keywords;
};
Settings ReadSettings(const fs::path& dir);
void SaveSettings(const fs::path& dir, const Settings& settings);
std::vector<std::string> NodeNames(const std::string& subscription);
std::string MakeConfig(const Settings& s, const std::string& subscription);
void CompileProfile(const fs::path& dir, bool refresh);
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
void RemoveService();
void RestartService();
std::wstring ServiceState();
int Gui(HINSTANCE instance, const fs::path& preview = {});
