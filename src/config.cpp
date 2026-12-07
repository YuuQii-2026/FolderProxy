#include "common.h"
#include <algorithm>
#include <set>
#include <regex>
#include <ws2tcpip.h>

static std::string EmitYaml(const YAML::Node& n) { YAML::Emitter e; e << n; if (!e.good()) throw std::runtime_error(e.GetLastError()); return e.c_str(); }
Settings ParseSettings(const YAML::Node& n) {
    Settings s;
    if (!n.IsMap()) throw std::runtime_error("Settings must be a mapping");
    s.subscription = n["subscription"].as<std::string>("");
    s.selected = n["selected"].as<std::string>("");
    if (n["sources"]) {
        if (!n["sources"].IsSequence()) throw std::runtime_error("sources must be a sequence");
        for (const auto& item : n["sources"]) {
            Settings::Source source;
            source.id = item["id"].as<std::string>(""); source.name = item["name"].as<std::string>("");
            source.kind = item["kind"].as<std::string>(""); source.location = item["location"].as<std::string>("");
            source.body = item["body"].as<std::string>("");
            s.sources.push_back(std::move(source));
        }
    }
    if (n["policies"]) {
        if (!n["policies"].IsSequence()) throw std::runtime_error("policies must be a sequence");
        for (const auto& item : n["policies"]) {
            Settings::Policy p;
            p.name = item["name"].as<std::string>(""); p.action = item["action"].as<std::string>("");
            p.node = item["node"].as<std::string>("");
            if (item["folders"]) p.folders = item["folders"].as<std::vector<std::string>>();
            if (item["suffixes"]) p.suffixes = item["suffixes"].as<std::vector<std::string>>();
            if (item["keywords"]) p.keywords = item["keywords"].as<std::vector<std::string>>();
            if (item["ips"]) p.ips = item["ips"].as<std::vector<std::string>>();
            s.policies.push_back(std::move(p));
        }
    } else {
        // Migrate the original single proxy rule set without changing its match behavior.
        for (auto pair : {std::pair{"folders", &s.folders}, {"suffixes", &s.suffixes}, {"keywords", &s.keywords}})
            if (n[pair.first]) *pair.second = n[pair.first].as<std::vector<std::string>>();
        if (!s.folders.empty() || !s.suffixes.empty() || !s.keywords.empty()) {
            Settings::Policy p; p.name = "Legacy proxy rules"; p.action = "proxy";
            p.folders = s.folders; p.suffixes = s.suffixes; p.keywords = s.keywords;
            s.policies.push_back(std::move(p));
        }
    }
    return s;
}
Settings ReadSettings(const fs::path& dir) {
    if (!fs::exists(dir / L"settings.dat")) return {};
    return ParseSettings(YAML::Load(ReadSecret(dir / L"settings.dat")));
}
void SaveSettings(const fs::path& dir, const Settings& s) {
    YAML::Node n;
    n["subscription"] = s.subscription; n["selected"] = s.selected;
    YAML::Node sources(YAML::NodeType::Sequence);
    for (const auto& source : s.sources) {
        YAML::Node item;
        item["id"] = source.id; item["name"] = source.name; item["kind"] = source.kind;
        item["location"] = source.location; item["body"] = source.body; sources.push_back(item);
    }
    n["sources"] = sources;
    YAML::Node policies(YAML::NodeType::Sequence);
    auto items = s.policies;
    if (items.empty() && (!s.folders.empty() || !s.suffixes.empty() || !s.keywords.empty())) {
        Settings::Policy p; p.name = "Legacy proxy rules"; p.action = "proxy";
        p.folders = s.folders; p.suffixes = s.suffixes; p.keywords = s.keywords; items.push_back(std::move(p));
    }
    for (const auto& p : items) {
        YAML::Node item; item["name"] = p.name; item["action"] = p.action;
        item["node"] = p.node;
        item["folders"] = p.folders; item["suffixes"] = p.suffixes; item["keywords"] = p.keywords;
        item["ips"] = p.ips;
        policies.push_back(item);
    }
    n["policies"] = policies;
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
        if (name.empty() || name.find_first_of(",\r\n") != std::string::npos
            || name == "DIRECT" || name == "REJECT" || name == "FolderProxy-Only"
            || name.rfind("FolderProxy-Policy-", 0) == 0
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
std::string SourceNodeKey(const Settings::Source& source, const std::string& name) {
    // The migrated first source keeps original keys so existing policy selections stay valid.
    return source.id == "legacy" ? name : "[" + source.id + "] " + name;
}
std::wstring NodeLabel(const Settings& settings, const std::string& key) {
    for (const auto& source : settings.sources) {
        if (source.id == "legacy") {
            for (const auto& name : NodeNames(source.body))
                if (name == key) return Wide(source.name) + L" / " + Wide(name);
        } else {
            auto prefix = "[" + source.id + "] ";
            if (key.rfind(prefix, 0) == 0) return Wide(source.name) + L" / " + Wide(key.substr(prefix.size()));
        }
    }
    return Wide(key);
}
std::string MergeSources(const std::vector<Settings::Source>& sources) {
    if (sources.empty() || sources.size() > 64) throw std::runtime_error("Configure 1..64 node sources");
    YAML::Node root;
    std::set<std::string> ids, keys;
    for (const auto& source : sources) {
        if (source.id.empty() || source.id.size() > 64 || source.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos
            || !ids.insert(source.id).second) throw std::runtime_error("Invalid or duplicate source id");
        if (source.name.empty() || (source.kind != "https" && source.kind != "file")) throw std::runtime_error("Invalid source name or type");
        if (source.body.empty() || source.body.size() > 8 * 1024 * 1024) throw std::runtime_error("Empty or too large source: " + source.name);
        for (const auto& original : Proxies(source.body)) {
            auto proxy = YAML::Clone(original);
            auto key = SourceNodeKey(source, proxy["name"].as<std::string>());
            if (!keys.insert(key).second) throw std::runtime_error("Duplicate merged node name");
            if (keys.size() > 1024) throw std::runtime_error("Merged sources exceed 1024 nodes");
            proxy["name"] = key; root["proxies"].push_back(proxy);
        }
    }
    auto text = EmitYaml(root); Proxies(text); return text;
}
std::string ResolveSources(Settings& settings, const fs::path& dir, bool refresh) {
    if (settings.sources.empty()) {
        if (!refresh) return ReadSecret(dir / L"subscription.dat");
        return Download(Wide(settings.subscription));
    }
    // Fetch into the caller's candidate copy. A failed source never partially replaces the saved snapshot.
    if (refresh) for (auto& source : settings.sources) {
        if (source.kind == "https") source.body = Download(Wide(source.location));
        else if (source.kind == "file") {
            auto path = fs::path(Wide(source.location));
            if (fs::file_size(path) > 8 * 1024 * 1024) throw std::runtime_error("Node file exceeds 8 MiB");
            source.body = ReadFile(path);
        } else throw std::runtime_error("Unknown source type");
    }
    return MergeSources(settings.sources);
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
static std::pair<std::string, std::string> IpRule(std::string token) {
    // URLs are accepted as a convenience; match only their literal destination IP and port.
    auto scheme = token.find("://");
    bool url = scheme != std::string::npos;
    std::string port, host = token;
    if (url) {
        auto protocol = token.substr(0, scheme);
        std::transform(protocol.begin(), protocol.end(), protocol.begin(), [](unsigned char c) { return (char)tolower(c); });
        if (protocol != "http" && protocol != "https") throw std::runtime_error("IP 地址仅接受 HTTP/HTTPS 链接");
        host = token.substr(scheme + 3);
        host = host.substr(0, host.find_first_of("/?#"));
        port = protocol == "https" ? "443" : "80";
    }
    std::string ip = host, mask;
    if (!host.empty() && host.front() == '[') {
        auto end = host.find(']');
        if (end == std::string::npos) throw std::runtime_error("IPv6 方括号不完整");
        ip = host.substr(1, end - 1);
        auto tail = host.substr(end + 1);
        if (!tail.empty()) {
            if (tail.front() != ':') throw std::runtime_error("IPv6 端口格式错误");
            port = tail.substr(1);
            if (port.empty()) throw std::runtime_error("端口不能为空");
        }
    } else if (std::count(host.begin(), host.end(), ':') == 1) {
        auto colon = host.find(':'); ip = host.substr(0, colon); port = host.substr(colon + 1);
        if (port.empty()) throw std::runtime_error("端口不能为空");
    }
    auto slash = ip.find('/');
    if (slash != std::string::npos) { mask = ip.substr(slash + 1); ip.resize(slash); if (mask.empty()) throw std::runtime_error("网段前缀不能为空"); }
    IN_ADDR v4{}; IN6_ADDR v6{};
    int family = InetPtonA(AF_INET, ip.c_str(), &v4) == 1 ? AF_INET : InetPtonA(AF_INET6, ip.c_str(), &v6) == 1 ? AF_INET6 : 0;
    if (!family) throw std::runtime_error("请输入有效 IP、CIDR 网段或 IP 链接，如 203.0.113.10:8443");
    if (url && family == AF_INET6 && host.front() != '[')
        throw std::runtime_error("IPv6 链接的地址需要方括号，如 https://[2001:db8::1]:443/");
    auto number = [](const std::string& text, int low, int high) {
        if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos || text.size() > 5)
            throw std::runtime_error("IP 前缀或端口必须是有效数字");
        int value = std::stoi(text);
        if (value < low || value > high) throw std::runtime_error("IP 前缀或端口超出有效范围");
        return value;
    };
    auto bits = family == AF_INET ? 32 : 128;
    int prefix = mask.empty() ? bits : number(mask, 0, bits);
    std::string rule = std::string(family == AF_INET ? "IP-CIDR," : "IP-CIDR6,") + ip + "/" + std::to_string(prefix);
    if (!port.empty()) {
        int value = number(port, 1, 65535);
        return {"AND,((" + rule + ",no-resolve),(DST-PORT," + std::to_string(value) + "))", ""};
    }
    return {rule, ",no-resolve"};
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
    size_t policyIndex = 0;
    auto emitPolicy = [&](const Settings::Policy& p) {
        ++policyIndex;
        if (p.name.empty() || p.name.find_first_of(",\r\n") != std::string::npos)
            throw std::runtime_error("Policy names cannot be empty or contain commas/newlines");
        if (p.action != "block" && p.action != "proxy" && p.action != "direct")
            throw std::runtime_error("Policy action must be block, proxy or direct");
        if (p.folders.empty() && p.suffixes.empty() && p.keywords.empty() && p.ips.empty())
            throw std::runtime_error("Policy needs at least one matching condition");
        std::string target = p.action == "block" ? "REJECT" : p.action == "direct" ? "DIRECT" : "FolderProxy-Only";
        if (p.action == "proxy" && !p.node.empty()) {
            bool exists = false;
            for (const auto& proxy : nodes) if (proxy["name"].as<std::string>() == p.node) exists = true;
            if (!exists) throw std::runtime_error("Policy proxy node is missing: " + p.name + " / " + p.node);
            target = "FolderProxy-Policy-" + std::to_string(policyIndex);
            for (const auto& proxy : nodes)
                if (proxy["name"].as<std::string>() == target) throw std::runtime_error("Proxy name conflicts with a policy group");
            YAML::Node dedicated;
            dedicated["name"] = target; dedicated["type"] = "select";
            dedicated["proxies"].push_back(p.node); dedicated["empty-fallback"] = "REJECT";
            n["proxy-groups"].push_back(dedicated);
        }
        auto add = [&](const std::string& rule, const std::string& parameters = "") {
            n["rules"].push_back(rule + "," + target + parameters);
            // Proxy transport failure (including unsupported UDP) is a hard reject,
            // and the first matching policy still owns the flow.
            if (p.action == "proxy") n["rules"].push_back(rule + ",REJECT" + parameters);
        };
        for (const auto& f : p.folders) add("PROCESS-PATH-REGEX," + FolderRegex(f));
        for (auto d : p.suffixes) { DomainToken(d, true); add("DOMAIN-SUFFIX," + d); }
        for (auto d : p.keywords) { DomainToken(d, false); add("DOMAIN-KEYWORD," + d); }
        for (const auto& token : p.ips) { auto rule = IpRule(token); add(rule.first, rule.second); }
    };
    if (!s.policies.empty()) {
        for (const auto& p : s.policies) emitPolicy(p);
    } else {
        // Compatibility for existing config-generation callers and old profile files.
        Settings::Policy legacy; legacy.name = "Legacy proxy rules"; legacy.action = "proxy";
        legacy.folders = s.folders; legacy.suffixes = s.suffixes; legacy.keywords = s.keywords;
        if (!legacy.folders.empty() || !legacy.suffixes.empty() || !legacy.keywords.empty()) emitPolicy(legacy);
    }
    n["rules"].push_back("MATCH,DIRECT");
    return EmitYaml(n);
}
void CompileProfile(const fs::path& dir, bool refresh) {
    auto s = ReadSettings(dir);
    auto body = ResolveSources(s, dir, refresh);
    auto config = MakeConfig(s, body);
    ValidateConfig(dir, config);
    if (refresh) { SaveSettings(dir, s); WriteSecret(dir / L"subscription.dat", body); }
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
    Settings::Policy p1; p1.name = "Direct allowlist"; p1.action = "direct";
    p1.suffixes = {".Anthropic.com"}; p1.keywords = {"claude"};
    Settings::Policy p2; p2.name = "Proxy apps"; p2.action = "proxy";
    p2.folders = {"C:\\Apps\\Claude", "D:\\Test.Apps\\Agent+Tool", "D:\\中文\\代理"}; p2.suffixes = {"googleapis.com"};
    Settings::Policy p3; p3.name = "Block test"; p3.action = "block"; p3.keywords = {"blocked"};
    s.policies = {p1, p2, p3};
    auto text = MakeConfig(s, body); auto n = YAML::Load(text);
    if (n["rules"].size() != 12 || n["rules"][0].as<std::string>() != "DOMAIN-SUFFIX,anthropic.com,DIRECT"
        || n["rules"][2].as<std::string>().find("PROCESS-PATH-REGEX,") != 0
        || n["rules"][2].as<std::string>().find(",FolderProxy-Only") == std::string::npos
        || n["rules"][3].as<std::string>().find(",REJECT") == std::string::npos
        || n["rules"][10].as<std::string>() != "DOMAIN-KEYWORD,blocked,REJECT"
        || n["rules"][11].as<std::string>() != "MATCH,DIRECT") throw std::runtime_error("Policy order/action test failed");
    auto dedicated = s;
    dedicated.policies[1].node = "SecondNode";
    const auto twoNodes = body + "  - {name: SecondNode, type: socks5, server: 127.0.0.1, port: 10, udp: false}\n";
    auto specific = YAML::Load(MakeConfig(dedicated, twoNodes));
    if (specific["proxy-groups"][1]["proxies"].size() != 1
        || specific["proxy-groups"][1]["proxies"][0].as<std::string>() != "SecondNode"
        || specific["rules"][2].as<std::string>().find(",FolderProxy-Policy-2") == std::string::npos
        || specific["rules"][3].as<std::string>().find(",REJECT") == std::string::npos)
        throw std::runtime_error("Dedicated node/fail-closed test failed");
    std::swap(dedicated.policies[0], dedicated.policies[1]);
    specific = YAML::Load(MakeConfig(dedicated, twoNodes));
    if (specific["rules"][0].as<std::string>().find(",FolderProxy-Policy-1") == std::string::npos
        || specific["proxy-groups"][1]["proxies"][0].as<std::string>() != "SecondNode")
        throw std::runtime_error("Reordering must keep the dedicated node with its policy");
    auto legacy = ParseSettings(YAML::Load("selected: TestNode\nfolders: ['C:\\Apps\\Claude']\nsuffixes: [example.com]\nkeywords: [claude]"));
    if (legacy.policies.size() != 1 || legacy.policies[0].action != "proxy"
        || YAML::Load(MakeConfig(legacy, body))["rules"].size() != 7)
        throw std::runtime_error("Legacy migration test failed");
    auto empty = ParseSettings(YAML::Load("selected: TestNode\npolicies: []\nfolders: ['C:\\Legacy']"));
    if (YAML::Load(MakeConfig(empty, body))["rules"].size() != 1)
        throw std::runtime_error("Explicit empty policy list must not reactivate legacy rules");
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
    Settings ipSettings; ipSettings.selected = "TestNode";
    Settings::Policy ipAllow; ipAllow.name = "Service allowlist"; ipAllow.action = "direct";
    ipAllow.ips = {"http://203.0.113.10:8443/app?post=1"};
    Settings::Policy ipProxy; ipProxy.name = "Proxy IP ranges"; ipProxy.action = "proxy"; ipProxy.node = "SecondNode";
    ipProxy.ips = {"203.0.113.10", "203.0.113.0/24", "2001:db8::1", "2001:db8::/32", "[2001:db8::1]:443"};
    Settings::Policy ipBlock; ipBlock.name = "Block IP"; ipBlock.action = "block"; ipBlock.ips = {"192.0.2.1:8080"};
    ipSettings.policies = {ipAllow, ipProxy, ipBlock};
    auto ipConfig = YAML::Load(MakeConfig(ipSettings, twoNodes));
    const std::vector<std::string> expectedIpRules{
        "AND,((IP-CIDR,203.0.113.10/32,no-resolve),(DST-PORT,8443)),DIRECT",
        "IP-CIDR,203.0.113.10/32,FolderProxy-Policy-2,no-resolve", "IP-CIDR,203.0.113.10/32,REJECT,no-resolve",
        "IP-CIDR,203.0.113.0/24,FolderProxy-Policy-2,no-resolve", "IP-CIDR,203.0.113.0/24,REJECT,no-resolve",
        "IP-CIDR6,2001:db8::1/128,FolderProxy-Policy-2,no-resolve", "IP-CIDR6,2001:db8::1/128,REJECT,no-resolve",
        "IP-CIDR6,2001:db8::/32,FolderProxy-Policy-2,no-resolve", "IP-CIDR6,2001:db8::/32,REJECT,no-resolve",
        "AND,((IP-CIDR6,2001:db8::1/128,no-resolve),(DST-PORT,443)),FolderProxy-Policy-2",
        "AND,((IP-CIDR6,2001:db8::1/128,no-resolve),(DST-PORT,443)),REJECT",
        "AND,((IP-CIDR,192.0.2.1/32,no-resolve),(DST-PORT,8080)),REJECT", "MATCH,DIRECT"
    };
    if (ipConfig["rules"].as<std::vector<std::string>>() != expectedIpRules)
        throw std::runtime_error("IP/CIDR/port priority and fail-closed test failed");
    if (IpRule("203.0.113.10:8443") != IpRule("http://203.0.113.10:8443/"))
        throw std::runtime_error("IP URL must match the same IP and port");
    if (IpRule("https://[2001:db8::1]/path") != IpRule("[2001:db8::1]:443")
        || IpRule("http://203.0.113.10/") != IpRule("203.0.113.10:80")
        || IpRule("0.0.0.0/0").first != "IP-CIDR,0.0.0.0/0"
        || IpRule("::/0").first != "IP-CIDR6,::/0") throw std::runtime_error("IP URL defaults or CIDR boundaries failed");
    auto parsedIps = ParseSettings(YAML::Load("selected: TestNode\npolicies:\n  - {name: DirectIP, action: direct, ips: ['203.0.113.10:8443']}"));
    if (parsedIps.policies.size() != 1 || parsedIps.policies[0].ips != std::vector<std::string>{"203.0.113.10:8443"}
        || YAML::Load(MakeConfig(parsedIps, body))["rules"][0].as<std::string>() != expectedIpRules[0])
        throw std::runtime_error("IP-only policy parsing failed");
    for (const auto* token : {"", "example.com", "256.1.1.1", "203.0.113.10/33", "203.0.113.10/-1", "203.0.113.10/",
        "2001:db8::/129", "203.0.113.10:0", "203.0.113.10:65536", "203.0.113.10:abc", "203.0.113.10:",
        "[2001:db8::1]:", "[2001:db8::1", "ftp://203.0.113.10/", "http://example.com:8443/",
        "http://user@203.0.113.10/", "http://2001:db8::1/", "203.0.113.10,DIRECT", "203.0.113.10/path"}) {
        auto invalidIp = ipSettings; invalidIp.policies[0].ips = {token}; reject(invalidIp, twoNodes);
    }
    Settings::Source sourceA{"source-a", "Subscription A", "https", "https://example.invalid/a", body};
    Settings::Source sourceB{"source-b", "Local nodes", "file", "C:\\nodes.yaml", body};
    auto merged = MergeSources({sourceA, sourceB}); auto mergedNames = NodeNames(merged);
    if (mergedNames.size() != 2 || mergedNames[0] == mergedNames[1]
        || mergedNames[0] != SourceNodeKey(sourceA, "TestNode")
        || mergedNames[1] != SourceNodeKey(sourceB, "TestNode")) throw std::runtime_error("Source identity/isolation test failed");
    Settings mergedSettings; mergedSettings.sources = {sourceA, sourceB}; mergedSettings.selected = mergedNames[0];
    auto sourcePolicy = p2; sourcePolicy.node = mergedNames[1]; mergedSettings.policies = {sourcePolicy};
    auto mergedConfig = YAML::Load(MakeConfig(mergedSettings, merged));
    if (mergedConfig["proxy-groups"][1]["proxies"][0].as<std::string>() != mergedNames[1])
        throw std::runtime_error("Cross-source dedicated node selection test failed");
    mergedSettings.sources[1].name = "Renamed";
    if (MergeSources(mergedSettings.sources) != merged) throw std::runtime_error("Renaming a source must preserve node keys");
    if (ResolveSources(mergedSettings, {}, false) != merged) throw std::runtime_error("Offline source snapshot test failed");
    auto parsedSources = ParseSettings(YAML::Load("selected: '[source-a] TestNode'\nsources:\n  - {id: source-a, name: Test, kind: file, location: 'C:\\nodes.yaml', body: 'cached'}"));
    if (parsedSources.sources.size() != 1 || parsedSources.sources[0].body != "cached") throw std::runtime_error("Source parsing test failed");
    auto roundTrip = mergedSettings;
    roundTrip.policies = {ipAllow, sourcePolicy}; roundTrip.policies[1].ips = ipProxy.ips;
    auto roundTripDir = ExeDir().parent_path() / L".codex" / L"tmp" / L"settings-roundtrip";
    SaveSettings(roundTripDir, roundTrip);
    auto restored = ReadSettings(roundTripDir);
    auto restoredBody = ResolveSources(restored, roundTripDir, false);
    if (restoredBody != merged || MakeConfig(restored, restoredBody) != MakeConfig(roundTrip, merged))
        throw std::runtime_error("Encrypted source/node/IP policy persistence test failed");
    auto rejectSources = [](const std::vector<Settings::Source>& list) {
        try { MergeSources(list); } catch (const std::exception&) { return; }
        throw std::runtime_error("Invalid source was accepted");
    };
    rejectSources({sourceA, sourceA});
    auto invalidSource = sourceB; invalidSource.body = "proxies: []"; rejectSources({sourceA, invalidSource});
    invalidSource = sourceB; invalidSource.kind = "invalid"; rejectSources({invalidSource});
    mergedSettings.policies[0].node = "[removed] TestNode"; reject(mergedSettings, merged);
    auto bad = s; bad.selected = "Missing"; reject(bad, body);
    bad = s; bad.policies[0].folders = {"relative\\app"}; reject(bad, body);
    bad = s; bad.policies[0].keywords = {"foo,DIRECT"}; reject(bad, body);
    bad = s; bad.policies[0].suffixes = {"https://example.com"}; reject(bad, body);
    bad = s; bad.policies[1].node = "Missing"; reject(bad, body);
    bad = s; bad.policies[0].action = "fallback"; reject(bad, body);
    bad = s; bad.policies[0].name = ""; reject(bad, body);
    bad = s; bad.policies[0].suffixes.clear(); bad.policies[0].keywords.clear(); reject(bad, body);
    try { ParseSettings(YAML::Load("policies: invalid")); throw std::logic_error("Malformed policies were accepted"); }
    catch (const YAML::Exception&) { throw; }
    catch (const std::logic_error&) { throw; }
    catch (const std::runtime_error&) {}
    reject(s, "proxies: [{name: TestNode, type: direct}]");
    reject(s, "proxies: [{name: TestNode, type: socks5, dialer-proxy: DIRECT}]");
    reject(s, "proxies: []");
    // Prove the subscription cannot import its own DIRECT rules, listeners or TUN settings.
    auto injected = body + "mixed-port: 65530\nrules: [MATCH,DIRECT]\nexternal-controller: 0.0.0.0:9090\n";
    auto clean = YAML::Load(MakeConfig(s, injected));
    if (clean["external-controller"] || clean["mixed-port"].as<int>() != 0) throw std::runtime_error("Subscription isolation test failed");
}
