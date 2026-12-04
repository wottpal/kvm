package usbgadget

import "testing"

// The host link's network function (FORK.md D17) has its IN endpoints
// counted, and comes before the external function (OS Services, order
// 5000): the external function's endpoint, and whether it needs the spare
// one, take the network function into account, and the network function's
// endpoints don't depend on whether the external function is on.
func TestNetworkFunctionComesBeforeTheExternalFunction(t *testing.T) {
	devices := defaultUsbGadgetDevices
	devices.Network = true
	u, f := externalTestGadget(devices)
	if networkConfig.order >= f.Order {
		t.Fatalf("network function order %d, want before the external function's %d", networkConfig.order, f.Order)
	}
	// Defaults: 5 IN endpoints, then the network function's 2.
	if got := u.inEndpointsBefore(f.Order) + 1; got != 8 {
		t.Fatalf("default devices and the host link: the external function's first IN endpoint %d, want 8", got)
	}
	if got := u.inEndpointsBefore(networkConfig.order) + 1; got != 6 {
		t.Fatalf("default devices: the network function's first IN endpoint %d, want 6", got)
	}
}

// For each set of enabled devices with the host link on, the external
// function either gets a reliable IN endpoint the controller has, or is left
// out of the gadget, which then binds without it.
func TestExternalFunctionWithTheHostLink(t *testing.T) {
	for set := 0; set < 1<<6; set++ {
		devices := Devices{
			AbsoluteMouse: set&1 != 0,
			RelativeMouse: set&2 != 0,
			Keyboard:      set&4 != 0,
			MassStorage:   set&8 != 0,
			SerialConsole: set&16 != 0,
			Audio:         set&32 != 0,
			Network:       true,
		}
		u, f := externalTestGadget(devices)
		spareIN := u.externalNeedsSpareIN(f)
		endpoint := u.inEndpointsBefore(f.Order) + 1
		if spareIN {
			endpoint++
		}
		fits := u.externalFitsController(f, spareIN)
		if fits != (endpoint <= controllerINEndpoints) {
			t.Errorf("%+v: endpoint %d, fits %v", devices, endpoint, fits)
		}
		if fits && unreliableINEndpoint(endpoint) {
			t.Errorf("%+v: the external function's IN endpoint is %d", devices, endpoint)
		}
	}
	// All of upstream's functions, the serial console and the host link
	// leave no IN endpoint for the external function.
	devices := defaultUsbGadgetDevices
	devices.SerialConsole = true
	devices.Network = true
	u, f := externalTestGadget(devices)
	if u.externalFitsController(f, u.externalNeedsSpareIN(f)) {
		t.Fatal("serial console and host link: the external function fits, want it left out")
	}
}

// Without the host link, every set of upstream's functions leaves room for
// the external function, as upstream's gadget does.
func TestExternalFunctionFitsWithoutTheHostLink(t *testing.T) {
	for set := 0; set < 1<<6; set++ {
		devices := Devices{
			AbsoluteMouse: set&1 != 0,
			RelativeMouse: set&2 != 0,
			Keyboard:      set&4 != 0,
			MassStorage:   set&8 != 0,
			SerialConsole: set&16 != 0,
			Audio:         set&32 != 0,
		}
		u, f := externalTestGadget(devices)
		if !u.externalFitsController(f, u.externalNeedsSpareIN(f)) {
			t.Errorf("%+v: the external function does not fit", devices)
		}
	}
	if udcINEndpoints != controllerINEndpoints {
		t.Fatalf("udcINEndpoints %d, upstream's test counts %d", udcINEndpoints, controllerINEndpoints)
	}
}
