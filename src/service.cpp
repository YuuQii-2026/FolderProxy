#include "common.h"
#include <aclapi.h>
#include <fstream>
#include <sstream>
#include <tlhelp32.h>

struct ScHandle {
    SC_HANDLE h{};
    ~ScHandle() { if (h) CloseServiceHandle(h); }
    operator SC_HANDLE() const { return h; }
};
static HANDLE stopEvent{}, job{};
static SERVICE_STATUS_HANDLE statusHandle{};
static SERVICE_STATUS status{};
static void Report(DWORD state, DWORD error = NO_ERROR) {
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    status.dwWin32ExitCode = error;
    status.dwWaitHint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? 30000 : 0;
    status.dwCheckPoint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? status.dwCheckPoint + 1 : 0;
    SetServiceStatus(statusHandle, &status);
}
static DWORD WINAPI Control(DWORD control, DWORD, void*, void*) {
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
        Report(SERVICE_STOP_PENDING); SetEvent(stopEvent); return NO_ERROR;
    }
    if (control == SERVICE_CONTROL_INTERROGATE) { SetServiceStatus(statusHandle, &status); return NO_ERROR; }
    return ERROR_CALL_NOT_IMPLEMENTED;
}
static PROCESS_INFORMATION StartCore() {
    auto dir = DataDir(); auto core = ExeDir() / L"mihomo.exe";
    if (fs::exists(dir / L"core.log") && fs::file_size(dir / L"core.log") > 1024 * 1024)
        MoveFileExW((dir / L"core.log").c_str(), (dir / L"core.log.old").c_str(), MOVEFILE_REPLACE_EXISTING);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE log = CreateFileW((dir / L"core.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) Check(GetLastError(), "Open core log");
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    std::wstring command = L"\"" + core.wstring() + L"\" -d \"" + dir.wstring() + L"\" -f \"" + (dir / L"config.yaml").wstring() + L"\"";
    STARTUPINFOW si{sizeof(si)}; si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = log; si.hStdInput = nul;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(core.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, ExeDir().c_str(), &si, &pi);
    DWORD error = GetLastError(); CloseHandle(log); if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) Check(error, "Start core");
    if (!AssignProcessToJobObject(job, pi.hProcess)) {
        error = GetLastError(); TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread); Check(error, "Assign core to job");
    }
    ResumeThread(pi.hThread); CloseHandle(pi.hThread); pi.hThread = nullptr; return pi;
}
static void WINAPI ServiceMain(DWORD, LPWSTR*) {
    statusHandle = RegisterServiceCtrlHandlerExW(ServiceName, Control, nullptr);
    if (!statusHandle) return;
    stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Report(SERVICE_START_PENDING);
    DWORD exitCode = NO_ERROR;
    try {
        if (!stopEvent) Check(GetLastError(), "Create stop event");
        GuardInstall(ExeDir() / L"mihomo.exe");
        job = CreateJobObjectW(nullptr, nullptr);
        if (!job) Check(GetLastError(), "Create core job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            Check(GetLastError(), "Configure core job");
        Report(SERVICE_RUNNING); Log("Service started; persistent guard is active");
        while (WaitForSingleObject(stopEvent, 0) != WAIT_OBJECT_0) {
            PROCESS_INFORMATION pi{};
            try {
                GuardSetTun(0);
                auto egressInterface = PhysicalEgressInterface();
                const auto lan = CompileProfile(DataDir(), false);
                LanPermit permit;
                pi = StartCore(); Log("Core started, pid=" + std::to_string(pi.dwProcessId));
                UINT64 allowed = 0;
                ULONGLONG nextNetworkCheck = GetTickCount64() + 2000;
                while (WaitForSingleObject(stopEvent, 250) != WAIT_OBJECT_0
                       && WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
                    UINT64 current = TunLuid();
                    if (current != allowed) {
                        permit.Reset();
                        GuardSetTun(current); allowed = current;
                        if (current) permit.Refresh(lan);
                        Log(current ? "TUN authorized; physical egress remains blocked for applications" : "TUN unavailable; external traffic blocked"); }
                    if (GetTickCount64() >= nextNetworkCheck) {
                        if (PhysicalEgressInterface() != egressInterface) {
                            Log("Physical default-route adapter changed; rebuilding core configuration");
                            break;
                        }
                        if (current) permit.Refresh(lan);
                        nextNetworkCheck = GetTickCount64() + 2000;
                    }
                }
                permit.Reset();
                GuardSetTun(0);
                if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 0);
                WaitForSingleObject(pi.hProcess, 5000); CloseHandle(pi.hProcess); pi.hProcess = nullptr;
                Log("Core stopped; guard retained");
            } catch (const std::exception& e) {
                if (pi.hProcess) { TerminateProcess(pi.hProcess, 1); CloseHandle(pi.hProcess); }
                try { GuardSetTun(0); } catch (...) {}
                Log(e.what());
            }
            if (WaitForSingleObject(stopEvent, 3000) == WAIT_OBJECT_0) break;
        }
        GuardSetTun(0);
    } catch (const std::exception& e) { Log(e.what()); exitCode = ERROR_SERVICE_SPECIFIC_ERROR; }
    if (job) CloseHandle(job);
    if (stopEvent) CloseHandle(stopEvent);
    Report(SERVICE_STOPPED, exitCode);
}
void RunService() {
    SERVICE_TABLE_ENTRYW table[]{{const_cast<wchar_t*>(ServiceName), ServiceMain}, {nullptr, nullptr}};
    if (!StartServiceCtrlDispatcherW(table)) Check(GetLastError(), "Service dispatcher");
}
static ScHandle Manager() {
    SC_HANDLE h = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!h) Check(GetLastError(), "Open service manager");
    return {h};
}
static void Stop(SC_HANDLE svc) {
    SERVICE_STATUS st{};
    if (!ControlService(svc, SERVICE_CONTROL_STOP, &st) && GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
        Check(GetLastError(), "Stop service");
    for (int i = 0; i < 120; ++i) {
        if (!QueryServiceStatus(svc, &st)) Check(GetLastError(), "Query service");
        if (st.dwCurrentState == SERVICE_STOPPED) return;
        Sleep(250);
    }
    throw std::runtime_error("Service stop timed out; persistent guard was retained");
}
static fs::path InstallDir() {
    wchar_t path[32768]{};
    GetEnvironmentVariableW(L"ProgramW6432", path, (DWORD)std::size(path));
    if (!path[0]) GetEnvironmentVariableW(L"ProgramFiles", path, (DWORD)std::size(path));
    return fs::path(path) / L"FolderProxy";
}
void PrepareServiceUpdate() {
    // Stop the old parser before writing a newer schema. Persistent filters stay installed.
    auto scm = Manager(); ScHandle service{OpenServiceW(scm, ServiceName, SERVICE_ALL_ACCESS)};
    if (!service) Check(GetLastError(), "Open service for program update");
    Stop(service);
    auto source = ExePath(), target = InstallDir() / L"FolderProxy.exe";
    if (!fs::equivalent(source, target) && !CopyFileW(source.c_str(), target.c_str(), FALSE))
        Check(GetLastError(), "Update service program (guard retained)");
}
static void CheckOtherCores() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) Check(GetLastError(), "Check existing proxy cores");
    PROCESSENTRY32W entry{sizeof(entry)};
    auto owned = (InstallDir() / L"mihomo.exe").wstring();
    std::wstring conflict;
    if (Process32FirstW(snapshot, &entry)) do {
        bool core = _wcsicmp(entry.szExeFile,L"mihomo.exe")==0 || _wcsicmp(entry.szExeFile,L"verge-mihomo.exe")==0
            || _wcsicmp(entry.szExeFile,L"clash-meta.exe")==0 || _wcsicmp(entry.szExeFile,L"clash.exe")==0;
        if (!core) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ProcessID);
        wchar_t image[32768]{}; DWORD size=(DWORD)std::size(image);
        bool isOwned = process && QueryFullProcessImageNameW(process,0,image,&size) && _wcsicmp(image,owned.c_str())==0;
        if(process) CloseHandle(process);
        if (!isOwned) { conflict=entry.szExeFile; break; }
    } while(Process32NextW(snapshot,&entry));
    CloseHandle(snapshot);
    if(!conflict.empty()) throw std::runtime_error("Another proxy core is running: " + Utf8(conflict)
        + ". Disable its TUN and auto-start, then close that core before installing FolderProxy.");
}
void InstallService(const fs::path& profile) {
    if (!IsAdmin()) throw std::runtime_error("Administrator access required");
    // Validate before changing service registration or network filtering.
    CompileProfile(profile, false);
    CheckOtherCores();
    auto dst = InstallDir(); auto data = DataDir();
    SecureDirectory(dst); SecureDirectory(data);
    auto scm = Manager();
    ScHandle existing{OpenServiceW(scm, ServiceName, SERVICE_ALL_ACCESS)};
    if (existing) Stop(existing);
    const wchar_t* files[]{L"mihomo.exe", L"wintun.dll"};
    auto appSource = ExePath(), appTarget = dst / L"FolderProxy.exe";
    if (fs::absolute(appSource).lexically_normal() != fs::absolute(appTarget).lexically_normal())
        if (!CopyFileW(appSource.c_str(), appTarget.c_str(), FALSE)) Check(GetLastError(), "Install program file");
    for (auto file : files) {
        auto src = ExeDir() / file, target = dst / file;
        if (!fs::equivalent(src.parent_path(), target.parent_path())) {
            if (!CopyFileW(src.c_str(), target.c_str(), FALSE)) Check(GetLastError(), "Install program file");
        }
    }
    if (fs::exists(ExeDir() / L"licenses")) fs::copy(ExeDir() / L"licenses", dst / L"licenses", fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    for (auto file : {L"settings.dat", L"subscription.dat", L"config.yaml"}) {
        auto src = profile / file, target = data / file;
        if (fs::absolute(src).lexically_normal() != fs::absolute(target).lexically_normal())
            if (!CopyFileW(src.c_str(), target.c_str(), FALSE)) Check(GetLastError(), "Install profile");
    }
    auto command = L"\"" + (dst / L"FolderProxy.exe").wstring() + L"\" --service";
    const wchar_t deps[] = L"BFE\0Tcpip\0";
    ScHandle created;
    SC_HANDLE svc = existing;
    if (!svc) {
        created.h = CreateServiceW(scm, ServiceName, L"FolderProxy 目录代理", SERVICE_ALL_ACCESS,
            SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.c_str(), nullptr,
            nullptr, deps, nullptr, nullptr);
        svc = created;
        if (!svc) Check(GetLastError(), "Create auto-start service");
    } else if (!ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
        command.c_str(), nullptr, nullptr, deps, nullptr, nullptr, nullptr)) Check(GetLastError(), "Update service");
    SERVICE_DESCRIPTIONW desc{const_cast<wchar_t*>(L"TUN routing with persistent and boot-time WFP fail-closed protection. Stopping the service retains network blocking.")};
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc);
    SC_ACTION actions[]{{SC_ACTION_RESTART,3000},{SC_ACTION_RESTART,5000},{SC_ACTION_RESTART,10000}};
    SERVICE_FAILURE_ACTIONSW failure{86400, nullptr, nullptr, 3, actions};
    if (!ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &failure)) Check(GetLastError(), "Set service recovery");
    SERVICE_FAILURE_ACTIONS_FLAG failureFlag{TRUE};
    if (!ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &failureFlag)) Check(GetLastError(), "Enable recovery after service errors");
    GuardInstall(dst / L"mihomo.exe");
    if (!StartServiceW(svc, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        Check(GetLastError(), "Start service (guard retained; use recovery if needed)");
    WriteFile(data / L"installed.txt", "FolderProxy service installed; persistent guard active.\n");
}
void RemoveService() {
    auto scm = Manager(); ScHandle svc{OpenServiceW(scm, ServiceName, SERVICE_ALL_ACCESS)};
    if (svc) Stop(svc);
    else if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) Check(GetLastError(), "Open service");
    // Removal is the single explicit action that restores physical egress.
    GuardRemove();
    if (svc && !DeleteService(svc)) Check(GetLastError(), "Remove service");
    std::error_code ec; fs::remove(DataDir() / L"installed.txt", ec);
    Log("Service registration and own network filters removed by user");
}
void RestartService() {
    auto scm = Manager(); ScHandle svc{OpenServiceW(scm, ServiceName, SERVICE_ALL_ACCESS)};
    if (!svc) Check(GetLastError(), "Open service");
    Stop(svc);
    if (!StartServiceW(svc, 0, nullptr)) Check(GetLastError(), "Start service");
}
std::wstring ServiceState() {
    ScHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!scm) return L"无法查询服务";
    ScHandle svc{OpenServiceW(scm, ServiceName, SERVICE_QUERY_STATUS)};
    if (!svc) return L"尚未安装";
    SERVICE_STATUS st{}; QueryServiceStatus(svc, &st);
    switch (st.dwCurrentState) {
    case SERVICE_RUNNING: return TunLuid() ? L"服务运行中 · TUN 已建立" : L"服务运行中 · 等待 TUN，外网阻断";
    case SERVICE_START_PENDING: return L"正在启动 · 外网保护保留";
    case SERVICE_STOPPED: return L"服务已停止 · 外网保护保留";
    default: return L"服务状态 " + std::to_wstring(st.dwCurrentState);
    }
}
