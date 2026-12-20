package main

import (
	"fmt"
	"strings"
	"testing"

	"github.com/metacubex/mihomo/component/process"
	"github.com/metacubex/mihomo/log"
	"github.com/metacubex/mihomo/tunnel"
)

func TestJournalFormat(t *testing.T) {
	labels := map[string]string{"FP1": nodeLabel("线路一", "订阅 A")}
	cases := []struct {
		line              string
		level             log.LogLevel
		action, app, rule string
		failed            bool
	}{
		{"[UDP] 198.18.0.1:32501(org.example.app) --> api.example.com:443 match DomainSuffix(example.com) using FP1", log.INFO, "PROXY", "org.example.app", "DomainSuffix(example.com)", false},
		{"[TCP] 198.18.0.1:1234 --> 192.0.2.1:80 match IPCIDR(192.0.2.0/24) using REJECT", log.INFO, "REJECT", "", "IPCIDR(192.0.2.0/24)", false},
		{"[TCP] 198.18.0.1:56000(dev.local, uid=10123) --> one.test:9090 match DstPort(9090) using DIRECT", log.INFO, "DIRECT", "dev.local", "DstPort(9090)", false},
		{"[TCP] dial FP1 (match Match/) 198.18.0.1:3333(a.b) --> test.test:443 error: https://user:secret@example.org/key?auth=abcd", log.WARNING, "PROXY", "a.b", "Match", true},
		{"[UDP] dial DIRECT (match IPCIDR/192.0.2.0/24) 198.18.0.1:3010 --> 192.0.2.1:53 error: failed", log.WARNING, "DIRECT", "", "IPCIDR(192.0.2.0/24)", true},
	}
	var records journal
	for _, c := range cases {
		d, ok := readDecision(log.Event{LogLevel: c.level, Payload: c.line}, labels)
		if !ok || d.Action != c.action || d.App != c.app || d.Failed != c.failed || d.Rule != c.rule || d.At == 0 {
			t.Errorf("log mismatch: %+v", d)
		}
		records.push(d)
	}
	if strings.Contains(records.encode(""), "secret") || strings.Contains(nodeLabel("https://user:secret@url", "a?secret"), "secret") {
		t.Fatal("unexpected sensitive data")
	}
	for _, line := range []string{"[TCP] mihomo --> example.org:53 match Match using FP1",
		"[TCP] 198.18.0.1:3001 --> foo:80 match Match using SECRET",
		"[TCP] 198.18.0.1:3001 --> user:secret@demo:80 match Match using DIRECT",
		"[TCP] 198.18.0.1:3001 --> test.test:80/details match Match using DIRECT", "[DNS] internal", "[UDP] "} {
		if _, ok := readDecision(log.Event{LogLevel: log.INFO, Payload: line}, labels); ok {
			t.Error(line)
		}
	}
}

func TestRepeatedFailures(t *testing.T) {
	var j journal
	d := decision{At: 100, App: "one", Target: "local.test:80", Action: "PROXY", Failed: true}
	j.push(d)
	_, old := j.snapshot("")
	for i := 0; i < 9; i++ {
		d.At += 250
		j.push(d)
	}
	rows, _ := j.snapshot(old)
	if len(rows) != 1 || rows[0].Repeats != 9 || rows[0].At != d.At {
		t.Fatalf("failed to group consecutive failures: %+v", rows)
	}
	d.At += 4000
	j.push(d)
	d.App = "another"
	j.push(d)
	d.Failed = false
	j.push(d)
	j.push(d)
	if rows, _ := j.snapshot(""); len(rows) != 5 {
		t.Fatalf("grouped unrelated connections: %+v", rows)
	}
}

func TestJournalLimits(t *testing.T) {
	previous := log.Level()
	log.SetLevel(log.SILENT)
	defer log.SetLevel(previous)
	var j journal
	for i := 0; i < journalSize+11; i++ {
		j.push(decision{At: int64(i)})
	}
	rows, v := j.snapshot("")
	if len(rows) != journalSize || rows[0].At != journalSize+10 || rows[journalSize-1].At != 11 || j.encode(v) != "" {
		t.Fatal("ring buffer")
	}
	j.clear()
	if rows, v2 := j.snapshot(v); v2 == v || rows == nil || len(rows) != 0 {
		t.Fatal("clear")
	}
	j.start(nil)
	if tunnel.FindProcessMode() != process.FindProcessAlways {
		t.Fatal("missing lookup")
	}
	for i := 0; i < 2000; i++ {
		log.Infoln("[TCP] 198.18.0.1:1234 --> test.test:%s match Match using DIRECT", fmt.Sprint(i+1))
	}
	j.stop()
	if tunnel.FindProcessMode() != process.FindProcessStrict {
		t.Fatal("unused lookup still enabled")
	}
	j.clear()
	log.Infoln("[TCP] 198.18.0.1:2345 --> test.test:22 match Match using DIRECT")
	if rows, _ := j.snapshot(""); len(rows) != 0 {
		t.Fatal("recorded while disabled")
	}
}
