package main

/*
#cgo LDFLAGS: -landroid
#include <android/multinetwork.h>
#include <netdb.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>

int exempt(int);

static int wifiLookup(net_handle_t handle, const char *host, unsigned char *out, int limit) {
    struct addrinfo hints = {0}, *list = NULL;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (android_getaddrinfofornetwork(handle, host, NULL, &hints, &list) != 0) return 0;
    int count = 0;
    for (struct addrinfo *it = list; it && count < limit; it = it->ai_next) {
        if (it->ai_family != AF_INET || it->ai_addrlen < sizeof(struct sockaddr_in)) continue;
        memcpy(out + 4 * count++, &((struct sockaddr_in *)it->ai_addr)->sin_addr, 4);
    }
    freeaddrinfo(list);
    return count;
}
*/
import "C"

import (
	"context"
	"errors"
	"net"
	"net/netip"
	"strconv"
	"strings"
	"syscall"
	"unsafe"
)

func init() { dialWifi = connectWifi }

// Bionic's synchronous lookup cannot be cancelled. Bound the number of
// concurrent native threads when the pre-login DNS server is unresponsive.
var lookupSlots = make(chan struct{}, 8)

func wifiAddresses(ctx context.Context, handle uint64, host string) ([][4]byte, error) {
	select {
	case lookupSlots <- struct{}{}:
	case <-ctx.Done():
		return nil, ctx.Err()
	}
	defer func() { <-lookupSlots }()
	name := C.CString(host)
	defer C.free(unsafe.Pointer(name))
	var ips [8][4]byte
	n := int(C.wifiLookup(C.net_handle_t(handle), name, (*C.uchar)(unsafe.Pointer(&ips[0][0])), C.int(len(ips))))
	return ips[:n], ctx.Err()
}

// An unvalidated Wi-Fi may not be Android's default. Use the same network
// handle for DNS and TCP; never retry a failed portal dial over cellular.
func connectWifi(ctx context.Context, handle uint64, host string, port uint16) (net.Conn, error) {
	if len(host) > 254 || !domain.MatchString(strings.TrimSuffix(host, ".")) {
		return nil, errors.New("invalid Wi-Fi host")
	}
	ips, err := wifiAddresses(ctx, handle, host)
	if err != nil {
		return nil, err
	}
	d := net.Dialer{Control: func(_, _ string, c syscall.RawConn) error {
		ok := false
		err := c.Control(func(fd uintptr) {
			ok = C.exempt(C.int(fd)) != 0 && C.android_setsocknetwork(C.net_handle_t(handle), C.int(fd)) == 0
		})
		if err != nil {
			return err
		}
		if !ok {
			return errors.New("Wi-Fi bind failed")
		}
		return nil
	}}
	last := errors.New("no Wi-Fi address")
	for _, b := range ips {
		ip := netip.AddrFrom4(b)
		// Only the physical network's answer is used. A Wi-Fi gateway may
		// itself use synthetic addresses, independent of the VPN's fake IPs.
		if !ip.IsGlobalUnicast() {
			continue
		}
		if link := portalNetwork.Load(); link == nil || link.handle != handle {
			return nil, errors.New("Wi-Fi changed")
		}
		conn, err := d.DialContext(ctx, "tcp4", net.JoinHostPort(ip.String(), strconv.Itoa(int(port))))
		if err == nil {
			return conn, nil
		}
		last = err
	}
	return nil, last
}
