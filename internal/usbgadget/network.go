package usbgadget

import (
	"os"
	"path"
	"strings"
)

// The host link's MAC addresses (FORK.md D17). Each link is point-to-point,
// so every JetKVM uses the same pair: locally administered, "JK" in the
// middle. The host keeps a stable address for the device side, so a key
// restricted to it (from= in authorized_keys) keeps working.
const (
	NetworkDeviceMAC = "02:4a:4b:00:00:01"
	NetworkHostMAC   = "02:4a:4b:00:00:02"
)

// networkConfig is a CDC-NCM network function: macOS, Windows and Linux
// drive it without a driver install. It comes after upstream's own functions
// and before OS Services' (order 5000), so that function's endpoint count
// includes this one's and turning OS Services on doesn't move this one's
// endpoints.
var networkConfig = gadgetConfigItem{
	order:      4900,
	device:     "ncm.usb0",
	path:       []string{"functions", "ncm.usb0"},
	configPath: []string{"ncm.usb0"},
	attrs: gadgetAttributes{
		"dev_addr":  NetworkDeviceMAC,
		"host_addr": NetworkHostMAC,
	},
	// The bulk data endpoint and the notification endpoint.
	inEndpoints: 2,
}

// udcINEndpoints is the number of IN endpoints of the RV1106 USB controller,
// besides the control endpoint.
const udcINEndpoints = 9

// externalFitsController reports whether the external function's IN
// endpoints (its own, after the spare one if any) are within the
// controller's. With the host link and the serial console both on, none is
// left: a function that cannot get its endpoints fails to bind, and with it
// the whole gadget, keyboard and mouse included.
func (u *UsbGadget) externalFitsController(f *ExternalFunction, spareIN bool) bool {
	last := u.inEndpointsBefore(f.Order) + 1
	if spareIN {
		last++
	}
	return last <= udcINEndpoints
}

// NetworkInterfaceName returns the network interface of the CDC-NCM
// function (usually usb0), or "" while it does not exist.
func (u *UsbGadget) NetworkInterfaceName() string {
	functionPath, err := u.GetPath("network")
	if err != nil {
		return ""
	}
	name, err := os.ReadFile(path.Join(functionPath, "ifname"))
	if err != nil {
		return ""
	}
	return strings.TrimSpace(string(name))
}
