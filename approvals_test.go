package kvm

import (
	"context"
	"errors"
	"testing"

	"github.com/jetkvm/kvm/internal/usbgadget"
)

// While OS Services' video owns the display, the hardware capture stays
// stopped. An approval request then goes without a picture of the screen
// (FORK.md D20), at once and without starting a capture for one: with no
// native process in this test, a grab would panic on nativeInstance.
func TestApprovalsScreenSkipsWhileServiceVideoOwnsTheDisplay(t *testing.T) {
	previous := osServices
	t.Cleanup(func() { osServices = previous })
	osServices = &osServicesService{}
	osServices.video.owned.Store(true)

	frame, err := approvalsScreen(context.Background())
	if !errors.Is(err, errApprovalsScreenServiceVideo) || frame != nil {
		t.Fatalf("got %d bytes and %v, want no picture and errApprovalsScreenServiceVideo", len(frame), err)
	}
}

// An API token, also an administrator's, is what an AI agent holds. It must
// not switch what decides about that agent's own requests: the approvals and
// the host link they come through, nor the browser switch and the session's
// encoder.
func TestAPITokensCannotSwitchApprovals(t *testing.T) {
	for _, method := range []string{
		"setApprovalsEnabled", "setHostLinkState", "setBrowserAccessState",
		"setVideoEncoderParams", "refreshRegions", "requestKeyframe",
	} {
		handler, ok := rpcHandlers[method]
		if !ok {
			t.Fatalf("no method %s", method)
		}
		if need := handler.role(); APIRoleAdmin.allows(need) {
			t.Errorf("an admin token may call %s (role %q)", method, need)
		}
	}
}

// Wake taps Shift (upstream #1996). While the broker answers a screen
// request, that would change a character of the password it types: the tap is
// left out like the session's other input.
func TestWakeDoesNotTapShiftWhileApprovalsHoldTheInput(t *testing.T) {
	usbStateLock.Lock()
	previous := usbState
	usbState = usbgadget.USBStateConfigured
	usbStateLock.Unlock()
	t.Cleanup(func() {
		approvalsHolding.Store(false)
		usbStateLock.Lock()
		usbState = previous
		usbStateLock.Unlock()
	})
	target := heldWakeTarget{&usbgadget.UsbGadget{}} // without a keyboard, a tap is an error

	if err := target.TapShift(); err == nil {
		t.Fatal("the tap didn't reach the gadget without a hold")
	}
	approvalsHolding.Store(true)
	if err := target.TapShift(); err != nil {
		t.Fatalf("the tap reached the gadget during a hold: %v", err)
	}
}
