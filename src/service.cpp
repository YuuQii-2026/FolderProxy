#include "common.h"
#include <aclapi.h>
#include <fstream>
#include <sstream>
#include <tlhelp32.h>
#include <shlobj.h>
#include <mutex>
#include <memory>
#include <functional>
#include <algorithm>

struct ScHandle {
    SC_HANDLE h{};
    explicit ScHandle(SC_HANDLE handle = nullptr) : h(handle) {}
    ScHandle(const ScHandle&) = delete;
    ScHandle& operator=(const ScHandle&) = delete;
    ~ScHandle() { if (h) CloseServiceHandle(h); }
    operator SC_HANDLE() const { return h; }
};
static HANDLE stopEvent{};
static SERVICE_STATUS_HANDLE statusHandle{};
static SERVICE_STATUS status{};
static std::mutex statusLock;
static void ReportLocked(DWORD state, DWORD error = NO_ERROR) {
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    status.dwWin32ExitCode = error;
    status.dwWaitHint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? 30000 : 0;
    status.dwCheckPoint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? status.dwCheckPoint + 1 : 0;
    SetServiceStatus(statusHandle, &status);
}
static void Report(DWORD state, DWORD error = NO_ERROR) {
    std::lock_guard lock(statusLock);
    ReportLocked(state, error);
}
static DWORD WINAPI Control(DWORD control, DWORD, void*, void*) {
    std::lock_guard lock(statusLock);
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
        if (status.dwCurrentState == SERVICE_RUNNING) {
            ReportLocked(SERVICE_STOP_PENDING);
            SetEvent(stopEvent);
        }
        return NO_ERROR;
    }
    if (control == SERVICE_CONTROL_INTERROGATE) return NO_ERROR;
    return ERROR_CALL_NOT_IMPLEMENTED;
}
static void TerminateCore(HANDLE process, DWORD code) {
    if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0) return;
    if (!TerminateProcess(process, code)) {
        auto error = GetLastError();
        if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0) WinError(error, "Stop core");
    }
    if (WaitForSingleObject(process, 5000) != WAIT_OBJECT_0) throw std::runtime_error("Core stop timed out");
}
static PROCESS_INFORMATION StartCore(HANDLE job) {
    auto dir = DataDir(); auto core = ExeDir() / L"mihomo.exe";
    if (fs::exists(dir / L"core.log") && fs::file_size(dir / L"core.log") > 1024 * 1024)
        MoveFileExW((dir / L"core.log").c_str(), (dir / L"core.log.old").c_str(), MOVEFILE_REPLACE_EXISTING);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    WinHandle log(CreateFileW((dir / L"core.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!log) WinError(GetLastError(), "Open core log");
    WinHandle nul(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr));
    if (!nul) WinError(GetLastError(), "Open core input");
    std::wstring command = L"\"" + core.wstring() + L"\" -d \"" + dir.wstring() + L"\" -f \"" + (dir / L"config.yaml").wstring() + L"\"";
    STARTUPINFOW si{sizeof(si)}; si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = log.get(); si.hStdInput = nul.get();
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(core.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir.c_str(), &si, &pi)) WinError(GetLastError(), "Start core");
    WinHandle thread(pi.hThread);
    pi.hThread = nullptr;
    if (!AssignProcessToJobObject(job, pi.hProcess) || ResumeThread(thread.get()) == DWORD(-1)) {
        DWORD error = GetLastError();
        WinHandle process(pi.hProcess);
        TerminateCore(process.get(), 1);
        WinError(error, "Assign or resume core process");
    }
    return pi;
}
static void WINAPI ServiceMain(DWORD, LPWSTR*) {
    statusHandle = RegisterServiceCtrlHandlerExW(ServiceName, Control, nullptr);
    if (!statusHandle) return;
    Report(SERVICE_START_PENDING);
    DWORD exitCode = NO_ERROR;
    try {
        stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stopEvent) WinError(GetLastError(), "Create stop event");
        GuardInstall(ExeDir() / L"mihomo.exe");
        WinHandle job(CreateJobObjectW(nullptr, nullptr));
        if (!job) WinError(GetLastError(), "Create core job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            WinError(GetLastError(), "Configure core job");
        Report(SERVICE_RUNNING); Log("Service started; persistent guard is active");
        while (WaitForSingleObject(stopEvent, 0) != WAIT_OBJECT_0) {
            PROCESS_INFORMATION pi{};
            try {
                GuardSetTun(0);
                const auto egress = PhysicalEgress();
                const auto lan = CompileProfile(DataDir(), egress);
                if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) break;
                LanPermit permit;
                pi = StartCore(job.get()); Log("Core started, pid=" + std::to_string(pi.dwProcessId));
                UINT64 allowed = 0;
                ULONGLONG nextNetworkCheck = GetTickCount64() + 2000;
                HANDLE signals[]{stopEvent, pi.hProcess};
                for (;;) {
                    const auto wait = WaitForMultipleObjects(2, signals, FALSE, 250);
                    if (wait == WAIT_FAILED) WinError(GetLastError(), "Monitor core");
                    if (wait != WAIT_TIMEOUT) break;
                    UINT64 current = TunLuid();
                    if (current != allowed) {
                        permit.Reset();
                        GuardSetTun(current); allowed = current;
                        if (current) permit.Refresh(lan);
                        Log(current ? "TUN authorized; physical egress remains blocked for applications" : "TUN unavailable; external traffic blocked"); }
                    if (GetTickCount64() >= nextNetworkCheck) {
                        if (PhysicalEgress() != egress) {
                            Log("Default-route adapter or DNS changed; rebuilding core configuration");
                            break;
                        }
                        if (current) permit.Refresh(lan);
                        nextNetworkCheck = GetTickCount64() + 2000;
                    }
                }
                permit.Reset();
                GuardSetTun(0);
                TerminateCore(pi.hProcess, 0);
                CloseHandle(pi.hProcess); pi.hProcess = nullptr;
                Log("Core stopped; guard retained");
            } catch (const std::exception& e) {
                try { GuardSetTun(0); }
                catch (const std::exception& guardError) { Log(std::string("Guard reset failed: ") + guardError.what()); }
                Log(e.what());
                if (pi.hProcess) {
                    WinHandle process(pi.hProcess);
                    // Do not launch a second core if the previous process won't stop.
                    TerminateCore(process.get(), 1);
                }
            }
            if (WaitForSingleObject(stopEvent, 3000) == WAIT_OBJECT_0) break;
        }
        GuardSetTun(0);
    } catch (const std::exception& e) { Log(e.what()); exitCode = ERROR_GEN_FAILURE; }
    std::lock_guard lock(statusLock);
    if (stopEvent) { CloseHandle(stopEvent); stopEvent = nullptr; }
    ReportLocked(SERVICE_STOPPED, exitCode);
}
void RunService() {
    SERVICE_TABLE_ENTRYW table[]{{const_cast<wchar_t*>(ServiceName), ServiceMain}, {nullptr, nullptr}};
    if (!StartServiceCtrlDispatcherW(table)) Check(GetLastError(), "Service dispatcher");
}
// Multiple Windows sessions can have separate UIs. Never interleave their
// stop/copy/start operations or an explicit recovery with an in-flight update.
struct ServiceChange {
    WinHandle mutex{CreateMutexW(nullptr, FALSE, L"Global\\FolderProxy.ServiceChange")};
    ServiceChange() {
        if (!mutex) WinError(GetLastError(), "Open service update lock");
        auto result = WaitForSingleObject(mutex.get(), 0);
        if (result == WAIT_FAILED) WinError(GetLastError(), "Acquire service update lock");
        if (result == WAIT_TIMEOUT) throw std::runtime_error("另一个窗口正在更改服务，请稍后重试");
    }
    ~ServiceChange() { ReleaseMutex(mutex.get()); }
};
static ScHandle Manager(bool create = false) {
    SC_HANDLE h = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | (create ? SC_MANAGER_CREATE_SERVICE : 0));
    if (!h) WinError(GetLastError(), "Open service manager");
    return ScHandle(h);
}
static DWORD ServiceStatus(SC_HANDLE svc) {
    SERVICE_STATUS st{};
    if (!QueryServiceStatus(svc, &st)) WinError(GetLastError(), "Query service");
    return st.dwCurrentState;
}
static void Stop(SC_HANDLE svc) {
    bool sent = false;
    for (int i = 0; i < 300; ++i) {
        auto state = ServiceStatus(svc);
        if (state == SERVICE_STOPPED) return;
        if (!sent && state != SERVICE_STOP_PENDING && state != SERVICE_START_PENDING) {
            SERVICE_STATUS st{};
            if (!ControlService(svc, SERVICE_CONTROL_STOP, &st)) {
                auto error = GetLastError();
                if (error == ERROR_SERVICE_NOT_ACTIVE) return;
                if (error != ERROR_SERVICE_CANNOT_ACCEPT_CTRL) WinError(error, "Stop service");
            } else sent = true;
        }
        Sleep(100);
    }
    throw std::runtime_error("Service stop timed out; persistent guard was retained");
}
static void Start(SC_HANDLE svc) {
    if (!StartServiceW(svc, 0, nullptr)) {
        auto error = GetLastError();
        if (error != ERROR_SERVICE_ALREADY_RUNNING) WinError(error, "Start service");
    }
    for (int i = 0; i < 300; ++i) {
        auto state = ServiceStatus(svc);
        if (state == SERVICE_RUNNING) return;
        if (state == SERVICE_STOPPED) throw std::runtime_error("Service failed during startup; see service.log");
        Sleep(100);
    }
    throw std::runtime_error("Service start timed out; check service.log");
}
static fs::path InstallDir() {
    PWSTR path{};
    Check(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &path), "Program Files");
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> folder(path, CoTaskMemFree);
    return fs::path(folder.get()) / L"FolderProxy";
}
static void StageProgram(FileUpdate& update, const fs::path& source, const wchar_t* name) {
    const auto target = update.directory().parent_path() / name;
    if (!fs::is_regular_file(source)) throw std::runtime_error("Missing program file: " + Utf8(source.wstring()));
    if (fs::exists(target) && fs::equivalent(source, target)) return;
    // Writing into the protected directory rather than copying a source ACL also
    // verifies readability before stopping anything. Avoid rewriting an identical UI.
    const auto bytes = ReadFile(source);
    if (fs::exists(target) && bytes.size() <= 8 * 1024 * 1024 && fs::file_size(target) == bytes.size()
        && ReadFile(target) == bytes) return;
    WriteFile(update.directory() / name, bytes);
    update.Add(name);
}
static void CheckOtherCores() {
    WinHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot) WinError(GetLastError(), "Check existing proxy cores");
    PROCESSENTRY32W entry{sizeof(entry)};
    auto owned = (InstallDir() / L"mihomo.exe").wstring();
    std::wstring conflict;
    std::wstring image(32768, L'\0');
    if (!Process32FirstW(snapshot.get(), &entry)) WinError(GetLastError(), "Read running processes");
    do {
        bool core = _wcsicmp(entry.szExeFile,L"mihomo.exe")==0 || _wcsicmp(entry.szExeFile,L"verge-mihomo.exe")==0
            || _wcsicmp(entry.szExeFile,L"clash-meta.exe")==0 || _wcsicmp(entry.szExeFile,L"clash.exe")==0;
        if (!core) continue;
        WinHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ProcessID));
        DWORD size = static_cast<DWORD>(image.size());
        bool isOwned = process && QueryFullProcessImageNameW(process.get(),0,image.data(),&size) && _wcsicmp(image.c_str(),owned.c_str())==0;
        if (!isOwned) { conflict=entry.szExeFile; break; }
    } while(Process32NextW(snapshot.get(),&entry));
    if(!conflict.empty()) throw std::runtime_error("Another proxy core is running: " + Utf8(conflict)
        + ". Disable its TUN and auto-start, then close that core before installing FolderProxy.");
}
static void ConfigureService(SC_HANDLE scm, ScHandle& service, const fs::path& dst) {
    auto command = L"\"" + (dst / L"FolderProxy.exe").wstring() + L"\" --service";
    const wchar_t deps[] = L"BFE\0Tcpip\0";
    if (!service) {
        service.h = CreateServiceW(scm, ServiceName, L"FolderProxy 目录代理", SERVICE_ALL_ACCESS,
            SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.c_str(), nullptr,
            nullptr, deps, nullptr, nullptr);
        if (!service.h) WinError(GetLastError(), "Create auto-start service");
    } else if (!ChangeServiceConfigW(service, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
        command.c_str(), nullptr, nullptr, deps, nullptr, nullptr, nullptr)) WinError(GetLastError(), "Update service");
    SC_HANDLE svc = service.h;
    SERVICE_DESCRIPTIONW desc{const_cast<wchar_t*>(L"TUN routing with persistent and boot-time WFP fail-closed protection. Stopping the service retains network blocking.")};
    if (!ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc)) WinError(GetLastError(), "Set service description");
    SC_ACTION actions[]{{SC_ACTION_RESTART,3000},{SC_ACTION_RESTART,5000},{SC_ACTION_RESTART,10000}};
    SERVICE_FAILURE_ACTIONSW failure{86400, nullptr, nullptr, 3, actions};
    if (!ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &failure)) Check(GetLastError(), "Set service recovery");
    SERVICE_FAILURE_ACTIONS_FLAG failureFlag{TRUE};
    if (!ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &failureFlag)) Check(GetLastError(), "Enable recovery after service errors");
}
// Keep the recovery decisions independent of the SCM. An absent stop callback
// means there was no prior service; configure includes the guard transaction.
struct Activation {
    std::function<void()> stop, configure, undoRegistration, start;
    bool wasRunning{};
};
static void Activate(FileUpdate& programs, FileUpdate& files, const Activation& service) {
    if (service.stop) service.stop();
    bool firstGuardInstalled = false;
    try {
        programs.Apply();
        files.Apply();
        if (service.configure) {
            service.configure();
            firstGuardInstalled = !service.stop;
        }
        service.start();
        files.Commit(); programs.Commit();
    } catch (const std::exception& e) {
        if (firstGuardInstalled) {
            // The user must still be able to run --recover after a failed first start.
            files.Commit(); programs.Commit();
            throw std::runtime_error(std::string(e.what()) + "。保护已登记，请重试启动或执行“恢复联网并卸载服务”。");
        }
        try {
            if (service.stop) service.stop();
            else if (service.undoRegistration) service.undoRegistration();
            files.Rollback(); programs.Rollback();
            if (service.wasRunning) service.start();
        } catch (const std::exception& failure) {
            throw std::runtime_error(std::string(e.what()) + "\n恢复原状态失败：" + failure.what());
        }
        throw;
    }
}
void TestServiceUpdate(const fs::path& scratch) {
    // Fault injection only: no service manager, kernel process or WFP calls.
    enum class Scenario { Update, RestartFailed, InitiallyStopped, GuardFailed, FirstStartFailed };
    for (auto test : {Scenario::Update, Scenario::RestartFailed, Scenario::InitiallyStopped,
                      Scenario::GuardFailed, Scenario::FirstStartFailed}) {
        TempDirectory root(scratch);
        FileUpdate files(root.path() / L"data"), programs(root.path() / L"programs");
        bool existing = test != Scenario::GuardFailed && test != Scenario::FirstStartFailed;
        for (FileUpdate* change : {&files, &programs}) {
            if (existing) WriteFile(change->directory().parent_path() / L"sample", "old");
            WriteFile(change->directory() / L"sample", "new");
            change->Add(L"sample");
        }
        auto state = [&] {
            std::string both;
            for (const auto& dir : {L"programs", L"data"}) {
                auto file = root.path() / dir / L"sample";
                if (fs::exists(file)) both += ReadFile(file);
            }
            return both;
        };
        Activation service;
        int starts = 0, stops = 0;
        bool undone = false;
        if (existing) {
            service.wasRunning = test != Scenario::InitiallyStopped;
            service.stop = [&] { ++stops; };
        } else {
            service.configure = [&] { if (test == Scenario::GuardFailed) throw std::runtime_error("test registration failure"); };
            service.undoRegistration = [&] { undone = true; };
        }
        service.start = [&] {
            ++starts;
            if (state() != (starts == 1 ? "newnew" : "oldold")) throw std::logic_error("Started on mixed profile versions");
            if (test != Scenario::Update && starts == 1) throw std::runtime_error("test start failure");
        };
        bool failed = false;
        try { Activate(programs, files, service); } catch (const std::runtime_error&) { failed = true; }
        const auto expected = test == Scenario::GuardFailed ? "" : test == Scenario::FirstStartFailed ||
            test == Scenario::Update ? "newnew" : "oldold";
        const int expectedStarts = test == Scenario::GuardFailed ? 0 : test == Scenario::RestartFailed ? 2 : 1;
        if (failed != (test != Scenario::Update) || state() != expected || undone != (test == Scenario::GuardFailed)
            || starts != expectedStarts || (stops > 0) != existing)
            throw std::runtime_error("Service update recovery test failed");
    }
}
static void CheckSnapshot(const fs::path& profile, const std::string& previous) {
    if (ReadSecret(profile / L"settings.dat") != previous)
        throw std::runtime_error("更新期间其他窗口更改了配置，已取消本次更新，请重新打开设置");
}
static void PublishProfile(const fs::path& profile, const Settings& settings, const std::string& body,
                           bool install, const std::string* previous = nullptr) {
    std::string catalog;
    const auto config = MakeConfig(settings, body, PhysicalEgress(), &catalog);
    if (!catalog.empty()) ValidateConfig(profile, catalog);
    ValidateConfig(profile, config);
    ServiceChange lock;
    if (previous) CheckSnapshot(profile, *previous);
    auto scm = Manager(install);
    ScHandle svc{OpenServiceW(scm, ServiceName, install ? SERVICE_ALL_ACCESS :
        SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS)};
    if (!svc) {
        auto error = GetLastError();
        if (error != ERROR_SERVICE_DOES_NOT_EXIST) WinError(error, "Open service");
    }
    const bool existing = svc.h != nullptr;
    const auto data = install || existing ? DataDir() : profile;
    if (install) { CheckOtherCores(); SecureDirectory(data); }
    else if (existing && !fs::equivalent(data, profile))
        throw std::runtime_error("服务已在其他窗口安装，请重新打开设置后再保存");

    // Stage and back up *all* files before stopping the old parser. settings.dat
    // is authoritative (including source snapshots), so publish it last.
    auto state = existing ? ServiceStatus(svc) : SERVICE_STOPPED;
    if (previous && state != SERVICE_STOPPED && state != SERVICE_RUNNING)
        throw std::runtime_error("服务正在切换状态，稍后重试");
    const auto yaml = data / L"config.yaml";
    const bool sameConfig = existing && !install && state == SERVICE_RUNNING && fs::is_regular_file(yaml)
        && fs::file_size(yaml) == config.size() && ReadFile(yaml) == config;
    FileUpdate files(data);
    if (!sameConfig) {
        WriteFile(files.directory() / L"config.yaml", config);
        files.Add(L"config.yaml");
    }
    WriteSecret(files.directory() / L"subscription.dat", body);
    SaveSettings(files.directory(), settings);
    for (auto name : {L"subscription.dat", L"settings.dat"}) files.Add(name);
    // A subscription timer must never install a program or start a stopped service.
    if ((!existing && !install) || (previous && state == SERVICE_STOPPED)) {
        files.Apply(); files.Commit();
        return;
    }
    const auto dst = InstallDir();
    if (install) SecureDirectory(dst);
    FileUpdate programs(dst);
    if (!previous) StageProgram(programs, ExePath(), L"FolderProxy.exe");
    if (sameConfig && programs.empty()) {
        files.Apply(); files.Commit();
        return;
    }
    if (install) {
        for (auto name : {L"mihomo.exe", L"wintun.dll"}) StageProgram(programs, ExeDir() / name, name);
        if (!fs::equivalent(ExeDir(), dst) && fs::is_directory(ExeDir() / L"licenses"))
            fs::copy(ExeDir() / L"licenses", dst / L"licenses", fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        WriteFile(files.directory() / L"installed.txt", "FolderProxy service installed; persistent guard active.\n");
        files.Add(L"installed.txt");
    }
    Activation service;
    if (existing) {
        service.wasRunning = state == SERVICE_RUNNING || state == SERVICE_START_PENDING;
        service.stop = [&] { Stop(svc); };
    }
    if (install) {
        service.configure = [&] {
            ConfigureService(scm, svc, dst);
            GuardInstall(dst / L"mihomo.exe");
        };
        if (!existing) service.undoRegistration = [&] {
            if (svc && !DeleteService(svc)) WinError(GetLastError(), "Undo service registration");
        };
    }
    service.start = [&] { Start(svc); };
    Activate(programs, files, service);
}
void ApplyProfile(const fs::path& profile, Settings settings, bool refresh, bool install) {
    if (!IsAdmin()) throw std::runtime_error("Administrator access required");
    if (settings.sources.empty() && settings.subscription.empty())
        throw std::runtime_error("请先在“订阅与节点”中添加来源并选择默认节点");
    auto body = ResolveSources(settings, profile, refresh);
    PublishProfile(profile, settings, body, install);
}

// Only the UI calls this path. Start from disk, not Gather(): a timer must not
// publish unsaved edits to policies, the default node, or any other source.
template<class Fetch, class Commit>
static Settings::Source RefreshSnapshot(const fs::path& profile, const Settings::Source& expected,
                                        Fetch fetch, Commit commit) {
    const auto previous = ReadSecret(profile / L"settings.dat");
    auto settings = ParseSettings(YAML::Load(previous));
    if (settings.sources.empty() && expected.id == "legacy" && settings.subscription == expected.location)
        settings.sources.push_back({"legacy", expected.name, "https", settings.subscription, ReadSecret(profile / L"subscription.dat")});
    auto source = std::find_if(settings.sources.begin(), settings.sources.end(),
        [&](const Settings::Source& item) { return item.id == expected.id; });
    if (source == settings.sources.end() || source->kind != "https" || source->location != expected.location
        || source->refreshMinutes != expected.refreshMinutes || source->updatedAt != expected.updatedAt
        || source->body != expected.body || source->name != expected.name || !(source->usage == expected.usage))
        throw std::runtime_error("来源已更改，请重新打开设置或保存修改后再更新");
    fetch(*source);
    std::string changed;
    if (source->body != expected.body) {
        // Ignore changes to provider notices and unused document sections.
        // A dialer may live in another subscription. Never validate an
        // individual snapshot in isolation or mutate the live profile.
        if (NodeContentChanged(source->body, expected.body))
            changed = MergeSources(settings.sources);
    }
    commit(settings, previous, changed);
    return std::move(*source);
}
SourceRefresh RefreshSavedSource(const fs::path& profile, const Settings::Source& expected,
                                 NodeCatalog candidate, size_t slot) {
    if (!IsAdmin()) throw std::runtime_error("Administrator access required");
    auto result = RefreshSnapshot(profile, expected, [&](Settings::Source& source) {
            FetchSource(source);
            // The window may contain additional, unsaved sources. Check that the
            // new nodes fit there as well, without publishing any of those edits.
            if (source.body != expected.body) candidate.ReplaceSource(slot, source);
        },
        [&](const Settings& settings, const std::string& previous, const std::string& changed) {
            if (!changed.empty()) {
                PublishProfile(profile, settings, changed, false, &previous);
            } else {
                ServiceChange lock;
                CheckSnapshot(profile, previous);
                SaveSettings(profile, settings);
            }
        });
    return {std::move(result), std::move(candidate)};
}
void TestSubscriptionUpdate(const fs::path& scratch) {
    TempDirectory temp(scratch);
    const auto& dir = temp.path();
    const std::string proxy = "  - {name: One, type: socks5, server: 127.0.0.1, port: 9}\n";
    const std::string first = "proxies:\n" + proxy;
    Settings s;
    s.sources = {{"a", "A", "https", "https://example.invalid/a", first, 15, 100},
                 {"b", "B", "https", "https://example.invalid/b", first, 60, 200},
                 {"file", "C", "file", "C:\\not-present.yaml", first}};
    s.selected = "[a] One";
    s.sources[1].usage = sub::ParseHeader("upload=0;download=20;total=100;expire=0");
    SaveSettings(dir, s);
    auto commit = [&](const Settings& settings, const std::string& old, const std::string& changed) {
        CheckSnapshot(dir, old);
        if (!changed.empty()) {
            // No SCM or network in this test. A missing selected node must fail before writing.
            MakeConfig(settings, changed, {"Test", {"udp://192.0.2.1:53"}, 1});
        }
        SaveSettings(dir, settings);
    };
    auto update = [&](Settings::Source& a) {
        a.body = "proxies:\n  - {name: '剩余流量：1.5 GB'}\n  - {name: '套餐到期：2032-01-01'}\n" + proxy;
        a.updatedAt = 500;
        a.usage = sub::ParseHeader("upload=10;download=20;total=100;expire=2000000000");
    };
    bool metadataOnly = false;
    auto fresh = RefreshSnapshot(dir, s.sources[0], update, [&](const auto& settings, const auto& old, const auto& changed) {
        metadataOnly = changed.empty();
        commit(settings, old, changed);
    });
    auto saved = ReadSettings(dir);
    auto catalog = IndexSources(saved.sources);
    auto candidate = catalog;
    if (!metadataOnly || fresh.updatedAt != 500 || saved.sources.at(0).refreshMinutes != 15
        || saved.sources.at(1).refreshMinutes != 60 || saved.sources.at(1).updatedAt != 200 || saved.sources.at(1).usage.expire != 0
        || saved.sources.at(2).body != first || saved.selected != s.selected || catalog.keys.size() != 3
        || catalog.UsageAt(saved.sources, 0).Left() != 70 || catalog.UsageAt(saved.sources, 0).expire != 2000000000
        || catalog.UsageAt(saved.sources, 1).Left() != 80)
        throw std::runtime_error("Per-source metadata refresh affected nodes, intervals or another source");
    auto snapshot = ReadSecret(dir / L"settings.dat");
    auto mustFail = [&](const auto& expected, auto fetch) {
        try { RefreshSnapshot(dir, expected, fetch, commit); }
        catch (const std::runtime_error&) {
            if (snapshot == ReadSecret(dir / L"settings.dat")) return;
        }
        throw std::runtime_error("Failed or stale subscription refresh changed the saved profile");
    };
    mustFail(s.sources[0], update); // stale UI
    mustFail(s.sources[2], update); // never read a local file on a timer
    mustFail(fresh, [](auto&) { throw std::runtime_error("simulated timeout"); });
    mustFail(fresh, [](auto& a) { a.body = "proxies: [{name: '剩余流量：0 GB'}]"; });
    mustFail(fresh, [](auto& a) { a.body = "proxies: [{name: Other, type: socks5, server: 127.0.0.1, port: 9}]"; });
    bool changedNodes = false;
    fresh = RefreshSnapshot(dir, fresh, [](auto& a) {
        a.body += "  - {name: Two, type: socks5, server: 127.0.0.1, port: 10}\n";
        a.usage = {};
    }, [&](const auto& settings, const auto& old, const auto& changed) {
        changedNodes = !changed.empty();
        commit(settings, old, changed);
    });
    saved = ReadSettings(dir);
    catalog = IndexSources(saved.sources);
    candidate.ReplaceSource(0, fresh);
    if (candidate.counts != catalog.counts || candidate.keys != catalog.keys || candidate.hints != catalog.hints
        || candidate.labels != catalog.labels) throw std::runtime_error("Incremental node catalog differs from full rebuild");
    candidate.ReplaceSource(1, saved.sources[1]);
    if (candidate.keys != catalog.keys || candidate.labels != catalog.labels)
        throw std::runtime_error("Replacing a middle source changed node order");
    if (!changedNodes || catalog.keys.size() != 4 || !catalog.UsageAt(saved.sources, 0).dateOnly
        || catalog.UsageAt(saved.sources, 0).Left() != 1610612736
        || sub::Date(catalog.UsageAt(saved.sources, 0).expire.value_or(0)) != L"2032-01-01")
        throw std::runtime_error("Updated source nodes or notice fallback not persisted");
    {
        auto linked = saved;
        linked.sources[0].body = "proxies: [{name: One, type: socks5, server: 127.0.0.1, port: 10, dialer-proxy: 'B / One'}]";
        SaveSettings(dir,linked);
        auto next=RefreshSnapshot(dir,linked.sources[0],[](auto& a){
            a.body.replace(a.body.find("port: 10"),8,"port: 11");
        },commit);
        auto index=IndexSources(linked.sources);
        index.ReplaceSource(0,next);
        if (index.links.at("[a] One")!="[b] One" || ReadSettings(dir).sources[0].body!=next.body)
            throw std::runtime_error("Cross-source dialer refresh failed");
        snapshot=ReadSecret(dir / L"settings.dat");
        mustFail(linked.sources[1],[](auto& b){
            b.body="proxies: [{name: Other, type: socks5, server: 127.0.0.1, port: 10}]";
        });
        SaveSettings(dir,saved);
    }
    try {
        RefreshSnapshot(dir, fresh, [&](auto& a) {
            update(a);
            saved.defaultAction = "block"; // a different writer wins during download
            SaveSettings(dir, saved);
        }, commit);
    } catch (const std::runtime_error&) {
        if (ReadSettings(dir).defaultAction == "block") return;
    }
    throw std::runtime_error("Concurrent subscription writer was overwritten");
}
void RemoveService() {
    ServiceChange lock;
    auto scm = Manager(); ScHandle svc{OpenServiceW(scm, ServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE)};
    if (svc) Stop(svc);
    else {
        auto error = GetLastError();
        if (error != ERROR_SERVICE_DOES_NOT_EXIST) WinError(error, "Open service");
    }
    // Removal is the single explicit action that restores physical egress.
    GuardRemove();
    if (svc && !DeleteService(svc)) Check(GetLastError(), "Remove service");
    std::error_code ec; fs::remove(DataDir() / L"installed.txt", ec);
    Log("Service registration and own network filters removed by user");
}
void RestartService() {
    ServiceChange lock;
    auto scm = Manager(); ScHandle svc{OpenServiceW(scm, ServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_START)};
    if (!svc) Check(GetLastError(), "Open service");
    Stop(svc);
    Start(svc);
}
std::wstring ServiceState() {
    ScHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!scm) return L"无法查询服务";
    ScHandle svc{OpenServiceW(scm, ServiceName, SERVICE_QUERY_STATUS)};
    if (!svc) return GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? L"尚未安装" : L"无法查询服务";
    SERVICE_STATUS st{};
    if (!QueryServiceStatus(svc, &st)) return L"无法查询服务";
    switch (st.dwCurrentState) {
    case SERVICE_RUNNING: return TunLuid() ? L"服务运行中 · TUN 已建立" : L"服务运行中 · 等待 TUN";
    case SERVICE_START_PENDING: return L"正在启动";
    case SERVICE_STOP_PENDING: return L"正在停止";
    case SERVICE_STOPPED: return L"服务已停止";
    default: return L"服务状态 " + std::to_wstring(st.dwCurrentState);
    }
}
