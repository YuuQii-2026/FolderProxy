//go:build cmfa && !android

package main

import (
	"bufio"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/netip"
	"reflect"
	"testing"
	"time"

	M "github.com/metacubex/mihomo/constant"
	"github.com/metacubex/mihomo/hub/executor"
	"go.yaml.in/yaml/v3"
)

func TestPolicyPaths(t *testing.T) {
	p := profile{Default: "s/out", Front: "via:a/in", Sources: []source{
		{"a", []node{{"name": "in"}}, "A"},
		{"s", []node{{"name": "out", "dialer-proxy": "in"}, {"name": "in"}, {"name": "idle"}}, "S"},
	}}
	for i, front := range []string{"inherit", "off", "via:s/in", "via:a/in", ""} {
		p.Rules = append(p.Rules, rule{"DST-PORT", fmt.Sprint(i + 1), "s/out", front})
	}
	before, _ := json.Marshal(p)
	labels := map[string]string{}
	raw, err := compile(p, labels)
	if err != nil {
		t.Fatal(err)
	}
	var result struct {
		Rules   []string `yaml:"rules"`
		Proxies []node   `yaml:"proxies"`
	}
	if err = yaml.Unmarshal(raw, &result); err != nil {
		t.Fatal(err)
	}
	if len(result.Proxies) != 5 || len(result.Rules) != 12 || result.Proxies[1]["dialer-proxy"] != "FP1" ||
		result.Proxies[2]["dialer-proxy"] != nil || result.Proxies[4]["dialer-proxy"] != "FP4" ||
		labels["FP2"] != "in · A → out · S" || labels["FP5"] != "in · S → out · S" ||
		result.Rules[6] != "DST-PORT,4,FP2" || result.Rules[8] != "DST-PORT,5,FP5" ||
		result.Rules[10] != "MATCH,FP2" || result.Rules[11] != "MATCH,REJECT" {
		t.Fatal(string(raw), labels)
	}
	after, _ := json.Marshal(p)
	if !reflect.DeepEqual(before, after) {
		t.Fatal("compiler modified source snapshot")
	}
	for _, bad := range []string{"via:s/out", "via:missing", "via:", "other"} {
		p.Rules[0].Front = bad
		if _, err := compile(p, nil); err == nil {
			t.Fatal("invalid route accepted", bad)
		}
	}
	p.Rules[0].Front = "inherit"
	p.Sources[0].Nodes = nil
	if _, err := compile(p, nil); err == nil {
		t.Fatal("missing default hop silently ignored")
	}
}

func TestNativeFront(t *testing.T) {
	const exit = "proxies: [{name: out, type: http, server: localhost, port: 80, dialer-proxy: "
	for _, suffix := range []string{"out}]", "missing}]", "DIRECT}]", "[in]}]", "in},{name: in, type: http, server: localhost, port: 81, dialer-proxy: out}]"} {
		if _, err := extract([]byte(exit + suffix)); err == nil {
			t.Fatal("accepted", suffix)
		}
	}
	if _, err := extract([]byte(exit + "in},{name: in, type: http, server: localhost, port: 81}]")); err != nil {
		t.Fatal(err)
	}
}

// A local fixture emulates both HTTP endpoints on one socket. An accidental
// direct dial to the exit cannot produce the two nested CONNECT handshakes.
func TestTwoHopConnect(t *testing.T) {
	l, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer l.Close()
	done := make(chan error, 1)
	go func() {
		c, e := l.Accept()
		if e != nil {
			done <- e
			return
		}
		defer c.Close()
		c.SetDeadline(time.Now().Add(5 * time.Second))
		in := bufio.NewReader(c)
		for _, want := range []string{"127.0.0.1:9", "192.0.2.1:443"} {
			r, e := http.ReadRequest(in)
			if e != nil {
				done <- e
				return
			}
			if r.Method != "CONNECT" || r.Host != want {
				done <- fmt.Errorf("unexpected target %s", r.Host)
				return
			}
			io.WriteString(c, "HTTP/1.1 200 Connection Established\r\n\r\n")
		}
		_, e = io.WriteString(c, "OK")
		done <- e
	}()
	M.SetHomeDir(t.TempDir())
	p := profile{Default: "DIRECT", Front: "via:s/first", Sources: []source{{"s", []node{
		{"type": "http", "name": "first", "server": "127.0.0.1", "port": l.Addr().(*net.TCPAddr).Port},
		{"type": "http", "name": "exit", "server": "127.0.0.1", "port": 9},
	}, "demo"}}, Rules: []rule{{"DST-PORT", "443", "s/exit", "inherit"}}}
	raw, _ := json.Marshal(p)
	cfg, err := parse(raw, nil)
	if err != nil {
		t.Fatal(err)
	}
	cfg.General.Tun.Enable = false
	cfg.DNS.Enable = false
	executor.ApplyConfig(cfg, true)
	defer executor.Shutdown()
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	c, err := cfg.Proxies["FP2"].DialContext(ctx, &M.Metadata{Type: M.TUN, NetWork: M.TCP, DstIP: netip.MustParseAddr("192.0.2.1"), DstPort: 443})
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	c.SetReadDeadline(time.Now().Add(4 * time.Second))
	var got [2]byte
	if _, err = io.ReadFull(c, got[:]); err != nil || string(got[:]) != "OK" {
		t.Fatal("missing response", err)
	}
	if err = <-done; err != nil {
		t.Fatal(err)
	}
}
