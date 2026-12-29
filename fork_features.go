package kvm

import (
	"github.com/jetkvm/kvm/internal/audio"
	"github.com/jetkvm/kvm/internal/native"
)

// firmwareFeature is one of the fork's protocol additions, by the name
// clients look for, and whether this build has it now.
type firmwareFeature struct {
	name      string
	available func() bool
}

func always() bool { return true }

// firmwareFeatures are the fork's protocol additions, so clients use them
// only where they exist (D12). What needs hardware support counts only in a
// build that has it (D22); the JetKVM's has everything.
var firmwareFeatures = []firmwareFeature{
	// Wheel reports over HID-RPC (0x04: vertical, horizontal), in order with
	// pointer reports.
	{"hidrpcWheel", always},
	// rpcRefreshRegions and the autoRefresh encoder parameter (D13).
	{"refreshRegions", hasEncoderControl},
	// Audio in Opus, 48 kHz stereo, for an offer with opus/48000/2, silent
	// frames not sent (D14).
	{"opusAudio", func() bool { return audio.HasOpus }},
	// getBrowserAccessState and setBrowserAccessState (D16).
	{"browserAccess", always},
	// USB networking and the SSH data channel (D17).
	{"hostLink", always},
	// The paceKbps encoder parameter, and frame rate changes without a
	// keyframe (D18).
	{"framePacing", hasEncoderControl},
	// STUN servers from a local client's session request (D19).
	{"stunServers", always},
	// The build never updates itself (D21).
	{"noAutoUpdate", func() bool { return !forkAutoUpdate }},
	// POST /api/proof (D24).
	{"tokenProof", always},
	// The approval broker is ready (D20).
	{"approvals", approvalsReady.Load},
}

func hasEncoderControl() bool { return native.HasEncoderControl }

func rpcGetFirmwareFeatures() []string {
	names := []string{}
	for _, feature := range firmwareFeatures {
		if feature.available() {
			names = append(names, feature.name)
		}
	}
	return names
}

// forkAutoUpdate keeps a fork build from updating itself (D21): the device's
// auto-update would install the next upstream release over it. Updating stays
// a manual choice (the web UI, MQTT's install command). The Auto Update
// setting keeps its saved value, which stock firmware honors after a rollback.
const forkAutoUpdate = false
