//go:build cmfa && !android

package main

import (
	"bufio"
	"io"
	"net"
	"net/http"
	"net/netip"
	"testing"
	"time"

	"github.com/metacubex/mihomo/component/process"
	"github.com/metacubex/mihomo/config"
	M "github.com/metacubex/mihomo/constant"
	"github.com/metacubex/mihomo/hub/executor"
	"github.com/metacubex/mihomo/tunnel"
)

// Actual Mihomo traffic through a loopback-only HTTP CONNECT responder and
// a direct endpoint. Only the Android UID lookup and TUN are substituted.
func TestLoopback(t *testing.T) {
	endpoint := func(proxy bool) uint16 {
		l, err := net.Listen("tcp4", "127.0.0.1:0")
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { l.Close() })
		go func() {
			for {
				c, err := l.Accept()
				if err != nil {
					return
				}
				go func(c net.Conn) {
					defer c.Close()
					c.SetDeadline(time.Now().Add(3 * time.Second))
					in := bufio.NewReader(c)
					answer := "DIRECT"
					if proxy {
						req, e := http.ReadRequest(in)
						if e != nil || req.Method != "CONNECT" {
							return
						}
						io.WriteString(c, "HTTP/1.1 200 Connection Established\r\n\r\n")
						answer = "PROXY"
					}
					// Consume the request on both paths before closing. Unread
					// input can cause a TCP reset, losing the reply on Windows.
					if b, e := in.ReadByte(); e != nil || b != 'x' {
						return
					}
					io.WriteString(c, answer)
				}(c)
			}
		}()
		return uint16(l.Addr().(*net.TCPAddr).Port)
	}
	M.SetHomeDir(t.TempDir())
	directPort, proxyPort := endpoint(false), endpoint(true)
	p := profile{Default: "REJECT", Sources: []source{{"source", []node{{"name": "local", "type": "http", "server": "127.0.0.1", "port": proxyPort}}, "测试"}},
		Rules: []rule{{"PROCESS-NAME", "demo.proxy", "source/local", ""}, {"PROCESS-NAME", "demo.direct", "DIRECT", ""}}}
	labels := map[string]string{}
	b, e := compile(p, labels)
	if e != nil {
		t.Fatal(e)
	}
	cfg, e := config.Parse(b)
	if e != nil {
		t.Fatal(e)
	}
	cfg.General.Tun.Enable = false
	cfg.DNS.Enable = false
	process.DefaultPackageNameResolver = func(m *M.Metadata) (string, error) {
		return map[uint16]string{1001: "demo.proxy", 1002: "demo.direct"}[m.SrcPort], nil
	}
	defer func() { process.DefaultPackageNameResolver = nil }()
	executor.ApplyConfig(cfg, true)
	defer executor.Shutdown()
	var records journal
	records.start(labels)
	defer records.stop()
	checkRoute := func(i int, want string) {
		t.Helper()
		client, server := net.Pipe()
		client.SetDeadline(time.Now().Add(3 * time.Second))
		go tunnel.Tunnel.HandleTCPConn(server, &M.Metadata{NetWork: M.TCP, Type: M.TUN,
			SrcIP: netip.MustParseAddr("198.18.0.1"), SrcPort: uint16(1001 + i),
			DstIP: netip.MustParseAddr("127.0.0.1"), DstPort: directPort})
		go client.Write([]byte("x"))
		data, e := io.ReadAll(client)
		client.Close()
		if string(data) != want || e != nil {
			t.Fatalf("route %d: got %q, %v; want %q", i, data, e, want)
		}
	}
	for i, want := range []string{"PROXY", "DIRECT", ""} {
		checkRoute(i, want)
	}
	// A closed client socket does not guarantee that the asynchronous
	// Mihomo observable has delivered the last (REJECT) event yet.
	deadline := time.Now().Add(2 * time.Second)
	for time.Now().Before(deadline) {
		rows, _ := records.snapshot("")
		if len(rows) >= 3 {
			break
		}
		time.Sleep(time.Millisecond)
	}
	records.stop()
	rows, _ := records.snapshot("")
	if len(rows) != 3 || rows[0].Action != "REJECT" || rows[1].Action != "DIRECT" ||
		rows[2].Action != "PROXY" || rows[2].App != "demo.proxy" || rows[2].Node != "local · 测试" ||
		rows[0].Rule != "Match" || rows[2].Rule != "ProcessName(demo.proxy)" {
		t.Fatalf("logged routes: %+v", rows)
	}
	records.clear()
	for i, want := range []string{"PROXY", "DIRECT", ""} {
		checkRoute(i, want)
	}
	if rows, _ := records.snapshot(""); len(rows) != 0 {
		t.Fatalf("logging off still captured traffic: %+v", rows)
	}
	// Reproduce the action offered by a proxy log entry. A changed network
	// interface must be rejected; the subsequent rules-only switch is live.
	p.Rules = append([]rule{{"PROCESS-NAME", "demo.proxy", "DIRECT", ""}}, p.Rules...)
	updated := map[string]string{}
	raw, err := compile(p, updated)
	if err != nil {
		t.Fatal(err)
	}
	next, err := config.Parse(raw)
	if err != nil {
		t.Fatal(err)
	}
	records.start(labels)
	if reloadRoutes(next, updated, &records) == nil {
		t.Fatal("replaced the interface")
	}
	checkRoute(0, "PROXY")
	next.General.Tun.Enable = false
	next.DNS.Enable = false
	if err := reloadRoutes(next, updated, &records); err != nil {
		t.Fatal(err)
	}
	checkRoute(0, "DIRECT")
	if records.unsubscribe == nil {
		t.Fatal("journal did not resume")
	}
	records.stop()
	if err := reloadRoutes(cfg, labels, &records); err != nil {
		t.Fatal(err)
	}
	checkRoute(0, "PROXY")
	if records.unsubscribe != nil {
		t.Fatal("unexpected journal activation")
	}
}
