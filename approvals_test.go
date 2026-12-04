package kvm

import (
	"context"
	"errors"
	"testing"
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
