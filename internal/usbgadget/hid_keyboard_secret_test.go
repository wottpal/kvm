package usbgadget

import (
	"os"
	"testing"

	"github.com/jetkvm/kvm/internal/timinglog"
)

// What the approval broker types is a password (FORK.md D20). Any session can
// start and read the timing log (GET /webrtc/stats?timing=read), so its
// reports must not reach it; an ordinary report still does.
func TestTimingLogLeavesOutSecretKeyboardReports(t *testing.T) {
	r, w, err := os.Pipe()
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	defer w.Close()
	u := newTestGadgetWithKeyboard(t, w)
	timinglog.Start()
	t.Cleanup(timinglog.Stop)

	if err := u.KeyboardReportSecret(0x02, []byte{0x04}); err != nil {
		t.Fatal(err)
	}
	if err := u.KeyboardReportSecret(0, nil); err != nil {
		t.Fatal(err)
	}
	if err := u.KeyboardReport(0, []byte{0x05}); err != nil {
		t.Fatal(err)
	}

	log := timinglog.Read()
	if len(log.Keys) != 1 || log.Keys[0][1] != 0x05 {
		t.Fatalf("got the keys %v, want only the ordinary report's key code 5", log.Keys)
	}
}
