package main

import (
	"encoding/json"
	"net"
	"net/netip"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode"

	"github.com/metacubex/mihomo/component/process"
	"github.com/metacubex/mihomo/log"
	"github.com/metacubex/mihomo/tunnel"
)

// Retain connection decisions, not raw core messages. Never expose a proxy
// endpoint, a dial error (which can contain credentials), or request contents.
const journalSize = 240

type decision struct {
	At      int64  `json:"at"`
	Network string `json:"network"`
	App     string `json:"app"`
	Target  string `json:"target"`
	Rule    string `json:"rule"`
	Action  string `json:"action"`
	Node    string `json:"node,omitempty"`
	Failed  bool   `json:"failed,omitempty"`
	Repeats int    `json:"repeats,omitempty"`
}

type journal struct {
	// start/stop are serialized by the caller. Do not hold lock while
	// unsubscribing: the observable may be waiting for its reader to drain.
	unsubscribe func()
	lock        sync.Mutex
	entries     [journalSize]decision
	next, count int
	revision    uint64
}

func safeName(s string) string {
	s = strings.TrimSpace(s)
	if strings.Contains(s, "://") || strings.ContainsAny(s, "?@#&=") {
		return "名称已隐藏"
	}
	s = strings.Map(func(c rune) rune {
		if unicode.IsControl(c) || unicode.Is(unicode.Cf, c) {
			return -1
		}
		return c
	}, s)
	if r := []rune(s); len(r) > 64 {
		return string(r[:63]) + "…"
	}
	return s
}

func nodeLabel(name, source string) string {
	if source == "" {
		return safeName(name)
	}
	return safeName(name) + " · " + safeName(source)
}

var hostText = regexp.MustCompile(`^[a-zA-Z0-9_.-]{1,253}$`)
var ruleText = regexp.MustCompile(`^(Match|(ProcessName|DomainSuffix|DomainKeyword|IPCIDR|DstPort)\([^()\r\n]{1,253}\))$`)

// The pinned v1.19.34 core sends INFO/WARNING to subscribers even with
// log-level:silent. Accept only its TCP/UDP connection grammar.
func readDecision(e log.Event, labels map[string]string) (d decision, ok bool) {
	if e.LogLevel != log.INFO && e.LogLevel != log.WARNING {
		return
	}
	if len(e.Payload) > 8192 || len(e.Payload) < 7 {
		return
	}
	switch e.Payload[:6] {
	case "[TCP] ":
		d.Network = "TCP"
	case "[UDP] ":
		d.Network = "UDP"
	default:
		return
	}
	left, right, found := strings.Cut(e.Payload[6:], " --> ")
	if !found {
		return
	}
	var alias string
	if e.LogLevel == log.WARNING {
		d.Failed = true
		rest, valid := strings.CutPrefix(left, "dial ")
		if !valid {
			return
		}
		alias, left, found = strings.Cut(rest, " ")
		if !found {
			return
		}
		match, valid := strings.CutPrefix(left, "(match ")
		if !valid {
			return
		}
		d.Rule, left, found = strings.Cut(match, ") ")
		if !found {
			return
		}
		kind, payload, valid := strings.Cut(d.Rule, "/")
		if !valid {
			return
		}
		d.Rule = kind
		if payload != "" {
			d.Rule += "(" + payload + ")"
		}
		d.Target, _, found = strings.Cut(right, " error: ")
		if !found {
			return
		}
	} else {
		rest := ""
		d.Target, rest, found = strings.Cut(right, " match ")
		if !found {
			return
		}
		d.Rule, alias, found = strings.Cut(rest, " using ")
		if !found {
			return
		}
	}
	if len(left) > 320 || !ruleText.MatchString(d.Rule) {
		return
	}
	if addr, app, has := strings.Cut(left, "("); has {
		if !strings.HasSuffix(app, ")") {
			return
		}
		left = addr
		app, _, _ = strings.Cut(strings.TrimSuffix(app, ")"), ", uid=")
		if pkg.MatchString(app) && len(app) <= 255 {
			d.App = app
		}
	}
	if _, err := netip.ParseAddrPort(left); err != nil {
		return
	}
	h, p, err := net.SplitHostPort(d.Target)
	if err != nil {
		return
	}
	if _, err = netip.ParseAddr(h); err != nil && !hostText.MatchString(h) {
		return
	}
	if n, err := strconv.ParseUint(p, 10, 16); err != nil || n == 0 {
		return
	}
	switch alias {
	case wifiAlias:
		d.Action, d.Node = "DIRECT", "Wi-Fi 认证"
	case "DIRECT", "REJECT":
		d.Action = alias
	default:
		d.Node, found = labels[alias]
		if !found {
			return
		}
		d.Action = "PROXY"
	}
	d.At = time.Now().UnixMilli()
	// Clone small fields so slices cannot retain an entire error string.
	d.Rule = strings.Clone(d.Rule)
	d.App = strings.Clone(d.App)
	d.Target = strings.Clone(d.Target)
	if d.Action != "PROXY" {
		d.Action = strings.Clone(d.Action)
	}
	return d, true
}

func (j *journal) start(labels map[string]string) {
	if j.unsubscribe != nil {
		return
	}
	events := log.Subscribe()
	done := make(chan struct{})
	go func() {
		defer close(done)
		for event := range events {
			if d, ok := readDecision(event, labels); ok {
				j.push(d)
			}
		}
	}()
	j.unsubscribe = func() { log.UnSubscribe(events); <-done }
	tunnel.SetFindProcessMode(process.FindProcessAlways)
}

func (j *journal) stop() {
	if j.unsubscribe == nil {
		return
	}
	tunnel.SetFindProcessMode(process.FindProcessStrict)
	j.unsubscribe()
	j.unsubscribe = nil
}

func (j *journal) push(d decision) {
	j.lock.Lock()
	defer j.lock.Unlock()
	j.revision++
	// One failed dial can generate many consecutive warnings. Count the
	// repeats instead of letting them evict other applications' decisions.
	if d.Failed && j.count > 0 {
		last := &j.entries[(j.next+journalSize-1)%journalSize]
		gap := d.At - last.At
		candidate := d
		candidate.At, candidate.Repeats = last.At, last.Repeats
		if gap >= 0 && gap <= 3000 && candidate == *last {
			last.At = d.At
			last.Repeats++
			return
		}
	}
	j.entries[j.next] = d
	j.next = (j.next + 1) % journalSize
	if j.count < journalSize {
		j.count++
	}
}

func (j *journal) clear() {
	j.lock.Lock()
	defer j.lock.Unlock()
	j.entries = [journalSize]decision{}
	j.next, j.count = 0, 0
	j.revision++
}

func (j *journal) snapshot(known string) ([]decision, string) {
	j.lock.Lock()
	defer j.lock.Unlock()
	version := strconv.FormatUint(j.revision, 10)
	if version == known {
		return nil, version
	}
	result := make([]decision, j.count)
	for i := range result {
		result[i] = j.entries[(j.next-1-i+journalSize)%journalSize]
	}
	return result, version
}

func (j *journal) encode(known string) string {
	rows, version := j.snapshot(known)
	if rows == nil {
		return ""
	}
	b, _ := json.Marshal(struct {
		Version string     `json:"version"`
		Rows    []decision `json:"rows"`
	}{version, rows})
	return string(b)
}
