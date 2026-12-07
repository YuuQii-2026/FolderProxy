#include "common.h"
#include <algorithm>
#include <set>
#include <regex>

static std::string EmitYaml(const YAML::Node& n) { YAML::Emitter e; e << n; if (!e.good()) throw std::runtime_error(e.GetLastError()); return e.c_str(); }
Settings ReadSettings(const fs::path& dir) {
    Settings s;
    if (!fs::exists(dir / L"settings.dat")) return s;
    auto n = YAML::Load(ReadSecret(dir / L"settings.dat"));
    s.subscription = n["subscription"].as<std::string>("");
    s.selected = n["selected"].as<std::string>("");
    for (auto pair : {std::pair{"folders", &s.folders}, {"suffixes", &s.suffixes}, {"keywords", &s.keywords}})
        if (n[pair.first]) *pair.second = n[pair.first].as<std::vector<std::string>>();
    return s;
}
void SaveSettings(const fs::path& dir, const Settings& s) {
    YAML::Node n;
    n["subscription"] = s.subscription; n["selected"] = s.selected;
    n["folders"] = s.folders; n["suffixes"] = s.suffixes; n["keywords"] = s.keywords;
    WriteSecret(dir / L"settings.dat", EmitYaml(n));
}
static YAML::Node Proxies(const std::string& body) {
    auto root = YAML::Load(body);
    auto nodes = root["proxies"];
    if (!nodes.IsSequence() || nodes.size() == 0 || nodes.size() > 1024)
        throw std::runtime_error("Subscription needs 1..1024 inline proxies (providers and Base64 URLs are not accepted)");
    std::set<std::string> names;
    for (const auto& node : nodes) {
        auto name = node["name"].as<std::string>("");
        auto type = node["type"].as<std::string>("");
        std::transform(type.begin(), type.end(), type.begin(), [](unsigned char c){return (char)tolower(c);});
        if (name.empty() || name == "DIRECT" || name == "REJECT" || name == "FolderProxy-Only"
            || !names.insert(name).second) throw std::runtime_error("Invalid or duplicate proxy name");
        static const std::set<std::string> allowed{"vless","vmess","trojan","ss","ssr","socks5","http","hysteria","hysteria2","tuic","wireguard","ssh","snell","mieru","anytls"};
        if (!allowed.count(type)) throw std::runtime_error("Unsupported proxy type: " + type);
        if (node["dialer-proxy"] || node["interface-name"] || node["routing-mark"])
            throw std::runtime_error("Proxy routing overrides are not accepted");
    }
    return nodes;
}
std::vector<std::string> NodeNames(const std::string& body) {
    std::vector<std::string> out;
    for (const auto& p : Proxies(body)) out.push_back(p["name"].as<std::string>());
    return out;
}
static std::string FolderRegex(const std::string& folder) {
    auto p = fs::path(Wide(folder));
    if (!p.is_absolute() || p.wstring().rfind(L"\\\\", 0) == 0)
        throw std::runtime_error("Folder must be an absolute local drive path");
    auto path = Utf8(p.lexically_normal().wstring());
    while (!path.empty() && (path.back() == '\\' || path.back() == '/')) path.pop_back();
    std::string pattern = "(?i)^";
    for (char c : path) {
        if (c == '\\' || c == '/') pattern += "[\\\\/]";
        else { if (std::string(".^$|()[]{}*+?\\").find(c) != std::string::npos) pattern += '\\'; pattern += c; }
    }
    pattern += "[\\\\/].*";
    if (pattern.find(',') != std::string::npos || pattern.find('\n') != std::string::npos || pattern.find('\r') != std::string::npos)
        throw std::runtime_error("Folder paths cannot contain commas or newlines");
    return pattern;
}
static void DomainToken(std::string& token, bool suffix) {
    std::transform(token.begin(), token.end(), token.begin(), [](unsigned char c){return (char)tolower(c);});
    if (suffix && !token.empty() && token.front() == '.') token.erase(0, 1);
    if (token.empty() || token.size() > 253) throw std::runtime_error("Empty or too long domain rule");
    for (unsigned char c : token)
        if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-' && c != '.' && (!(!suffix && c == '_')))
            throw std::runtime_error("Domain rules must use ASCII domain names, without URL, wildcard or comma");
}
std::string MakeConfig(const Settings& s, const std::string& body) {
    YAML::Node n;
    n["mode"] = "rule"; n["log-level"] = "warning"; n["ipv6"] = true;
    n["allow-lan"] = false; n["mixed-port"] = 0;
    n["find-process-mode"] = "always";
    n["geo-auto-update"] = false;
    n["profile"]["store-selected"] = false;
    n["profile"]["store-fake-ip"] = false;
    auto nodes = Proxies(body);
    bool found = false;
    for (const auto& p : nodes) if (p["name"].as<std::string>() == s.selected) found = true;
    if (!found) throw std::runtime_error("Select an available proxy node first");
    n["proxies"] = nodes;
    YAML::Node group;
    group["name"] = "FolderProxy-Only"; group["type"] = "select";
    group["proxies"].push_back(s.selected);
    group["empty-fallback"] = "REJECT";
    n["proxy-groups"].push_back(group);
    auto tun = n["tun"];
    tun["enable"] = true; tun["device"] = "FolderProxyTUN"; tun["stack"] = "mixed";
    tun["auto-route"] = true; tun["strict-route"] = true; tun["auto-detect-interface"] = true;
    tun["dns-hijack"].push_back("any:53"); tun["dns-hijack"].push_back("tcp://any:53");
    auto dns = n["dns"];
    dns["enable"] = true; dns["listen"] = "127.0.0.1:1053";
    dns["enhanced-mode"] = "fake-ip"; dns["fake-ip-range"] = "198.18.0.1/16";
    dns["ipv6"] = true; dns["default-nameserver"].push_back("1.1.1.1");
    dns["nameserver"].push_back("https://1.1.1.1/dns-query#FolderProxy-Only");
    dns["proxy-server-nameserver"].push_back("https://1.1.1.1/dns-query");
    // Sniff TLS/HTTP/QUIC for applications using their own DNS or cached public IPs.
    auto sn = n["sniffer"]; sn["enable"] = true; sn["force-dns-mapping"] = true;
    sn["parse-pure-ip"] = true; sn["override-destination"] = true;
    sn["sniff"]["TLS"]["ports"].push_back(443);
    sn["sniff"]["HTTP"]["ports"].push_back(80);
    sn["sniff"]["QUIC"]["ports"].push_back(443);
    auto add = [&](const std::string& rule) {
        n["rules"].push_back(rule + ",FolderProxy-Only");
        // Unsupported UDP must never reach MATCH,DIRECT.
        n["rules"].push_back(rule + ",REJECT");
    };
    for (const auto& f : s.folders) add("PROCESS-PATH-REGEX," + FolderRegex(f));
    for (auto d : s.suffixes) { DomainToken(d, true); add("DOMAIN-SUFFIX," + d); }
    for (auto d : s.keywords) { DomainToken(d, false); add("DOMAIN-KEYWORD," + d); }
    n["rules"].push_back("MATCH,DIRECT");
    return EmitYaml(n);
}
void CompileProfile(const fs::path& dir, bool refresh) {
    auto s = ReadSettings(dir);
    auto body = refresh ? Download(Wide(s.subscription)) : ReadSecret(dir / L"subscription.dat");
    auto config = MakeConfig(s, body);
    ValidateConfig(dir, config);
    if (refresh) WriteSecret(dir / L"subscription.dat", body);
    WriteFile(dir / L"config.yaml", config);
}
void ValidateConfig(const fs::path& dir, const std::string& config) {
    auto candidate = dir / L"candidate.yaml";
    WriteFile(candidate, config);
    auto core = ExeDir() / L"mihomo.exe";
    auto logPath = dir / L"validation.log";
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE log = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) Check(GetLastError(), "Create validation log");
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{sizeof(si)}; si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = log; si.hStdInput = nul;
    std::wstring args = L"\"" + core.wstring() + L"\" -t -d \"" + dir.wstring() + L"\" -f \"" + candidate.wstring() + L"\"";
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(core.c_str(), args.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, ExeDir().c_str(), &si, &pi);
    DWORD error = GetLastError(); CloseHandle(log); if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { fs::remove(candidate); Check(error, "Start configuration validator"); }
    auto wait = WaitForSingleObject(pi.hProcess, 20000);
    DWORD code = 1;
    if (wait != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
    else GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread); fs::remove(candidate);
    if (code != 0) throw std::runtime_error("Mihomo configuration validation failed; see " + Utf8(logPath.wstring()));
}
void SelfTest() {
    const std::string body = "proxies:\n  - {name: TestNode, type: socks5, server: 127.0.0.1, port: 9, udp: false}\n";
    Settings s; s.selected = "TestNode";
    s.folders = {"C:\\Apps\\Claude", "D:\\Test.Apps\\Agent+Tool", "D:\\中文\\代理"};
    s.suffixes = {".Anthropic.com", "googleapis.com"}; s.keywords = {"claude"};
    auto text = MakeConfig(s, body); auto n = YAML::Load(text);
    if (n["rules"].size() != 13 || n["rules"][12].as<std::string>() != "MATCH,DIRECT") throw std::runtime_error("Rule count/order test failed");
    auto expr = FolderRegex("C:\\Apps\\Claude");
    std::string portable = expr.substr(4); // C++ regex uses the separate icase option.
    std::regex re(portable, std::regex::icase);
    if (!std::regex_search("C:\\Apps\\Claude\\bin\\Claude.exe", re)
        || !std::regex_search("c:/apps/claude/new/sub/helper.exe", re)
        || std::regex_search("C:\\Apps\\ClaudeElse\\x.exe", re)) throw std::runtime_error("Folder boundary test failed");
    auto reject = [&](Settings bad, std::string b) {
        try { MakeConfig(bad, b); } catch (...) { return; }
        throw std::runtime_error("Invalid configuration was accepted");
    };
    auto bad = s; bad.selected = "Missing"; reject(bad, body);
    bad = s; bad.folders = {"relative\\app"}; reject(bad, body);
    bad = s; bad.keywords = {"foo,DIRECT"}; reject(bad, body);
    bad = s; bad.suffixes = {"https://example.com"}; reject(bad, body);
    reject(s, "proxies: [{name: TestNode, type: direct}]");
    reject(s, "proxies: [{name: TestNode, type: socks5, dialer-proxy: DIRECT}]");
    reject(s, "proxies: []");
    // Prove the subscription cannot import its own DIRECT rules, listeners or TUN settings.
    auto injected = body + "mixed-port: 65530\nrules: [MATCH,DIRECT]\nexternal-controller: 0.0.0.0:9090\n";
    auto clean = YAML::Load(MakeConfig(s, injected));
    if (clean["external-controller"] || clean["mixed-port"].as<int>() != 0) throw std::runtime_error("Subscription isolation test failed");
}
