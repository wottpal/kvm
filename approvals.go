package kvm

import (
	"context"
	"errors"
	"fmt"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"time"

	"github.com/coder/websocket"
	"github.com/gin-gonic/gin"
	"github.com/wottpal/blitzkvm/approval/broker"
	"github.com/wottpal/blitzkvm/approval/wire"
	"golang.org/x/time/rate"

	"github.com/jetkvm/kvm/internal/hostlink"
	"github.com/jetkvm/kvm/internal/logging"
)

// Remote approvals (FORK.md D20): the approval broker (BlitzKVM's
// approval/broker, MIT) takes asks from the computer's approval daemon over
// the host link, offers them to the owner's approvers (BlitzKVM on a Mac,
// directly at /approvals/v1/ws or through a relay; the iPhone app through
// the relay) and, for screen asks, clicks and types on the computer with
// the USB keyboard and pointer. This file holds only the device's side:
// storage, the keyboard and pointer, the link listener and the routes.

// approvalsDir keeps the broker's keys and roster; approvals are on while a
// roster is there. Stock firmware ignores the directory.
var approvalsDir = "/userdata/jetkvm/approvals"

var approvalsLogger = logging.GetSubsystemLogger("approvals")

var (
	approvalsBroker *broker.Broker
	// approvalsHolding blocks the session's keyboard and pointer, and hides
	// key states from it, from the approval of a screen request until it
	// ends: every step and character the broker presses, and the gaps
	// between them (Hold). approvalsActing does the same around each press,
	// for a press outside a hold. Session reports hold approvalsInput's read
	// lock while they check these and write, so the broker starts only after
	// any report in flight is out.
	approvalsHolding atomic.Bool
	approvalsActing  atomic.Bool
	approvalsInput   sync.RWMutex
)

// approvalsBlocking: the session's input doesn't reach the computer.
func approvalsBlocking() bool { return approvalsHolding.Load() || approvalsActing.Load() }

// approvalsAct marks the broker as acting until the returned func runs.
func approvalsAct() func() {
	approvalsInput.Lock()
	approvalsActing.Store(true)
	approvalsInput.Unlock()
	return func() { approvalsActing.Store(false) }
}

type approvalsStore struct{}

func (approvalsStore) Load(name string) ([]byte, error) {
	return os.ReadFile(filepath.Join(approvalsDir, name))
}

func (approvalsStore) Save(name string, data []byte) error {
	if err := os.MkdirAll(approvalsDir, 0700); err != nil {
		return err
	}
	tmp, err := os.CreateTemp(approvalsDir, name+".*")
	if err != nil {
		return err
	}
	if _, err := tmp.Write(data); err != nil {
		_ = tmp.Close()
		_ = os.Remove(tmp.Name())
		return err
	}
	if err := tmp.Sync(); err != nil {
		_ = tmp.Close()
		_ = os.Remove(tmp.Name())
		return err
	}
	_ = tmp.Close()
	if err := os.Rename(tmp.Name(), filepath.Join(approvalsDir, name)); err != nil {
		return err
	}
	// The rename is durable only once the directory is.
	if dir, err := os.Open(approvalsDir); err == nil {
		_ = dir.Sync()
		_ = dir.Close()
	}
	return nil
}

func (approvalsStore) Remove(name string) error {
	if err := os.Remove(filepath.Join(approvalsDir, name)); err != nil && !os.IsNotExist(err) {
		return err
	}
	return nil
}

// approvalsHID presses on the computer for the broker, past the session's
// input path (which is blocked meanwhile) and without logging keys.
type approvalsHID struct{}

const (
	approvalsKeyDelay   = 25 * time.Millisecond
	approvalsClickDelay = 80 * time.Millisecond
	// A Mac needs Caps Lock held a moment to take it.
	approvalsCapsHold = 150 * time.Millisecond
	hidCapsLock       = 0x39
)

// Hold blocks the session's input for an approved screen request, from its
// approval until it ends. Keys the session held go up first and their
// auto-release timers stop, so nothing it pressed fires mid-typing; after,
// the session learns the keyboard's state.
func (approvalsHID) Hold(on bool) {
	approvalsInput.Lock()
	approvalsHolding.Store(on)
	approvalsInput.Unlock()
	if on {
		gadget.CancelAllAutoReleaseTimers()
		_ = gadget.KeyboardReportSecret(0, nil)
		return
	}
	if currentSession != nil {
		currentSession.enqueueKeysDownState(gadget.GetKeysDownState())
	}
}

func (approvalsHID) Click(ctx context.Context, x, y float64) error {
	if !usbReadyForHidReports() {
		return errors.New("the computer's USB isn't ready")
	}
	if !gadget.AbsoluteMouseEnabled() {
		return errors.New("the absolute pointer is off (USB devices)")
	}
	defer approvalsAct()()
	ax, ay := int(x*32767), int(y*32767)
	for _, buttons := range []uint8{0, 1, 0} {
		if err := gadget.AbsMouseReport(ax, ay, buttons); err != nil {
			return err
		}
		select {
		case <-ctx.Done():
			_ = gadget.AbsMouseReport(ax, ay, 0)
			return ctx.Err()
		case <-time.After(approvalsClickDelay):
		}
	}
	return nil
}

func (approvalsHID) Type(ctx context.Context, strokes []wire.Stroke) error {
	if !usbReadyForHidReports() {
		return errors.New("the computer's USB isn't ready")
	}
	// A disabled keyboard drops reports without an error: nothing would
	// reach the computer while the broker reported it typed.
	if !gadget.HasKeyboard() {
		return errors.New("the keyboard is off (USB devices)")
	}
	defer approvalsAct()()
	release := func() { _ = gadget.KeyboardReportSecret(0, nil) }
	release()
	defer release()
	if gadget.GetKeyboardState().CapsLock && typesCharacters(strokes) {
		if err := pressFor(hidCapsLock, 0, approvalsCapsHold); err != nil {
			return err
		}
	}
	// No error counts strokes: for a secret (or its erase) that would tell
	// its length. The broker counts the characters it typed itself.
	for _, s := range strokes {
		if err := ctx.Err(); err != nil {
			return fmt.Errorf("stopped while typing: %w", err)
		}
		if !usbReadyForHidReports() {
			return errors.New("the computer's USB went away while typing")
		}
		// The daemon turns Caps Lock off with a stroke of its own before
		// it sends a password.
		hold := approvalsKeyDelay
		if s[0] == hidCapsLock {
			hold = approvalsCapsHold
		}
		if err := pressFor(s[0], s[1], hold); err != nil {
			return fmt.Errorf("a key press failed: %w", err)
		}
	}
	return nil
}

// pressFor presses one key. Any write error counts, also a transient one
// (a USB rebind): the broker then tells the daemon how many characters went
// in, and the daemon erases them.
func pressFor(key, mods byte, hold time.Duration) error {
	var keys []byte
	if key != 0 {
		keys = []byte{key}
	}
	if err := gadget.KeyboardReportSecret(mods, keys); err != nil {
		return err
	}
	time.Sleep(hold)
	if err := gadget.KeyboardReportSecret(0, nil); err != nil {
		return err
	}
	time.Sleep(approvalsKeyDelay)
	return nil
}

// typesCharacters: strokes beyond Return, Escape, Tab, Backspace and bare
// modifiers, which Caps Lock would change.
func typesCharacters(strokes []wire.Stroke) bool {
	for _, s := range strokes {
		if _, safe := wire.SafeKeys[s[0]]; !safe {
			return true
		}
	}
	return false
}

// approvalsReady: the broker started (getFirmwareFeatures lists approvals).
var approvalsReady atomic.Bool

func initApprovals() {
	b, err := broker.New(broker.Config{
		Store:  approvalsStore{},
		HID:    approvalsHID{},
		Synced: func() bool { return timeSync != nil && timeSync.IsSyncSuccess() },
		Logf:   func(format string, args ...any) { approvalsLogger.Info().Msgf(format, args...) },
		Screen: approvalsScreen,
		DialRelay: func(ctx context.Context, url string) (broker.Conn, error) {
			c, _, err := websocket.Dial(ctx, url, nil)
			if err != nil {
				return nil, err
			}
			c.SetReadLimit(64 << 10)
			return wsConn{c}, nil
		},
	})
	if err != nil {
		approvalsLogger.Warn().Err(err).Msg("approvals unavailable")
		return
	}
	approvalsBroker = b
	approvalsReady.Store(true)
	go b.Run(context.Background())
	go superviseApprovalsLink(b)
}

// superviseApprovalsLink listens on each host link the supervisor starts
// (a link is replaced when the gadget recreates its interface).
func superviseApprovalsLink(b *broker.Broker) {
	var link *hostlink.Link
	var ln net.Listener
	var stopped chan struct{}
	for {
		current := currentHostLink()
		lost := stopped != nil && isClosed(stopped) // the accept loop ended: listen again
		if current != link || lost {
			if ln != nil {
				_ = ln.Close()
				ln = nil
			}
			link, stopped = current, nil
			if link != nil {
				var err error
				if ln, err = link.Listen(hostlink.ApprovalsPort); err != nil {
					approvalsLogger.Warn().Err(err).Msg("can't listen on the host link")
				} else {
					stopped = make(chan struct{})
					go func(ln net.Listener, stopped chan struct{}) {
						defer close(stopped)
						acceptApprovalsLink(b, ln)
					}(ln, stopped)
				}
			}
		}
		time.Sleep(2 * time.Second)
	}
}

func isClosed(c chan struct{}) bool {
	select {
	case <-c:
		return true
	default:
		return false
	}
}

// acceptApprovalsLink serves the computer's daemon, a few connections at a
// time; each must authenticate within the broker's handshake.
func acceptApprovalsLink(b *broker.Broker, ln net.Listener) {
	slots := make(chan struct{}, 4)
	for {
		conn, err := ln.Accept()
		if err != nil {
			return
		}
		select {
		case slots <- struct{}{}:
		default:
			_ = conn.Close()
			time.Sleep(100 * time.Millisecond) // a flood mustn't spin the core
			continue
		}
		go func() {
			defer func() { <-slots }()
			if !b.Enabled() {
				_ = conn.Close()
				return
			}
			b.ServeLink(context.Background(), conn)
		}()
		time.Sleep(100 * time.Millisecond) // a flood costs the computer waiting
	}
}

// wsConn adapts coder/websocket to broker.Conn.
type wsConn struct{ c *websocket.Conn }

func (w wsConn) Read(ctx context.Context) ([]byte, error) {
	_, data, err := w.c.Read(ctx)
	return data, err
}

func (w wsConn) Write(ctx context.Context, data []byte) error {
	return w.c.Write(ctx, websocket.MessageText, data)
}

// Close doesn't wait for the peer's close frame: a stale peer (a Mac asleep)
// would hold the broker for seconds.
func (w wsConn) Close() error { return w.c.CloseNow() }

var approverSockets = make(chan struct{}, 16)

// approverArrivals paces new approver sockets: each one that hasn't
// authenticated may cost the device an HPKE open (an enrollment), so a LAN
// host can't keep its single core busy with them.
var approverArrivals = rate.NewLimiter(rate.Limit(2), 8)

// handleApprovalsWS serves an approver. No cookie: approvers authenticate
// with their keys inside the protocol. Browsers never get here (they send
// Origin), so no website can talk to the broker through one.
func handleApprovalsWS(c *gin.Context) {
	b := approvalsBroker
	if b == nil || !b.Enabled() {
		c.JSON(http.StatusNotFound, gin.H{"error": "approvals are off"})
		return
	}
	if c.Request.Header.Get("Origin") != "" {
		c.JSON(http.StatusForbidden, gin.H{"error": "not for browsers"})
		return
	}
	if !approverArrivals.Allow() {
		c.JSON(http.StatusTooManyRequests, gin.H{"error": "too many new connections"})
		return
	}
	select {
	case approverSockets <- struct{}{}:
		defer func() { <-approverSockets }()
	default:
		c.JSON(http.StatusTooManyRequests, gin.H{"error": "too many approvers"})
		return
	}
	conn, err := websocket.Accept(c.Writer, c.Request, &websocket.AcceptOptions{})
	if err != nil {
		return
	}
	conn.SetReadLimit(64 << 10)
	b.ServeApprover(c.Request.Context(), wsConn{conn})
}

var approvalsRPCMu sync.Mutex

func rpcGetApprovalsState() (broker.State, error) {
	if approvalsBroker == nil {
		return broker.State{}, errors.New("approvals unavailable")
	}
	return approvalsBroker.State(), nil
}

// rpcSetApprovalsEnabled turns approvals on with a roster (the first one,
// or an owner-signed update) or off. It runs over the identity-pinned
// session of an authenticated client, which is what makes a genesis roster
// trustworthy.
func rpcSetApprovalsEnabled(enabled bool, roster wire.Envelope) (broker.State, error) {
	approvalsRPCMu.Lock()
	defer approvalsRPCMu.Unlock()
	b := approvalsBroker
	if b == nil {
		return broker.State{}, errors.New("approvals unavailable")
	}
	if !enabled {
		err := b.Disable()
		return b.State(), err
	}
	if roster.Type == "" {
		return broker.State{}, errors.New("missing roster")
	}
	if !hostLinkEnabled() {
		return broker.State{}, errors.New("turn the host link on first: approvals reach the computer through it")
	}
	if err := b.Enable(&roster); err != nil {
		return broker.State{}, err
	}
	approvalsLogger.Info().Msg("approvals on")
	return b.State(), nil
}

func approvalsEnabled() bool { return approvalsBroker != nil && approvalsBroker.Enabled() }

var errApprovalsScreenServiceVideo = errors.New("no picture: OS Services video owns the display")

// approvalsScreen takes a picture of the computer's screen for a request:
// from the running capture, or, with no session, from a capture started for
// it alone (the capture loop wakes the bridge from sleep mode). A session's
// pause (virtual media) is kept: no picture then.
func approvalsScreen(ctx context.Context) ([]byte, error) {
	// While OS Services' video owns the display, the hardware capture stays
	// stopped (upstream's rule): no picture then, and no capture started for
	// one.
	if osServicesOwnsVideo() {
		return nil, errApprovalsScreenServiceVideo
	}
	timeout := 4 * time.Second
	if d, ok := ctx.Deadline(); ok {
		timeout = min(timeout, time.Until(d)-500*time.Millisecond)
	}
	videoPauseMu.Lock()
	// Again under the lock: service video may have taken the display since.
	if osServicesOwnsVideo() {
		videoPauseMu.Unlock()
		return nil, errApprovalsScreenServiceVideo
	}
	cold := getActiveSessions() == 0 && videoPausedBy == nil && !vncVideoHeld.Load()
	if cold {
		stopVideoSleepModeTicker()
		_ = nativeInstance.VideoStart()
	}
	videoPauseMu.Unlock()
	if cold {
		// Stops the capture unless a session, a VNC viewer or a screenshot
		// has started to use it, and arms the sleep timer again.
		defer releaseVideo("approval_screen")
	}
	frame, err := nativeInstance.VideoGrabFrame(640, 480, timeout)
	if err != nil {
		return nil, err
	}
	img, err := broker.ScreenFromYUYV(frame.Width, frame.Height, frame.YUYV)
	if err != nil {
		return nil, err
	}
	return broker.EncodeScreen(img)
}
