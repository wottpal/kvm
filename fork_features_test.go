package kvm

import (
	"slices"
	"testing"

	"github.com/jetkvm/kvm/internal/audio"
	"github.com/jetkvm/kvm/internal/native"
)

// The JetKVM's build lists every feature, in the order clients have always
// got them; a build without the encoder or Opus lists neither (D22). The
// approval broker counts once it is ready (D20).
func TestFirmwareFeatures(t *testing.T) {
	all := []string{"hidrpcWheel", "refreshRegions", "opusAudio", "browserAccess", "hostLink", "framePacing", "stunServers",
		"noAutoUpdate", "tokenProof", "approvals"}
	var names []string
	for _, feature := range firmwareFeatures {
		names = append(names, feature.name)
	}
	if !slices.Equal(names, all) {
		t.Fatalf("features = %v, want %v", names, all)
	}

	var want []string
	for _, name := range all[:len(all)-1] {
		switch name {
		case "refreshRegions", "framePacing":
			if !native.HasEncoderControl {
				continue
			}
		case "opusAudio":
			if !audio.HasOpus {
				continue
			}
		}
		want = append(want, name)
	}
	before := approvalsReady.Load()
	t.Cleanup(func() { approvalsReady.Store(before) })
	approvalsReady.Store(false)
	if got := rpcGetFirmwareFeatures(); !slices.Equal(got, want) {
		t.Errorf("without the broker: %v, want %v", got, want)
	}
	approvalsReady.Store(true)
	if got := rpcGetFirmwareFeatures(); !slices.Equal(got, append(want, "approvals")) {
		t.Errorf("with the broker: %v, want %v and approvals", got, want)
	}
}
