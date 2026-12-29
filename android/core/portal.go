package main

import (
	"context"
	"net"
	"net/netip"
	"strings"
	"sync/atomic"

	"github.com/metacubex/mihomo/adapter/outbound"
	"github.com/metacubex/mihomo/component/process"
	M "github.com/metacubex/mihomo/constant"
)

const wifiAlias = "WIFI-DIRECT"

type wifiLink struct {
	handle  uint64
	pending bool
}

var portalNetwork atomic.Pointer[wifiLink]
var dialWifi func(context.Context, uint64, string, uint16) (net.Conn, error)

// Wrap only the built-in DIRECT adapter after rule selection. In particular
// this must never promote a PROXY or REJECT decision to a Wi-Fi connection.
type portalDirect struct {
	M.Proxy
	keyword string
}

func (p *portalDirect) matches(m *M.Metadata, link *wifiLink) bool {
	if link == nil || m.Type != M.TUN || m.NetWork != M.TCP {
		return false
	}
	if p.keyword != "" {
		if ip, err := netip.ParseAddr(p.keyword); err == nil {
			if m.Host == "" && ip == m.DstIP.Unmap() {
				return true
			}
		} else if strings.Contains(strings.ToLower(m.Host), p.keyword) {
			return true
		}
	}
	if !link.pending {
		return false
	}
	app := m.Process
	if app == "" {
		app, _ = process.FindPackageName(m)
	}
	return app == "com.android.captiveportallogin" || app == "com.google.android.captiveportallogin"
}

type wifiLabel struct{ M.ProxyAdapter }

func (wifiLabel) Name() string { return wifiAlias }

func (p *portalDirect) DialContext(ctx context.Context, m *M.Metadata) (M.Conn, error) {
	link := portalNetwork.Load()
	if !p.matches(m, link) || dialWifi == nil {
		return p.Proxy.DialContext(ctx, m)
	}
	c, err := dialWifi(ctx, link.handle, m.String(), m.DstPort)
	if err != nil {
		return nil, err
	}
	return outbound.NewConn(c, wifiLabel{p.Proxy}), nil
}
