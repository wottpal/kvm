package kvm

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"net/http/httptest"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/pion/webrtc/v4"

	"github.com/jetkvm/kvm/internal/hidrpc"
	"github.com/jetkvm/kvm/internal/native"
	"github.com/jetkvm/kvm/internal/usbgadget"
)

// sleepingNative is a capture chip that sleeps or not, and a computer without
// a picture.
type sleepingNative struct {
	native.EmptyNativeInterface
	asleep bool
	err    error
	asked  int
}

func (n *sleepingNative) VideoGetSleepMode() (bool, error) {
	n.asked++
	return n.asleep, n.err
}

func (n *sleepingNative) VideoSnapshot(native.SnapshotOptions) (*native.Snapshot, error) {
	return nil, errors.New("no picture in this test")
}

func useNative(t *testing.T, instance native.NativeInterface) {
	t.Helper()
	previous := nativeInstance
	nativeInstance = instance
	t.Cleanup(func() { nativeInstance = previous })
}

func setupTypingTest(t *testing.T) (*apiAccessTest, string) {
	t.Helper()
	at := setupAPIAccessTest(t)
	useNative(t, &sleepingNative{})
	config.KeyboardLayout, config.KeyboardTargetSystem = "de-DE", "windows"
	config.UsbDevices = &usbgadget.Devices{Keyboard: true}
	previousGadget := gadget
	gadget = usbgadget.NewUsbGadget("test", config.UsbDevices, nil, nil)
	t.Cleanup(func() { gadget = previousGadget })
	return at, at.token("control", 0)
}

func TestMCPTypeTextTakesALayoutForOneCall(t *testing.T) {
	at, control := setupTypingTest(t)

	for arguments, want := range map[string]string{
		`{"text":"yz"}`:                                     "Typed 2 character(s) with the de-DE layout for windows.",
		`{"text":"yz","layout":"en-US"}`:                    "Typed 2 character(s) with the en-US layout for windows.",
		`{"text":"yz","layout":"en-US","system":"linux"}`:   "Typed 2 character(s) with the en-US layout for linux.",
		`{"text":"yz","system":"macos"}`:                    "Typed 2 character(s) with the de-DE layout for macos.",
		`{"text":"yz","layout":"xx-XX"}`:                    `there is no layout "xx-XX". The layouts: `,
		`{"text":"yz","layout":7}`:                          "layout must be a text",
		`{"text":"yz","layout":""}`:                         "layout must be a text",
		`{"text":"yz","layout":"en-US","system":"solaris"}`: "system must be windows, linux, macos",
	} {
		got := at.mcpTool(control, "type_text", arguments)
		if !strings.HasPrefix(got.text(), want) || got.Result.IsError == strings.HasPrefix(want, "Typed") {
			t.Errorf("%s: isError %v, text %q, want %q", arguments, got.Result.IsError, got.text(), want)
		}
	}
	if config.KeyboardLayout != "de-DE" || config.KeyboardTargetSystem != "windows" {
		t.Errorf("a call changed the settings to %s for %s", config.KeyboardLayout, config.KeyboardTargetSystem)
	}
}

func TestMCPTypingLayoutPicksTheKeysOfTheLayout(t *testing.T) {
	setupTypingTest(t)
	for id, key := range map[string]string{"de-DE": "KeyZ", "en-US": "KeyY"} {
		layout, _, err := mcpTypingLayout(mcpArgs{"layout": id})
		if err != nil {
			t.Fatal(err)
		}
		if got := layout.Chars["y"][0].Key; got != key {
			t.Errorf("y on %s: key %s, want %s", id, got, key)
		}
	}
}

func TestMCPRefusesAnUnknownArgumentBeforeItSendsInput(t *testing.T) {
	at, control := setupTypingTest(t)
	releases := 0
	releaseHeldInput = func() { releases++ }

	got := at.mcpTool(control, "press_key", `{"key":"down"}`)
	want := `press_key does not have the argument "key". Its arguments: keys, repeat, seconds`
	if !got.Result.IsError || got.text() != want {
		t.Errorf("isError %v, text %q, want %q", got.Result.IsError, got.text(), want)
	}
	got = at.mcpTool(control, "type_text", `{"text":"a","keyboard":"en-US","delay":3}`)
	if !got.Result.IsError || !strings.Contains(got.text(), `the argument "delay", "keyboard".`) {
		t.Errorf("isError %v, text %q", got.Result.IsError, got.text())
	}
	if releases != 0 {
		t.Errorf("a refused call released the input of a person %d time(s)", releases)
	}
	// Some clients send a filler to a tool without arguments.
	if got := at.mcpTool(control, "copy_text", `{"random_string":"x"}`); strings.Contains(got.text(), "random_string") {
		t.Errorf("a tool without arguments refused a filler: %q", got.text())
	}
}

func TestMCPToolsAcceptTheirRequiredArguments(t *testing.T) {
	for _, tool := range mcpTools() {
		for _, name := range tool.Required {
			if _, ok := tool.Properties[name]; !ok {
				t.Errorf("%s requires %q, which it refuses as unknown", tool.Name, name)
			}
		}
	}
}

func TestMCPPressKeyForSecondsChecksItsArguments(t *testing.T) {
	at, control := setupTypingTest(t)
	for arguments, want := range map[string]string{
		`{"keys":"delete","seconds":0}`:             "seconds must be a whole number from 1 to 30",
		`{"keys":"delete","seconds":31}`:            "seconds must be a whole number from 1 to 30",
		`{"keys":"delete","seconds":30.9}`:          "seconds must be a whole number from 1 to 30",
		`{"keys":"delete","seconds":1.5}`:           "seconds must be a whole number from 1 to 30",
		`{"keys":"delete","seconds":1e300}`:         "seconds must be a whole number from 1 to 30",
		`{"keys":"delete","seconds":"5"}`:           "seconds must be a whole number from 1 to 30",
		`{"keys":"delete","seconds":2,"repeat":3}`:  "give repeat or seconds, not both",
		`{"keys":"no-such-key","seconds":2}`:        "unknown key",
		`{"keys":"delete","seconds":1,"times":100}`: `does not have the argument "times"`,
	} {
		got := at.mcpTool(control, "press_key", arguments)
		if !got.Result.IsError || !strings.Contains(got.text(), want) {
			t.Errorf("%s: isError %v, text %q, want %q", arguments, got.Result.IsError, got.text(), want)
		}
	}
	if registeredKeyboardMacro() != nil {
		t.Error("a refused call left the keyboard in use")
	}
}

func TestMCPPressKeyForSecondsRunsAndSaysWhatTheComputerMissed(t *testing.T) {
	at, control := setupTypingTest(t)
	previousEvery, previousReport := mcpKeyActivity, mcpReportKeyActivity
	t.Cleanup(func() { mcpKeyActivity, mcpReportKeyActivity = previousEvery, previousReport })
	reports := 0
	mcpKeyActivity = 300 * time.Millisecond
	mcpReportKeyActivity = func(*APIToken, string, *APIPointer, bool) { reports++ }
	start := time.Now()
	got := at.mcpTool(control, "press_key", `{"keys":"delete","seconds":1}`)
	if took := time.Since(start); took < time.Second || took > 3*time.Second {
		t.Errorf("one second took %s", took)
	}
	// No USB in a test: the computer took none.
	if got.Result.IsError || !strings.HasPrefix(got.text(), "Pressed delete for 1 second(s): ") ||
		!strings.Contains(got.text(), "the USB of the computer was not ready") {
		t.Errorf("isError %v, text %q", got.Result.IsError, got.text())
	}
	if registeredKeyboardMacro() != nil {
		t.Error("the keyboard stayed in use")
	}
	// The web UI shows Take control only for a while after each of them.
	if reports < 3 {
		t.Errorf("the web UI heard of the presses %d time(s)", reports)
	}
}

func stopsSoon(t *testing.T, done <-chan mcpTestResponse, want string) {
	t.Helper()
	select {
	case got := <-done:
		if !got.Result.IsError || !strings.Contains(got.text(), want) {
			t.Errorf("isError %v, text %q, want %q", got.Result.IsError, got.text(), want)
		}
	case <-time.After(3 * time.Second):
		cancelKeyboardMacro()
		<-done
		t.Fatal("the presses went on")
	}
}

func TestAKeyOfAPersonStopsWhatATokenPresses(t *testing.T) {
	at, control := setupTypingTest(t)
	session := usePersonSession(t)
	for name, message := range map[string][]byte{
		"keypress": {byte(hidrpc.TypeKeypressReport), 0x29, 1},
		"keyboard": {byte(hidrpc.TypeKeyboardReport), 0, 0x29, 0, 0, 0, 0, 0},
	} {
		lastHumanInput.Store(nil)
		done := make(chan mcpTestResponse, 1)
		go func() { done <- at.mcpTool(control, "press_key", `{"keys":"delete","seconds":30}`) }()
		waitForRegisteredMacro(t)
		time.Sleep(50 * time.Millisecond)

		handled := make(chan struct{})
		go func() {
			onHidMessage(hidQueueMessage{DataChannelMessage: webrtc.DataChannelMessage{Data: message}}, session)
			close(handled)
		}()
		stopsSoon(t, done, "person is using")
		select {
		case <-handled:
		case <-time.After(time.Second):
			t.Errorf("%s: the key of the person did not get through", name)
		}
	}
}

func TestAKeyOfAReplacedSessionDoesNotStopWhatATokenPresses(t *testing.T) {
	setupTypingTest(t)
	old := usePersonSession(t)
	takeOverCurrentSession(newInputTestSession(t))
	onHidMessage(hidQueueMessage{DataChannelMessage: webrtc.DataChannelMessage{Data: []byte{byte(hidrpc.TypeKeypressReport), 0x29, 1}}}, old)
	if lastHumanInput.Load() != nil {
		t.Error("the key counted as the input of a person")
	}
}

func TestMCPPressKeyForSecondsEndsWithTheRequest(t *testing.T) {
	at, control := setupTypingTest(t)
	server := httptest.NewServer(at.router)
	defer server.Close()
	body := `{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"press_key","arguments":{"keys":"delete","seconds":30}}}`
	for name, reader := range map[string]io.Reader{
		"with a length": strings.NewReader(body),
		"in chunks":     io.MultiReader(strings.NewReader(body)),
		"with padding":  strings.NewReader(body + strings.Repeat(" ", 100_000)),
	} {
		ctx, leave := context.WithCancel(context.Background())
		req, err := http.NewRequestWithContext(ctx, http.MethodPost, server.URL+"/api/mcp", reader)
		if err != nil {
			t.Fatal(err)
		}
		req.Header.Set("Authorization", "Bearer "+control)
		done := make(chan error, 1)
		go func() {
			response, err := http.DefaultClient.Do(req)
			if err == nil {
				response.Body.Close()
			}
			done <- err
		}()
		waitForRegisteredMacro(t)
		time.Sleep(50 * time.Millisecond)
		leave()
		<-done
		eventually(t, "the end of the presses "+name, func() bool { return registeredKeyboardMacro() == nil })
	}
}

func TestPressUntilGoesOnWhileTheUSBIsAway(t *testing.T) {
	setupTypingTest(t)
	defer cancelKeyboardMacro()
	run := tryRegisterKeyboardMacro()
	calls := 0
	presses, err := pressUntil(run, time.Now().Add(700*time.Millisecond), func() bool { return calls != 0 }, func() error {
		calls++
		if calls == 2 {
			return errors.New("write failed")
		}
		time.Sleep(100 * time.Millisecond)
		return nil
	})
	// The first finds no USB, the second fails.
	if err != nil || presses.attempts != calls || calls < 4 || presses.disconnected != 1 || presses.failed != 1 {
		t.Errorf("%d calls, %+v, error %v", calls, presses, err)
	}
	if text := presses.String(); !strings.Contains(text, "During 1 of them, the USB") || !strings.Contains(text, "1 failed: write failed.") {
		t.Errorf("text %q", text)
	}
}

func TestPressUntilEndsWhenTheRunIsCanceled(t *testing.T) {
	setupTypingTest(t)
	run := tryRegisterKeyboardMacro()
	_, err := pressUntil(run, time.Now().Add(10*time.Second), func() bool { return true }, func() error {
		cancelKeyboardMacro()
		return errors.New("write failed")
	})
	if !errors.Is(err, context.Canceled) {
		t.Errorf("got %v, want context.Canceled", err)
	}
}

func TestPressUntilPressesNothingAfterACancelDuringTheUSBCheck(t *testing.T) {
	setupTypingTest(t)
	run := tryRegisterKeyboardMacro()
	calls := 0
	_, err := pressUntil(run, time.Now().Add(10*time.Second), func() bool { cancelKeyboardMacro(); return true }, func() error {
		calls++
		return nil
	})
	if !errors.Is(err, context.Canceled) || calls != 0 {
		t.Errorf("%d presses, error %v", calls, err)
	}

	run = tryRegisterKeyboardMacro()
	_, err = pressUntil(run, time.Now().Add(50*time.Millisecond), func() bool { time.Sleep(100 * time.Millisecond); return true }, func() error {
		calls++
		return nil
	})
	if err != nil || calls != 0 {
		t.Errorf("%d presses after the time was over, error %v", calls, err)
	}
}

func TestPressUntilReleasesNoKeyOfAPerson(t *testing.T) {
	setupTypingTest(t)
	previous := releaseKeys
	t.Cleanup(func() { releaseKeys = previous })
	releases := 0
	releaseKeys = func() error { releases++; return nil }
	for _, person := range []bool{false, true} {
		run := tryRegisterKeyboardMacro()
		used := false
		run.allowed = func() error {
			if used {
				return &apiError{Message: "a person"}
			}
			return nil
		}
		releases = 0
		_, err := pressUntil(run, time.Now().Add(50*time.Millisecond), func() bool { return true }, func() error {
			time.Sleep(60 * time.Millisecond)
			used = person // after the last step's check
			return nil
		})
		if want := map[bool]int{false: 1, true: 0}[person]; err != nil || releases != want {
			t.Errorf("person %v: %d releases, want %d, error %v", person, releases, want, err)
		}
	}
}

func TestMCPPressKeyForSecondsDoesNotStartForACallerThatLeft(t *testing.T) {
	setupTypingTest(t)
	releases := 0
	releaseHeldInput = func() { releases++ }
	ctx, leave := context.WithCancel(context.Background())
	leave()
	result, apiErr := mcpCallTool(ctx, &config.APIAccess.Tokens[0], json.RawMessage(`{"name":"press_key","arguments":{"keys":"delete","seconds":30}}`))
	if apiErr != nil || !result.IsError || !strings.Contains(result.Content[0].Text, "stopped") || releases != 0 {
		t.Errorf("result %+v, error %v, released the input of a person %d time(s)", result, apiErr, releases)
	}
}

// A long text stops soon after its caller left, not at its end.
func TestMCPTypingStopsWhenTheCallerLeaves(t *testing.T) {
	setupTypingTest(t)
	for _, call := range []string{
		`{"name":"type_text","arguments":{"text":"` + strings.Repeat("a", 2000) + `"}}`,
		`{"name":"press_key","arguments":{"keys":"a","repeat":50}}`,
	} {
		ctx, leave := context.WithCancel(context.Background())
		time.AfterFunc(100*time.Millisecond, leave)
		start := time.Now()
		result, apiErr := mcpCallTool(ctx, &config.APIAccess.Tokens[0], json.RawMessage(call))
		if took := time.Since(start); apiErr != nil || !result.IsError || !strings.Contains(result.Content[0].Text, "stopped") || took > 2*time.Second {
			t.Errorf("%.40s: result %+v, error %v after %v", call, result, apiErr, took)
		}
		leave()
	}
}

func TestMCPRefusesABodyThatIsNotOneRequest(t *testing.T) {
	at, control := setupTypingTest(t)
	ping := `{"jsonrpc":"2.0","id":1,"method":"ping"}`
	for name, body := range map[string]string{
		"two requests": ping + ping,
		"cut off":      ping[:20],
		"too large":    ping + strings.Repeat(" ", apiMaxBodyBytes),
	} {
		if got := at.mcp(control, body); got.status != http.StatusBadRequest || got.Error.Code != -32700 {
			t.Errorf("%s: status %d, code %d", name, got.status, got.Error.Code)
		}
	}
	if got := at.mcp(control, "\n"+ping+"\n"); got.status != http.StatusOK {
		t.Errorf("white space around a request: status %d", got.status)
	}
}

func TestATokenTypesNothingAfterItsRunIsCanceled(t *testing.T) {
	setupTypingTest(t)
	run, err := registerTokenKeyboardMacro(&config.APIAccess.Tokens[0])
	if err != nil {
		t.Fatal(err)
	}
	if err := run.allowed(); err != nil {
		t.Errorf("before: %v", err)
	}
	cancelKeyboardMacro()
	if err := run.allowed(); !errors.Is(err, context.Canceled) {
		t.Errorf("after: %v", err)
	}
}

func TestVideoStateSaysThatTheCaptureSleeps(t *testing.T) {
	setupAPIAccessTest(t)
	chip := &sleepingNative{asleep: true}
	useNative(t, chip)

	fields := func() map[string]any {
		state, err := rpcGetVideoState()
		if err != nil {
			t.Fatal(err)
		}
		raw, err := json.Marshal(state)
		if err != nil {
			t.Fatal(err)
		}
		var got map[string]any
		if err := json.Unmarshal(raw, &got); err != nil {
			t.Fatal(err)
		}
		return got
	}

	if got := fields(); got["captureAsleep"] != true {
		t.Errorf("asleep: %v", got)
	}
	chip.asleep = false
	if got := fields(); got["captureAsleep"] != false {
		t.Errorf("awake: %v", got)
	}
	chip.asleep, chip.err = true, errors.New("the native process restarts")
	if got, ok := fields()["captureAsleep"]; ok {
		t.Errorf("not known: %v", got)
	}

	failsafeModeActive = true
	chip.err = nil
	got, known := fields()["captureAsleep"]
	failsafeModeActive = false
	if known {
		t.Errorf("without a native process: %v", got)
	}

	// With a viewer the chip is awake, and the state must not wait for the
	// native side.
	chip.err, chip.asked = nil, 0
	vncVideoHeld.Store(true)
	defer vncVideoHeld.Store(false)
	if got := fields(); got["captureAsleep"] != false || chip.asked != 0 {
		t.Errorf("with a viewer: %v, asked the native side %d time(s)", got, chip.asked)
	}
}

func TestUptime(t *testing.T) {
	if got, err := parseProcUptime("350735.47 234388.90\n"); err != nil || got != 350735 {
		t.Errorf("got %d, %v", got, err)
	}
	for _, broken := range []string{"", "\n", "up 3 days"} {
		if got, err := parseProcUptime(broken); err == nil {
			t.Errorf("%q: got %d, want an error", broken, got)
		}
	}
	if role := rpcHandlers["getUptime"].role(); role != APIRoleView {
		t.Errorf("getUptime needs the %s role", role)
	}
}

func TestStorageDownloadTakesASHA256Hash(t *testing.T) {
	handler := rpcHandlers["startStorageDownload"]
	if !slices.Equal(handler.OptionalParams, []string{"sha256"}) || handler.role() != APIRoleControl {
		t.Errorf("startStorageDownload: optional %v, role %s", handler.OptionalParams, handler.role())
	}
}
