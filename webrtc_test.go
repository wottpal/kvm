package kvm

import (
	"reflect"
	"slices"
	"strconv"
	"strings"
	"testing"

	"github.com/jetkvm/kvm/internal/native"
	"github.com/jetkvm/kvm/internal/usbgadget"
	"github.com/pion/webrtc/v4"
)

type recordingNative struct {
	native.EmptyNativeInterface
	calls []string
}

func (n *recordingNative) VideoSetCodecType(codecType int) error {
	n.calls = append(n.calls, "set-codec:"+strconv.Itoa(codecType))
	return nil
}

func (n *recordingNative) VideoStart() error {
	n.calls = append(n.calls, "start")
	return nil
}

func (n *recordingNative) VideoStop() error {
	n.calls = append(n.calls, "stop")
	return nil
}

func TestStartNativeVideoForSessionSetsCodecBeforeStart(t *testing.T) {
	tests := []struct {
		name  string
		codec string
		want  []string
	}{
		{
			name:  "h264",
			codec: webrtc.MimeTypeH264,
			want:  []string{"set-codec:0", "start"},
		},
		{
			name:  "h265",
			codec: webrtc.MimeTypeH265,
			want:  []string{"stop", "set-codec:1", "start"},
		},
	}

	for _, tt := range tests {
		t.Run(tt.name, func(t *testing.T) {
			originalNative := nativeInstance
			recorder := &recordingNative{}
			nativeInstance = recorder
			originalCodec := nativeVideoCodec.Swap(videoCodecH264)
			t.Cleanup(func() {
				nativeInstance = originalNative
				nativeVideoCodec.Store(originalCodec)
			})

			startNativeVideoForSession(&Session{codecMimeType: tt.codec})

			if !reflect.DeepEqual(recorder.calls, tt.want) {
				t.Fatalf("native calls = %v, want %v", recorder.calls, tt.want)
			}
		})
	}
}

func TestLastSessionDisconnectedPreservesReplacementAudioAndVideo(t *testing.T) {
	// Do not run in parallel: this exercises the package's global session state.
	track, err := webrtc.NewTrackLocalStaticRTP(
		webrtc.RTPCodecCapability{MimeType: webrtc.MimeTypePCMU, ClockRate: 8000}, "audio", "replacement")
	if err != nil {
		t.Fatal(err)
	}

	originalNative, originalConfig := nativeInstance, config
	recorder := &recordingNative{} // EmptyNativeInterface disables sleep-mode support.
	nativeInstance = recorder
	config = &Config{VideoSleepAfterSec: -1}
	hostDisplayAdvertiseLock.Lock()
	originalAdvertised := hostDisplayAdvertised
	hostDisplayAdvertised = true // Avoid an EDID update during teardown.
	hostDisplayAdvertiseLock.Unlock()
	usbStateLock.Lock()
	originalUSBState := usbState
	usbState = usbgadget.USBStateNotAttached // Keyboard clear must not touch HID.
	usbStateLock.Unlock()
	activeSessionsMutex.Lock()
	originalSessions := actionSessions
	actionSessions = 1
	activeSessionsMutex.Unlock()
	audioMu.Lock()
	originalTrack, originalCancel, originalStopped := audioTrack, audioCancel, audioStopped
	audioMu.Unlock()
	t.Cleanup(func() {
		audioMu.Lock()
		audioTrack, audioCancel, audioStopped = originalTrack, originalCancel, originalStopped
		audioMu.Unlock()
		activeSessionsMutex.Lock()
		actionSessions = originalSessions
		activeSessionsMutex.Unlock()
		usbStateLock.Lock()
		usbState = originalUSBState
		usbStateLock.Unlock()
		hostDisplayAdvertiseLock.Lock()
		hostDisplayAdvertised = originalAdvertised
		hostDisplayAdvertiseLock.Unlock()
		nativeInstance, config = originalNative, originalConfig
	})

	// Reproduce the interleaving without scheduler timing: old teardown has
	// already performed its owner-specific stop and decided it was last.
	if remaining := decrActiveSessions(); remaining != 0 {
		t.Fatalf("old session left %d sessions, want 0", remaining)
	}
	// Before that teardown resumes, a replacement connects and owns capture.
	if active := incrActiveSessions(); active != 1 {
		t.Fatalf("replacement has %d sessions, want 1", active)
	}
	canceled := false
	stopped := make(chan struct{})
	close(stopped) // No capture goroutine or ALSA device is needed.
	audioMu.Lock()
	audioTrack = track
	audioCancel = func() { canceled = true }
	audioStopped = stopped
	audioMu.Unlock()

	onLastSessionDisconnected()

	if slices.Contains(recorder.calls, "stop") {
		t.Error("stale last-session teardown stopped the video of the replacement")
	}
	audioMu.Lock()
	if canceled {
		t.Error("stale last-session teardown canceled replacement audio capture")
	}
	if audioTrack != track || audioCancel == nil || audioStopped != stopped {
		t.Error("stale last-session teardown discarded replacement audio ownership")
	}
	canceled = false
	audioMu.Unlock()

	// The replacement's own teardown must still release its capture.
	stopAudioIfOwner(track)

	audioMu.Lock()
	defer audioMu.Unlock()
	if !canceled {
		t.Error("owner teardown did not cancel replacement audio capture")
	}
	if audioTrack != nil || audioCancel != nil || audioStopped != nil {
		t.Error("owner teardown did not clear replacement audio ownership")
	}
}

func TestNegotiateAudioCodecPrefersOpus(t *testing.T) {
	tests := []struct {
		name  string
		offer string
		opus  bool
		want  string
	}{
		{"opus first", "a=rtpmap:111 opus/48000/2\r\na=rtpmap:9 G722/8000\r\na=rtpmap:0 PCMU/8000\r\n", true, webrtc.MimeTypeOpus},
		{"build without opus", "a=rtpmap:111 opus/48000/2\r\na=rtpmap:9 G722/8000\r\na=rtpmap:0 PCMU/8000\r\n", false, webrtc.MimeTypeG722},
		{"g722 without opus", "a=rtpmap:9 G722/8000\r\na=rtpmap:0 PCMU/8000\r\n", true, webrtc.MimeTypeG722},
		{"pcmu only", "a=rtpmap:0 PCMU/8000\r\n", true, webrtc.MimeTypePCMU},
		{"no audio", "a=rtpmap:96 H264/90000\r\n", true, ""},
	}
	for _, tt := range tests {
		t.Run(tt.name, func(t *testing.T) {
			got := negotiateAudioCodec(tt.offer, tt.opus)
			if got.MimeType != tt.want {
				t.Fatalf("codec = %q, want %q", got.MimeType, tt.want)
			}
			if tt.want == webrtc.MimeTypeOpus && (got.ClockRate != 48000 || got.Channels != 2) {
				t.Fatalf("opus = %d Hz, %d channels; want 48000 Hz stereo", got.ClockRate, got.Channels)
			}
		})
	}
}

// One media line carries the speaker and the browser's microphone (upstream
// #1853), and the browser sends the answer's first codec: with Opus in the
// offer that is Opus both ways (D14), which the microphone decodes, and an
// offer without it keeps upstream's codecs. A build without Opus (D22) never
// answers with it: it takes the next codec, or refuses the line.
func TestAnswerCarriesOpusForSpeakerAndMicrophone(t *testing.T) {
	built := opusAudio
	t.Cleanup(func() { opusAudio = built })
	opus := webrtc.RTPCodecParameters{RTPCodecCapability: opusAudioCodec, PayloadType: 111}
	opus.SDPFmtpLine = "minptime=10;useinbandfec=1" // Chrome's
	g722 := webrtc.RTPCodecParameters{RTPCodecCapability: webrtc.RTPCodecCapability{MimeType: webrtc.MimeTypeG722, ClockRate: 8000}, PayloadType: 9}
	pcmu := webrtc.RTPCodecParameters{RTPCodecCapability: webrtc.RTPCodecCapability{MimeType: webrtc.MimeTypePCMU, ClockRate: 8000}, PayloadType: 0}
	for _, tt := range []struct {
		name  string
		build bool // the device's build has Opus
		offer []webrtc.RTPCodecParameters
		want  string // the answer's first codec; "" for a refused line
	}{
		{"opus", true, []webrtc.RTPCodecParameters{opus, g722, pcmu}, "opus/48000/2"},
		{"offer without opus", true, []webrtc.RTPCodecParameters{g722, pcmu}, "G722/8000"},
		{"build without opus", false, []webrtc.RTPCodecParameters{opus, g722, pcmu}, "G722/8000"},
		{"build without opus, no g722", false, []webrtc.RTPCodecParameters{opus, pcmu}, "PCMU/8000"},
		{"build without opus, nothing else", false, []webrtc.RTPCodecParameters{opus}, ""},
	} {
		t.Run(tt.name, func(t *testing.T) {
			opusAudio = tt.build
			media := &webrtc.MediaEngine{}
			codecs := tt.offer
			for _, codec := range codecs {
				if err := media.RegisterCodec(codec, webrtc.RTPCodecTypeAudio); err != nil {
					t.Fatal(err)
				}
			}
			browser, err := webrtc.NewAPI(webrtc.WithMediaEngine(media)).NewPeerConnection(webrtc.Configuration{})
			if err != nil {
				t.Fatal(err)
			}
			defer browser.Close()
			device, err := webrtc.NewPeerConnection(webrtc.Configuration{})
			if err != nil {
				t.Fatal(err)
			}
			defer device.Close()

			if _, err := browser.AddTransceiverFromKind(webrtc.RTPCodecTypeAudio); err != nil {
				t.Fatal(err)
			}
			offer, err := browser.CreateOffer(nil)
			if err != nil {
				t.Fatal(err)
			}
			session := &Session{peerConnection: device}
			if err := session.attachAudioTrack(offer.SDP); err != nil {
				t.Fatal(err)
			}
			if err := device.SetRemoteDescription(offer); err != nil {
				t.Fatal(err)
			}
			preferDecodableAudioCodecs(device)
			answer, err := device.CreateAnswer(nil)
			if err != nil {
				t.Fatal(err)
			}
			if tt.want == "" {
				if !strings.Contains(answer.SDP, "a=inactive") {
					t.Fatalf("the answer takes audio nothing here decodes:\n%s", answer.SDP)
				}
				return
			}
			_, first, ok := strings.Cut(answer.SDP, "a=rtpmap:")
			if !ok || !strings.Contains(strings.SplitN(first, "\r\n", 2)[0], tt.want) {
				t.Fatalf("the answer's first codec isn't %s:\n%s", tt.want, answer.SDP)
			}
			if !strings.Contains(answer.SDP, "a=sendrecv") {
				t.Fatalf("the answer doesn't take the microphone:\n%s", answer.SDP)
			}
		})
	}
}
