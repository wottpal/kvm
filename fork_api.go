package kvm

import (
	"context"
	"errors"
	"fmt"
	"math"
	"os"
	"slices"
	"sort"
	"strconv"
	"strings"
	"time"

	"github.com/jetkvm/kvm/internal/hidrpc"
	"github.com/jetkvm/kvm/internal/keyboard"
	"github.com/jetkvm/kvm/internal/usbgadget"
)

// The fork's additions to the API and the MCP server for setting up a
// computer: its BIOS, its boot menu and an installer (D23).

const (
	// mcpMaxKeySeconds leaves room for the screenshot after it (9 s without
	// a signal) in a client's usual timeout of 60 s.
	mcpMaxKeySeconds = 30
	mcpKeyInterval   = 200 * time.Millisecond
	mcpKeyPress      = 20 * time.Millisecond // keyboard.HIDSteps' press
)

var (
	// The web UI drops its Take control button 20 s after the last activity.
	mcpKeyActivity       = 5 * time.Second
	mcpReportKeyActivity = reportAPIActivity
)

var appStarted = time.Now()

// Uptime tells a restart of the JetKVM or its app from a network that dropped:
// both in seconds.
type Uptime struct {
	Device int64 `json:"device"`
	App    int64 `json:"app"`
}

func parseProcUptime(data string) (int64, error) {
	first, _, _ := strings.Cut(strings.TrimSpace(data), " ")
	seconds, err := strconv.ParseFloat(first, 64)
	if err != nil {
		return 0, fmt.Errorf("failed to read the uptime: %w", err)
	}
	return int64(seconds), nil
}

func rpcGetUptime() (*Uptime, error) {
	data, err := os.ReadFile("/proc/uptime")
	if err != nil {
		return nil, fmt.Errorf("failed to read the uptime: %w", err)
	}
	device, err := parseProcUptime(string(data))
	if err != nil {
		return nil, err
	}
	return &Uptime{Device: device, App: int64(time.Since(appStarted).Seconds())}, nil
}

// captureAsleep tells whether the capture chip sleeps, which it does a while
// after the last viewer, or nil if that is not known. While it sleeps, the
// video state may be the one from before. Waking it here would keep it awake
// for whoever polls the state; a screenshot wakes it.
func captureAsleep() *bool {
	if failsafeModeActive {
		return nil // no native process to ask
	}
	asleep := false
	// It doesn't sleep with a viewer, and the native side may hold its lock for
	// a while as it starts the video for one. With OS Services' video, the
	// state is the one of that stream, which is current.
	if getActiveSessions() > 0 || vncVideoHeld.Load() || osServicesOwnsVideo() {
		return &asleep
	}
	asleep, err := nativeInstance.VideoGetSleepMode()
	if err != nil {
		nativeLogger.Warn().Err(err).Msg("failed to read whether the capture chip sleeps")
		return nil
	}
	return &asleep
}

// mcpUnknownArguments refuses arguments that the tool does not have: a tool
// that ignored them would do something else than the agent asked for. A tool
// without arguments takes any, since some clients send a filler to those.
func mcpUnknownArguments(tool mcpTool, args mcpArgs) error {
	if len(tool.Properties) == 0 {
		return nil
	}
	var unknown, known []string
	for name := range args {
		if _, ok := tool.Properties[name]; !ok {
			unknown = append(unknown, strconv.Quote(name))
		}
	}
	if len(unknown) == 0 {
		return nil
	}
	for name := range tool.Properties {
		known = append(known, name)
	}
	sort.Strings(unknown)
	sort.Strings(known)
	return fmt.Errorf("%s does not have the argument %s. Its arguments: %s", tool.Name, strings.Join(unknown, ", "), strings.Join(known, ", "))
}

// mcpTypingLayout is the layout that type_text types with: the one from the
// settings, or the one of this call. A name describes it.
func mcpTypingLayout(args mcpArgs) (*keyboard.Layout, string, error) {
	id, system := config.KeyboardLayout, keyboardTargetSystem()
	for name, target := range map[string]*string{"layout": &id, "system": &system} {
		value, ok := args[name]
		if !ok {
			continue
		}
		text, ok := value.(string)
		if !ok || text == "" {
			return nil, "", fmt.Errorf("%s must be a text that is not empty", name)
		}
		*target = text
	}
	if !slices.Contains(keyboard.Systems, system) {
		return nil, "", fmt.Errorf("system must be %s", strings.Join(keyboard.Systems, ", "))
	}
	infos, err := keyboard.Layouts()
	if err != nil {
		return nil, "", err
	}
	ids := make([]string, len(infos))
	for i, info := range infos {
		ids[i] = info.ID
	}
	if _, given := args["layout"]; given && !slices.Contains(ids, id) {
		return nil, "", fmt.Errorf("there is no layout %q. The layouts: %s", id, strings.Join(ids, ", "))
	}
	layout, err := keyboard.GetLayout(id, system)
	return layout, fmt.Sprintf("%s layout for %s", id, system), err
}

// mcpPressForSeconds presses a key again and again, for the moment in which a
// computer that starts takes the key of its BIOS or boot menu. That computer's
// USB goes away and comes back meanwhile, so a press that fails doesn't end it.
// The end of the caller's request does.
func mcpPressForSeconds(ctx context.Context, token *APIToken, combo string, step keyboard.MacroStep, args mcpArgs) (*mcpResult, error) {
	seconds, ok := args["seconds"].(float64)
	if !ok || seconds < 1 || seconds > mcpMaxKeySeconds || seconds != math.Trunc(seconds) {
		return nil, fmt.Errorf("seconds must be a whole number from 1 to %d", mcpMaxKeySeconds)
	}
	if _, ok := args["repeat"]; ok {
		return nil, errors.New("give repeat or seconds, not both")
	}
	step.Delay = int((mcpKeyInterval - mcpKeyPress).Milliseconds())
	steps, err := keyboard.HIDSteps([]keyboard.MacroStep{step})
	if err != nil {
		return nil, err
	}
	run, err := registerTokenKeyboardMacro(token)
	if err != nil {
		return nil, err
	}
	defer context.AfterFunc(ctx, run.cancel)()

	var reported time.Time
	presses, err := pressUntil(run, time.Now().Add(time.Duration(seconds)*time.Second), usbConfigured, func() error {
		if time.Since(reported) >= mcpKeyActivity {
			reported = time.Now()
			mcpReportKeyActivity(token, fmt.Sprintf("Pressed %s for %v seconds", combo, seconds), nil, false)
		}
		return rpcDoExecuteKeyboardMacro(run.ctx, nil, steps, run.allowed)
	})
	if err != nil {
		return nil, err
	}
	return mcpAfterAction(fmt.Sprintf("Pressed %s for %v second(s): %s", combo, seconds, presses))
}

// mcpExecuteMacro types for a caller that waits: when it leaves, the typing
// stops, so that nothing it sends next lands in between.
func mcpExecuteMacro(ctx context.Context, token *APIToken, macro []hidrpc.KeyboardMacroStep) error {
	run, err := registerTokenKeyboardMacro(token)
	if err != nil {
		return err
	}
	defer context.AfterFunc(ctx, run.cancel)()
	return run.execute(nil, macro)
}

// usbConfigured tells whether the computer has set up the JetKVM's USB
// devices, without which it takes no key.
func usbConfigured() bool {
	usbStateLock.Lock()
	defer usbStateLock.Unlock()
	return usbState == usbgadget.USBStateConfigured
}

// keyPresses counts attempts: a write that times out gives no error, so not
// every other one has reached the computer.
type keyPresses struct {
	attempts     int
	disconnected int
	failed       int
	lastError    error
	releaseError error
}

func (p keyPresses) String() string {
	text := fmt.Sprintf("%d attempts.", p.attempts)
	if p.disconnected > 0 {
		text += fmt.Sprintf(" During %d of them, the USB of the computer was not ready, for example because it restarted.", p.disconnected)
	}
	if p.failed > 0 {
		text += fmt.Sprintf(" %d failed: %s.", p.failed, p.lastError)
	}
	if p.releaseError != nil {
		text += fmt.Sprintf(" The last release failed: %s.", p.releaseError)
	}
	return text
}

// pressUntil presses until the deadline. It ends early when a person takes
// over, when the token loses its access and when the run is canceled.
func pressUntil(run *keyboardMacroRun, deadline time.Time, connected func() bool, press func() error) (presses keyPresses, err error) {
	err = run.hold(func() error {
		for {
			// It may wait for a USB recovery, so the checks come after it.
			ready := connected()
			if err := run.ctx.Err(); err != nil {
				return err
			}
			if !time.Now().Before(deadline) {
				break
			}
			err := press()
			var refused *apiError
			if errors.As(err, &refused) || errors.Is(err, context.Canceled) {
				return err
			}
			presses.attempts++
			switch {
			case !ready:
				presses.disconnected++
			case err != nil:
				presses.failed++
				presses.lastError = err
			}
			if err != nil {
				select {
				case <-time.After(mcpKeyInterval):
				case <-run.ctx.Done():
					return run.ctx.Err()
				}
			}
		}
		// The last release may have been lost, which gives no error. Not once
		// a person uses the keyboard: that would release their keys.
		if run.allowed == nil || run.allowed() == nil {
			presses.releaseError = releaseKeys()
		}
		return nil
	})
	return presses, err
}

var releaseKeys = func() error { return rpcKeyboardReport(0, keyboardClearStateKeys) }
