#include "common.h"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <set>
#include <regex>
#include <sstream>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <memory>
#include <map>
#include <numeric>
#include <unordered_set>

static std::string DnsEndpoint(const SOCKADDR* address, ULONG ipv6Index = 0) {
    char text[INET6_ADDRSTRLEN]{};
    if (address->sa_family == AF_INET) {
        const auto* a = reinterpret_cast<const SOCKADDR_IN*>(address);
        auto value = ntohl(a->sin_addr.s_addr);
        if (!(value >> 24) || (value >> 24) == 127 || (value >> 24) >= 224
            || (value & 0xffff0000) == 0xa9fe0000 || (value & 0xfffe0000) == 0xc6120000) return {};
        if (!InetNtopA(AF_INET, const_cast<IN_ADDR*>(&a->sin_addr), text, sizeof(text))) return {};
        return std::string("udp://") + text + ":53";
    }
    if (address->sa_family == AF_INET6) {
        const auto* a = reinterpret_cast<const SOCKADDR_IN6*>(address);
        ULONG scope = a->sin6_scope_id;
        if (!scope && IN6_IS_ADDR_LINKLOCAL(&a->sin6_addr)) scope = ipv6Index;
        if (IN6_IS_ADDR_UNSPECIFIED(&a->sin6_addr) || IN6_IS_ADDR_LOOPBACK(&a->sin6_addr)
            || IN6_IS_ADDR_V4MAPPED(&a->sin6_addr) || (IN6_IS_ADDR_LINKLOCAL(&a->sin6_addr) && !scope)
            || IN6_IS_ADDR_MULTICAST(&a->sin6_addr) || IN6_IS_ADDR_SITELOCAL(&a->sin6_addr)) return {};
        if (!InetNtopA(AF_INET6, const_cast<IN6_ADDR*>(&a->sin6_addr), text, sizeof(text))) return {};
        std::string zone = scope ? "%25" + std::to_string(scope) : "";
        return std::string("udp://[") + text + zone + "]:53";
    }
    return {};
}
struct DnsAdapter {
    UINT64 metric;
    Egress egress;
};
static Egress BestAdapterDns(const std::vector<DnsAdapter>& adapters) {
    const DnsAdapter* best = nullptr;
    for (const auto& adapter : adapters) {
        if (!adapter.egress.servers.empty() && (!best || adapter.metric < best->metric)) best = &adapter;
    }
    if (best) return best->egress;
    throw std::runtime_error("没有找到联网网卡的 DNS；请先连接网络后重试，不会自动使用公共 DNS");
}
static std::vector<unsigned char> AdapterData(ULONG family) {
    ULONG size = 16384, result = ERROR_BUFFER_OVERFLOW;
    std::vector<unsigned char> buffer;
    for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(size);
        result = GetAdaptersAddresses(family, GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST,
            nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    Check(result, "Read network adapters");
    return buffer;
}
Egress PhysicalEgress() {
    auto buffer = AdapterData(AF_UNSPEC);
    MIB_IPFORWARD_TABLE2* table{};
    Check(GetIpForwardTable2(AF_UNSPEC, &table), "Read default network routes");
    std::unique_ptr<MIB_IPFORWARD_TABLE2, decltype(&FreeMibTable)> routes(table, FreeMibTable);
    std::unordered_multimap<UINT64, const MIB_IPFORWARD_ROW2*> defaults;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const auto& route = table->Table[i];
        if (!route.DestinationPrefix.PrefixLength && route.ValidLifetime)
            defaults.emplace(route.InterfaceLuid.Value, &route);
    }
    std::vector<DnsAdapter> candidates;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL
            || !a->FriendlyName || !a->FriendlyName[0] || _wcsicmp(a->FriendlyName, TunName) == 0) continue;
        UINT64 best = UINT64_MAX;
        auto range = defaults.equal_range(a->Luid.Value);
        for (auto it = range.first; it != range.second; ++it) {
            const auto& route = *it->second;
            auto metric = route.DestinationPrefix.Prefix.si_family == AF_INET ? a->Ipv4Metric : a->Ipv6Metric;
            best = std::min(best, UINT64(route.Metric) + metric);
        }
        if (best == UINT64_MAX) continue;
        DnsAdapter candidate{best, {Utf8(a->FriendlyName), {}, a->Luid.Value}};
        auto& servers = candidate.egress.servers;
        for (auto* dns = a->FirstDnsServerAddress; dns; dns = dns->Next) {
            if (!dns->Address.lpSockaddr) continue;
            auto endpoint = DnsEndpoint(dns->Address.lpSockaddr, a->Ipv6IfIndex);
            if (!endpoint.empty() && std::find(servers.begin(), servers.end(), endpoint) == servers.end())
                servers.push_back(std::move(endpoint));
        }
        candidates.push_back(std::move(candidate));
    }
    return BestAdapterDns(candidates);
}
static bool HasPhysicalIpv6DefaultRoute(const std::set<UINT64>& physicalAdapters,
                                        const std::vector<UINT64>& defaultRoutes) {
    for (UINT64 adapter : physicalAdapters)
        if (std::find(defaultRoutes.begin(), defaultRoutes.end(), adapter) != defaultRoutes.end()) return true;
    return false;
}
bool PhysicalIpv6Available() {
    auto buffer = AdapterData(AF_INET6);
    std::set<UINT64> physicalAdapters;
    for (auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK
            || adapter->IfType == IF_TYPE_TUNNEL || (adapter->FriendlyName && _wcsicmp(adapter->FriendlyName, TunName) == 0)) continue;
        MIB_IF_ROW2 row{}; row.InterfaceLuid = adapter->Luid;
        if (GetIfEntry2(&row) == NO_ERROR && row.InterfaceAndOperStatusFlags.HardwareInterface)
            physicalAdapters.insert(adapter->Luid.Value);
    }
    MIB_IPFORWARD_TABLE2* table{};
    Check(GetIpForwardTable2(AF_INET6, &table), "Read IPv6 default routes");
    std::unique_ptr<MIB_IPFORWARD_TABLE2, decltype(&FreeMibTable)> routes(table, FreeMibTable);
    std::vector<UINT64> defaults;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const auto& route = table->Table[i];
        if (route.DestinationPrefix.Prefix.si_family == AF_INET6 && !route.DestinationPrefix.PrefixLength && route.ValidLifetime)
            defaults.push_back(route.InterfaceLuid.Value);
    }
    return HasPhysicalIpv6DefaultRoute(physicalAdapters, defaults);
}

static std::string EmitYaml(const YAML::Node& n) { YAML::Emitter e; e << n; if (!e.good()) throw std::runtime_error(e.GetLastError()); return e.c_str(); }
LanLink ParseLanLink(const std::string& text) {
    if (text.empty()) return {};
    std::istringstream input(text);
    LanLink link;
    std::string extra;
    auto valid = [](const std::string& ip) {
        IN_ADDR addr{};
        if (ip.size() > 15 || ip.find_first_not_of("0123456789.") != std::string::npos
            || InetPtonA(AF_INET, ip.c_str(), &addr) != 1) return false;
        const auto first = ntohl(addr.s_addr) >> 24;
        return first != 0 && first != 127 && first < 224;
    };
    if (!(input >> link.local >> link.remote) || (input >> extra) || !valid(link.local)
        || !valid(link.remote) || link.local == link.remote)
        throw std::runtime_error("请填写两个不同的单播 IPv4 地址，中间用空格分隔。清空可关闭专网直连。");
    return link;
}
static void CheckMapping(const YAML::Node& node, const char* label) {
    if (!node.IsMap()) throw std::runtime_error(std::string(label) + " must be a mapping");
    std::unordered_set<std::string> fields;
    for (const auto& entry : node) {
        if (!entry.first.IsScalar() || entry.first.Scalar() == "<<" || !fields.insert(entry.first.Scalar()).second)
            throw std::runtime_error(std::string(label) + " has duplicate, merged or invalid fields");
    }
}
// yaml-cpp's as<T>(fallback) also applies to conversion errors. A malformed
// action must never silently turn into DIRECT; only a missing key gets a default.
static std::string Setting(const YAML::Node& node, const char* key, std::string fallback = {}) {
    auto field = node[key];
    if (!field) return fallback;
    if (!field.IsScalar() || field.Scalar().find('\0') != std::string::npos)
        throw std::runtime_error(std::string("Invalid scalar setting: ") + key);
    return field.Scalar();
}
static void CheckAction(const std::string& action) {
    if (action != "direct" && action != "proxy" && action != "block")
        throw std::runtime_error("Action must be direct, proxy or block");
}
static sub::Value SourceNumber(const YAML::Node& item, const char* key) {
    if (!item[key]) return {};
    auto text = Setting(item, key);
    uint64_t value{};
    auto read = std::from_chars(text.data(), text.data() + text.size(), value);
    if (read.ec != std::errc{} || read.ptr != text.data() + text.size())
        throw std::runtime_error(std::string("Invalid subscription field: ") + key);
    return value;
}
static void CheckInterval(const Settings::Source& source) {
    if (!sub::ValidInterval(source.refreshMinutes) || (source.refreshMinutes && source.kind != "https"))
        throw std::runtime_error("仅 HTTPS 订阅可自动更新，间隔为 5 至 43200 分钟，0 表示关闭");
}
Settings ParseSettings(const YAML::Node& n) {
    Settings s;
    CheckMapping(n, "Settings");
    s.lan = ParseLanLink(Setting(n, "lan-link"));
    s.subscription = Setting(n, "subscription");
    s.selected = Setting(n, "selected");
    s.defaultAction = Setting(n, "default-action", "direct");
    CheckAction(s.defaultAction);
    if (n["connection-logging"]) s.connectionLogging = n["connection-logging"].as<bool>();
    if (n["ipv6-enabled"]) s.ipv6Enabled = n["ipv6-enabled"].as<bool>();
    if (n["fake-ip-exclusions"])
        s.fakeIpExclusions = NormalizeFakeIpExclusions(n["fake-ip-exclusions"].as<std::vector<std::string>>());
    if (n["sources"]) {
        if (!n["sources"].IsSequence() || n["sources"].size() > 64)
            throw std::runtime_error("sources must be a sequence of at most 64 items");
        for (const auto& item : n["sources"]) {
            CheckMapping(item, "Source");
            Settings::Source source;
            source.id = Setting(item, "id"); source.name = Setting(item, "name");
            source.kind = Setting(item, "kind"); source.location = Setting(item, "location");
            source.body = Setting(item, "body");
            auto interval = SourceNumber(item, "refresh-minutes").value_or(0);
            if (interval > sub::MaxMinutes) throw std::runtime_error("Invalid subscription interval");
            source.refreshMinutes = (unsigned)interval;
            CheckInterval(source);
            source.updatedAt = SourceNumber(item, "updated-at").value_or(0);
            if (auto info = item["usage"]) {
                CheckMapping(info, "Subscription usage");
                source.usage = {SourceNumber(info, "upload"), SourceNumber(info, "download"),
                    SourceNumber(info, "total"), SourceNumber(info, "expire"), SourceNumber(info, "remaining")};
            }
            s.sources.push_back(std::move(source));
        }
    }
    if (n["policies"]) {
        if (!n["policies"].IsSequence()) throw std::runtime_error("policies must be a sequence");
        for (const auto& item : n["policies"]) {
            CheckMapping(item, "Policy");
            Settings::Policy p;
            p.name = Setting(item, "name"); p.action = Setting(item, "action");
            CheckAction(p.action);
            p.node = Setting(item, "node");
            p.front = Setting(item, "front");
            if (item["folders"]) p.folders = item["folders"].as<std::vector<std::string>>();
            if (item["suffixes"]) p.suffixes = item["suffixes"].as<std::vector<std::string>>();
            if (item["keywords"]) p.keywords = item["keywords"].as<std::vector<std::string>>();
            if (item["ips"]) p.ips = item["ips"].as<std::vector<std::string>>();
            s.policies.push_back(std::move(p));
        }
    } else {
        // Migrate the original single proxy rule set without changing its match behavior.
        Settings::Policy p; p.name = "Legacy proxy rules"; p.action = "proxy";
        for (auto pair : {std::pair{"folders", &p.folders}, {"suffixes", &p.suffixes}, {"keywords", &p.keywords}})
            if (n[pair.first]) *pair.second = n[pair.first].as<std::vector<std::string>>();
        if (!p.folders.empty() || !p.suffixes.empty() || !p.keywords.empty())
            s.policies.push_back(std::move(p));
    }
    if (n["chains"]) {
        if (!n["chains"].IsMap()) throw std::runtime_error("chains must be a mapping");
        for (const auto& entry : n["chains"]) {
            if (!entry.first.IsScalar() || !entry.second.IsScalar() || entry.first.Scalar().empty()
                || entry.second.Scalar().empty() || entry.first.Scalar().find('\0') != std::string::npos
                || entry.second.Scalar().find('\0') != std::string::npos
                || entry.second.Scalar().find_first_of("\r\n") != std::string::npos)
                throw std::runtime_error("chains must map node names to non-empty front node names");
            if (!s.chains.emplace(entry.first.Scalar(), entry.second.Scalar()).second)
                throw std::runtime_error("chains has duplicate node entries");
        }
    }
    return s;
}
Settings ReadSettings(const fs::path& dir) {
    if (!fs::exists(dir / L"settings.dat")) return {};
    return ParseSettings(YAML::Load(ReadSecret(dir / L"settings.dat")));
}
void SaveSettings(const fs::path& dir, const Settings& s) {
    CheckAction(s.defaultAction);
    YAML::Node n;
    if (!s.lan.empty()) {
        const auto text = s.lan.local + " " + s.lan.remote;
        ParseLanLink(text);
        n["lan-link"] = text;
    }
    n["subscription"] = s.subscription; n["selected"] = s.selected;
    n["default-action"] = s.defaultAction;
    n["connection-logging"] = s.connectionLogging;
    n["ipv6-enabled"] = s.ipv6Enabled;
    n["fake-ip-exclusions"] = NormalizeFakeIpExclusions(s.fakeIpExclusions);
    YAML::Node sources(YAML::NodeType::Sequence);
    for (const auto& source : s.sources) {
        YAML::Node item;
        item["id"] = source.id; item["name"] = source.name; item["kind"] = source.kind;
        item["location"] = source.location; item["body"] = source.body;
        CheckInterval(source);
        if (source.refreshMinutes) item["refresh-minutes"] = source.refreshMinutes;
        if (source.updatedAt) item["updated-at"] = source.updatedAt;
        const auto& usage = source.usage;
        if (usage.upload) item["usage"]["upload"] = *usage.upload;
        if (usage.download) item["usage"]["download"] = *usage.download;
        if (usage.total) item["usage"]["total"] = *usage.total;
        if (usage.expire) item["usage"]["expire"] = *usage.expire;
        if (usage.remaining) item["usage"]["remaining"] = *usage.remaining;
        sources.push_back(item);
    }
    n["sources"] = sources;
    YAML::Node policies(YAML::NodeType::Sequence);
    auto savePolicy = [&](const Settings::Policy& p) {
        CheckAction(p.action);
        YAML::Node item; item["name"] = p.name; item["action"] = p.action;
        item["node"] = p.node;
        if (!p.front.empty()) item["front"] = p.front;
        item["folders"] = p.folders; item["suffixes"] = p.suffixes; item["keywords"] = p.keywords;
        item["ips"] = p.ips;
        policies.push_back(item);
    };
    for (const auto& p : s.policies) savePolicy(p);
    if (s.policies.empty() && (!s.folders.empty() || !s.suffixes.empty() || !s.keywords.empty())) {
        Settings::Policy p; p.name = "Legacy proxy rules"; p.action = "proxy";
        p.folders = s.folders; p.suffixes = s.suffixes; p.keywords = s.keywords; savePolicy(p);
    }
    n["policies"] = policies;
    if (!s.chains.empty()) {
        YAML::Node chains(YAML::NodeType::Map);
        std::vector<std::string> keys;
        keys.reserve(s.chains.size());
        for (const auto& [node, front] : s.chains) {
            if (node.empty() || front.empty() || node.find('\0') != std::string::npos
                || front.find('\0') != std::string::npos || front.find_first_of("\r\n") != std::string::npos
                || node == front)
                throw std::runtime_error("Invalid chain setting");
            keys.push_back(node);
        }
        std::sort(keys.begin(), keys.end());
        for (const auto& node : keys) chains[node] = s.chains.at(node);
        n["chains"] = chains;
    }
    WriteSecret(dir / L"settings.dat", EmitYaml(n));
}
using ProxyIndex = std::unordered_map<std::string, YAML::Node>;
static YAML::Node Proxies(const std::string& body, ProxyIndex* index = nullptr,
                          sub::Usage* usage = nullptr) {
    const auto root = YAML::Load(body);
    CheckMapping(root, "Subscription");
    auto nodes = root["proxies"];
    if (!nodes || !nodes.IsSequence() || nodes.size() == 0 || nodes.size() > 1024)
        throw std::runtime_error("Subscription needs 1..1024 inline proxies (providers and Base64 URLs are not accepted)");
    ProxyIndex names;
    names.reserve(nodes.size());
    sub::Usage notices;
    for (const auto& node : nodes) {
        CheckMapping(node, "Proxy");
        for (const auto& field : node) {
            auto key=field.first.Scalar();
            std::transform(key.begin(),key.end(),key.begin(),[](unsigned char ch){return (char)tolower(ch);});
            if ((key=="dialer-proxy" || key=="interface-name" || key=="routing-mark" || key=="name")
                    && key!=field.first.Scalar())
                throw std::runtime_error("节点路由字段需要小写：" + key);
        }
        auto name = Setting(node, "name");
        if (sub::ReadNotice(name, notices)) continue;
        auto type = Setting(node, "type");
        std::transform(type.begin(), type.end(), type.begin(), [](unsigned char c){return (char)tolower(c);});
        if (name.find_first_not_of(' ') == std::string::npos || name.find_first_of(",\r\n\t") != std::string::npos
            || name == "DIRECT" || name == "REJECT" || name == "REJECT-DROP" || name == "PASS"
            || name == "GLOBAL" || name == "COMPATIBLE" || name == "FolderProxy-Only"
            || name.rfind("FolderProxy-Policy-", 0) == 0 || name.rfind("FolderProxy-Route-", 0) == 0
            || !names.emplace(name, node).second) throw std::runtime_error("Invalid or duplicate proxy name");
        static const std::set<std::string> allowed{"vless","vmess","trojan","ss","ssr","socks5","http","hysteria","hysteria2","tuic","wireguard","ssh","snell","mieru","anytls"};
        if (!allowed.count(type)) throw std::runtime_error("Unsupported proxy type: " + type);
        if (node["interface-name"] || node["routing-mark"])
            throw std::runtime_error("Proxy routing overrides are not accepted");
        if (auto dialer = node["dialer-proxy"]) {
            if (!dialer.IsScalar() || dialer.Scalar().empty() || dialer.Scalar().find('\0') != std::string::npos
                || dialer.Scalar().find_first_of("\r\n") != std::string::npos)
                throw std::runtime_error("dialer-proxy must be a non-empty node name");
        }
    }
    if (names.empty()) throw std::runtime_error("订阅只包含流量或到期提示，没有可用节点");
    if (usage) {
        usage->FillMissing(sub::CommentUsage(body));
        usage->FillMissing(notices);
    }
    // Most providers only have ordinary nodes. Avoid rebuilding their already
    // validated YAML sequence on every index, merge and config generation.
    if (names.size() != nodes.size()) {
        YAML::Node filtered(YAML::NodeType::Sequence);
        for (const auto& node : nodes)
            if (names.count(node["name"].Scalar())) filtered.push_back(node);
        nodes.reset(filtered);
    }
    if (index) *index = std::move(names);
    return nodes;
}
bool NodeContentChanged(const std::string& next, const std::string& old) {
    return EmitYaml(Proxies(next)) != EmitYaml(Proxies(old));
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
std::wstring NodeCatalog::Label(const std::string& key) const {
    auto found = labels.find(key);
    return found == labels.end() ? DisplayText(key) : found->second;
}
template<class Visit>
static void VisitSources(const std::vector<Settings::Source>& sources, Visit visit, std::vector<sub::Usage>* usage = nullptr) {
    if (sources.empty() || sources.size() > 64) throw std::runtime_error("Configure 1..64 node sources");
    std::unordered_set<std::string> ids, keys;
    for (size_t i = 0; i < sources.size(); ++i) {
        const auto& source = sources[i];
        if (source.id.empty() || source.id.size() > 64 || source.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos
            || !ids.insert(source.id).second) throw std::runtime_error("Invalid or duplicate source id");
        if (source.name.empty() || (source.kind != "https" && source.kind != "file")) throw std::runtime_error("Invalid source name or type");
        if (source.body.empty() || source.body.size() > SourceLimit) throw std::runtime_error("Empty or too large source: " + source.name);
        CheckInterval(source);
        auto* info = usage ? &usage->emplace_back() : nullptr;
        for (const auto& original : Proxies(source.body, nullptr, info)) {
            auto key = SourceNodeKey(source, original["name"].Scalar());
            if (!keys.insert(key).second) throw std::runtime_error("Duplicate merged node name");
            if (keys.size() > 1024) throw std::runtime_error("Merged sources exceed 1024 nodes");
            visit(i, original, key);
        }
    }
}
static NodeCatalog::Ref NodeRef(const Settings::Source& source, const YAML::Node& node) {
    return {node["name"].Scalar(), SourceNodeKey(source, ""), Setting(node,"dialer-proxy")};
}
NodeCatalog IndexSources(const std::vector<Settings::Source>& sources) {
    NodeCatalog catalog;
    if (sources.empty()) return catalog;
    catalog.counts.resize(sources.size());
    catalog.hints.reserve(sources.size());
    VisitSources(sources, [&](size_t i, const YAML::Node& node, const std::string& key) {
        catalog.keys.push_back(key);
        catalog.refs.emplace(key, NodeRef(sources[i],node));
        catalog.labels.emplace(key, Wide(sources[i].name) + L" / " + Wide(node["name"].Scalar()));
        ++catalog.counts[i];
    }, &catalog.hints);
    catalog.ResolveLinks();
    return catalog;
}
void NodeCatalog::ReplaceSource(size_t slot, const Settings::Source& source) {
    auto old = counts.at(slot);
    auto start = std::accumulate(counts.begin(), counts.begin() + static_cast<std::ptrdiff_t>(slot), size_t{});
    if (start > keys.size() || old > keys.size() - start || slot >= hints.size())
        throw std::logic_error("Inconsistent source index");
    sub::Usage hint;
    auto nodes = Proxies(source.body, nullptr, &hint);
    if (keys.size() - old + nodes.size() > 1024) throw std::runtime_error("新节点与当前来源合计超过 1024 个，请先整理来源");
    for (size_t i = 0; i < old; ++i) {
        labels.erase(keys[start + i]);
        refs.erase(keys[start + i]);
    }
    auto first = keys.begin() + static_cast<std::ptrdiff_t>(start);
    auto position = keys.erase(first, first + static_cast<std::ptrdiff_t>(old));
    std::vector<std::string> replacement;
    replacement.reserve(nodes.size());
    auto prefix = Wide(source.name) + L" / ";
    for (const auto& node : nodes) {
        auto name = node["name"].Scalar();
        auto key = SourceNodeKey(source, name);
        if (!labels.emplace(key, prefix + Wide(name)).second) throw std::runtime_error("Duplicate merged node name");
        refs.emplace(key,NodeRef(source,node));
        replacement.push_back(std::move(key));
    }
    keys.insert(position, std::make_move_iterator(replacement.begin()), std::make_move_iterator(replacement.end()));
    counts[slot] = nodes.size();
    hints[slot] = hint;
    ResolveLinks();
}
static void CheckChainCycles(const Links& links) {
    // A node has at most one upstream. Visit each edge once.
    std::unordered_map<std::string, unsigned> state;
    for (const auto& edge : links) {
        std::vector<std::string> path;
        for (auto it = links.find(edge.first); it != links.end(); it = links.find(it->second)) {
            auto& mark = state[it->first];
            if (mark == 2) break;
            if (mark == 1) throw std::runtime_error("链路成环，请检查前置节点：" + it->first);
            mark = 1;
            path.push_back(it->first);
        }
        for (const auto& key : path) state[key] = 2;
    }
}
void NodeCatalog::ResolveLinks() {
    links.clear();
    Links local, qualified;
    auto index = [](Links& map, const std::string& name, const std::string& key) {
        auto result = map.emplace(name,key);
        if (!result.second) result.first->second.clear(); // ambiguous
    };
    for (const auto& key : keys) {
        index(local, refs.at(key).local, key);
        index(qualified, Utf8(labels.at(key)), key);
    }
    for (const auto& key : keys) {
        const auto& ref = refs.at(key);
        const auto& name = ref.dialer;
        if (name.empty()) continue;
        std::string target;
        auto sibling = refs.find(ref.prefix + name);
        if (sibling != refs.end() && sibling->second.prefix == ref.prefix) target = sibling->first;
        else if (qualified.count(name)) target = qualified.at(name);
        else if (local.count(name)) target = local.at(name);
        else if (refs.count(name)) target = name;
        else throw std::runtime_error("找不到前置节点：" + ref.local + " → " + name);
        if (target.empty()) throw std::runtime_error("前置节点重名，请写「来源名 / 节点名」：" + name);
        links.emplace(key, target);
    }
    CheckChainCycles(links);
}
std::string MergeSources(const std::vector<Settings::Source>& sources) {
    NodeCatalog catalog;
    std::vector<YAML::Node> originals;
    VisitSources(sources, [&](size_t i, const YAML::Node& node, const std::string& key) {
        catalog.keys.push_back(key);
        catalog.refs.emplace(key, NodeRef(sources[i],node));
        catalog.labels.emplace(key, Wide(sources[i].name + " / " + node["name"].Scalar()));
        originals.push_back(node);
    });
    catalog.ResolveLinks();
    YAML::Node root;
    for (size_t i = 0; i < originals.size(); ++i) {
        const auto& key = catalog.keys[i];
        auto proxy = YAML::Clone(originals[i]);
        proxy["name"] = key;
        if (auto it = catalog.links.find(key); it != catalog.links.end()) proxy["dialer-proxy"] = it->second;
        root["proxies"].push_back(proxy);
    }
    return EmitYaml(root);
}
std::vector<std::string> ProxyPath(const std::string& exitKey, const std::string& choice,
                                   const std::string& defaultKey, const Links& links) {
    if (exitKey.empty()) throw std::runtime_error("请先选择出口节点");
    auto upstream = [&](const std::string& key) {
        auto it = links.find(key);
        return it == links.end() || it->second == "DIRECT" ? std::string{} : it->second;
    };
    std::string front;
    if (choice.empty()) front = upstream(exitKey);
    else if (choice == "inherit") front = upstream(defaultKey);
    else if (choice.rfind("via:",0) == 0 && choice.size() > 4) front = choice.substr(4);
    else if (choice != "off") throw std::runtime_error("无效的前置选项，请重新选择");
    std::vector<std::string> path{exitKey};
    std::unordered_set<std::string> seen{exitKey};
    while (!front.empty()) {
        if (!seen.insert(front).second) throw std::runtime_error("链路成环，请更换前置或出口：" + front);
        path.push_back(front);
        front = upstream(front);
    }
    std::reverse(path.begin(),path.end());
    return path;
}
void FetchSource(Settings::Source& source) {
    sub::Usage usage;
    if (source.kind == "https") source.body = Download(Wide(source.location), &usage);
    else if (source.kind == "file") source.body = ReadFile(fs::path(Wide(source.location)), SourceLimit);
    else throw std::runtime_error("Unknown source type");
    source.usage = usage;
    source.updatedAt = sub::Now();
}
std::string ResolveSources(Settings& settings, const fs::path& dir, bool refresh) {
    if (settings.sources.empty()) {
        if (!refresh) return ReadSecret(dir / L"subscription.dat");
        return Download(Wide(settings.subscription));
    }
    if (!refresh) return MergeSources(settings.sources);
    std::vector<Settings::Source> pending;
    pending.reserve(settings.sources.size());
    for (const auto& source : settings.sources) {
        auto& item = pending.emplace_back(Settings::Source{source.id, source.name, source.kind, source.location, {}});
        item.refreshMinutes = source.refreshMinutes;
        try { FetchSource(item); }
        catch (const std::exception& e) { throw std::runtime_error("刷新来源「" + item.name + "」失败：" + e.what()); }
    }
    auto merged = MergeSources(pending);
    settings.sources = std::move(pending);
    return merged;
}
static std::string FolderRegex(const std::string& folder) {
    if (folder.size() < 3 || !((folder[0] >= 'A' && folder[0] <= 'Z') || (folder[0] >= 'a' && folder[0] <= 'z'))
        || folder[1] != ':' || (folder[2] != '\\' && folder[2] != '/')
        || folder.find_first_of(":*?\"<>|,", 2) != std::string::npos
        || std::any_of(folder.begin(), folder.end(), [](unsigned char c){ return c < 32; }))
        throw std::runtime_error("Folder must be an absolute local drive path");
    auto p = fs::path(Wide(folder));
    auto path = Utf8(p.lexically_normal().wstring());
    while (!path.empty() && (path.back() == '\\' || path.back() == '/')) path.pop_back();
    std::string pattern = "(?i)^";
    for (char c : path) {
        if (c == '\\' || c == '/') pattern += "[\\\\/]";
        else { if (std::strchr(".^$|()[]{}*+?\\", c)) pattern += '\\'; pattern += c; }
    }
    pattern += "[\\\\/].*";
    return pattern;
}
static bool ValidHost(const std::string& host, bool allowUnderscore) {
    if (host.empty() || host.size() > 253) return false;
    size_t label = 0;
    char prev = 0;
    for (char c : host) {
        if (c == '.') {
            if (!label || prev == '-') return false;
            label = 0;
        } else {
            if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && !(allowUnderscore && c == '_')
                && !(c == '-' && label)) return false;
            if (++label > 63) return false;
        }
        prev = c;
    }
    return label && prev != '-';
}
static void DomainToken(std::string& token, bool suffix) {
    std::transform(token.begin(), token.end(), token.begin(), [](unsigned char c){return (char)tolower(c);});
    if (suffix && !token.empty() && token.front() == '.') token.erase(0, 1);
    if (suffix ? !ValidHost(token, false) : (token.empty() || token.size() > 253 ||
        token.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-._") != std::string::npos))
        throw std::runtime_error("Domain rules must use valid ASCII labels, without URL, wildcard or comma");
}
static std::pair<std::string, std::string> IpRule(std::string token) {
    // URLs are accepted as a convenience; match only their literal destination IP and port.
    if (token.find('\0') != std::string::npos || token.find_first_of("\r\n\t ") != std::string::npos)
        throw std::runtime_error("IP 或链接不能含空白或控制字符");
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
    if (family == AF_INET && host.front() == '[') throw std::runtime_error("只有 IPv6 地址需要方括号");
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
std::vector<std::string> NormalizeFakeIpExclusions(const std::vector<std::string>& values) {
    if (values.size() > 1024) throw std::runtime_error("fake-IP 排除列表最多支持 1024 项");
    std::vector<std::string> result;
    std::set<std::string> seen;
    for (auto value : values) {
        auto first = value.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) continue;
        value = value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return (char)tolower(c); });
        auto host = value;
        if (host.rfind("*.", 0) == 0 || host.rfind("+.", 0) == 0) host.erase(0, 2);
        if (!ValidHost(host, true))
            throw std::runtime_error("无效的 fake-IP 排除项：" + value + "；请输入域名、*.example.com 或 +.example.com");
        if (seen.insert(value).second) result.push_back(std::move(value));
    }
    return result;
}
template<class Emit>
static void VisitConditions(const Settings::Policy& p, Emit add) {
    if (p.name.find_first_not_of(" \t") == std::string::npos || p.name.find_first_of(",\r\n") != std::string::npos
        || p.name.find('\0') != std::string::npos)
        throw std::runtime_error("Policy names cannot be empty or contain commas/newlines");
    CheckAction(p.action);
    if (p.folders.empty() && p.suffixes.empty() && p.keywords.empty() && p.ips.empty())
        throw std::runtime_error("Policy needs at least one matching condition");
    // Conditions in one policy are ORed and have the same destination. Try
    // metadata already available before asking Windows for a process path.
    for (auto d : p.suffixes) { DomainToken(d, true); add("DOMAIN-SUFFIX," + d, ""); }
    for (auto d : p.keywords) { DomainToken(d, false); add("DOMAIN-KEYWORD," + d, ""); }
    for (const auto& token : p.ips) { auto rule = IpRule(token); add(rule.first, rule.second); }
    for (const auto& f : p.folders) add("PROCESS-PATH-REGEX," + FolderRegex(f), "");
}
void ValidatePolicy(const Settings::Policy& policy) {
    VisitConditions(policy, [](const std::string&, const std::string&) {});
}
std::string MakeConfig(const Settings& s, const std::string& body, const Egress& egress,
                       std::string* catalogForValidation) {
    CheckAction(s.defaultAction);
    if (egress.interfaceName.empty() || egress.servers.empty()) throw std::runtime_error("No active adapter DNS");
    YAML::Node n;
    const bool ipv6 = s.ipv6Enabled;
    n["mode"] = "rule"; n["log-level"] = s.connectionLogging ? "info" : "warning"; n["ipv6"] = ipv6;
    n["allow-lan"] = false; n["mixed-port"] = 0;
    n["tcp-concurrent"] = true;
    n["geo-auto-update"] = false;
    n["profile"]["store-selected"] = false;
    n["profile"]["store-fake-ip"] = false;
    ProxyIndex catalog;
    auto nodes = Proxies(body, &catalog);
    // Emit only nodes reachable through our own groups, in selection order, not
    // provider list order. A dialer-proxy target is emitted before the node that
    // dials through it. Reordering or changing unrelated nodes must not restart
    // a running TUN.
    std::unordered_map<std::string, std::string> dialers;
    for (const auto& node : nodes) {
        auto dialer = node["dialer-proxy"];
        if (!dialer) continue;
        const auto name = node["name"].Scalar(), target = dialer.Scalar();
        if (!catalog.count(target)) throw std::runtime_error("链式代理的前置节点不存在：" + target);
        if (target == name) throw std::runtime_error("节点不能把自身设为前置代理：" + name);
        dialers[name] = target;
    }
    for (const auto& [node, front] : s.chains) {
        if (!catalog.count(node)) continue;
        if (front.empty()) throw std::runtime_error("前置节点为空");
        if (front == "DIRECT") dialers.erase(node); // explicit single-hop, not an outbound
        else dialers[node] = front;
    }
    CheckChainCycles(dialers);
    auto emitNode = [&](const std::string& name) {
        YAML::Node proxy = YAML::Clone(catalog.at(name));
        if (auto it = dialers.find(name); it != dialers.end()) proxy["dialer-proxy"] = it->second;
        else proxy.remove("dialer-proxy");
        return proxy;
    };
    std::unordered_set<std::string> active;
    std::map<std::pair<std::string,std::string>,std::string> variants;
    std::vector<YAML::Node> aliases;
    auto useNode = [&](const std::string& name, const std::string& choice) {
        auto path = ProxyPath(name,choice,s.selected,dialers);
        for (const auto& key : path)
            if (!catalog.count(key)) throw std::runtime_error("链路节点已失效，请重新选择：" + key);
        for (size_t i = 0; i + 1 < path.size(); ++i)
            if (active.insert(path[i]).second) n["proxies"].push_back(emitNode(path[i]));
        const auto front = path.size() > 1 ? path[path.size()-2] : std::string{};
        const auto base = dialers.find(name);
        if (front == (base == dialers.end() ? "" : base->second)) {
            if (active.insert(name).second) n["proxies"].push_back(emitNode(name));
            return name;
        }
        // Never rewrite the shared exit. Only materialize distinct combinations.
        auto& id = variants[{name,front}];
        if (id.empty()) {
            id = "FolderProxy-Route-" + std::to_string(variants.size()) + " " +
                 (front.empty() ? "单跳" : front) + " → " + name;
            auto proxy = YAML::Clone(catalog.at(name));
            proxy["name"] = id;
            if (front.empty()) proxy.remove("dialer-proxy");
            else proxy["dialer-proxy"] = front;
            aliases.push_back(proxy);
            n["proxies"].push_back(proxy);
        }
        return id;
    };
    if (!catalog.count(s.selected)) throw std::runtime_error("默认节点不可用，请在“订阅与节点”中重新选择");
    useNode(s.selected, {});
    YAML::Node group;
    group["name"] = "FolderProxy-Only"; group["type"] = "select";
    group["proxies"].push_back(s.selected);
    group["empty-fallback"] = "REJECT";
    n["proxy-groups"].push_back(group);
    auto tun = n["tun"];
    tun["enable"] = true; tun["device"] = "FolderProxyTUN"; tun["stack"] = "mixed";
    tun["auto-route"] = true; tun["strict-route"] = true; tun["auto-detect-interface"] = false;
    tun["dns-hijack"].push_back("any:53"); tun["dns-hijack"].push_back("tcp://any:53");
    auto dns = n["dns"];
    dns["enable"] = true; dns["listen"] = "127.0.0.1:1053";
    dns["enhanced-mode"] = "fake-ip"; dns["fake-ip-range"] = "198.18.0.1/16";
    dns["fake-ip-filter-mode"] = "blacklist";
    dns["fake-ip-filter"] = NormalizeFakeIpExclusions(s.fakeIpExclusions);
    dns["use-hosts"] = true;
    n["hosts"]["localhost.weixin.qq.com"] = "127.0.0.1";
    dns["ipv6"] = ipv6;
    // Direct destinations and node bootstrap must use the active physical adapter's
    // DNS, not a fixed public resolver that may be unreachable on this network.
    for (const auto& server : egress.servers) {
        dns["default-nameserver"].push_back(server);
        dns["direct-nameserver"].push_back(server);
        dns["proxy-server-nameserver"].push_back(server);
    }
    // Bind to the same default-route adapter as DNS. Destination-based interface
    // detection can select an offline on-link subnet on another physical adapter.
    n["interface-name"] = egress.interfaceName;
    dns["direct-nameserver-follow-policy"] = false;
    dns["nameserver"].push_back("https://1.1.1.1/dns-query#FolderProxy-Only");
    bool hasFolders = false, hasDomains = false, hasIps = false;
    size_t policyIndex = 0;
    auto emitPolicy = [&](const Settings::Policy& p) {
        ++policyIndex;
        hasFolders |= !p.folders.empty();
        hasDomains |= !p.suffixes.empty() || !p.keywords.empty();
        hasIps |= !p.ips.empty();
        std::string target = p.action == "block" ? "REJECT" : p.action == "direct" ? "DIRECT" : "FolderProxy-Only";
        if (p.action == "proxy" && (!p.node.empty() || !p.front.empty())) {
            std::string chosen;
            try { chosen = useNode(p.node.empty() ? s.selected : p.node, p.front); }
            catch (const std::runtime_error& e) { throw std::runtime_error("策略「" + p.name + "」：" + e.what()); }
            target = "FolderProxy-Policy-" + std::to_string(policyIndex);
            YAML::Node dedicated;
            dedicated["name"] = target; dedicated["type"] = "select";
            dedicated["proxies"].push_back(chosen); dedicated["empty-fallback"] = "REJECT";
            n["proxy-groups"].push_back(dedicated);
        }
        VisitConditions(p, [&](const std::string& rule, const std::string& parameters) {
            n["rules"].push_back(rule + "," + target + parameters);
            // Proxy transport failure (including unsupported UDP) is a hard reject,
            // and the first matching policy still owns the flow.
            if (p.action == "proxy") n["rules"].push_back(rule + ",REJECT" + parameters);
        });
    };
    if (!s.policies.empty()) {
        for (const auto& p : s.policies) emitPolicy(p);
    } else {
        // Compatibility for existing config-generation callers and old profile files.
        Settings::Policy legacy; legacy.name = "Legacy proxy rules"; legacy.action = "proxy";
        legacy.folders = s.folders; legacy.suffixes = s.suffixes; legacy.keywords = s.keywords;
        if (!legacy.folders.empty() || !legacy.suffixes.empty() || !legacy.keywords.empty()) emitPolicy(legacy);
    }
    const std::string defaultTarget = s.defaultAction == "proxy" ? "FolderProxy-Only"
        : s.defaultAction == "block" ? "REJECT" : "DIRECT";
    n["rules"].push_back("MATCH," + defaultTarget);
    if (s.defaultAction == "proxy") n["rules"].push_back("MATCH,REJECT");
    // Mihomo's strict mode resolves the process once, on the first process
    // rule reached. Only detailed logging needs a process for every flow.
    n["find-process-mode"] = s.connectionLogging ? "always" : hasFolders ? "strict" : "off";
    auto sn = n["sniffer"];
    sn["enable"] = hasDomains || s.connectionLogging;
    if (hasDomains || s.connectionLogging) {
        sn["force-dns-mapping"] = true;
        sn["parse-pure-ip"] = true;
        // With IP rules, use the sniffed host for domain matching only.
        // Replacing DstIP would break no-resolve CIDR/port policies.
        sn["override-destination"] = !hasIps;
        if (hasIps) sn["skip-dst-address"].push_back("198.18.0.0/16");
        sn["sniff"]["TLS"]["ports"].push_back(443);
        sn["sniff"]["HTTP"]["ports"].push_back(80);
        sn["sniff"]["QUIC"]["ports"].push_back(443);
    }
    auto runtime = EmitYaml(n);
    if (catalogForValidation) {
        catalogForValidation->clear();
        if (active.size() != nodes.size()) {
            YAML::Node all(YAML::NodeType::Sequence);
            for (const auto& node : nodes) all.push_back(emitNode(node["name"].Scalar()));
            for (const auto& alias : aliases) all.push_back(alias);
            n["proxies"] = all;
            *catalogForValidation = EmitYaml(n);
        }
    }
    return runtime;
}
LanLink CompileProfile(const fs::path& dir, const Egress& egress) {
    auto s = ReadSettings(dir);
    auto body = ResolveSources(s, dir, false);
    auto config = MakeConfig(s, body, egress);
    ValidateConfig(dir, config);
    WriteFile(dir / L"config.yaml", config);
    return s.lan;
}
static DWORD RunValidator(const fs::path& dir, const fs::path& candidate) {
    auto core = ExeDir() / L"mihomo.exe";
    auto logPath = dir / L"validation.log";
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    WinHandle log(CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!log) WinError(GetLastError(), "Create validation log");
    WinHandle nul(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr));
    if (!nul) WinError(GetLastError(), "Open validator input");
    STARTUPINFOW si{sizeof(si)}; si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = log.get(); si.hStdInput = nul.get();
    std::wstring args = L"\"" + core.wstring() + L"\" -t -d \"" + dir.wstring() + L"\" -f \"" + candidate.wstring() + L"\"";
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(core.c_str(), args.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi))
        WinError(GetLastError(), "Start configuration validator");
    WinHandle process(pi.hProcess), thread(pi.hThread);
    auto wait = WaitForSingleObject(process.get(), 20000);
    if (wait != WAIT_OBJECT_0) {
        auto error = wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
        TerminateProcess(process.get(), 1);
        WaitForSingleObject(process.get(), 5000);
        WinError(error, "Wait for configuration validator");
    }
    DWORD code{};
    if (!GetExitCodeProcess(process.get(), &code)) WinError(GetLastError(), "Read validator exit code");
    return code;
}
void ValidateConfig(const fs::path& dir, const std::string& config) {
    TempDirectory scratch(dir);
    auto candidate = scratch.path() / L"candidate.yaml";
    WriteFile(candidate, config);
    if (RunValidator(scratch.path(), candidate) != 0) {
        auto log = dir / L"validation.log";
        WriteFile(log, ReadFile(scratch.path() / L"validation.log"));
        throw std::runtime_error("Mihomo configuration validation failed; see " + Utf8(log.wstring()));
    }
}
static void TestFileUpdates(const fs::path& scratch) {
    const auto a = scratch / L"first.dat", b = scratch / L"second.dat", c = scratch / L"created.dat";
    WriteFile(a, "original"); WriteFile(b, "original");
    auto prepare = [](FileUpdate& change) {
        for (auto file : {L"first.dat", L"created.dat", L"second.dat"}) {
            WriteFile(change.directory() / file, "replacement");
            change.Add(file);
        }
    };
    {
        FileUpdate change(scratch);
        prepare(change);
        WinHandle locked(CreateFileW(b.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!locked) WinError(GetLastError(), "Lock rollback test fixture");
        bool failed = false;
        try { change.Apply(); } catch (const std::runtime_error&) { failed = true; }
        if (!failed || ReadFile(a) != "original" || ReadFile(b) != "original" || fs::exists(c))
            throw std::runtime_error("Partial profile write was not rolled back");
    }
    { FileUpdate change(scratch); prepare(change); change.Apply(); }
    if (ReadFile(a) != "original" || ReadFile(b) != "original" || fs::exists(c))
        throw std::runtime_error("Uncommitted profile rollback failed");
    { FileUpdate change(scratch); prepare(change); change.Apply(); change.Commit(); }
    if (ReadFile(a) != "replacement" || ReadFile(b) != "replacement" || ReadFile(c) != "replacement")
        throw std::runtime_error("Profile commit failed");
    try { ReadFile(a, 2); throw std::logic_error("File read limit ignored"); }
    catch (const std::runtime_error&) {}
}
static void TestDirectConfig(const fs::path& scratch, bool validateCore, const Egress& network) {
    const std::string a = "  - {name: A, type: socks5, server: 127.0.0.1, port: 9}\n";
    const std::string b = "  - {name: B, type: socks5, server: 127.0.0.1, port: 10}\n";
    const std::string c = "  - {name: C, type: socks5, server: 127.0.0.1, port: 11}\n";
    const auto body = "proxies:\n" + a + b + c;
    Settings s;
    s.selected = "A";
    auto check = [&](const char* mode, bool sniff) {
        auto config = MakeConfig(s, body, network);
        const auto n = YAML::Load(config);
        if (n["find-process-mode"].as<std::string>() != mode || n["sniffer"]["enable"].as<bool>() != sniff
            || !n["tun"]["enable"].as<bool>() || !n["tun"]["auto-route"].as<bool>()
            || !n["tun"]["strict-route"].as<bool>() || n["tun"]["dns-hijack"].size() != 2
            || n["tun"]["route-exclude-address"] || n["allow-lan"].as<bool>() || n["mixed-port"].as<int>() != 0)
            throw std::runtime_error("Unexpected direct routing, TUN protection, process or sniffer mode");
        return config;
    };
    auto direct = check("off", false);
    if (NodeNames(direct) != std::vector<std::string>{"A"}
        || direct != MakeConfig(s, "proxies:\n" + c + a, network))
        throw std::runtime_error("Unused nodes changed the active direct configuration");
    s.connectionLogging = true;
    check("always", true);
    s.connectionLogging = false;
    s.folders = {"C:\\Sample"};
    auto legacy = check("strict", false);
    s.keywords = {"example"};
    check("strict", true);
    Settings::Policy p;
    p.name = "Domain"; p.action = "direct"; p.suffixes = {"example.org"};
    s.policies = {p}; // Explicit policies take precedence over any legacy fields.
    auto domains = check("off", true);
    if (!YAML::Load(domains)["sniffer"]["override-destination"].as<bool>())
        throw std::runtime_error("Domain-only profile lost hostname recovery");
    p.name = "Proxy"; p.action = "proxy"; p.node = "B"; p.suffixes.clear();
    p.folders = {"C:\\Apps"}; p.ips = {"192.0.2.1:443"};
    s.policies.push_back(p);
    s.policies.push_back(p); // Multiple policies may share the same node.
    auto mixed = check("strict", true);
    auto parsed = YAML::Load(mixed);
    if (parsed["sniffer"]["override-destination"].as<bool>()
        || parsed["rules"][0].as<std::string>() != "DOMAIN-SUFFIX,example.org,DIRECT"
        || parsed["rules"][1].as<std::string>().find("AND,((IP-CIDR,") != 0
        || parsed["rules"][3].as<std::string>().find("PROCESS-PATH-REGEX,") != 0
        || NodeNames(mixed) != std::vector<std::string>{"A", "B"})
        throw std::runtime_error("Mixed IP/domain/folder policy or active-node ordering changed");
    std::string catalog;
    if (mixed != MakeConfig(s, "proxies:\n" + c + b + a, network, &catalog)
        || NodeNames(catalog) != std::vector<std::string>{"C", "B", "A"})
        throw std::runtime_error("Catalog validation must not alter the running configuration");
    auto changed = body;
    changed.replace(changed.find("port: 10"), 8, "port: 12");
    if (mixed == MakeConfig(s, changed, network))
        throw std::runtime_error("Dedicated node changes did not trigger configuration replacement");
    if (validateCore) {
        for (auto* config : {&direct, &legacy, &domains, &mixed, &catalog}) ValidateConfig(scratch, *config);
    }
    if (mixed != MakeConfig(s, "proxies:\n" + a + b, network, &catalog) || !catalog.empty())
        throw std::runtime_error("Redundant catalog validation or runtime drift");
}
static void TestChains(const fs::path& scratch, bool validateCore, const Egress& network,
                       const Settings::Source& sourceA, const Settings::Source& sourceB,
                       const std::string& twoNodes) {
    auto generate = [&](const Settings& settings,const std::string& body) {
        return MakeConfig(settings,body,network);
    };
    auto reject = [&](const Settings& settings,const std::string& body) {
        try { generate(settings,body); }
        catch (const std::runtime_error&) { return; }
        throw std::runtime_error("Invalid policy chain was accepted");
    };
    auto rejectSources = [](const std::vector<Settings::Source>& list) {
        try { MergeSources(list); } catch (const std::exception&) { return; }
        throw std::runtime_error("Invalid source was accepted");
    };
    auto chainA = sourceA, chainB = sourceB;
    chainA.body = "proxies:\n  - {name: Exit, type: socks5, server: 127.0.0.1, port: 20, dialer-proxy: Entry}\n";
    chainB.body = "proxies:\n  - {name: Entry, type: socks5, server: 127.0.0.1, port: 21}\n";
    auto chainMerged = MergeSources({chainA, chainB});
    auto chainKeys = NodeNames(chainMerged);
    Settings chainSettings; chainSettings.sources = {chainA, chainB}; chainSettings.selected = chainKeys.at(0);
    auto chainText = generate(chainSettings, chainMerged);
    auto chainConfig = YAML::Load(chainText);
    if (chainKeys.size() != 2 || chainKeys[0] != SourceNodeKey(chainA, "Exit")
        || chainKeys[1] != SourceNodeKey(chainB, "Entry")
        || NodeNames(chainText) != std::vector<std::string>{chainKeys[1], chainKeys[0]}
        || chainConfig["proxies"][0]["name"].as<std::string>() != chainKeys[1]
        || chainConfig["proxies"][1]["name"].as<std::string>() != chainKeys[0]
        || chainConfig["proxies"][1]["dialer-proxy"].as<std::string>() != chainKeys[1])
        throw std::runtime_error("Dialer-proxy cross-source resolution and dependency order failed");
    auto chainIdle = chainA;
    chainIdle.body = "proxies:\n  - {name: Exit, type: socks5, server: 127.0.0.1, port: 20, dialer-proxy: Entry}\n"
        "  - {name: Idle, type: socks5, server: 127.0.0.1, port: 22}\n";
    std::string chainCatalog;
    auto idleText = MakeConfig(chainSettings, MergeSources({chainIdle, chainB}), network, &chainCatalog);
    if (NodeNames(idleText) != std::vector<std::string>{chainKeys[1], chainKeys[0]}
        || NodeNames(chainCatalog) != std::vector<std::string>{SourceNodeKey(chainIdle, "Exit"),
            SourceNodeKey(chainIdle, "Idle"), SourceNodeKey(chainB, "Entry")})
        throw std::runtime_error("Dialer-proxy runtime pruning or full catalog validation failed");
    auto chainChangedB = chainB;
    chainChangedB.body = "proxies:\n  - {name: Entry, type: socks5, server: 127.0.0.1, port: 23}\n";
    if (idleText == MakeConfig(chainSettings, MergeSources({chainIdle, chainChangedB}), network))
        throw std::runtime_error("Dialer-proxy front node changes did not trigger configuration replacement");
    auto chainLocal = sourceB;
    chainLocal.body = "proxies:\n  - {name: Exit, type: socks5, dialer-proxy: Entry}\n  - {name: Entry, type: socks5}\n";
    Settings localSettings; localSettings.selected = SourceNodeKey(chainLocal, "Exit");
    auto localConfig = YAML::Load(generate(localSettings, MergeSources({chainLocal})));
    if (localConfig["proxies"][1]["dialer-proxy"].as<std::string>() != SourceNodeKey(chainLocal, "Entry"))
        throw std::runtime_error("Dialer-proxy same-source local name resolution failed");
    auto legacyEntry = sourceA; legacyEntry.id = "legacy";
    legacyEntry.body = "proxies:\n  - {name: Entry, type: socks5}\n";
    auto localChainSource = chainLocal;
    localChainSource.body = "proxies:\n  - {name: Exit, type: socks5, dialer-proxy: Entry}\n"
        "  - {name: Entry, type: socks5}\n";
    auto legacyMerged = YAML::Load(MergeSources({legacyEntry, localChainSource}));
    if (legacyMerged["proxies"][1]["dialer-proxy"].as<std::string>() != SourceNodeKey(localChainSource, "Entry"))
        throw std::runtime_error("Dialer-proxy must prefer the same-source sibling over another source's plain key");
    Settings uiChain; uiChain.selected = "TestNode"; uiChain.chains["TestNode"] = "SecondNode";
    auto uiChainText = generate(uiChain, twoNodes);
    auto uiChainConfig = YAML::Load(uiChainText);
    if (NodeNames(uiChainText) != std::vector<std::string>{"SecondNode", "TestNode"}
        || uiChainConfig["proxies"][1]["dialer-proxy"].as<std::string>() != "SecondNode")
        throw std::runtime_error("UI chain setting did not override the node dialer chain");
    Settings overrideChain; overrideChain.selected = "Exit"; overrideChain.chains["Exit"] = "New";
    auto overrideText = generate(overrideChain,
        "proxies:\n  - {name: Exit, type: socks5, dialer-proxy: Old}\n  - {name: Old, type: socks5}\n"
        "  - {name: New, type: socks5}\n");
    auto overrideConfig = YAML::Load(overrideText);
    if (NodeNames(overrideText) != std::vector<std::string>{"New", "Exit"}
        || overrideConfig["proxies"][1]["dialer-proxy"].as<std::string>() != "New")
        throw std::runtime_error("UI chain setting must replace a YAML dialer-proxy without leaking the old front");
    Settings missingFront; missingFront.selected = "TestNode"; missingFront.chains["TestNode"] = "Missing";
    try { generate(missingFront, twoNodes); throw std::logic_error("Missing UI front node accepted"); }
    catch (const std::logic_error&) { throw; }
    catch (const std::runtime_error&) {}
    Settings selfFront; selfFront.selected = "TestNode"; selfFront.chains["TestNode"] = "TestNode";
    try { generate(selfFront, twoNodes); throw std::logic_error("Self UI front node accepted"); }
    catch (const std::logic_error&) { throw; }
    catch (const std::runtime_error&) {}
    auto chainAmbiguous = chainB; chainAmbiguous.id = "source-c";
    const auto multi = twoNodes +
        "  - {name: Third, type: socks5, server: 127.0.0.1, port: 11}\n"
        "  - {name: Idle, type: socks5, server: 127.0.0.1, port: 12}\n";
    Settings independent=uiChain;
    for (auto front : {"inherit","via:Third","off","via:Third"}) {
        Settings::Policy route;
        route.name="Split "+std::to_string(independent.policies.size());
        route.action="proxy"; route.node="TestNode"; route.front=front;
        route.suffixes={"p"+std::to_string(independent.policies.size())+".example"};
        independent.policies.push_back(route);
    }
    independent.policies[1].node.clear(); // default exit, independent first hop
    std::string full;
    auto isolated=MakeConfig(independent,multi,network,&full);
    auto doc=YAML::Load(isolated);
    auto groupKey=[&](size_t i){return doc["proxy-groups"][i]["proxies"][0].as<std::string>();};
    Links rendered;
    for (const auto& node : doc["proxies"]) rendered[node["name"].Scalar()]=Setting(node,"dialer-proxy");
    if (rendered.size()!=5 || rendered.count("Idle") || rendered.at(groupKey(0))!="SecondNode"
        || groupKey(0)!=groupKey(1) || rendered.at(groupKey(2))!="Third" || !rendered.at(groupKey(3)).empty()
        || groupKey(2)!=groupKey(4) || YAML::Load(full)["proxies"].size()!=6)
        throw std::runtime_error("A per-policy front mutated another exit or was not deduplicated");
    if (validateCore) { ValidateConfig(scratch,isolated); ValidateConfig(scratch,full); }
    independent.policies[0].node="SecondNode";
    reject(independent,multi);
    independent.policies[0].node="TestNode";
    independent.policies[0].front="via:Missing";
    reject(independent,multi);
    independent.policies[0].front="bad-mode";
    reject(independent,multi);
    auto nested=uiChain; nested.chains["SecondNode"]="Missing";
    reject(nested,multi);
    nested.chains["SecondNode"]="TestNode";
    reject(nested,multi);
    auto disabled=chainSettings;
    disabled.chains[disabled.selected]="DIRECT";
    auto single=YAML::Load(generate(disabled,chainMerged));
    if (single["proxies"].size()!=1 || single["proxies"][0]["dialer-proxy"])
        throw std::runtime_error("Explicit off did not suppress a provider dialer");
    rejectSources({chainA, chainB, chainAmbiguous});
    auto chainMissing = chainA;
    chainMissing.body = "proxies:\n  - {name: Exit, type: socks5, dialer-proxy: Missing}\n";
    rejectSources({chainMissing});
    auto chainCycle = chainA;
    chainCycle.body = "proxies:\n  - {name: Exit, type: socks5, dialer-proxy: Entry}\n"
        "  - {name: Entry, type: socks5, dialer-proxy: Exit}\n";
    rejectSources({chainCycle});
    auto chainSelf = chainA;
    chainSelf.body = "proxies:\n  - {name: Exit, type: socks5, dialer-proxy: Exit}\n";
    rejectSources({chainSelf});
    rejectSources({sourceA, sourceA});
    auto invalidSource = sourceB; invalidSource.body = "proxies: []"; rejectSources({sourceA, invalidSource});
    invalidSource = sourceB; invalidSource.kind = "invalid"; rejectSources({invalidSource});
    if (validateCore) ValidateConfig(scratch, chainText);
}
void SelfTest(const fs::path& scratch, bool validateCore) {
    TestFileUpdates(scratch);
    TestServiceUpdate(scratch);
    // No dependency on the host's active network, adapter names or DNS.
    const Egress network{"Test Ethernet", {"udp://192.0.2.53:53"}, 123};
    TestDirectConfig(scratch, validateCore, network);
    const auto generate = [&](const Settings& settings, const std::string& content) {
        return MakeConfig(settings, content, network);
    };
    const std::string body = "proxies:\n  - {name: TestNode, type: socks5, server: 127.0.0.1, port: 9, udp: false}\n";
    Settings s; s.selected = "TestNode";
    Settings::Policy p1; p1.name = "Direct allowlist"; p1.action = "direct";
    p1.suffixes = {".Example.com"}; p1.keywords = {"sample"};
    Settings::Policy p2; p2.name = "Proxy apps"; p2.action = "proxy";
    p2.folders = {"C:\\Apps\\Sample", "D:\\Test.Apps\\Agent+Tool", "D:\\中文\\代理"}; p2.suffixes = {"example.org"};
    Settings::Policy p3; p3.name = "Block test"; p3.action = "block"; p3.keywords = {"blocked"};
    s.policies = {p1, p2, p3};
    auto text = generate(s, body); auto n = YAML::Load(text);
    if (n["hosts"]["localhost.weixin.qq.com"].as<std::string>() != "127.0.0.1"
        || n["dns"]["fake-ip-filter"].as<std::vector<std::string>>()
            != std::vector<std::string>{"localhost.weixin.qq.com"})
        throw std::runtime_error("WeChat loopback endpoint must bypass fake-IP and remain local");
    auto exclusions = s;
    exclusions.fakeIpExclusions = {" Example.COM ", "*.Example.org", "+.Example.net", "example.com", ""};
    const std::vector<std::string> expectedExclusions{"example.com", "*.example.org", "+.example.net"};
    auto excludedConfig = YAML::Load(generate(exclusions, body));
    if (excludedConfig["dns"]["fake-ip-filter"].as<std::vector<std::string>>() != expectedExclusions
        || excludedConfig["dns"]["fake-ip-filter-mode"].as<std::string>() != "blacklist"
        || !excludedConfig["dns"]["use-hosts"].as<bool>()
        || excludedConfig["rules"].as<std::vector<std::string>>() != n["rules"].as<std::vector<std::string>>()
        || ParseSettings(YAML::Load("selected: TestNode")).fakeIpExclusions != s.fakeIpExclusions
        || !ParseSettings(YAML::Load("fake-ip-exclusions: []")).fakeIpExclusions.empty())
        throw std::runtime_error("Fake-IP exclusion normalization, migration or routing test failed");
    exclusions.fakeIpExclusions.clear();
    if (!YAML::Load(generate(exclusions, body))["dns"]["fake-ip-filter"].IsSequence()
        || YAML::Load(generate(exclusions, body))["dns"]["fake-ip-filter"].size() != 0)
        throw std::runtime_error("Explicit empty fake-IP exclusion list must be preserved");
    for (const auto* token : {"https://example.com", "example.com:443", "example.com,DIRECT", "a..com", "foo*bar.com", "-bad.com"}) {
        try {
            NormalizeFakeIpExclusions({token});
            throw std::logic_error("Invalid fake-IP exclusion was accepted");
        } catch (const std::logic_error&) { throw; }
        catch (const std::runtime_error&) {}
    }
    const auto& physicalDns = network.servers;
    if (n["dns"]["nameserver"].size() != 1
        || n["dns"]["nameserver"][0].as<std::string>() != "https://1.1.1.1/dns-query#FolderProxy-Only"
        || n["dns"]["direct-nameserver"].as<std::vector<std::string>>() != physicalDns
        || n["dns"]["default-nameserver"].as<std::vector<std::string>>() != physicalDns
        || n["dns"]["proxy-server-nameserver"].as<std::vector<std::string>>() != physicalDns
        || n["dns"]["direct-nameserver-follow-policy"].as<bool>())
        throw std::runtime_error("Split proxy/direct DNS resolver test failed");
    if (n["ipv6"].as<bool>() || n["dns"]["ipv6"].as<bool>())
        throw std::runtime_error("IPv6 must be disabled by default");
    auto ipv6Settings = s; ipv6Settings.ipv6Enabled = true;
    auto enabledIpv6 = YAML::Load(generate(ipv6Settings, body));
    if (!enabledIpv6["ipv6"].as<bool>() || !enabledIpv6["dns"]["ipv6"].as<bool>())
        throw std::runtime_error("User-enabled core and DNS IPv6 settings must stay in sync");
    if (BestAdapterDns({{200, {"backup", {"backup"}}}, {5, {}}, {10, {"primary", {"primary", "secondary"}}}}).servers
        != std::vector<std::string>{"primary", "secondary"}) throw std::runtime_error("Default-route DNS preference failed");
    auto selected = BestAdapterDns({{55, {"usb", {"usb-dns"}}}, {25, {"uplink", {"uplink-dns"}}}});
    if (selected.interfaceName != "uplink" || selected.servers != std::vector<std::string>{"uplink-dns"}
        || n["interface-name"].as<std::string>() != network.interfaceName
        || n["tun"]["auto-detect-interface"].as<bool>() || !n["tcp-concurrent"].as<bool>())
        throw std::runtime_error("Physical default-route egress binding/concurrent dialing failed");
    if (network != network || !(network != Egress{"Test Ethernet", {"udp://192.0.2.54:53"}, 123})
        || !(network != Egress{"Test Ethernet", network.servers, 124}))
        throw std::runtime_error("Changes to DNS and interface identity must trigger a reload");
    try { BestAdapterDns({{1, {}}}); throw std::logic_error("Adapter with no DNS was accepted"); }
    catch (const std::runtime_error&) {}
    if (HasPhysicalIpv6DefaultRoute({1}, {2}) || !HasPhysicalIpv6DefaultRoute({1, 2}, {2}))
        throw std::runtime_error("Physical IPv6 default-route detection failed");
    if (!ParseSettings(YAML::Load("selected: TestNode\nipv6-enabled: true")).ipv6Enabled
        || ParseSettings(YAML::Load("selected: TestNode")).ipv6Enabled)
        throw std::runtime_error("IPv6 setting persistence/default migration failed");
    for (const auto* ip : {"127.0.0.1", "0.0.0.0", "0.0.0.1", "198.18.0.1", "198.19.0.1", "224.0.0.1", "169.254.1.1"}) {
        SOCKADDR_IN addr{}; addr.sin_family = AF_INET; InetPtonA(AF_INET, ip, &addr.sin_addr);
        if (!DnsEndpoint(reinterpret_cast<SOCKADDR*>(&addr)).empty()) throw std::runtime_error("Unsafe DNS endpoint accepted");
    }
    SOCKADDR_IN6 linkLocal{}; linkLocal.sin6_family = AF_INET6;
    InetPtonA(AF_INET6, "fe80::1", &linkLocal.sin6_addr);
    if (!DnsEndpoint(reinterpret_cast<SOCKADDR*>(&linkLocal)).empty()
        || DnsEndpoint(reinterpret_cast<SOCKADDR*>(&linkLocal), 4) != "udp://[fe80::1%254]:53")
        throw std::runtime_error("Link-local IPv6 DNS needs a zone");
    SOCKADDR_IN localDns{}; localDns.sin_family = AF_INET; InetPtonA(AF_INET, "10.10.10.10", &localDns.sin_addr);
    if (DnsEndpoint(reinterpret_cast<SOCKADDR*>(&localDns)) != "udp://10.10.10.10:53") throw std::runtime_error("LAN DNS formatting failed");
    if (n["rules"].size() != 12 || n["rules"][0].as<std::string>() != "DOMAIN-SUFFIX,example.com,DIRECT"
        || n["rules"][2].as<std::string>() != "DOMAIN-SUFFIX,example.org,FolderProxy-Only"
        || n["rules"][3].as<std::string>() != "DOMAIN-SUFFIX,example.org,REJECT"
        || n["rules"][4].as<std::string>().find("PROCESS-PATH-REGEX,") != 0
        || n["rules"][4].as<std::string>().find(",FolderProxy-Only") == std::string::npos
        || n["rules"][5].as<std::string>().find(",REJECT") == std::string::npos
        || n["rules"][10].as<std::string>() != "DOMAIN-KEYWORD,blocked,REJECT"
        || n["rules"][11].as<std::string>() != "MATCH,DIRECT") throw std::runtime_error("Policy order/action test failed");
    auto unmatched = s;
    unmatched.defaultAction = "block";
    auto blockDefault = YAML::Load(generate(unmatched, body));
    if (blockDefault["rules"][blockDefault["rules"].size() - 1].as<std::string>() != "MATCH,REJECT")
        throw std::runtime_error("Unmatched block action test failed");
    unmatched.defaultAction = "proxy";
    auto proxyDefault = YAML::Load(generate(unmatched, body));
    auto last = proxyDefault["rules"].size() - 1;
    if (proxyDefault["rules"][last - 1].as<std::string>() != "MATCH,FolderProxy-Only"
        || proxyDefault["rules"][last].as<std::string>() != "MATCH,REJECT")
        throw std::runtime_error("Unmatched proxy action test failed");
    if (ParseSettings(YAML::Load("default-action: block")).defaultAction != "block"
        || ParseSettings(YAML::Load("selected: TestNode")).defaultAction != "direct")
        throw std::runtime_error("Unmatched action setting migration test failed");
    unmatched.connectionLogging = true;
    auto loggedConfig = YAML::Load(generate(unmatched, body));
    if (loggedConfig["log-level"].as<std::string>() != "info"
        || YAML::Load(generate(s, body))["log-level"].as<std::string>() != "warning")
        throw std::runtime_error("Optional connection logging level test failed");
    auto dedicated = s;
    dedicated.policies[1].node = "SecondNode";
    const auto twoNodes = body + "  - {name: SecondNode, type: socks5, server: 127.0.0.1, port: 10, udp: false}\n";
    auto specific = YAML::Load(generate(dedicated, twoNodes));
    if (specific["proxy-groups"][1]["proxies"].size() != 1
        || specific["proxy-groups"][1]["proxies"][0].as<std::string>() != "SecondNode"
        || specific["rules"][2].as<std::string>().find(",FolderProxy-Policy-2") == std::string::npos
        || specific["rules"][3].as<std::string>().find(",REJECT") == std::string::npos)
        throw std::runtime_error("Dedicated node/fail-closed test failed");
    std::swap(dedicated.policies[0], dedicated.policies[1]);
    specific = YAML::Load(generate(dedicated, twoNodes));
    if (specific["rules"][0].as<std::string>().find(",FolderProxy-Policy-1") == std::string::npos
        || specific["proxy-groups"][1]["proxies"][0].as<std::string>() != "SecondNode")
        throw std::runtime_error("Reordering must keep the dedicated node with its policy");
    auto legacy = ParseSettings(YAML::Load("selected: TestNode\nfolders: ['C:\\Apps\\Sample']\nsuffixes: [example.com]\nkeywords: [sample]"));
    if (legacy.policies.size() != 1 || legacy.policies[0].action != "proxy"
        || YAML::Load(generate(legacy, body))["rules"].size() != 7)
        throw std::runtime_error("Legacy migration test failed");
    legacy.policies.clear();
    if (YAML::Load(generate(legacy, body))["rules"].size() != 1)
        throw std::runtime_error("Removed legacy rules became active again");
    auto empty = ParseSettings(YAML::Load("selected: TestNode\npolicies: []\nfolders: ['C:\\Legacy']"));
    if (YAML::Load(generate(empty, body))["rules"].size() != 1)
        throw std::runtime_error("Explicit empty policy list must not reactivate legacy rules");
    auto expr = FolderRegex("C:\\Apps\\Sample");
    std::string portable = expr.substr(4); // C++ regex uses the separate icase option.
    std::regex re(portable, std::regex::icase);
    if (!std::regex_search("C:\\Apps\\Sample\\bin\\Sample.exe", re)
        || !std::regex_search("c:/apps/sample/new/sub/helper.exe", re)
        || std::regex_search("C:\\Apps\\SampleElse\\x.exe", re)) throw std::runtime_error("Folder boundary test failed");
    auto reject = [&](Settings bad, std::string b) {
        try { generate(bad, b); } catch (...) { return; }
        throw std::runtime_error("Invalid configuration was accepted");
    };
    Settings ipSettings; ipSettings.selected = "TestNode";
    Settings::Policy ipAllow; ipAllow.name = "Service allowlist"; ipAllow.action = "direct";
    ipAllow.ips = {"http://203.0.113.10:8443/app?post=1"};
    Settings::Policy ipProxy; ipProxy.name = "Proxy IP ranges"; ipProxy.action = "proxy"; ipProxy.node = "SecondNode";
    ipProxy.ips = {"203.0.113.10", "203.0.113.0/24", "2001:db8::1", "2001:db8::/32", "[2001:db8::1]:443"};
    Settings::Policy ipBlock; ipBlock.name = "Block IP"; ipBlock.action = "block"; ipBlock.ips = {"192.0.2.1:8080"};
    ipSettings.policies = {ipAllow, ipProxy, ipBlock};
    auto ipConfig = YAML::Load(generate(ipSettings, twoNodes));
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
        || YAML::Load(generate(parsedIps, body))["rules"][0].as<std::string>() != expectedIpRules[0])
        throw std::runtime_error("IP-only policy parsing failed");
    for (const auto* token : {"", "example.com", "256.1.1.1", "203.0.113.10/33", "203.0.113.10/-1", "203.0.113.10/",
        "2001:db8::/129", "203.0.113.10:0", "203.0.113.10:65536", "203.0.113.10:abc", "203.0.113.10:",
        "[2001:db8::1]:", "[2001:db8::1", "[203.0.113.10]:80", "ftp://203.0.113.10/", "http://example.com:8443/",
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
    auto catalog = IndexSources(mergedSettings.sources);
    if (catalog.keys != mergedNames || catalog.counts != std::vector<size_t>{1, 1}
        || catalog.Label(mergedNames[1]) != L"Local nodes / TestNode")
        throw std::runtime_error("Source catalog and merged keys differ");
    if (SubscriptionLabel("https://example.invalid:8443/secret?token=private") != L"https://example.invalid:8443/…"
        || SubscriptionLabel("https://user:secret@example.invalid/path").find(L"example.invalid") != std::wstring::npos)
        throw std::runtime_error("Subscription address masking or userinfo check failed");
    auto partial = mergedSettings;
    partial.sources[0].kind = "file";
    partial.sources[0].location = Utf8((scratch / L"local.yaml").wstring());
    partial.sources[1].location = Utf8((scratch / L"missing.yaml").wstring());
    WriteFile(scratch / L"local.yaml", twoNodes);
    try { ResolveSources(partial, scratch, true); throw std::logic_error("Missing node file accepted"); }
    catch (const std::runtime_error&) {}
    if (partial.sources[0].body != body) throw std::runtime_error("Failed refresh partially changed a source snapshot");
    auto sourcePolicy = p2; sourcePolicy.node = mergedNames[1]; mergedSettings.policies = {sourcePolicy};
    auto mergedConfig = YAML::Load(generate(mergedSettings, merged));
    if (mergedConfig["proxy-groups"][1]["proxies"][0].as<std::string>() != mergedNames[1])
        throw std::runtime_error("Cross-source dedicated node selection test failed");
    mergedSettings.sources[1].name = "Renamed";
    if (MergeSources(mergedSettings.sources) != merged) throw std::runtime_error("Renaming a source must preserve node keys");
    if (ResolveSources(mergedSettings, {}, false) != merged) throw std::runtime_error("Offline source snapshot test failed");
    auto parsedSources = ParseSettings(YAML::Load("selected: '[source-a] TestNode'\nsources:\n  - {id: source-a, name: Test, kind: file, location: 'C:\\nodes.yaml', body: 'cached'}"));
    if (parsedSources.sources.size() != 1 || parsedSources.sources[0].body != "cached") throw std::runtime_error("Source parsing test failed");
    auto roundTrip = mergedSettings;
    roundTrip.policies = {ipAllow, sourcePolicy}; roundTrip.policies[1].ips = ipProxy.ips;
    roundTrip.defaultAction = "proxy"; roundTrip.connectionLogging = true; roundTrip.ipv6Enabled = true;
    roundTrip.fakeIpExclusions = expectedExclusions;
    roundTrip.chains = {{mergedNames[0], mergedNames[1]}};
    roundTrip.policies[1].front = "off";
    TestLanPermit();
    roundTrip.lan = ParseLanLink("192.0.2.10 192.0.2.11");
    if (!ParseSettings(YAML::Load("selected: TestNode")).lan.empty() || !ParseLanLink("").empty())
        throw std::runtime_error("LAN link must be opt-in");
    for (auto invalid : {"192.0.2.10", "0.0.0.0 192.0.2.1", "192.0.2.1 192.0.2.1", "192.0.2.1 192.0.2.0/24",
                         "192.0.2.1 192.0.2.2 192.0.2.3", "192.0.2.1 224.0.0.1", "::1 192.0.2.2"}) {
        try { ParseLanLink(invalid); } catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("Invalid LAN link accepted");
    }
    auto roundTripDir = scratch / L"settings-roundtrip";
    SaveSettings(roundTripDir, roundTrip);
    auto restored = ReadSettings(roundTripDir);
    auto restoredBody = ResolveSources(restored, roundTripDir, false);
    if (restored.lan.local != "192.0.2.10" || restored.lan.remote != "192.0.2.11")
        throw std::runtime_error("LAN link persistence failed");
    if (restoredBody != merged || !restored.ipv6Enabled || restored.fakeIpExclusions != expectedExclusions
        || restored.chains != roundTrip.chains || restored.policies.at(1).front != "off"
        || generate(restored, restoredBody) != generate(roundTrip, merged))
        throw std::runtime_error("Encrypted source/node/IP policy persistence test failed");
    TestChains(scratch,validateCore,network,sourceA,sourceB,twoNodes);
    mergedSettings.policies[0].node = "[removed] TestNode"; reject(mergedSettings, merged);
    auto bad = s; bad.selected = "Missing"; reject(bad, body);
    bad = s; bad.policies[0].folders = {"relative\\app"}; reject(bad, body);
    for (auto path : {"//server/share", "\\\\server\\share", "C:relative", "C:\\apps,other", "D:/app*",
                      "\\\\?\\C:\\apps", "C:\\apps:stream"}) {
        bad = s; bad.policies[0].folders = {path}; reject(bad, body);
    }
    for (auto domain : {"a..com", "foo-.example", "-foo.test", "example.com.", "..example.org",
                        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.test"}) {
        bad = s; bad.policies[0].suffixes = {domain}; reject(bad, body);
    }
    bad = s; bad.defaultAction = "bypass"; reject(bad, body);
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
    for (auto invalid : {"default-action: [block]", "default-action: null", "ipv6-enabled: typo",
                         "default-action: block\ndefault-action: direct", "connection-logging: [true]",
                         "sources: [{kind: file, refresh-minutes: 5}]", "sources: [{kind: https, refresh-minutes: 4}]",
                         "sources: [{kind: https, refresh-minutes: 4294967301}]", "sources: [{usage: {total: -1}}]",
                         "sources: [{updated-at: null}]", "sources: [{usage: {upload: 10, upload: 40}}]",
                         "chains: [bad]", "chains: {a: ''}", "chains: {'': b}",
                         "policies: [{action: proxy, node: [TestNode]}]"}) {
        try { ParseSettings(YAML::Load(invalid)); }
        catch (const std::runtime_error&) { continue; }
        throw std::runtime_error("Malformed setting silently defaulted");
    }
    try { ParseSettings(YAML::Load("default-action: fallback")); throw std::logic_error("Invalid unmatched action was accepted"); }
    catch (const std::logic_error&) { throw; }
    catch (const std::runtime_error&) {}
    reject(s, "proxies: [{name: TestNode, type: direct}]");
    reject(s, "proxies: [{name: TestNode, type: socks5, type: direct}]");
    reject(s, "proxies: [{name: TestNode, type: socks5, <<: {dialer-proxy: DIRECT}}]");
    reject(s, "proxies: [{name: TestNode, type: socks5, dialer-proxy: DIRECT}]");
    reject(s, "proxies: [{name: TestNode, type: socks5, dialer-proxy: ''}]");
    reject(s, "proxies: [{name: TestNode, type: socks5, dialer-proxy: [TestNode]}]");
    reject(s, "proxies: [{name: TestNode, type: socks5, Dialer-Proxy: DIRECT}]");
    {
        Settings self; self.selected = "Loop";
        reject(self, "proxies: [{name: Loop, type: socks5, dialer-proxy: Loop}]");
        Settings cycle; cycle.selected = "First";
        reject(cycle, "proxies:\n  - {name: First, type: socks5, dialer-proxy: Second}\n"
            "  - {name: Second, type: socks5, dialer-proxy: First}");
    }
    reject(s, "proxies: []");
    // Prove the subscription cannot import its own DIRECT rules, listeners or TUN settings.
    auto injected = body + "mixed-port: 65530\nrules: [MATCH,DIRECT]\nexternal-controller: 0.0.0.0:9090\n";
    auto clean = YAML::Load(generate(s, injected));
    if (clean["external-controller"] || clean["mixed-port"].as<int>() != 0) throw std::runtime_error("Subscription isolation test failed");
    if (validateCore) {
        ValidateConfig(scratch, text);
        ValidateConfig(scratch, generate(unmatched, body));
        ValidateConfig(scratch, generate(ipSettings, twoNodes));
        auto lan = CompileProfile(roundTripDir, network);
        if (lan.remote != restored.lan.remote || ReadFile(roundTripDir / L"config.yaml") != generate(restored, restoredBody))
            throw std::runtime_error("Service profile compilation failed");
        bool rejected = false;
        try { ValidateConfig(scratch, "rules: [\n"); }
        catch (const std::runtime_error&) { rejected = true; }
        if (!rejected || !fs::is_regular_file(scratch / L"validation.log"))
            throw std::runtime_error("Invalid Mihomo configuration was not rejected with diagnostics");
    }
}
