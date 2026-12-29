package main

/*
#include <stdlib.h>
int exempt(int);
char *owner(int, const char *, int, const char *, int);
*/
import "C"
import (
	"encoding/json"
	"errors"
	"net/netip"
	"strconv"
	"sync"
	"syscall"
	"unsafe"

	"github.com/metacubex/mihomo/component/dialer"
	"github.com/metacubex/mihomo/component/process"
	"github.com/metacubex/mihomo/config"
	M "github.com/metacubex/mihomo/constant"
	"github.com/metacubex/mihomo/hub/executor"
	"github.com/metacubex/mihomo/listener"
	LC "github.com/metacubex/mihomo/listener/config"
	"github.com/metacubex/mihomo/tunnel"
	"github.com/metacubex/mihomo/tunnel/statistic"
)

func main() {}

var mu sync.Mutex
var ready *config.Config
var once sync.Once
var records journal
var labels map[string]string
var active bool

func init() {
	dialer.DefaultSocketHook = func(_, _ string, c syscall.RawConn) error {
		var ok bool
		if e := c.Control(func(fd uintptr) { ok = C.exempt(C.int(fd)) != 0 }); e != nil {
			return e
		}
		if !ok {
			return errors.New("protect failed")
		}
		return nil
	}
	process.DefaultPackageNameResolver = func(m *M.Metadata) (string, error) {
		proto := 6
		if m.NetWork == M.UDP {
			proto = 17
		}
		dst := m.AddrPort()
		if m.RawDstAddr != nil {
			if a, e := netip.ParseAddrPort(m.RawDstAddr.String()); e == nil {
				dst = a
			}
		}
		if !dst.IsValid() {
			return "", process.ErrNotFound
		}
		src := C.CString(m.SrcIP.Unmap().String())
		defer C.free(unsafe.Pointer(src))
		addr := C.CString(dst.Addr().Unmap().String())
		defer C.free(unsafe.Pointer(addr))
		p := C.owner(C.int(proto), src, C.int(m.SrcPort), addr, C.int(dst.Port()))
		if p == nil {
			return "", process.ErrNotFound
		}
		defer C.free(unsafe.Pointer(p))
		return C.GoString(p), nil
	}
}

func stop() {
	records.stop()
	active = false
	labels = nil
	ready = nil
	// Reset LastTunConf as well: the OS may reuse the same fd on the next start.
	listener.ReCreateTun(LC.Tun{}, tunnel.Tunnel)
	statistic.DefaultManager.Range(func(c statistic.Tracker) bool { _ = c.Close(); return true })
	executor.Shutdown()
}

//export runCore
func runCore(op C.int, buf unsafe.Pointer, size C.int, fd C.int) (ret *C.char) {
	defer func() {
		if recover() != nil {
			ret = C.CString("内核操作失败，请检查配置")
		}
	}()
	if op == 4 {
		up, down := statistic.DefaultManager.Now()
		return C.CString(strconv.FormatInt(up, 10) + "," + strconv.FormatInt(down, 10))
	}
	if op == 8 {
		return C.CString(records.encode(string(C.GoBytes(buf, size))))
	}
	if op == 11 {
		handle, _ := strconv.ParseUint(string(C.GoBytes(buf, size)), 10, 64)
		if handle == 0 {
			portalNetwork.Store(nil)
		} else {
			portalNetwork.Store(&wifiLink{handle: handle, pending: fd == 1})
		}
		return C.CString("")
	}
	mu.Lock()
	defer mu.Unlock()
	data := C.GoBytes(buf, size)
	switch op {
	case 0:
		once.Do(func() { M.SetHomeDir(string(data)) })
	case 1:
		b, e := extract(data)
		if e != nil {
			return C.CString(e.Error())
		}
		return C.CString(string(b))
	case 2:
		if active {
			return C.CString("请先断开当前连接")
		}
		labels = make(map[string]string)
		cfg, e := parse(data, labels)
		if e != nil {
			return C.CString(e.Error())
		}
		ready = cfg
	case 3:
		if ready == nil || fd < 1 {
			return C.CString("未获取 VPN 接口")
		}
		cfg := ready
		ready = nil
		cfg.General.Tun.FileDescriptor = int(fd)
		if string(data) == "1" {
			cfg.General.FindProcessMode = process.FindProcessAlways
			records.start(labels)
		}
		statistic.DefaultManager.ResetStatistic()
		executor.ApplyConfig(cfg, true)
		if !listener.GetTunConf().Enable {
			return C.CString("虚拟网卡启动失败")
		}
		active = true
	case 5:
		stop()
	case 6:
		var r rule
		if json.Unmarshal(data, &r) != nil {
			return C.CString("请检查策略")
		}
		if _, e := condition(r); e != nil {
			return C.CString(e.Error())
		}
	case 7:
		if string(data) == "1" {
			if active {
				records.start(labels)
			}
		} else {
			records.stop()
			records.clear()
		}
	case 9:
		enabled := records.unsubscribe != nil
		records.stop()
		records.clear()
		if enabled {
			records.start(labels)
		}
	case 10:
		if !active || !listener.LastTunConf.Enable || listener.LastTunConf.FileDescriptor < 1 {
			return C.CString("VPN 未连接")
		}
		names := make(map[string]string)
		cfg, err := parse(data, names)
		if err != nil {
			return C.CString(err.Error())
		}
		if err = reloadRoutes(cfg, names, &records); err != nil {
			return C.CString(err.Error())
		}
		labels = names
	}
	return C.CString("")
}
