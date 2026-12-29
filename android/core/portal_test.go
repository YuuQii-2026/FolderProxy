//go:build cmfa && !android

package main

import (
	"context"
	"errors"
	"github.com/metacubex/mihomo/component/process"
	M "github.com/metacubex/mihomo/constant"
	"github.com/metacubex/mihomo/log"
	"net"
	"net/netip"
	"testing"
)

func TestPortalSelection(t *testing.T) {
	p := portalDirect{keyword: "login"}
	link := &wifiLink{handle: 101}
	m := &M.Metadata{Type: M.TUN, NetWork: M.TCP, Host: "campus-LOGIN.example"}
	if p.matches(m, nil) || !p.matches(m, link) {
		t.Fatal("keyword or missing Wi-Fi")
	}
	m.Type = M.HTTP
	if p.matches(m, link) {
		t.Fatal("non-TUN request")
	}
	m.Type = M.TUN
	m.NetWork = M.UDP
	if p.matches(m, link) {
		t.Fatal("UDP")
	}
	m.NetWork = M.TCP
	m.Host = "other.example"
	m.Process = "com.android.captiveportallogin"
	if p.matches(m, link) {
		t.Fatal("automatic match after validation")
	}
	link.pending = true
	p.keyword = ""
	if !p.matches(m, link) {
		t.Fatal("system login redirect")
	}
	m.Process = "demo.browser"
	if p.matches(m, link) {
		t.Fatal("unrelated browser")
	}
	old := process.DefaultPackageNameResolver
	defer func() { process.DefaultPackageNameResolver = old }()
	process.DefaultPackageNameResolver = func(*M.Metadata) (string, error) { return "com.google.android.captiveportallogin", nil }
	m.Process = ""
	if !p.matches(m, link) {
		t.Fatal("system login without logging")
	}
	link.pending = false
	m.Host = ""
	p.keyword = "10.11.0.1"
	m.DstIP = netip.MustParseAddr("10.11.0.10")
	if p.matches(m, link) {
		t.Fatal("partial IP match")
	}
	m.DstIP = netip.MustParseAddr(p.keyword)
	if !p.matches(m, link) {
		t.Fatal("exact IP not matched")
	}
}

func TestPortalDial(t *testing.T) {
	cfg, err := parse([]byte(`{"default":"DIRECT","portal":"Login","rules":[{"kind":"DST-PORT","value":"25","out":"REJECT"}]}`), nil)
	if err != nil {
		t.Fatal(err)
	}
	if cfg.Proxies["REJECT"].Type() != M.Reject {
		t.Fatal("reject replaced")
	}
	m := &M.Metadata{Type: M.TUN, NetWork: M.TCP, Host: "sso-login.example", DstPort: 8443}
	old := dialWifi
	defer func() { dialWifi = old; portalNetwork.Store(nil) }()
	portalNetwork.Store(&wifiLink{handle: 102})
	fail := errors.New("unavailable")
	dialWifi = func(_ context.Context, h uint64, host string, port uint16) (net.Conn, error) {
		if h != 102 || host != m.Host || port != 8443 {
			t.Fatal("incorrect portal target")
		}
		return nil, fail
	}
	direct := cfg.Proxies["DIRECT"]
	if _, err = direct.DialContext(context.Background(), m); err != fail {
		t.Fatal("failed Wi-Fi must not fall back", err)
	}
	c, peer := net.Pipe()
	defer peer.Close()
	dialWifi = func(context.Context, uint64, string, uint16) (net.Conn, error) { return c, nil }
	conn, err := direct.DialContext(context.Background(), m)
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	d, ok := readDecision(log.Event{LogLevel: log.INFO, Payload: "[TCP] 198.18.0.1:4321 --> sso-login.example:8443 match Match using " + conn.Chains().String()}, nil)
	if !ok || d.Action != "DIRECT" || d.Node != "Wi-Fi 认证" {
		t.Fatalf("portal log: %+v", d)
	}
}
