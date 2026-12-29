package main

import (
	"encoding/json"
	"github.com/metacubex/mihomo/config"
	_ "github.com/metacubex/mihomo/hub/executor"
	"go.yaml.in/yaml/v3"
	"strings"
	"testing"
)

func TestRoute(t *testing.T) {
	b, e := extract([]byte("proxies:\n - {name: '🇯🇵,节点', type: socks5, server: 127.0.0.1, port: 1080}\nexternal-controller: 0.0.0.0:9000\nrules: [MATCH,DIRECT]"))
	if e != nil {
		t.Fatal(e)
	}
	var nodes []node
	if json.Unmarshal(b, &nodes) != nil || len(nodes) != 1 || strings.Contains(string(b), "controller") {
		t.Fatal(string(b))
	}
	p := profile{Sources: []source{{"a", nodes, "A"}, {"b", nodes, "B"}}, Rules: []rule{
		{"PROCESS-NAME", "dev.example.app", "a/🇯🇵,节点", ""},
		{"DOMAIN-SUFFIX", "example.org", "REJECT", ""},
		{"IP-CIDR", "10.0.0.1", "DIRECT", ""},
		{"DST-PORT", "80", "b/🇯🇵,节点", ""},
	}, Default: "a/🇯🇵,节点"}
	labels := map[string]string{}
	raw, e := compile(p, labels)
	if labels["FP1"] != "🇯🇵,节点 · A" || labels["FP2"] != "🇯🇵,节点 · B" {
		t.Fatal(labels)
	}
	if e != nil {
		t.Fatal(e)
	}
	var doc struct {
		Rules []string `yaml:"rules"`
	}
	yaml.Unmarshal(raw, &doc)
	want := "PROCESS-NAME,dev.example.app,FP1|PROCESS-NAME,dev.example.app,REJECT|DOMAIN-SUFFIX,example.org,REJECT|IP-CIDR,10.0.0.1/32,DIRECT,no-resolve|DST-PORT,80,FP2|DST-PORT,80,REJECT|MATCH,FP1|MATCH,REJECT"
	if strings.Join(doc.Rules, "|") != want {
		t.Fatal(doc.Rules)
	}
	cfg, e := config.Parse(raw)
	if e != nil {
		t.Fatal(e)
	}
	if cfg.General.Tun.AutoRoute || cfg.General.Tun.AutoDetectInterface || !cfg.General.Tun.Enable || len(cfg.Rules) != 8 || cfg.General.MixedPort != 0 {
		t.Fatal("unexpected config")
	}
}
func TestInvalid(t *testing.T) {
	for _, s := range []string{"proxies: []", "proxies: [{type: direct, name: bypass, server: a, port: 2}]", "proxy-providers: {}"} {
		if _, e := extract([]byte(s)); e == nil {
			t.Fatal(s)
		}
	}
	for _, r := range []rule{{"DST-PORT", "65536", "DIRECT", ""}, {"PROCESS-NAME", "a,b", "DIRECT", ""}, {"IP-CIDR", "10.0.0.0/40", "REJECT", ""}, {"DOMAIN-SUFFIX", "http://abc", "DIRECT", ""}, {"DOMAIN-KEYWORD", "foo", "missing", ""}} {
		if _, e := compile(profile{Rules: []rule{r}, Default: "DIRECT"}, nil); e == nil {
			t.Fatal(r)
		}
	}
}
func TestLocalOnly(t *testing.T) {
	if _, e := parse([]byte(`{"sources":[],"rules":[],"default":"DIRECT"}`), nil); e != nil {
		t.Fatal(e)
	}
}
