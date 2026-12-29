package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"net/netip"
	"regexp"
	"strconv"
	"strings"

	"github.com/metacubex/mihomo/config"
	"go.yaml.in/yaml/v3"
)

type node = map[string]any
type source struct {
	ID    string
	Nodes []node
	Label string
}
type rule struct{ Kind, Value, Out, Front string }
type profile struct {
	Sources []source
	Rules   []rule
	Default string
	Portal  string
	Front   string
}

var (
	domain    = regexp.MustCompile(`^([a-zA-Z0-9]([a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?\.)*[a-zA-Z0-9]([a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?$`)
	pkg       = regexp.MustCompile(`^[a-zA-Z][a-zA-Z0-9_]*(\.[a-zA-Z][a-zA-Z0-9_]*)*$`)
	protocols = map[string]bool{"ss": true, "ssr": true, "trojan": true, "vmess": true, "vless": true,
		"hysteria": true, "hysteria2": true, "tuic": true, "socks5": true, "http": true, "anytls": true}
)

// Accept only inline proxies. Never import third-party listeners, routes or providers.
func extract(data []byte) ([]byte, error) {
	var doc struct {
		Proxies []node `yaml:"proxies"`
	}
	if len(data) > 4<<20 || yaml.Unmarshal(data, &doc) != nil || len(doc.Proxies) == 0 || len(doc.Proxies) > 4096 {
		return nil, errors.New("需要包含 proxies 列表的 Clash YAML / JSON（最多 4096 个节点）")
	}
	seen := map[string]bool{}
	for _, n := range doc.Proxies {
		name, _ := n["name"].(string)
		typ, _ := n["type"].(string)
		host, _ := n["server"].(string)
		if strings.TrimSpace(name) == "" || len(name) > 512 || strings.ContainsAny(name, "\n\r\x00") || seen[name] {
			return nil, errors.New("同一来源的节点名不能为空或重复")
		}
		seen[name] = true
		if !protocols[typ] || host == "" || n["port"] == nil {
			return nil, errors.New("存在不支持的协议或缺少服务器、端口")
		}
		for key := range n {
			switch strings.ToLower(key) {
			case "dialer-proxy":
				if key != "dialer-proxy" {
					return nil, errors.New("前置字段应为 dialer-proxy")
				}
			case "interface-name", "routing-mark", "certificate", "private-key", "ca", "ca-str", "client-cert", "client-key", "ech-opts-file":
				return nil, errors.New("不支持包含外部文件或接口设置的节点")
			}
		}
	}
	if _, err := indexRoutes([]source{{ID: "local", Nodes: doc.Proxies}}); err != nil {
		return nil, err
	}
	return json.Marshal(doc.Proxies)
}

func condition(r rule) (string, error) {
	s := r.Value
	if s == "" || len(s) > 253 || strings.ContainsAny(s, ",\r\n()\x00") || strings.TrimSpace(s) != s {
		return "", errors.New("请检查匹配条件")
	}
	switch r.Kind {
	case "PROCESS-NAME":
		if pkg.MatchString(s) {
			return r.Kind + "," + s + ",", nil
		}
	case "DOMAIN-SUFFIX":
		if domain.MatchString(s) {
			return r.Kind + "," + strings.ToLower(s) + ",", nil
		}
	case "DOMAIN-KEYWORD":
		if !strings.ContainsAny(s, " /:") {
			return r.Kind + "," + s + ",", nil
		}
	case "DST-PORT":
		if port, e := strconv.ParseUint(s, 10, 16); e == nil && port > 0 {
			return fmt.Sprintf("DST-PORT,%d,", port), nil
		}
	case "IP-CIDR":
		if a, e := netip.ParseAddr(s); e == nil && a.Is4() {
			s += "/32"
		}
		if p, e := netip.ParsePrefix(s); e == nil && p.Addr().Is4() {
			return "IP-CIDR," + p.Masked().String() + ",", nil
		}
	}
	return "", errors.New("匹配条件格式不正确")
}

func compile(p profile, labels map[string]string) ([]byte, error) {
	routes, err := indexRoutes(p.Sources)
	if err != nil {
		return nil, err
	}
	routes.labels = labels
	if err = routes.setDefault(p.Default, p.Front); err != nil {
		return nil, err
	}
	rules := []string{}
	// A second rule rejects UDP if the selected node doesn't support it.
	for _, r := range append(p.Rules, rule{Kind: "MATCH", Out: p.Default, Front: p.Front}) {
		prefix := "MATCH,"
		if r.Kind != "MATCH" {
			var err error
			prefix, err = condition(r)
			if err != nil {
				return nil, err
			}
		}
		suffix := ""
		if r.Kind == "IP-CIDR" {
			suffix = ",no-resolve"
		}
		if r.Out == "DIRECT" || r.Out == "REJECT" {
			rules = append(rules, prefix+r.Out+suffix)
			continue
		}
		alias, err := routes.use(r.Out, r.Front)
		if err != nil {
			return nil, err
		}
		rules = append(rules, prefix+alias+suffix, prefix+"REJECT"+suffix)
	}
	return yaml.Marshal(node{
		"mode": "rule", "log-level": "silent", "ipv6": false, "find-process-mode": "strict",
		"allow-lan": false, "geo-auto-update": false, "profile": node{"store-selected": false, "store-fake-ip": false},
		"dns": node{"enable": true, "ipv6": false, "enhanced-mode": "fake-ip", "fake-ip-range": "198.18.0.1/16",
			"default-nameserver": []string{"223.5.5.5", "1.1.1.1"},
			"nameserver":         []string{"https://223.5.5.5/dns-query", "https://1.1.1.1/dns-query"}},
		"tun": node{"enable": true, "stack": "gvisor", "mtu": 1500, "auto-route": false,
			"auto-detect-interface": false, "dns-hijack": []string{"any:53", "tcp://any:53"}},
		"proxies": routes.proxies, "rules": rules,
	})
}

func parse(data []byte, labels map[string]string) (*config.Config, error) {
	var p profile
	if json.Unmarshal(data, &p) != nil {
		return nil, errors.New("配置无法读取")
	}
	b, e := compile(p, labels)
	if e != nil {
		return nil, e
	}
	cfg, e := config.Parse(b)
	if e != nil {
		return nil, errors.New("内核无法加载配置，请检查节点协议与参数")
	}
	cfg.Proxies["DIRECT"] = &portalDirect{Proxy: cfg.Proxies["DIRECT"], keyword: strings.ToLower(p.Portal)}
	return cfg, nil
}
