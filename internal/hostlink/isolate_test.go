//go:build linux

package hostlink

import (
	"os"
	"path/filepath"
	"testing"
)

// NetBird loosens reverse-path filtering on every interface while it runs;
// with it loose, the kernel's own services would take packets from the
// computer's end of the cable.
func TestIsolateRestoresALoosenedFilter(t *testing.T) {
	previous := netSysctls
	netSysctls = t.TempDir() + "/"
	t.Cleanup(func() { netSysctls = previous })
	write := func(path, value string) {
		t.Helper()
		full := filepath.Join(netSysctls, path)
		if err := os.MkdirAll(filepath.Dir(full), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(full, []byte(value+"\n"), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	write("ipv6/conf/usb0/disable_ipv6", "1")
	write("ipv4/conf/usb0/rp_filter", "2")
	write("ipv4/conf/usb0/arp_ignore", "8")

	if err := Isolate("usb0"); err != nil {
		t.Fatal(err)
	}
	if got, _ := os.ReadFile(filepath.Join(netSysctls, "ipv4/conf/usb0/rp_filter")); string(got) != "1" {
		t.Fatalf("rp_filter is %q, want 1", got)
	}
}
