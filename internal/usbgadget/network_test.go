package usbgadget

import "testing"

// The host link's network function (FORK.md D17) in upstream's endpoint
// planner: whatever else is on, the gadget stays within the controller's IN
// endpoints (one that doesn't fails to bind, keyboard included), and the
// network function gets none that loses data. Only the camera, the
// microphone and the external function (OS Services) may be left out for it.
func TestEndpointLayoutWithTheHostLink(t *testing.T) {
	on, lossy := false, 0
	_, f := externalTestGadget(defaultUsbGadgetDevices)
	f.Enabled = func() bool { return on }
	withExternalFunction(t, f)

	for set := range 1 << 10 {
		bit := func(n int) bool { return set&(1<<n) != 0 }
		devices := Devices{
			AbsoluteMouse: bit(0),
			RelativeMouse: bit(1),
			Keyboard:      bit(2),
			MassStorage:   bit(3),
			SerialConsole: bit(4),
			Audio:         bit(5),
			Camera:        bit(6),
			Microphone:    bit(7),
			Network:       bit(8),
		}
		on = bit(9)
		u := layoutTestGadget(devices)
		u.configMap[f.Key] = f.configItem()
		u.applyEndpointLayout()

		want := devices
		want.Camera, want.Microphone = u.effectiveDevices.Camera, u.effectiveDevices.Microphone
		if u.effectiveDevices != want {
			t.Errorf("%+v: left out more than the camera and the microphone: %+v", devices, u.effectiveDevices)
		}
		if !u.externalFits && (!on || !devices.Network) {
			t.Errorf("%+v, external %v: the external function doesn't fit without the host link", devices, on)
		}
		endpoints, _, ok := u.assignEndpoints(u.layoutFunctions(u.effectiveDevices, on && u.externalFits, u.layout), true)
		if !ok {
			t.Errorf("%+v, external %v: the layout asks for endpoints that don't work: %v", devices, on, endpoints)
		}
		network := endpoints["network"]
		if !devices.Network {
			continue
		}
		if len(network) != 2 {
			t.Errorf("%+v: network endpoints %v, want 2", devices, network)
			continue
		}
		if unreliableINEndpoint(network[0]) || network[1] > controllerINEndpoints {
			t.Errorf("%+v, external %v: the network function has IN endpoints %v", devices, on, network)
		}
		if unreliableINEndpoint(network[1]) {
			lossy++
			// Sound on (the default) gives the planner an idle endpoint to
			// place there instead.
			if devices.Audio && !on && !devices.SerialConsole {
				t.Errorf("%+v: the notification endpoint is %d", devices, network[1])
			}
		}
	}
	t.Logf("%d sets have the notification endpoint on one that loses data", lossy)
}

// The devices of a KVM as it comes (upstream turns the camera and the
// microphone on, #1956) and the host link: what stays on.
func TestHostLinkWithTheDefaultDevices(t *testing.T) {
	devices := defaultUsbGadgetDevices
	devices.Audio, devices.Camera, devices.Microphone, devices.Network = true, true, true, true
	u := layoutTestGadget(devices)
	u.applyEndpointLayout()
	t.Logf("effective: %+v, endpoints %v", u.effectiveDevices, linkedEndpoints(u))
	if network := linkedEndpoints(u)["network"]; unreliableINEndpoint(network[0]) || unreliableINEndpoint(network[1]) {
		t.Errorf("the network function has IN endpoints %v", network)
	}
	if !u.effectiveDevices.Network || !u.effectiveDevices.Keyboard || !u.effectiveDevices.MassStorage {
		t.Fatalf("left out: %+v", u.effectiveDevices)
	}
}
