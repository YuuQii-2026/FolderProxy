package main

import (
	"errors"

	"github.com/metacubex/mihomo/component/process"
	"github.com/metacubex/mihomo/config"
	"github.com/metacubex/mihomo/hub/executor"
	"github.com/metacubex/mihomo/listener"
	"github.com/metacubex/mihomo/tunnel/statistic"
)

// Always-on users shouldn't have to disable the system VPN to correct a rule.
// ReCreateTun reuses the interface only for an exactly equal configuration.
// Reject changes to it before touching the live routing table or descriptor.
func reloadRoutes(cfg *config.Config, names map[string]string, records *journal) error {
	tun := &cfg.General.Tun
	tun.FileDescriptor = listener.LastTunConf.FileDescriptor
	tun.Sort()
	if !tun.Equal(listener.LastTunConf) {
		return errors.New("网络接口有变化，需要重新连接")
	}
	enabled := records.unsubscribe != nil
	if enabled {
		records.stop()
		cfg.General.FindProcessMode = process.FindProcessAlways
	}
	executor.ApplyConfig(cfg, false)
	// An existing TCP/UDP flow can still carry traffic through its old
	// proxy. Reset flows when the user explicitly confirms the switch.
	statistic.DefaultManager.Range(func(c statistic.Tracker) bool { _ = c.Close(); return true })
	if enabled {
		records.start(names)
	}
	return nil
}
