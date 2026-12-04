package kvm

import (
	"context"
	"fmt"
	"strings"
	"time"

	"github.com/jetkvm/kvm/internal/native"
	"github.com/jetkvm/kvm/internal/sync"
)

var (
	lastVideoState       native.VideoState
	videoSleepModeCtx    context.Context
	videoSleepModeCancel context.CancelFunc
)

const (
	defaultVideoSleepModeDuration = 1 * time.Minute

	// keyframeRequestInterval caps on-demand IDRs (receiver PLI/FIR, new
	// sessions) at two per second. Requests inside the window coalesce into
	// one that is sent when it ends, so none is lost.
	keyframeRequestInterval = 500 * time.Millisecond
)

var keyframeRequests = make(chan string, 1)

// requestKeyframe queues an encoder IDR request without blocking the caller.
func requestKeyframe(reason string) {
	select {
	case keyframeRequests <- reason:
	default: // one is already pending
	}
}

func runKeyframeRequester() {
	for reason := range keyframeRequests {
		if err := nativeInstance.VideoRequestKeyframe(); err != nil {
			nativeLogger.Warn().Err(err).Str("reason", reason).Msg("keyframe request failed")
		} else {
			nativeLogger.Debug().Str("reason", reason).Msg("requested keyframe")
		}
		time.Sleep(keyframeRequestInterval)
	}
}

func triggerVideoStateUpdate() {
	go func() {
		writeJSONRPCEvent("videoInputState", currentVideoState(), currentSession)
	}()

	// Publish video state to MQTT
	if mqttManager != nil {
		mqttManager.publishVideoState()
	}

	nativeLogger.Info().Interface("state", lastVideoState).Msg("video state updated")
}

func rpcGetVideoState() (rpcVideoState, error) {
	notifyFailsafeMode(currentSession)
	return currentVideoState(), nil
}

var (
	hostDisplayAdvertiseLock = sync.Mutex{}
	hostDisplayAdvertised    bool
)

func configuredVideoEDID() string {
	// While service video owns the display, the target sees the KVM
	// display that OS Services presents.
	if edid := osServicesDisplayEDID(); edid != "" {
		return edid
	}
	if config.EdidString == "" || isInternalDisabledEDID(config.EdidString) {
		return native.DefaultEDID
	}
	return config.EdidString
}

func isInternalDisabledEDID(edid string) bool {
	return edid == native.DisabledEDID
}

func isHostDisplayAdvertised() bool {
	hostDisplayAdvertiseLock.Lock()
	defer hostDisplayAdvertiseLock.Unlock()
	return hostDisplayAdvertised
}

func shouldAdvertiseHostDisplayLocked() bool {
	return !config.HideDisplayWhenIdle || getActiveSessions() > 0 || osServicesDisplayEDID() != ""
}

func setHostDisplayAdvertised(enabled bool, reason string, force bool) error {
	hostDisplayAdvertiseLock.Lock()
	defer hostDisplayAdvertiseLock.Unlock()

	return setHostDisplayAdvertisedLocked(enabled, reason, force)
}

func setHostDisplayAdvertisedLocked(enabled bool, reason string, force bool) error {
	if !force && enabled == hostDisplayAdvertised {
		return nil
	}

	edid := native.DisabledEDID
	if enabled {
		edid = configuredVideoEDID()
	}

	if err := nativeInstance.VideoSetEDID(edid); err != nil {
		nativeLogger.Warn().Err(err).Bool("advertised", enabled).Str("reason", reason).Msg("failed to update host display advertisement")
		return err
	}

	hostDisplayAdvertised = enabled
	nativeLogger.Info().Bool("advertised", enabled).Str("reason", reason).Msg("host display advertisement updated")
	return nil
}

// hostDisplayChangeHPDLow is how long HPD stays low when the target gets
// another display. Some sources ignore a shorter pulse and keep the old
// display: a Mac powers its DP-to-HDMI converter off only 300 ms after HPD
// falls. A target that sees the display go and come back also sets the mode
// of the new display before it shows a picture on it.
const hostDisplayChangeHPDLow = 2 * time.Second

// changeHostDisplay gives the target the configured EDID as another display:
// it takes the display away, keeps HPD low for hostDisplayChangeHPDLow and
// advertises the display again.
func changeHostDisplay(reason string) error {
	hostDisplayAdvertiseLock.Lock()
	defer hostDisplayAdvertiseLock.Unlock()

	if hostDisplayAdvertised {
		if err := setHostDisplayAdvertisedLocked(false, reason, true); err != nil {
			return err
		}
		time.Sleep(hostDisplayChangeHPDLow)
	}
	err := setHostDisplayAdvertisedLocked(shouldAdvertiseHostDisplayLocked(), reason, true)
	if err != nil {
		// HPD is low now. Without a second try, the target has no display
		// until the next change.
		err = setHostDisplayAdvertisedLocked(shouldAdvertiseHostDisplayLocked(), reason, true)
	}
	return err
}

// applyHostDisplayAdvertisement reconciles the advertised state without rewriting
// EDID when the host display is already in the desired state.
func applyHostDisplayAdvertisement(reason string) error {
	return updateHostDisplayAdvertisement(reason, false)
}

// reapplyHostDisplayAdvertisement rewrites EDID even if the advertised
// boolean is unchanged; use it when native state or configured EDID changed.
func reapplyHostDisplayAdvertisement(reason string) error {
	return updateHostDisplayAdvertisement(reason, true)
}

// restoreHostDisplayAdvertisement re-applies the advertisement after the
// native process (re)started. Writing the EDID pulses HDMI hot-plug, and a
// host with several displays then rearranges them (a Mac may move windows and
// spaces, or bind the absolute pointer to another display). The bridge keeps
// its EDID across a native restart, so the write is skipped when it still has
// it. Explicit changes (setEDID) always write, and re-plug, as upstream does.
func restoreHostDisplayAdvertisement(reason string) error {
	hostDisplayAdvertiseLock.Lock()
	defer hostDisplayAdvertiseLock.Unlock()

	enabled := shouldAdvertiseHostDisplayLocked()
	if enabled {
		if current, err := nativeInstance.VideoGetEDID(); err == nil && strings.EqualFold(current, configuredVideoEDID()) {
			hostDisplayAdvertised = true
			nativeLogger.Info().Str("reason", reason).Msg("host display advertisement kept: the bridge already has this EDID")
			return nil
		}
	}
	return setHostDisplayAdvertisedLocked(enabled, reason, true)
}

func updateHostDisplayAdvertisement(reason string, force bool) error {
	hostDisplayAdvertiseLock.Lock()
	defer hostDisplayAdvertiseLock.Unlock()

	return setHostDisplayAdvertisedLocked(shouldAdvertiseHostDisplayLocked(), reason, force)
}

type rpcVideoSleepModeResponse struct {
	Supported bool `json:"supported"`
	Enabled   bool `json:"enabled"`
	Duration  int  `json:"duration"`
}

func rpcGetVideoSleepMode() rpcVideoSleepModeResponse {
	sleepMode, _ := nativeInstance.VideoGetSleepMode()
	return rpcVideoSleepModeResponse{
		Supported: nativeInstance.VideoSleepModeSupported(),
		Enabled:   sleepMode,
		Duration:  config.VideoSleepAfterSec,
	}
}

func rpcSetVideoSleepMode(duration int) error {
	if duration < 0 {
		duration = -1 // disable
	}

	config.VideoSleepAfterSec = duration
	if err := SaveConfig(); err != nil {
		return fmt.Errorf("failed to save config: %w", err)
	}

	// we won't restart the ticker here,
	// as the session can't be inactive when this function is called
	return nil
}

func stopVideoSleepModeTicker() {
	nativeLogger.Trace().Msg("stopping HDMI sleep mode ticker")

	if videoSleepModeCancel != nil {
		nativeLogger.Trace().Msg("canceling HDMI sleep mode ticker context")
		videoSleepModeCancel()
		videoSleepModeCancel = nil
		videoSleepModeCtx = nil
	}
}

func startVideoSleepModeTicker() {
	if !nativeInstance.VideoSleepModeSupported() {
		return
	}

	var duration time.Duration

	if config.VideoSleepAfterSec == 0 {
		duration = defaultVideoSleepModeDuration
	} else if config.VideoSleepAfterSec > 0 {
		duration = time.Duration(config.VideoSleepAfterSec) * time.Second
	} else {
		stopVideoSleepModeTicker()
		return
	}

	// Stop any existing timer and goroutine
	stopVideoSleepModeTicker()

	// Create new context for this ticker
	videoSleepModeCtx, videoSleepModeCancel = context.WithCancel(context.Background())

	go doVideoSleepModeTicker(videoSleepModeCtx, duration)
}

func doVideoSleepModeTicker(ctx context.Context, duration time.Duration) {
	timer := time.NewTimer(duration)
	defer timer.Stop()

	nativeLogger.Trace().Msg("HDMI sleep mode ticker started")

	for {
		select {
		case <-timer.C:
			if getActiveSessions() > 0 {
				nativeLogger.Warn().Msg("not going to enter HDMI sleep mode because there are active sessions")
				continue
			}

			nativeLogger.Trace().Msg("entering HDMI sleep mode")
			_ = nativeInstance.VideoSetSleepMode(true)
		case <-ctx.Done():
			nativeLogger.Trace().Msg("HDMI sleep mode ticker stopped")
			return
		}
	}
}
