# Fork divergences

This repository is a fork of [jetkvm/kvm](https://github.com/jetkvm/kvm) (GPL-2.0), the JetKVM device firmware. It is
the firmware that the [BlitzKVM](https://github.com/wottpal/blitzkvm) app ships: an encoder tuned for desktop content
that the app controls, Opus audio, a USB link to the computer, an approval broker, and security fixes. This file lists
every **divergence**: each change that makes this fork differ from upstream `dev`. A change that adds, changes or
removes a divergence updates this file in the same commit.

It is a reference: read [Policy](#policy) and the sections of the divergences you touch
([index](#index)), and a [procedure](#procedures) when you need it. Rules and commands are in the
[README](README.md#fork-guide-maintainers-and-coding-agents).

## Base

- **Upstream:** [jetkvm/kvm](https://github.com/jetkvm/kvm), branch `dev`
- **Merge base:** `1adb4148da674f3c00115c3025b754e54fcbcbf9`, upstream `dev` at "fix(https): create the self-signed
  certificate before the first time sync" (#2046), 2026-12-27: `release/0.5.12` and the 101 `dev` commits after it,
  which upstream has released only in part, as 0.5.13 pre-releases.
- **Fork created:** 2026-10-11. Last upstream sync: 2026-12-27 (`dev` to #2040, then to #2046); the one before,
  2026-12-04, took `release/0.5.11`.
- **Latest release:** `release/0.5.12-fork.5` (see **Releases**).

## Policy

- **Firmware only.** The fork never changes the web UI (`ui/`) or the device's persisted configuration, and changes
  its update mechanism in one way only: a fork build never updates itself (D21). A divergence in the firmware does
  one of these:
  - improve video, audio, input or the connection, or the API that controls them;
  - harden the device (D15, D16, D24);
  - add a service for BlitzKVM that stock firmware simply lacks (D17's host link, D20's approval broker);
  - extend upstream's API and MCP server (D23);
  - prepare for other hardware without changing anything on a JetKVM (D22).

  The fork's state lives outside the configuration, where stock firmware ignores it: D16's and D17's flag files and
  D20's directory (`/userdata/jetkvm/approvals`).
- **Defaults change for every client.** Encoder divergences change what every client gets, the web UI included.
  Runtime overrides stay in memory and drop back to those defaults whenever the stream stops or another session
  takes over.
- **Upstream version.** Builds keep upstream's `VERSION` (see **Releases**). A fork build never installs an upstream
  release by itself (D21): upstream releases reach the fork through an upstream sync and a new fork release.
- **Upstream later.** No divergence is proposed upstream yet. Each records its upstream status, and a divergence is
  removed once upstream ships it.

## Format

Each divergence is a `### Dnn — title` section below. IDs are never reused. Each section has these bullets:

- **Since:** date the divergence was first merged into the fork.
- **Kind:** `feature`, `fix`, `refactor`, `test`, `docs` or `ci`.
- **Upstream:** `fork-only`, `not proposed`, or a link to the upstream pull request or issue with its state.
- **Files:** one backticked path per nested bullet: an exact path, or a directory prefix ending in `/` for a directory
  the fork adds (changes inside upstream directories are listed file by file). Deleted files and the old path of a
  renamed file are listed too. A path may appear under more than one divergence.
- **What**, **Why** (optional) and **Remove when**.

The divergence audit (D02) reads the **Files** lists and the workflow inventory mechanically; keep them in this format.
It skips HTML comments and fenced code blocks.

## Divergences

### Index

- **Video:** [D03](#d03--color-signaling-matches-the-hdmi-bridge) color tags; [D04](#d04--keyframes-on-demand) keyframes on demand; [D05](#d05--encoder-tuned-for-desktop-content) encoder settings; [D06](#d06--runtime-encoder-control) encoder control at run time, table of all parameters; [D07](#d07--still-screen-refresh) still-screen refresh; [D08](#d08--no-hdmi-re-plug-when-the-app-restarts) no HDMI re-plug at app start; [D10](#d10--capture-buffers-for-modes-up-to-419-megapixels) capture buffers; [D11](#d11--early-submit-encoding-overlaps-the-capture) early encode; [D13](#d13--client-driven-region-refresh) region refresh; [D18](#d18--frame-pacing-and-frame-rate-changes-without-a-keyframe) frame pacing
- **Audio, input, connection:** [D09](#d09--data-channels-recover-within-a-second-after-a-network-hiccup) data channels after a network hiccup; [D12](#d12--wheel-reports-over-hid-rpc-and-the-firmware-feature-list) wheel and `getFirmwareFeatures`; [D14](#d14--opus-audio-with-silence-suppression) Opus; [D19](#d19--stun-servers-from-a-local-client) STUN servers
- **Security:** [D15](#d15--security-hardening) hardening and dependency fixes; [D16](#d16--browser-access-switch) browser access switch; [D24](#d24--proof-before-the-token) proof before the token
- **Services for BlitzKVM:** [D17](#d17--host-link) host link; [D20](#d20--approval-broker) approval broker
- **API and MCP:** [D23](#d23--api-and-mcp-additions-for-setting-up-a-computer) setting up a computer
- **The fork itself:** [D01](#d01--fork-notice-and-divergence-log) notice and this file; [D02](#d02--divergence-audit-in-ci) audit and CI; [D21](#d21--no-automatic-updates) no automatic updates; [D22](#d22--ready-for-other-hardware) other hardware

### D01 — Fork notice and divergence log

- **Since:** 2026-10-11
- **Kind:** docs
- **Upstream:** fork-only
- **Files:**
  - `README.md`
  - `FORK.md`
  - `AGENTS.md`
- **What:** a notice and a fork guide for maintainers and coding agents (rules, playbook, release steps, device safety)
  at the top of `README.md`, above upstream's text; this file; `AGENTS.md`, a symlink to `README.md`, so agents read
  the same guide. (The guide replaced a separate `CLAUDE.md` on 2026-11-02.)
- **Remove when:** never (fork-only).

### D02 — Divergence audit in CI

- **Since:** 2026-10-11
- **Kind:** ci
- **Upstream:** fork-only
- **Files:**
  - `.github/workflows/fork-checks.yml`
  - `.github/workflows/release-notify.yml`
  - `scripts/fork/`
  - `.github/workflows/diagnostics-reminder.yml`
  - `.github/workflows/release-sync.yml`
- **What:** the `fork-checks` workflow runs `scripts/fork/audit_divergence.py` on every push to `dev` and every pull
  request. Every file that differs from the merge base with upstream `dev` must be listed under a divergence, every
  listed path must still differ, a directory entry may only name a directory the fork adds, and every workflow file
  must be in the workflow inventory. Run it locally with `python3 scripts/fork/audit_divergence.py` after
  `git fetch upstream dev` (`--staged` audits the index before committing). Since D15 the workflow also runs the fork's
  plain Go tests on linux/386. `scripts/fork/install_guard.sh` is the boot guard for remote installs, and
  `scripts/fork/merge_losses.py` lists the lines an upstream sync may have lost (see Procedures).
  Three of upstream's workflows run only in `jetkvm/kvm`, by a condition the fork adds: `release-notify` (0.5.11,
  #1814) comments on the issues that a release fixes, `diagnostics-reminder` (0.5.12, #1850) on recovery mode
  reports, and `release-sync` (#1893) registers a pushed `release/*` tag with upstream's update API. The issues and
  the API are upstream's, and the fork's `-fork.<n>` tags would fail the first and the last.
- **Remove when:** never (fork-only).

### D03 — Color signaling matches the HDMI bridge

- **Since:** 2026-10-11
- **Kind:** fix
- **Upstream:** not proposed
- **Files:**
  - `internal/native/cgo/video.c`
- **What:** the stream is tagged with the BT.601 matrix, BT.709 primaries and transfer, limited range, at every
  resolution: in the H.264/H.265 VUI, the V4L2 capture format and the encoder's frame color gamut. Upstream tags
  modes above 576 lines as BT.709 throughout.
- **Why:** the TC358749 bridge converts RGB to BT.601 limited-range YCbCr for the YUV 4:2:2 bus whatever the
  resolution (`tc35874x_set_csi_color_space()`, `MASK_VOUT_COLOR_601_YCBCR_LIMITED`). Measured against a test image,
  decoded colors match the BT.601 matrix within 0.5 code values; decoded as BT.709, they are off by about 8. Only the
  tags change; the conversion is the bridge's.
- **Remove when:** upstream tags the stream by the bridge's conversion.

### D04 — Keyframes on demand

- **Since:** 2026-10-11
- **Kind:** feature
- **Upstream:** partly shipped after 0.5.12 (#2011, #2013): PLI and FIR get a keyframe
- **Files:**
  - `jsonrpc.go`
  - `fork_encoder_rpc.go`
  - `internal/native/cgo/ctrl.c`
  - `internal/native/cgo/ctrl.h`
  - `internal/native/cgo/video.c`
  - `internal/native/cgo/video.h`
  - `internal/native/cgo_linux_arm.go`
  - `internal/native/cgo_other.go`
  - `internal/native/video.go`
- **What:** the encoder sends an IDR frame when a client asks for one, and the fork makes sure that it does.
  - Upstream answers RTCP PLI and FIR itself since #2011, starts a session's video with a keyframe (#2013), and asks
    for at most one in 300 ms (`video_keyframe.go`). The fork uses all of that; its own requester (two a second, only
    for the current session) is gone.
  - The JSON-RPC method `requestKeyframe` (no parameters, returns `null`) goes to upstream's requester, for the
    current session only.
  - The native side (`video_request_keyframe`) verifies each request by watching the encoder output for an IDR, and
    keeps the first path that works: `RK_MPI_VENC_RequestIDR` instant (this rockit build rejects it with
    `0xa0048008`), non-instant (upstream's only path; it returns success even when the encoder ignores it), then a one-frame change of the GOP
    length, which makes MPP resend SPS/PPS with an IDR. The wait runs on the monotonic clock, so a wall-clock step
    (NTP at boot) cannot stretch it, and takes no lock that a stream restart holds.
  - The still refresh (D07) uses the same paths but cannot wait for its own keyframe: a path that is rejected, or
    whose refresh produces no keyframe, moves the shared choice on to the next one.
- **Why:** without it, a decoder that lost a frame shows corruption until the next periodic keyframe: up
  to 60 s away here (D07), 10 s upstream.
- **Remove when:** upstream verifies its keyframe requests and lets a client ask for one.

### D05 — Encoder tuned for desktop content

- **Since:** 2026-10-11
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `internal/native/cgo/ctrl.h`
  - `internal/native/cgo/log.h`
  - `internal/native/cgo/video.c`
  - `internal/native/chan.go`
- **What:**
  - **QP range 18–42** (keyframes up to 40) and **texture-adaptive QP off**: AQ steps and row QP deltas are zeroed,
    so the bitrate target decides quality uniformly.
  - **GOP 4 s** instead of upstream's then 0.5 s (10 s since #2011; D07 raises the fork's to 60 s); keyframes come on
    demand (D04).
  - **Super-frame re-encode** of any frame above 800 KiB (2.5 MiB since D07), below the native frame socket's limit
    in `internal/native/proxy.go` (then 1,036,800 bytes; D07 raises it), which would otherwise end the stream.
  - Env overrides, read once when the native process starts: `JETKVM_VENC_MIN_QP` (8–40), `JETKVM_VENC_MAX_QP`,
    `JETKVM_VENC_GOP_SECONDS` (0.5–60; 0.5–300 since D07) and `JETKVM_VENC_AQ` (0/1). D06 has the table of all of them.
    An invalid value is ignored and logged; an invalid GOP becomes 0.5 s.
  - `log_notice` is always emitted (rendered as info, whatever the native log level), and the encoder's configuration
    lines use it, so the active settings are visible in every log.
- **Why:** upstream never sets rate-control parameters, so Rockchip's defaults apply: a frame-level QP floor of about
  26–28 plus up to +8 on high-texture blocks, which is exactly where text is. Text stayed at QP 32–36 whatever the
  bitrate: 32.5 dB on a test image, against 46.4 dB at the QP 18 floor.
- **Remove when:** upstream configures rate control for desktop content.

### D06 — Runtime encoder control

- **Since:** 2026-10-11
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `cloud.go`
  - `jsonrpc.go`
  - `fork_encoder_rpc.go`
  - `native.go`
  - `internal/native/cgo/ctrl.c`
  - `internal/native/cgo/ctrl.h`
  - `internal/native/cgo/video.c`
  - `internal/native/cgo_linux_arm.go`
  - `internal/native/cgo_other.go`
  - `internal/native/empty.go`
  - `internal/native/encoder_params.go`
  - `internal/native/grpc_clientmethods.go`
  - `internal/native/grpc_servermethods.go`
  - `internal/native/interface.go`
  - `internal/native/proxy.go`
  - `internal/native/video.go`
  - `internal/native/proto/native.proto`
  - `internal/native/proto/native.pb.go`
  - `internal/native/proto/native_grpc.pb.go`
  - `API.md`
  - `approvals_test.go`
- **What:** two JSON-RPC methods let a client tune the encoder while it streams:
  - `getVideoEncoderParams` returns the status object below, with the running channel's frame rate, GOP and
    bitrates while it streams.
  - `setVideoEncoderParams {"params": {...}}` merges a partial update (omitted fields keep their value), validates the
    result as a whole (an invalid one changes nothing) and returns the new status. Fields: `minQp` (8–40), `maxQp`
    (`minQp`–51), `gopSeconds`, `aq`, `maxFps` (0 = source rate, up to 120), `bitrateKbps` and `maxBitrateKbps`
    (100–50,000; 0 = derived from the quality factor, max 1.5× the target).
  - Bitrate, QP and AQ apply to the running channel without a keyframe; frame rate and GOP apply live, and a GOP
    change costs one keyframe (a frame rate change did too, until D18). If a live change fails, the stream restarts
    the way a quality-factor change does (capture and encoder only; EDID and HDMI hot-plug are untouched).
  - `maxFps` drops captured frames evenly before the encoder (`JETKVM_VENC_MAX_FPS`, 0–120, sets its default).
    Rate control keeps the frame rate the channel was created with, and the bitrates are scaled to it: changing it
    live made rockit reprogram the encoder's input stride in pixels instead of bytes (packed YUV 4:2:2), and the
    kernel then dropped every frame (`frame info no equal set drop`) until the stream restarted (fixed in
    `release/0.5.9-fork.3`; before, the video stopped after any quality change between 60 and 30 fps). A scaled
    bitrate above 200,000 kbps takes the restart path instead, which recreates the channel at the new rate.
  - Overrides live in memory only. They reset to the defaults (D05, env included) when the stream stops (the last
    session leaves, or a session pauses it) and when the stream quality factor changes.
  - Overrides belong to the session that set them, and only the current session may set them. The stream keeps
    running across a session handoff, so the main app then restores the defaults it read when the native process
    started; the next client never inherits the previous one's settings. Partial updates are serialised.
  - A change of the stream quality factor drops the overrides and applies live too, as upstream's does since #2011; the
    stream restarts only if that fails. Upstream keeps the capture running for 10 s after the last session (#2013),
    and for VNC viewers: the overrides end with the session, not with the stream.
  - Upstream's API tokens and MCP (0.5.12, #1834) reach every JSON-RPC method that doesn't say otherwise. The methods
    that change the encoder, the browser switch (D16), the host link (D17) and the approvals (D20) have upstream's
    `webui` role, which no token has; the `get…` methods need an admin token. `API.md` is generated from the table
    (`go test -run TestAPIReferenceIsCurrent -update-api-reference .`).
  - Status object: the parameters, plus `sourceFps`, `encodeFps`, `gopFrames`, `effectiveBitrateKbps`,
    `effectiveMaxBitrateKbps`, `codec` and `streaming` (and `captureMaxBytes`, D10).
  - All parameters today, with those that later divergences added (`VideoEncoderParams` in
    `internal/native/encoder_params.go`). A variable sets the default of a field and is read when the native process
    starts; an installed build starts without any.

    | Field            | Variable                  | Default | Range                        | Changed live                |
    | ---------------- | ------------------------- | ------- | ---------------------------- | --------------------------- |
    | `minQp`          | `JETKVM_VENC_MIN_QP`      | 18      | 8–40                         | no keyframe                 |
    | `maxQp`          | `JETKVM_VENC_MAX_QP`      | 42      | `minQp`–51                   | no keyframe                 |
    | `aq`             | `JETKVM_VENC_AQ` (0/1)    | `false` |                              | no keyframe                 |
    | `gopSeconds`     | `JETKVM_VENC_GOP_SECONDS` | 60      | 0.5–300                      | one keyframe                |
    | `maxFps`         | `JETKVM_VENC_MAX_FPS`     | 0       | 0–120, 0 = source rate       | no keyframe since D18       |
    | `bitrateKbps`    |                           | 0       | 100–50,000, 0 = by quality   | no keyframe                 |
    | `maxBitrateKbps` |                           | 0       | 100–50,000, 0 = 1.5× target  | no keyframe                 |
    | `stillQp`        | `JETKVM_VENC_STILL_QP`    | 8       | 1–51, `minQp` or more = off  | no keyframe                 |
    | `autoRefresh`    |                           | `true`  |                              | no keyframe (D13)           |
    | `paceKbps`       |                           | 0       | 100–50,000, 0 = off          | no keyframe (D18)           |
- **Why:** the BlitzKVM app adapts quality to the network (frame rate, bitrate, QP floor) without re-plugging
  HDMI or restarting the stream.
- **Remove when:** upstream offers equivalent runtime control.

### D07 — Still-screen refresh

- **Since:** 2026-10-11
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `webrtc.go`
  - `internal/native/cgo/ctrl.h`
  - `internal/native/cgo/video.c`
  - `internal/native/cgo_linux_arm.go`
  - `internal/native/encoder_params.go`
  - `internal/native/proxy.go`
  - `internal/native/proto/native.proto`
  - `internal/native/proto/native.pb.go`
  - `internal/videosend/packetizer.h`
- **What:** half a second after the screen stops changing, one keyframe at QP `stillQp` (default 8) makes the still
  picture near-lossless; the empty P-frames that follow keep it at no cost.
  - **Detection** reads the encoder's own output, never frame pixels. Each P-frame's cost above the empty-frame
    baseline (the smallest frame of the last one to two seconds, plus 150 bytes) feeds two decaying sums: over about
    3 s, 2,000 bytes mark the picture as changed (typing does, a blinking caret does not); over about 0.1 s, the sum
    tells when the changes have stopped. A frame above an eighth of the per-frame budget (1,500 bytes at least) and
    any other keyframe count as changes.
  - **Refresh:** a whole-frame ROI with absolute QP `stillQp` plus a keyframe request (D04's paths). The keyframe QP
    floor is permanently `stillQp`, since the encoder clamps ROI QPs to the frame type's floor; P-frames keep
    `minQp`. Nothing touches rate-control parameters at runtime (changing them restarts MPP rate control, which costs
    the next moving frames 2–7 dB), except D04's GOP-nudge path where RequestIDR does not work.
  - **Pacing:** refreshes are at least 1.5 s apart. A keyframe within 2 s after a refresh is taken as a receiver
    repairing a loss in it: it does not count as a change, and the interval doubles (up to 16 times, 24 s) until the
    picture changes. A refresh larger than a second of the target bitrate (at least 256 KiB, at most 1.5 MiB) raises
    the QP of the next ones by 6, up to +24, and one below half of that lowers it again, so a slow link does not
    stall behind near-lossless keyframes. A ROI that cannot be set is retried at the refresh interval.
  - **Parameters:** `stillQp` (1–51; at or above `minQp` turns the refresh off) joins D06's parameters and
    `JETKVM_VENC_STILL_QP` the env overrides. The GOP default becomes 60 s (`gopSeconds` up to 300).
  - **Frame size:** the encoder's stream buffer is 2 bytes per pixel of the mode, capped at 6 MiB, which is also the
    native frame socket's limit (`maxFrameSize`; modes up to 2176×1200 fit), and super frames re-encode above
    2.5 MiB: a refresh sets its QP per block, which the re-encode cannot raise.
  - **Loss repair:** 4096 packets are kept to send again instead of 1024 (about 1.2 MB, shorter than a refresh
    keyframe), so a loss early in a large keyframe can still be repaired: in upstream's own video sender
    (`internal/videosend`, #2012), which would also hand a longer frame to pion's slower path, and in pion's NACK
    responder, for the video that goes through TURN.
- **Why:** P-frames never refine a still picture: the encoder skips blocks whose residual is small, at any QP. Measured
  on the BlitzKVM app's maximum level: light text 53.2 → 60.5 dB, colored text 28.1 → 51.5 dB (with the app's
  color reconstruction), a still screen 0.54 → 0.08 Mbit/s.
- **Tried and dropped:** a lower QP floor for P-frames (they never refine a still picture, see above); changing
  rate-control parameters for the refresh (it restarts rate control, 2–7 dB on the next moving frames); reading frame
  pixels on the CPU to detect changes (1.6–4.5 ms per frame through the uncached mapping).
- **Trade-off:** other keyframes may go below `minQp` too. On a still desktop, keyframes from a PLI measured 103 KB
  instead of 87 KB (default parameters) and 165 KB instead of 136 KB (minimum QP 10).
- **Remove when:** upstream refines still screens.

### D08 — No HDMI re-plug when the app restarts

- **Since:** 2026-10-11
- **Kind:** fix
- **Upstream:** not proposed
- **Files:**
  - `native.go`
  - `video.go`
- **What:** each time the native process starts (app start, update, crash recovery), upstream rewrites the EDID
  (`reapplyHostDisplayAdvertisement("native_started")`, since upstream #1476), and every EDID write pulses HDMI
  hot-plug. When the native process (re)starts, the fork reads the bridge's EDID first and skips the write when it
  already matches; a different or missing EDID is still written. Explicit changes (`setEDID`, also with the same
  EDID) always write and re-plug, as upstream does, so re-applying an EDID still makes a host re-detect its display.
- **Why:** a host with several displays rearranges them on every hot-plug. Seen on a Mac mini with a second monitor:
  after an app restart its full-screen spaces moved and the JetKVM's absolute pointer was bound to the other monitor
  until USB re-enumerated. With the fix a restart leaves the host alone; video resumes within 2 s instead of after a
  re-detection of over 10 s.
- **Remove when:** upstream skips unchanged EDID writes.

### D09 — Data channels recover within a second after a network hiccup

- **Since:** 2026-10-11
- **Kind:** fix
- **Upstream:** not proposed
- **Files:**
  - `webrtc.go`
- **What:** the SCTP retransmission timeout is capped at 1 s (`SettingEngine.SetSCTPRTOMax`), pion's minimum RTO.
- **Why:** SCTP carries every data channel (HID, RPC, serial) and retransmits a lost packet after an RTO that doubles
  on every miss, up to 60 s by default. After a network hiccup the video resumes at once, but the data channels stay
  stuck until the backed-off timer fires: keyboard and pointer seem dead for seconds, or minutes after a longer
  outage. Measured with 3.3 s outages: 3.4–3.6 s of extra stall with the default, at most 0.7 s with the cap. The JetKVM
  Desktop app caps its own side the same way (it sends the input).
- **Remove when:** upstream caps the SCTP RTO.

### D10 — Capture buffers for modes up to 4.19 megapixels

- **Since:** 2026-10-11
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `internal/native/cgo/video.c`
  - `internal/native/encoder_params.go`
- **What:** the three capture buffers hold 8 MiB each instead of upstream's 1920×1080×3 bytes, so modes up to 4.19
  megapixels at 2 bytes per pixel (YUYV) capture, e.g. 3008×1268 or 2560×1600. `getVideoEncoderParams` reports the size
  as `captureMaxBytes`. A mode that does not fit logs its size against the buffers' instead of a bare failure.
  Format detection counts the height padded to 16 lines and reports oversized modes as `out_of_range`.
  The driver can report a larger plane in `VIDIOC_QUERYBUF` than in `sizeimage` (3168×1320 needs 8,414,208 bytes).
  Upstream refuses modes above 1920×1080×3 bytes since 0.5.11 and gives the blocks back after a failed setup (#1821).
  The fork's capture loop checks that length too and requests blocks without waiting. If setup fails, it releases
  any blocks it acquired and retries, so a mode change or stop can recover.
- **Why:** the TC358749's driver runs the CSI link at 109.7 Mpx/s for modes of 33 Hz or less (745 Mbit/s a lane above,
  438.75 at or below). A pixel clock just under that rate drains each line about as fast as it arrives, so any width up to
  the bridge's 4000-pixel lines streams, where the fast link stops near 2500 pixels. The BlitzKVM app uses this to
  give a large window its full resolution: 3008×1268 at 25 Hz for a 40" 21:9 display (measured clean, 0 decode errors).
  Upstream's buffers capped those modes at 3.1 megapixels. Video CMA: 42.6 of 48 MiB in use at 3008×1268 (the buffers
  are preallocated, 24.6 MiB idle).
- **Remove when:** upstream sizes the capture buffers for modes above 1080p.

### D11 — Early submit: encoding overlaps the capture

- **Since:** 2026-10-13
- **Kind:** feature
- **Upstream:** shipped its own after 0.5.12 (#2011, #2026); the fork keeps the timing
- **Files:**
  - `internal/native/cgo/video.c`
- **What:** upstream's capture loop (since #2011) hands the encoder the buffer that the capture is still writing, timed
  by a clock it follows from the frames' start times, and encodes a frame again that started later than predicted
  (#2026). The fork dropped its own loop for it on 2026-12-27 (the maintainer's decision) and keeps, on top:
  - **Timing:** the encoder starts at the next frame's start plus the active picture time (height × line time) minus
    the fastest recent encode, plus 2 ms. That is the fastest of either frame type: keyframes encode about 2 ms
    faster than P-frames, and with a 60 s GOP none is among upstream's last 64 frames, so its 1 ms margin would let a
    keyframe read lines that have not arrived. An encoder slower than the scan-out also starts early (2 ms after the
    frame's start); upstream waits for the whole frame there.
  - **Frames left out** by `maxFps` (D06) or the pacing (D18) are decided once per captured frame, at the moment the
    early encode would start.
  - `JETKVM_EARLY_SUBMIT_US` overrides the offset (0 turns the early encode off). `JETKVM_TIMING=1` logs capture, frame
    start → bitstream, handoff, sizes and the encode times and offset every 2 s.
- **Why:** (measured with the fork's own loop, before upstream's) on the RV1106 the encoder takes about as long as a frame (15.2 ms at 2400×1012), and it only started once the
  frame was complete. Measured on a Mac host: frame start → bitstream 31.9 → 19.9 ms at 2400×1012@60 and 10.6 ms at
  1280×720@120; key press → screen 89 → 76 ms, pointer 67 → 50 ms (full screen, 40 samples each). A tear probe (frame
  counters at the top, middle and bottom of a page that changes every frame) found no torn frame in ~2000 frames with a
  keyframe every 0.5 s; tearing starts ~1.3 ms below the automatic offset (P-frames ~2 ms below).
- **Remove when:** upstream times the early encode by frame type.

### D12 — Wheel reports over HID-RPC, and the firmware feature list

- **Since:** 2026-10-13
- **Kind:** feature
- **Upstream:** the wheel: [jetkvm/kvm#1462](https://github.com/jetkvm/kvm/pull/1462) (merged, in 0.5.11); the
  feature list: fork-only
- **Files:**
  - `jsonrpc.go`
  - `fork_features.go`
  - `fork_features_test.go`
- **What:** the `getFirmwareFeatures` RPC lists the fork's protocol additions, so a client uses them only where they
  exist; `hidrpcWheel` says that HID-RPC message 0x04 (wheel step: vertical, then horizontal, one signed byte each)
  goes to the pointer's queue and the wheel report.
  - Since upstream 0.5.11 (#1462) upstream handles 0x04 itself, with the same two bytes, and the fork uses its
    handler; the fork's took a one-byte report (vertical only) too, which no client sends. Upstream also removed the
    JSON-RPC `wheelReport`, so a client of stock 0.5.11 must use 0x04 although it gets no feature list.
- **Why:** wheel steps went over JSON-RPC: each one a goroutine, JSON parsing and a reply on the single core, and no
  order between steps or against pointer moves. Single steps measured the same to the screen on a Mac host (83 ms
  either way, full screen); the gain is order and device CPU while scrolling fast.
- **Remove when:** never for the feature list (the other divergences' clients read it); `hidrpcWheel` stays listed for
  clients that tell fork builds from stock firmware before 0.5.11 by it.

### D13 — Client-driven region refresh

- **Since:** 2026-10-13
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `jsonrpc.go`
  - `fork_encoder_rpc.go`
  - `internal/native/cgo/ctrl.c`
  - `internal/native/cgo/ctrl.h`
  - `internal/native/cgo/video.c`
  - `internal/native/cgo_linux_arm.go`
  - `internal/native/cgo_other.go`
  - `internal/native/empty.go`
  - `internal/native/encoder_params.go`
  - `internal/native/grpc_clientmethods.go`
  - `internal/native/grpc_servermethods.go`
  - `internal/native/interface.go`
  - `internal/native/proxy.go`
  - `internal/native/video.go`
  - `internal/native/proto/native.proto`
  - `internal/native/proto/native.pb.go`
  - `internal/native/proto/native_grpc.pb.go`
  - `internal/native/refresh/`
- **What:** the client decides when and where the picture is refreshed (it diffs decoded frames and knows its input
  timing and the link); the device executes.
  - `refreshRegions {"rects": [{"x", "y", "w", "h"}, ...], "qp": 1–51, "frames": 1–4}` returns `null`; `frames`
    defaults to 2 (omitted or 0). With 1–6 rects, each becomes a forced-intra ROI (indexes 0–5; D07's whole-frame ROI
    keeps 7) at absolute QP `qp`, aligned outward to 16 px and clipped to the frame, for the next `frames` encoded
    frames (frames already in the encoder when the ROIs are set do not count), then turned off (retried every frame if
    that fails). No keyframe; the encoder clamps `qp` to the P-frame floor, `minQp`. Without rects it is a full refresh
    now: D07's refresh (whole-frame ROI at `qp`, keyframe by D04's paths, its size and QP-boost bookkeeping) without its
    quiet and interval gating; the keyframe floor stays the lower of `stillQp` and `minQp`.
  - The encoder output thread applies a request right after a frame came out, when the next one has usually not
    reached the encoder. A request waits while a D07 refresh is in progress; a new one replaces the active one. Only
    the current session may call it, only while the stream runs; invalid parameters, a rect outside the frame and a
    stopped stream are JSON-RPC errors. Each request logs one always-on line:
    `region refresh: 2 rects, 215296 px, qp 8, 2 frames` or `region refresh: full frame, qp 8`.
  - `autoRefresh` (default `true`) joins D06's parameters: `false` keeps the device from starting D07 refreshes
    itself, while its change tracking runs on. It resets with the other overrides when the stream stops or another
    session takes over. The web UI never sets it, so it keeps D07's automatic refresh.
  - `getFirmwareFeatures` (D12) lists `refreshRegions`. The JSON-RPC dispatcher decodes a parameter that is a slice
    of structs from its JSON, as it did for a struct.
- **Why:** big frames block everything behind them on this device: Go's SRTP and the UDP send cost about 0.47 ms of CPU
  per 1200-byte packet, so a keystroke 10–60 ms after a keyframe is delayed by 23–61 ms (p90 +125 ms), and D07 sends a
  near-lossless whole-frame keyframe after every typing pause (250–350 KB, 120–230 ms to send). A forced-intra ROI
  refreshes only what changed: an 880×224 text rect went from 44.3 to 49.3 dB in one 41.5 KB P-frame, the rest
  untouched. Without forced intra it reached 46.0 dB; QP 1 and QP 8 gave the same result at `minQp` 18. Verified on the device (2400×1012, busy desktop page, `minQp` 10): an 880×224 text rect went from 50.2 to 55.3 dB in one 54 KB P-frame, leaving the rest untouched; a full refresh was 355 KB (59.1 dB).
- **Remove when:** upstream lets a client drive the encoder's refreshes.

### D14 — Opus audio with silence suppression

- **Since:** 2026-10-13
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `audio.go`
  - `fork_features.go`
  - `webrtc.go`
  - `webrtc_test.go`
  - `internal/audio/capture.go`
  - `internal/audio/capture_test.go`
  - `internal/audio/opus_cgo.go`
  - `internal/audio/opus_cgo_test.go`
  - `internal/audio/opus_stub.go`
  - `internal/native/cgo/.gitignore`
  - `internal/native/cgo/CMakeLists.txt`
  - `internal/audio/alsa_cgo.go`
  - `internal/audio/mic.go`
  - `microphone.go`
- **What:** the host's USB audio (the UAC1 gadget, 48 kHz stereo) goes out as Opus when the offer has
  `opus/48000/2`, and only while it is not silent.
  - Opus: 48 kHz stereo, 20 ms frames, restricted low delay (CELT only, 5 ms look-ahead), 128 kbit/s VBR,
    complexity 3, signal type music; `fmtp` `minptime=10;useinbandfec=0;stereo=1;sprop-stereo=1`. Offers without
    Opus get G.722, then PCMU, as before. Browsers offer Opus, so the web UI gets it too.
  - Silence suppression for every codec: a frame whose samples all lie within ±2 is neither encoded nor sent. The
    track is a `TrackLocalStaticRTP` with the fork's packetization: the RTP timestamp advances one frame per frame
    read, the marker bit starts each talkspurt, and sequence numbers stay continuous, so receivers see a timestamp
    jump rather than loss (RFC 3551, RFC 7587). A gap longer than ALSA's 80 ms buffer (the host stopped streaming,
    or an overrun) moves the timestamp on by the time that passed and starts a new talkspurt. Upstream 0.5.11 (#1774)
    added a similar step for its sample track (`rtpclock.SilenceGap`, after 100 ms); the fork's packetization keeps
    its own.
  - libopus 1.5.2 (release tarball, SHA-256 pinned) is fetched and built by the native CMake build: static, float
    with `OPUS_FLOAT_APPROX`, `-mcpu=cortex-a7`, NEON detected at run time. It installs `lib/libopus.a` and
    `include/opus/`, which `internal/audio` links on the device (`linux && arm && cgo`); other builds, such as CI's
    host tests and lint, get a stub. Fixed point would need ARMv7 assembly that libopus's CMake build
    does not compile.
  - **Microphone:** one media line carries the speaker and, since 0.5.12 (#1853), the browser's microphone, and a browser
    sends the answer's first codec. Upstream limits the answer to G.722 and PCMU, which its microphone decodes; the
    fork puts Opus first and decodes it there too (libopus, to 16 kHz mono).
  - `getFirmwareFeatures` (D12) lists `opusAudio`.
- **Why:** upstream sends 50 packets a second as long as audio is on, silence included, as G.722 (16 kHz mono) or
  PCMU (8 kHz mono). Measured on the device (Mac host playing into the gadget): 50 packets and about 128 kbit/s a
  second while sound plays, nothing while it is silent or the host is not streaming. The Go app's CPU rises by about
  7 % of the core while sound plays (Opus 3.6–4.1 %, SRTP and the send about 2.9 %, the ALSA read about 1 %) and
  0.1 % while silent. Packets arrived at most about 50 ms behind their timestamps on the LAN.
- **Remove when:** upstream streams Opus and suppresses silence.

### D15 — Security hardening

- **Since:** 2026-10-15
- **Kind:** fix
- **Upstream:** partly shipped in 0.5.12 and after it (see the last item)
- **Files:**
  - `web.go`
  - `web_tls.go`
  - `ratelimit.go`
  - `local_auth_timeout.go`
  - `hidrpc.go`
  - `jsonrpc.go`
  - `terminal.go`
  - `internal/hidrpc/message.go`
  - `internal/hidrpc/message_test.go`
  - `internal/native/cgo/log.h`
  - `internal/websecure/selfsign.go`
  - `internal/websecure/selfsign_test.go`
  - `internal/websecure/store.go`
  - `pkg/nmlite/hostname.go`
  - `go.mod`
  - `go.sum`
  - `Dockerfile.build`
  - `.github/workflows/build.yml`
  - `.github/workflows/fork-checks.yml`
- **What:** a client can no longer crash the app or fill the device's storage with malformed input, guess the password
  in parallel, or find keystrokes in a log.
  - The session token is compared in constant time.
  - **Password checks** run one at a time: the limit is checked before and recorded after bcrypt, so parallel
    attempts all passed it. Upstream 0.5.11 (#1773) gave the login, the Basic auth of `/metrics` and of `/developer/`
    one rate-limited check (`checkPassword` in `ratelimit.go`), which the fork serialises. The fork also counts
    changing or turning off the password against that limit (`passwordAccepted`); upstream leaves them out, so that a
    session's mistyped old password can't lock its address out of the login.
  - **Keystrokes out of logs:** HID-RPC bytes, i.e. keystrokes and pasted text, are logged at debug level only. Upstream
    still writes them with every message that takes over 200 ms (so with pastes) and with one it can't parse.
  - **Self-signed TLS** (`internal/websecure`): a certificate is minted per TLS server name a client sends, before
    any authentication. Handshakes read the store's map while another wrote it (a fatal concurrent map access: a few
    parallel handshakes with new names ended the app) and could mint two CAs; the store's lock now covers it. After 32
    certificates, a new name a client chose gets the default domain's certificate instead of a new one on disk; the
    default domain, the address the connection reached and the device's own host name, FQDN and mDNS name are always
    minted, and so is the replacement of an expired certificate (#2046).
  - **HID-RPC:** the keypress, keyboard, mouse, macro and macro-state reports check their length (a short one
    panicked, and a panic in a HID queue ends the app); the macro's length check is computed in 64 bits: with the
    device's 32-bit `int`, a step count of 954437177 passed it for a one-byte body and the parser panicked
    (`makeslice: cap out of range`). A panic while handling a message is logged and the message dropped. The
    `fork-checks` workflow runs the fork's plain Go tests on linux/386 for the 32-bit cases.
  - **Terminal:** the `terminal` channel's root shell runs only in developer mode. The web UI opens the channel with
    every session but shows the terminal only in developer mode, while the device started a shell for every session.
    The shell starts when the channel opens in developer mode, else with the first message once it is on (with the
    last window size the client sent), and ends when developer mode is turned off. This narrows what a session starts
    by default; it is not an access boundary, since a session can turn developer mode on.
  - **Native logs:** messages are formatted with `snprintf`, truncated at the 1 KiB buffer instead of overflowing it.
  - **Known vulnerabilities:** builds use Go 1.26.12 (upstream 1.26.10), `golang.org/x/net` 0.64.0 and
    `github.com/pkg/sftp` 1.13.13 (upstream 0.60.0 and 1.13.9). `govulncheck` found seven vulnerabilities that the
    app's code reaches with upstream's versions (GO-2026-6859, 7037, 7039, 7049, 7051, 7052, 7077), some of them in
    the web server before any login. `golang.org/x/crypto` stays at upstream's 0.57.0 (a `replace`): from 0.60.0 on,
    which `x/net` asks for, NetBird's code panics as the app starts. The fork raises a dependency only for such a finding; everything else stays at
    upstream's version. Remove when upstream has these versions or later.
  - **Now upstream's** (the fork's versions, `internal/redact` and most of `internal/webguard`, were removed on
    2026-12-27): requests and WebSockets from other origins (#1886; it compares `Origin` with `Host` only, so an HTTPS
    proxy must pass the browser's `Host` on), names the device answers to without a password (#1934: its own, its DHCP
    lease's, Tailscale's and NetBird's, and those in Settings › Password and HTTPS; any other gets a 421. The fork had
    let every `.lan`, `.home` or `.internal` name through, and those of an uploaded certificate), the
    `SameSite=Strict` cookie, RPC parameters and the MQTT password (#1841), cloud registration (#1885), Pion DTLS
    3.1.16 (#1949).
- **Why:** the device holds a keyboard, a mouse and a screen of the host: whoever drives a session controls that
  computer, and the device has to stay up to be of use.
- **Remove when:** each item when upstream ships an equivalent.

### D16 — Browser access switch

- **Since:** 2026-10-15
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `browser_access.go`
  - `web.go`
  - `jsonrpc.go`
  - `web_guard_test.go`
  - `internal/webguard/`
- **What:** a client can turn browser access off. The device's HTTP and HTTPS servers then answer every request
  from a web browser with a 403 that says why, so only native clients such as BlitzKVM reach the device; BlitzKVM's
  JetKVM Setup offers the switch.
  - **API:** JSON-RPC `getBrowserAccessState` and `setBrowserAccessState` (`{"enabled": bool}`), listed as
    `browserAccess` by `getFirmwareFeatures`. The web UI does not show it.
  - **Browsers:** a request with `Origin` or `Sec-Fetch-Site`, or whose `User-Agent` starts with `Mozilla/` (every
    browser's, and all a navigation over plain HTTP carries). Native clients send none of them (the BlitzKVM engine,
    URLSession, curl). Firefox lets a page set its own `User-Agent` for requests to its own origin, but no page can
    drop `Origin`, which every WebSocket handshake and POST carries: what starts a session or changes state is always
    refused.
  - **State:** the flag file `/userdata/jetkvm/browser-access.off`, read with every browser request, so removing it
    over SSH takes effect at once. It is not a configuration key: stock firmware ignores it, so going back to it turns
    browser access on again, and a factory reset removes it. Sessions already running stay; the cloud's sessions
    (`app.jetkvm.com`) do not go through the device's web servers and are not affected.
  - **Not** upstream's "Local network access" (after 0.5.12, #1935), which closes the web servers to the whole local
    network, native clients included, and leaves Tailscale, WireGuard, NetBird and the cloud. The two are independent.
- **Why:** the web UI is how other sites reach the device through the user's browser (cross-site requests, DNS
  rebinding, a malicious extension). Someone who only uses a native client can take that surface away.
- **Remove when:** upstream ships an equivalent switch.

### D17 — Host link

- **Since:** 2026-10-15
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `host_link.go`
  - `internal/hostlink/`
  - `internal/usbgadget/network.go`
  - `internal/usbgadget/network_test.go`
  - `internal/usbgadget/config.go`
  - `internal/usbgadget/external_function.go`
  - `internal/usbgadget/usbgadget.go`
  - `usb.go`
  - `jsonrpc.go`
  - `webrtc.go`
  - `main.go`
  - `go.mod`
  - `.github/workflows/fork-checks.yml`
  - `internal/usbgadget/layout.go`
- **What:** an opt-in USB network link to the computer that a client uses to reach the computer's SSH server; BlitzKVM
  syncs a Mac's clipboard over it with nothing installed on the Mac but a key (Remote Login on).
  - **Gadget:** a CDC-NCM function (`ncm.usb0`, after the existing functions), which macOS, Windows and Linux drive
    with their own drivers. Every JetKVM uses the same locally administered MACs, `02:4a:4b:00:00:01` (device) and
    `02:4a:4b:00:00:02` (computer): each link is point-to-point, and the computer keeps a stable source address to
    restrict a key to (`from="fe80::4a:4bff:fe00:1%*"`).
  - **Endpoints:** the controller has 9 IN endpoints, of which 6 and 8 lose data after a re-enumeration. Upstream's
    planner (after 0.5.12, `layout.go`) orders the functions so that nothing that matters gets one of those; the link
    takes part in it with two IN endpoints that both matter (a computer brings the link up on the notification). For
    the link the planner may also go before mass storage: with the standard devices and sound on, the link gets 4 and
    5, sound's idle endpoint 6 and mass storage 7. (Until `release/0.5.11-fork.2` the link's data went over 6.)
  - **What doesn't fit** is left out of the gadget, never the keyboard, the mice or mass storage: first the camera, then
    the microphone (both on by default on a new KVM since #1956; an update leaves them off), then the link's
    notification endpoint may be one that loses data (sound off, or the serial console on), last OS Services. The web
    UI's own check doesn't know the link, so it may show a camera as on that the gadget leaves out.
    For OS Services, turning the link on or off is a restart of the KVM's USB device, like upstream's device changes.
  - **Isolation:** the kernel never configures an address on the interface: its IPv6 is off there, and its IPv4
    answers no ARP (`IFF_NOARP`, `arp_ignore=8`) and accepts no packet (`rp_filter=1`: with no address or route on
    the interface, every packet fails the check). None of the device's services (web servers, SSH, mDNS) is
    reachable from the computer. Upstream's NetBird client loosens that filter on every interface while it runs, so the
    supervisor sets it back within 5 s (`Isolate`). `internal/hostlink` runs its own IPv6 and TCP stack (gVisor's
    netstack, the version upstream's Tailscale client needs) on the interface's frames through a
    packet socket. The stack listens on port 4022 for the computer's report and port 4023 for its approval daemon
    (D20). gVisor's `fdbased`
    link endpoint fails every multi-buffer packet with `EMSGSIZE` on 32-bit ARM, so the frames go through a channel
    endpoint instead.
  - **On the computer** the link is one more network card (`cdc_ncm` on Linux). It has no DHCP server and no route, so an
    operating system's installer must use the real card; without a cable in that one, it may offer the link first.
  - **Discovery:** the computer's link-local address comes from a ping to all nodes and an mDNS query (answered even
    with the macOS firewall's stealth mode on); duplicate address detection is off.
  - **API:** JSON-RPC `getHostLinkState` (`{"probe": bool}`: with probe it also tries the SSH server) returns
    `enabled`, `running`, `deviceAddress`, `hostAddress`, `ssh`, `report` and `error`; `setHostLinkState`
    (`{"enabled": bool}`) re-enumerates the computer's USB devices once. Listed as `hostLink` by
    `getFirmwareFeatures`.
  - **SSH channel:** a data channel labelled `hostlink-ssh` carries the TCP stream to the computer's port 22, with
    backpressure both ways; it closes within seconds when the computer can't be reached. The client speaks SSH end
    to end, so the device never sees the key or the clipboard.
  - **Report:** port 4022 on the device takes `user=` and `name=` lines (1 KiB at most, one connection at a time)
    from the installer a client types on the computer, so the client learns the account name to log in as. The
    device keeps the last report in memory and doesn't log its contents.
  - **State:** the flag file `/userdata/jetkvm/host-link.on`; a supervisor starts, restarts (on a recreated
    interface, or when the packet socket fails) and stops the stack every 5 s to match it. A gadget change that fails
    puts the flag back. `Devices.Network` follows the flag and is never saved.
- **Why:** a KVM sees the computer's screen and types on it, but can't copy text off it. With the link, a client
  reaches the computer's own SSH server even when the computer is on no network the client can reach.
- **Remove when:** never (fork-only).

### D18 — Frame pacing, and frame rate changes without a keyframe

- **Since:** 2026-10-18
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `fork_features.go`
  - `internal/native/cgo/ctrl.h`
  - `internal/native/cgo/video.c`
  - `internal/native/cgo_linux_arm.go`
  - `internal/native/encoder_params.go`
  - `internal/native/encoder_params_test.go`
  - `internal/native/proto/native.proto`
  - `internal/native/proto/native.pb.go`
  - `internal/native/proto/native_grpc.pb.go`
- **What:**
  - **Pacing:** `paceKbps` (0 = off, the default; else 100–50,000) joins D06's parameters. Each encoded frame's bytes
    go into a bucket that drains at that rate; while it holds more than 40 ms of it, the capture loop leaves the next
    due frame out, before the encoder, so no reference is lost and the next frame carries the change. A frame left out
    spends its `maxFps` turn, so no burst follows. Small frames (a key's echo, the pointer) go out at the full rate; a
    run of large ones (scrolling, a keyframe, a still refresh) thins out to the rate instead of queueing in the send
    path, where every frame behind it waited as long and arrived stale.
  - **GOP:** counted in the channel's frames (its rate control's frame rate, fixed per channel) instead of the encoded
    ones. A GOP length change makes MPP send an IDR, so every `maxFps` change used to cost a keyframe, and the still
    refresh half a second later; now only a `gopSeconds` change does. At a lower `maxFps` the GOP lasts longer in
    seconds (60 s at 30 of 60 fps: 120 s); clients ask for keyframes when they need one.
  - Listed as `framePacing` by `getFirmwareFeatures`.
- **Why:** over a slow link, or Tailscale on the device, a burst of large frames held every frame behind it, and the
  BlitzKVM app's quality changes (frame rate steps) sent keyframes into links that were already congested. Measured
  on the maintainer's device: four `maxFps` changes on a still screen sent four keyframe pairs before, none after.
- **Remove when:** upstream paces frames by a byte budget and keeps the GOP across frame rate changes.

### D19 — STUN servers from a local client

- **Since:** 2026-10-18
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `webrtc.go`
  - `fork_features.go`
  - `stun_servers.go`
  - `stun_servers_test.go`
  - `go.mod`
- **What:** a session request on the device's own signaling socket may name STUN servers in `iceServers`, as the
  cloud's requests do: up to 4 `stun:` URLs that pion parses (one it rejected would fail the session), 256 bytes each
  at most. Anything else is ignored: TURN (it relays, and takes credentials), and `stuns:`, which this pion doesn't
  gather over TLS. The device then also offers its public address
  (server-reflexive candidates). Listed as `stunServers` by `getFirmwareFeatures`. A request that names none gets
  what upstream gives a local session: no STUN servers. Since upstream 0.5.11 (#1807) a local session reached through
  an IPv4 address that isn't the device's own (1:1 NAT) also gets a server-reflexive candidate with that address; the
  rule appends, so pion still gathers from the STUN servers.
- **Why:** with Tailscale on the device, the device's single core encrypts every packet of a session over the
  tailnet (about 1.1 ms of CPU each), which caps the picture near 2.5 Mbit/s, and Tailscale may relay it through
  DERP besides. When BlitzKVM reaches the device that way, it names public STUN servers so ICE can find a direct UDP
  path; the session stays on the tunnel where none works.
- **Remove when:** upstream lets local clients name STUN servers.

### D20 — Approval broker

- **Since:** 2026-11-01
- **Kind:** feature
- **Upstream:** fork-only
- **Files:**
  - `approvals.go`
  - `approvals_test.go`
  - `third_party/blitzkvm-approval/`
  - `scripts/fork/sync_approval.sh`
  - `internal/hostlink/hostlink.go`
  - `internal/hostlink/hostlink_test.go`
  - `internal/native/cgo/video.c`
  - `internal/native/cgo/ctrl.c`
  - `internal/native/cgo/ctrl.h`
  - `internal/native/video.go`
  - `internal/native/interface.go`
  - `internal/native/cgo_linux_arm.go`
  - `internal/native/cgo_other.go`
  - `internal/native/empty.go`
  - `internal/native/proxy.go`
  - `internal/native/grpc_clientmethods.go`
  - `internal/native/grpc_servermethods.go`
  - `internal/native/proto/native.proto`
  - `internal/native/proto/native.pb.go`
  - `internal/native/proto/native_grpc.pb.go`
  - `internal/usbgadget/config.go`
  - `internal/usbgadget/hid_keyboard.go`
  - `internal/usbgadget/hid_keyboard_secret_test.go`
  - `internal/usbgadget/utils.go`
  - `internal/logging/logger.go`
  - `host_link.go`
  - `usb.go`
  - `jsonrpc.go`
  - `web.go`
  - `main.go`
  - `go.mod`
  - `Dockerfile.build`
  - `scripts/build_utils.sh`
  - `.github/workflows/fork-checks.yml`
- **What:** BlitzKVM's remote approvals. A request on the computer (sudo, a 1Password CLI access prompt, a password
  dialog, the lock screen, an agent's `blitzkvm-remote confirm`) reaches the owner's iPhone and Macs, who approve it
  with Face ID or Touch ID; for screen requests the device then clicks or types on the computer. The protocol is
  BlitzKVM's `approval/PROTOCOL.md`; its broker (`approval/broker`, MIT) is copied into
  `third_party/blitzkvm-approval` by `scripts/fork/sync_approval.sh` and replaced in `go.mod`, so the emulator and the
  device run the same code; `SOURCE` there names the BlitzKVM commit, and CI checks the copy against it.
  - **Trust:** a roster signed by an owner's Secure Enclave key lists the approvers, the targets (the computer's
    root daemon key) and the relay. The first roster arrives through `setApprovalsEnabled` on an authenticated,
    identity-pinned session; later ones only signed by an owner of the current one, with a higher sequence number
    (a roster stored for another broker key is ignored).
    Every request is signed by the computer's daemon and the broker, every decision by an approver; the computer's
    daemon checks decisions itself, so a compromised device can't approve sudo.
  - **Link:** the host link's stack (D17) listens on port 4023 for the computer's daemon (4 connections at a time,
    each authenticated by the roster's target key within the first message). The stack serves nothing else; the
    device's own services stay unreachable from the computer.
  - **Approvers:** `GET /approvals/v1/ws` (no cookie: approvers authenticate with their keys inside the protocol;
    requests with an `Origin` header, that is browsers, get 403; 16 sockets at most, new ones at 2 a second with a
    burst of 8, since each may cost an HPKE open), and outbound to the roster's relay (a Cloudflare Worker that only
    sees sealed boxes). Every message to and from an approver is sealed with HPKE. The broker sends a pending request
    again to the roster's iPhones every 10 s (1Password) or 20 s (others) until it's answered, and a quiet push once
    it ends. If an approved action fails or is cancelled, a second quiet push corrects the notification.
  - **Screen:** with each request the broker sends one picture of the computer's screen, signed with its key
    (`VideoGrabFrame`: the capture loop copies the next frame it dequeues, between `DQBUF` and `QBUF`, from the
    dma-buf it maps for that, 2x2-averaged down to at most 640x480 YUYV; the app makes it a full-range JPEG of at most
    64 KiB). The wait uses the monotonic clock. With no session, VNC viewer or screenshot the app
    starts the shared capture and encoder for that grab alone and lets go of them again the way upstream does, which
    re-arms the sleep timer; a session's pause (virtual media) is kept. The grab logs its size and time (`grab: …`). One grab at a time;
    a request that comes while one runs goes without, and so does one while OS Services' video owns the display
    (upstream 0.5.11, #1769), which keeps the hardware capture stopped: no capture is started for it.
  - **Keyboard and pointer:** for an approved screen request the computer's daemon sends steps (a click as a fraction
    of the display; Return, Escape, Tab, Backspace, Shift, Caps Lock; the approval's password with the key map of the
    computer's input source, once). From the approval of a screen request until it ends (`Hold`), the session's
    keyboard and pointer reports are dropped, between steps and characters too; keys the session held go up first
    and their auto-release timers stop, and afterwards the session learns the keyboard's state. Key states aren't
    sent to the session meanwhile (or answered by `getKeyDownState`), and `KeyboardReportSecret` writes reports
    without logging keys (not even a failed write's trace) and outside upstream's timing log (0.5.11,
    `GET /webrtc/stats?timing=`), which any session can start and read. Session reports take a read lock around that check, so
    none in flight lands mid-typing. Caps Lock is turned off before characters are typed. A secret is typed a
    character at a time; the daemon can abort between characters and learns how many were typed. Upstream's
    Wake, which taps Shift since #1996, leaves the tap out meanwhile, and so do its MCP tools, VNC and typed
    text, which use the session's functions. Any failed key
    write counts, also a transient one, and a click needs the absolute pointer on (USB devices).
  - **Agents:** upstream's API tokens and MCP (0.5.12) can hold a computer's keyboard and pointer, but can't turn
    approvals on or off or change the link they use (D06). An agent with a control token can still click a prompt on the
    screen itself, as anyone with a session can.
  - **HPKE** comes from Go's standard library (`crypto/hpke`, Go 1.26) since 2026-12-27: upstream's NetBird client
    replaces `circl`, which the broker used, with a fork of it from 2023. The protocol's test vectors are unchanged.
  - **API:** `getApprovalsState` (broker identity, roster sequence, approvers, the connected target, pending count,
    recent events without secrets) and `setApprovalsEnabled` (`{"enabled": bool, "roster": envelope}`; on needs the
    host link on). `setHostLinkState` refuses to turn the link off while approvals are on. Listed as `approvals` by
    `getFirmwareFeatures`. The broker takes requests only once the device's clock is synced.
  - **State:** `/userdata/jetkvm/approvals/` holds the broker's keys (`broker.key`) and the roster (`roster.json`),
    written atomically (the directory synced after the rename); approvals are on while a roster is there.
    `getFirmwareFeatures` lists `approvals` only once the broker has started. A factory reset removes the directory
    and D17's host-link flag. If the link listener's accept loop ends, the supervisor listens again.
  - **Log:** the `approvals` logger defaults to Info (the firmware's default is Warn), so the broker's timeline, one
    line per step of a request and never a secret or a key, reaches `/userdata/jetkvm/last.log`. A Caps Lock stroke
    from the computer's daemon is held 150 ms like the firmware's own (a Mac ignores a 25 ms tap, and the password
    was then refused as "Caps Lock is on").
- **Why:** the computer's own prompts (1Password, sudo, macOS) accept only its Touch ID, an Apple Watch or a
  password; on a computer reached through the KVM none of them is at hand. The broker turns an approval on the
  owner's phone or Mac into the click or the typed password the prompt needs, or into a signed approval sudo checks.
- **Remove when:** never (fork-only).

### D21 — No automatic updates

- **Since:** 2026-11-02
- **Kind:** feature
- **Upstream:** fork-only
- **Files:**
  - `main.go`
  - `fork_features.go`
- **What:** a fork build never updates itself, whatever the Auto Update setting says.
  - The auto-update loop ends at start-up and logs `auto-update off: fork builds update only by hand (FORK.md D21)`.
    The loop is upstream's; only its first lines are the fork's (`forkAutoUpdate` in `fork_features.go`).
  - Updates someone asks for still run: the web UI's update page (`tryUpdate`, `tryUpdateComponents`) and MQTT's
    install command. Checking for updates (`getUpdateStatus`, MQTT's update entity) is unchanged.
  - The setting keeps its saved value: the web UI still shows and saves it (the fork doesn't change the UI), and stock
    firmware honors it again after a rollback.
  - Upstream skips its rollout stages for an update that someone asks for (#1917), so Check for Updates in the web UI
    offers upstream's newest release at once.
  - System (rootfs) updates no longer install by themselves either; a manual update brings them, with upstream's app.
  - OS Services (upstream 0.5.11, off by default) updates the OS Services app on the computer by itself while the
    setting is on; that is the computer's software, not the device's, and stays as upstream has it.
  - Listed as `noAutoUpdate` by `getFirmwareFeatures`.
- **Why:** fork builds carry upstream's version, so with auto-update on (the default) the device installed the next
  upstream release over the fork: upstream's 0.5.10 (published 2026-11-02) replaced `release/0.5.9-fork.11` on the
  maintainer's device the day it was installed, and BlitzKVM lost the fork's video tuning, audio and approvals until
  someone reinstalled it. Upstream's changes reach the fork through an upstream sync instead.
- **Remove when:** never (fork-only).

### D22 — Ready for other hardware

- **Since:** 2026-12-28
- **Kind:** refactor
- **Upstream:** fork-only
- **Files:**
  - `PORTING.md`
  - `fork_encoder_rpc.go`
  - `fork_features.go`
  - `fork_features_test.go`
  - `jsonrpc.go`
  - `webrtc.go`
  - `webrtc_test.go`
  - `internal/audio/opus_cgo.go`
  - `internal/audio/opus_stub.go`
  - `internal/native/encoder_control_arm.go`
  - `internal/native/encoder_control_other.go`
  - `internal/native/encoder_params_test.go`
  - `.github/workflows/fork-checks.yml`
- **What:** groundwork for running on KVM hardware other than the JetKVM, which stays the only supported device. A
  JetKVM behaves exactly as before.
  - [PORTING.md](PORTING.md) is the contract a port has to meet and what is known about the NanoKVM Pro.
  - `getFirmwareFeatures` is a table (`fork_features.go`) and lists what the build can do: a build without the encoder
    backend (`HasEncoderControl`) leaves out `refreshRegions` and `framePacing`, one without libopus (`HasOpus`)
    `opusAudio`, negotiates the client's next codec, and turns the audio line off (`inactive`) when an offer has only Opus. The JetKVM's build has both.
  - The fork's RPC methods moved, unchanged, out of `jsonrpc.go`, which upstream changes often, into
    `fork_encoder_rpc.go` and `fork_features.go`; the rows in `rpcHandlers` stay.
  - `fork-checks` builds, vets and tests the app on linux/arm64, the NanoKVM Pro's architecture.
- **Why:** a client must be able to trust the feature list on any board, and the fork should not have to be untangled
  from one board later.
- **Remove when:** never (fork-only).

### D23 — API and MCP additions for setting up a computer

- **Since:** 2026-12-29
- **Kind:** feature
- **Upstream:** not proposed. Related: jetkvm/kvm#1915 asks for tools that hold a key down, jetkvm/kvm#1913 for input
  tools without a screenshot (both open)
- **Files:**
  - `fork_api.go`
  - `fork_api_test.go`
  - `api_access.go`
  - `api_mcp.go`
  - `hidrpc.go`
  - `internal/native/grpc_clientmethods.go`
  - `internal/native/proxy.go`
  - `internal/native/video.go`
  - `internal/imagedownload/imagedownload.go`
  - `internal/imagedownload/imagedownload_test.go`
  - `jsonrpc.go`
  - `os_services.go`
  - `storage_download.go`
  - `video.go`
  - `API.md`
- **What:** what an agent or script lacked while it installed Proxmox on a PC through `/api/mcp` and `/api/rpc`.
  `API.md` describes the use (**Set up a computer**).
  - `type_text` takes `layout` and `system` for one call; the settings stay as they are.
  - `press_key` takes `seconds` (1–30): about five presses a second, on through the USB resets of a computer that
    starts. It stops like all of a token's input (a person's input or control, a revoked token) and when the client
    closes the request; the web UI hears of it every 5 s, since it hides Take control 20 s after the last activity. The result
    counts attempts: a report that times out gives no error. `repeat` takes 50 presses in 3.5 s, and the screenshot
    after them may wait over 8 s without a signal: together they miss the BIOS' moment.
  - A key that a person presses in a native client, or in a web UI that doesn't show the token, now stops what a token
    types at once. Upstream recorded that key only after it got the lock that the typing holds to its end, so 2000
    characters of `type_text` ran on in front of it (`hidrpc.go`). What stops still sends a last release, as
    upstream does, so no key stays down after a lost report; a key that a person pressed over VNC or JSON-RPC in that
    fifth of a second goes with it.
  - `type_text`, `paste_text` and `press_key` with `repeat` stop when the client closes the request, as `press_key` with
    `seconds` does. Upstream typed on to the end, up to 2000 characters, into whatever the agent did next.
  - An MCP tool refuses arguments it doesn't have, by name and before it sends input (`{"key": "down"}` was "keys must
    name a key", and a misspelled `layout` would type other characters). A tool without arguments still takes any,
    since some clients send a filler.
  - `getUptime` (View): seconds since the device and the app started, `device` and `app`.
  - `getVideoState` has `captureAsleep`: `true` while the capture chip sleeps (a minute after the last viewer, by
    default), and absent if that can't be read. During the Proxmox installation, `ready` stayed `true` for at least
    49 s after the computer was off, until a screenshot. The call doesn't wake the chip, or a View token that polls
    would keep it awake. With a viewer it is `false` without asking the native process, whose lock a starting video
    may hold for a second; otherwise that question has a limit of 3 s. The `videoInputState` event doesn't have the
    field. A state that anyone may poll also needed two locks that upstream leaves out: around the copy of the video
    state, and where a restarted native process gets its client (`proxy.go`).
  - `startStorageDownload` takes `sha256`: the download fails for a file with another hash, before the file gets its
    name. `getStorageDownloadState` has `sha256` only after a check, so a client can tell that the firmware did one.
- **Left out on purpose:** `deleteStorageFile` for Control tokens (it deletes the owner's images for good, and "its own
  downloads" would need a record that survives the restarts of the JetKVM), and an HDMI re-plug method (D08 avoids
  re-plugs; an Admin token can force one with `setEDID` and the current EDID).
- **Remove when:** each item when upstream ships an equivalent.

### D24 — Proof before the token

- **Since:** 2026-12-29
- **Kind:** feature
- **Upstream:** not proposed
- **Files:**
  - `api_proof.go`
  - `api_proof_test.go`
  - `fork_features.go`
  - `fork_features_test.go`
  - `web.go`
  - `API.md`
- **What:** `POST /api/proof` takes the ID of an API token and a nonce of 32 bytes, and answers with an HMAC-SHA256
  under the token's hash, which the device stores anyway. A client compares it and sends the token only then.
  `getFirmwareFeatures` lists it as `tokenProof`. It needs no login, answers only for a token that works (401 and 403
  as the API does), and doesn't count as a use of the token.
- **Why:** BlitzKVM's agent bridge falls back from the tailnet to the LAN address. On another network, that private
  address belongs to someone else's device, which plain HTTP would hand the token.
- **Limits:** someone who relays the traffic to the real device on the same network still gets the token, as with
  every plain HTTP call. The hash is no credential: knowing it (from the configuration file) lets a device pose as
  this one, not use the API.
- **Remove when:** upstream ships an equivalent, or serves HTTPS with a certificate clients can pin by default.

## Repository settings

Settings that live in GitHub rather than in files:

- GitHub Actions are enabled, for upstream's `build` and `lint` workflows and the fork's `fork-checks`.
- Merge methods: squash for fork changes, merge commits for upstream syncs.

### Workflow inventory

Every file in `.github/workflows/` must be listed here (the divergence audit enforces it), so a workflow added by an
upstream sync cannot start running in this fork unnoticed.

| Workflow             | Origin     | State in this fork                      |
| -------------------- | ---------- | --------------------------------------- |
| `build.yml`          | upstream   | enabled                                 |
| `lint.yml`           | upstream   | enabled                                 |
| `release-notify.yml` | upstream   | its job runs only in `jetkvm/kvm` (D02) |
| `release-sync.yml`   | upstream   | its job runs only in `jetkvm/kvm` (D02) |
| `diagnostics-reminder.yml` | upstream | its job runs only in `jetkvm/kvm` (D02) |
| `fork-checks.yml`    | fork (D02) | enabled                                 |

## Releases

| Fork tag               | Upstream base                                         | `jetkvm_app` SHA-256                                               | Divergences | Notes                                                                                     |
| ---------------------- | ----------------------------------------------------- | ------------------------------------------------------------------ | ----------- | ----------------------------------------------------------------------------------------- |
| `release/0.5.9-fork.1` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `578ed5f58523cd5a5d40833061b093104edbe9ba48f4075767c69985c59b453e` | D01–D08     | First release, of `8f7e586`; 31,534,728 bytes; installed on the maintainer's device 2026-10-11 |
| `release/0.5.9-fork.2` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `a6d3fbf7d2cba58261c066d70ad5fb2b2b6c6d75834185f755decc8106849488` | D01–D09     | Adds D09 (SCTP RTO cap), of `6120af0`; 31,534,728 bytes; installed on the maintainer's device 2026-10-11 |
| `release/0.5.9-fork.3` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `88dbed94a6fd1c185e7adcaa47da94d23a42151503ebaeded39aab7d0b6fd7a1` | D01–D09     | D06 live frame-rate fix (#11) and review fixes for D04, D06–D08 (#12), of `5fc9be5`; 31,547,016 bytes; installed on the maintainer's device 2026-10-11 |
| `release/0.5.9-fork.4` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `9052cccccf3dd4355a4292728574f8d2ef21a1e2596d27dbce9923acfdc05d65` | D01–D10     | Adds D10 (capture buffers for modes up to 4.19 megapixels, #14), of `4a68d63`; 31,547,016 bytes; installed on the maintainer's device 2026-10-11 |
| `release/0.5.9-fork.5` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `0d2305b38e21597200b09cbd1c8ef63f557dbd9916c7726040737ac7c857e091` | D01–D13     | Adds D11 (early submit), D12 (wheel over HID-RPC, getFirmwareFeatures) and D13 (client-driven region refresh), of `e215918` (the binary reports `1dbe52c`, its hash before the 2026-10-13 author-email rewrite); 31,575,784 bytes; installed on the maintainer's device 2026-10-13 |
| `release/0.5.9-fork.6` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `67f2a0f10cb632d9e1509846277d20bd7bc81be73561e97cd91724868e68f3ce` | D01–D14     | Adds D14 (Opus audio with silence suppression), of `b8cdccf` (the binary reports `2575f88`, its hash before the 2026-10-13 author-email rewrite); 31,993,648 bytes; installed on the maintainer's device 2026-10-13 |
| `release/0.5.9-fork.7` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `0e401f32b645b59f78ff87064bf57b56472e321365a8d7aa1792f40443a4e6b9` | D01–D16     | Adds D15 (security hardening) and D16 (browser access switch), #16, of `b577d91`; 32,022,560 bytes; tested on the maintainer's device 2026-10-15, not installed |
| `release/0.5.9-fork.8` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `663c28be2ef170d732824570f1449dab5ebb3ff8a7022b930d543ae05978e9b8` | D01–D17     | Adds D17 (host link), of `ab02b13`; 35,253,096 bytes; installed on the maintainer's device 2026-10-15 |
| `release/0.5.9-fork.9` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `7ac763ebd33f67b0c37fcc7dd28888916a88680c4db7b8be48a3a1dbc9706660` | D01–D19     | Adds D18 (frame pacing, frame rate changes without a keyframe) and D19 (STUN servers from a local client), of `9f30d24`; 35,257,208 bytes; installed on the maintainer's device 2026-10-18, over Tailscale with the boot guard |
| `release/0.5.9-fork.10` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `5043c605948e7ae3ab3767febb360b3d264c0089acc80eed35feca869216cecb` | D01–D20     | Adds D20 (approval broker for BlitzKVM's remote approvals, BlitzKVM `7443f1f`), of `84ed6ba`; 35,762,392 bytes; installed on the maintainer's device 2026-11-02 with the boot guard |
| `release/0.5.9-fork.11` | `8f6c300` (`release/0.5.9` plus upstream `dev` to #1693) | `8f105e7c7d9b1fcccf9b5b7d2f406312aa0bfb64d3535ff1516f0785f0b1b2b1` | D01–D20     | D20: a picture of the screen with each approval request (`VideoGrabFrame`), BlitzKVM `5a422b0`, of `7d9fe9a`; 35,807,984 bytes; installed on the maintainer's device 2026-11-02 with the boot guard |
| `release/0.5.10-fork.1` | `d646be8` (upstream `dev` to #1725, the changes of `release/0.5.10`) | `1e3c70b891bd06d6dbada61107373a3bce1a12744383216328dc540ca966fb2f` | D01–D21     | Upstream sync (Go 1.26.10, root certificates, Multipath TCP off) and D21 (no automatic updates), of `212cca1`, built as 0.5.10; 36,038,648 bytes; not installed (the maintainer's device runs upstream's 0.5.10) |
| `release/0.5.10-fork.2` | `d646be8` (upstream `dev` to #1725, the changes of `release/0.5.10`) | `b723f8ab69ce8b9228724a3f6721ef1d778f27a2cbbcf2c94d198e16b989df5c` | D01–D21     | D20: the broker logs a timeline of each request at Info (never a secret or a password's length), tells the computer before the approvers, falls back to the relay for a quiet direct socket, keeps screen frames under 64 KiB; a Caps Lock stroke is held 150 ms; of `2e22de1`, built as 0.5.10; 36,096,144 bytes; installed on the maintainer's device (BlitzKVM 0.5.0 bundles it) |
| `release/0.5.11-fork.1` | `1de15d1` (`release/0.5.11`, tagged on upstream `dev`) | `dcc9693d681d421fa3970b0f0ac9d3c1f4036b13d870c9c8b0f535c81d4530fc` | D01–D21     | Upstream sync to 0.5.11 (OS Services, wheel over HID-RPC upstream, idle sign-out, login rate limits); D15: clipboard text from OS Services stays out of the log; D20: the screen grab checks OS Services' video under its lock, no "typed" while the USB keyboard is off, overlapping secret writes keep their keys out of the logs; of `67b4268`, built as 0.5.11; 37,102,104 bytes; installed on the maintainer's device 2026-12-04, over Tailscale with the boot guard (BlitzKVM 0.5.1 bundles it) |
| `release/0.5.11-fork.2` | `1de15d1` (`release/0.5.11`) | `02e6175537f7b54418b70161bb143502913512d70c31328938b8bd2424c51116` | D01–D21 | D10 rejects oversized capture planes without blocking. D15 updates Pion DTLS to 3.1.16. D20 corrects failed approvals on iPhones and uses a monotonic timeout for screenshots. Built from `02670622` as 0.5.11, 37,139,000 bytes. Bundled with BlitzKVM 0.5.3. |
| `release/0.5.12-fork.1` | `efe1e8d` (`release/0.5.12` plus upstream `dev` to #2040) | `6102c17a3ea3b9cad061ee1df608764d1bb32a78e5c5241121d214dd249318a5` | D01–D21 | Upstream sync: D04 and D11 build on upstream's keyframe requests and early encode, D15 loses what upstream ships, D14 decodes the browser's microphone in Opus, D17 joins upstream's USB endpoint planner, no API token may switch approvals (D06, D20); of `247a2cd7`, built as 0.5.12; 66,156,900 bytes; installed on the maintainer's device 2026-12-27 with the boot guard (BlitzKVM 0.6.0 bundles it). At 1504×948, 90 Hz: frame start → bitstream 13.7 ms (13.8 before), CPU at rest 6–7 % app and 9 % video (8 % and 13 % before) |
| `release/0.5.12-fork.2` | `1adb414` (`release/0.5.12` plus upstream `dev` to #2046) | `69811560aa8c317267e082888aec29e7ab34d6faebc80c118fb2f4a3003e520c` | D01–D21 | Upstream sync (self-signed HTTPS before the first time sync, #2046) and D15: Go 1.26.12, `x/net` 0.64.0 and `sftp` 1.13.13 fix seven known vulnerabilities the app reached; of `51c0bc9b`, built as 0.5.12; 66,185,724 bytes; installed on the maintainer's device 2026-12-27 with the boot guard (BlitzKVM 0.6.2 bundles it). Frame start → bitstream 13.7 ms at 1504×948, 90 Hz, as before |
| `release/0.5.12-fork.3` | `1adb414` (`release/0.5.12` plus upstream `dev` to #2046) | `f90e174a1a4b68f855f089be6ebb3fa7e9ef9c60b3af7cce7d19f58d9bb8f6c4` | D01–D22 | D22: groundwork for other hardware, nothing changes on a JetKVM; of `015a34ac`, built as 0.5.12; 66,185,700 bytes; installed on the maintainer's device 2026-12-28 with the boot guard (BlitzKVM 0.6.3 bundles it) |
| `release/0.5.12-fork.4` | `1adb414` (`release/0.5.12` plus upstream `dev` to #2046) | `0bc1842a9b6ff208fb716baff6092478e915c94f72a0f28c711259e0c54e2b86` | D01–D23 | D23: API and MCP additions for setting up a computer, and a person's key stops a token's typing at once; of `f5978fbd`, built as 0.5.12; 66,210,332 bytes; installed on the maintainer's device 2026-12-29 (BlitzKVM 0.6.4 bundles it). Checked there: `layout` per call, `press_key` with `seconds` (50 presses in 9.9 s), a person's key stops `type_text` (after 32 of 700 characters) and `press_key`, `captureAsleep` with the chip put to sleep by hand, downloads with a right and a wrong `sha256`, a remote approval. Not checked: `press_key` with `seconds` through a computer's restart |
| `release/0.5.12-fork.5` | `1adb414` (`release/0.5.12` plus upstream `dev` to #2046) | `a7b9ab237d11b9d2ad3fdf931dd44457b68b9bbc64121b695787e6372dcaf3e2` | D01–D24 | D24: a JetKVM proves that it knows a token before a client sends it; D23: typing stops when the agent's request ends; of `0ba8063f`, built as 0.5.12; 66,214,476 bytes; installed on the maintainer's device 2026-12-29 (BlitzKVM 0.7.0 bundles it). Checked there: the proof, and BlitzKVM's agent bridge over the local address alone. Not checked: typing that stops when its request ends |

Fork releases are tagged `release/<upstream version>-fork.<n>`, for example `release/0.5.10-fork.1`, where
`<upstream version>` is the latest upstream release whose changes the merge base holds (upstream released 0.5.10
from a branch, so a release tag need not be in `dev`; 0.5.11 is tagged on `dev`). The binary itself is built with that version
(`make build_release VERSION=0.5.12`): a `-dev` or other pre-release version sorts below the release, and the web UI
would offer the release as an update. Always pass `VERSION`: the Makefile's default is upstream's next version (0.5.13
now). Builds before `release/0.5.10-fork.1` update themselves: with auto-update on, the
next upstream release replaced them (D21).

The fork publishes tags, not binaries. BlitzKVM bundles the binary of the release its `macos/Support/Firmware.json`
pins; a rebuild of the tag has another SHA-256, since the build time is in it.

## Procedures

### Set up a clone

```sh
git clone https://github.com/wottpal/blitzkvm.git            # next to kvm: optional, but recommended
git clone https://github.com/wottpal/kvm.git && cd kvm
git remote add --no-tags upstream https://github.com/jetkvm/kvm.git
git remote set-url --push upstream DISABLED
git fetch upstream dev
```

Keep both clones side by side under these names: the Mac app bundles `../kvm/bin/jetkvm_app`, and
`scripts/fork/sync_approval.sh` takes the approval module from `../blitzkvm`. `--no-tags` keeps upstream's release tags
out of the clone.

### Build

The commands are in the README's [playbook](README.md#playbook): build image, web UI, release binary, in this order.

- `ghcr.io/jetkvm/buildkit` refuses anonymous pulls, so the image is built locally from `Dockerfile.build` (Go 1.26.12,
  D15; linux/amd64, so Rosetta runs it on Apple silicon). Rebuild it when that file changes. `DOCKER_BUILD_TAG` names it
  for the image and for the build.
- `make build_release` embeds the web UI from `static/`, which `make frontend` writes.
- Every build overwrites `bin/jetkvm_app`, the binary that BlitzKVM pins and bundles. Copy a released one aside before
  you build something else.
- After a change to `internal/native/proto/native.proto`, run `scripts/generate_proto.sh` with the generator versions
  the README names.

### Install on a device

BlitzKVM's Device Settings does all of this by itself for the build it ships. For your own build, BlitzKVM's
[firmware/DEPLOY.md](https://github.com/wottpal/blitzkvm/blob/main/firmware/DEPLOY.md) has the commands, with the checks
before and after. Ask the maintainer before you touch their device. How it works:

- **Access:** SSH as `root`, with Developer mode and a key set in the web UI. The device has no SFTP server; copy files
  with `ssh ... "cat > file" < file`.
- **Test without installing:** copy the binary to `/userdata/jetkvm/bin/jetkvm_app_debug`, stop the installed app
  (`killall jetkvm_app`) and start the copy. A reboot brings back the installed app. Stop the copy first
  (`killall jetkvm_app_debug`): the shutdown script waits for a process named `jetkvm_app`, so `reboot` hangs while
  the copy runs.
- **Install:** back up `/userdata/jetkvm/bin/jetkvm_app`, copy the build to `/userdata/jetkvm/jetkvm_app.update`,
  check its SHA-256, `sync` and reboot. At boot the device moves the update into place, as an OTA update does.
  `scripts/dev_deploy.sh -i` skips the backup, the check and the guard, and builds with the Makefile's version: don't
  use it.
- **Install remotely** (a device you reach only over the network, such as Tailscale): also copy
  `scripts/fork/install_guard.sh` to `/userdata/init.d/S99install-guard` and `chmod +x` it (the boot scripts run
  only executables there), keep the running build as `/userdata/jetkvm/jetkvm_app.backup`, and write `0` to
  `/userdata/install-guard.armed` before the reboot. If the new app doesn't answer `/device/status` within 2.5–4
  minutes of a boot and again 5 minutes later, or the device boots 3 times without that (a crash loop), the guard
  puts the backup back and reboots. A `reboot` sent to the background (`(sleep 1; reboot) > /dev/null 2>&1 &`) must
  have its output redirected: a write to the SSH channel after it closed kills it. Delete the marker and the script
  once the new build has proven itself.
- **VPN clients:** upstream's built-in Tailscale (since 0.5.12) and NetBird (after it) run inside the app. A device
  reached through one of them is gone while the app is stopped or doesn't start, so do a test run only on the local
  network. A separately installed Tailscale (`/userdata/init.d/S22tailscale`) doesn't depend on the app.

### Sync with upstream

1. `git fetch upstream`, then create `sync/upstream-<version-or-sha>` from `origin/dev` and run `git merge upstream/dev`
   (or an upstream release tag). Do not use GitHub's "Sync fork" button.
2. Resolve conflicts by keeping upstream's change and re-applying the divergence on top of it. Drop a divergence only
   on purpose, and remove its section in the same pull request.
3. Review every change under `.github/workflows/` and add new workflows to the inventory.
4. Update **Base**, the upstream status of each divergence, and remove divergences that upstream has shipped. Open a
   pull request and merge it with a merge commit; squashing a sync loses the merge base.
5. Look past the conflicts: new upstream code can bypass a divergence without touching its lines. Learned in the
   0.5.11 sync:
   - Input: every keyboard and pointer write of the session must go through `rpcHidReport` (D20's hold), and nothing
     the approval broker types may reach a log or a buffer a session can read (upstream's timing log did).
   - USB gadget: a new function declares its IN endpoints (`inEndpoints`), and its `order` must not equal the host
     link's; the RV1106 controller has 9 IN endpoints (D17).
   - Video: whatever starts the hardware capture must respect a new owner of the display (OS Services' video, D20's
     screen grab).
   - Tests: upstream's root package tests run on x86 in `build.yml` since 0.5.11.

   Learned in the 0.5.12 sync:
   - Lost lines: keeping one side of a conflict drops what the other side moved elsewhere, and it still compiles. The
     encoder ran with a bitrate of 0 that way until someone looked at the picture. After resolving, read
     `python3 scripts/fork/merge_losses.py <fork commit before the sync>` in full, and compare the picture and
     `JETKVM_TIMING=1`'s frame sizes with the old build's on a device before releasing.
   - RPC: a new method of the fork gets a role on purpose (`Role` in `rpcHandlers`). Without one, an admin API token,
     and so an AI agent, may call it.
   - Modules: a `replace` in upstream's `go.mod` applies to the fork's code too, also in `third_party/`.
   - Network: a new VPN client may change kernel settings that the host link's isolation needs (`Isolate`, D17).
   - Audio: pion keeps a preferred codec only with exactly the negotiated parameters (D14).
   - Workflows: look at each new one's trigger. A `release/*` tag of the fork starts upstream's release jobs.

## Rollback notes

- **Firmware:** install upstream's `jetkvm_app` the same way (the backup, or the release binary with its `.sha256`
  and `.sig`). The fork adds no configuration keys (encoder overrides live in memory), so the stock app starts from
  the same configuration; it ignores D16's and D17's flag files and D20's directory.
- **D15:** stock firmware drops these protections again; the TLS certificates already minted stay in the store.
- **D16:** stock firmware answers browsers again whatever the flag says. `rm /userdata/jetkvm/browser-access.off`
  (SSH in developer mode) turns browser access back on without BlitzKVM.
- **D17:** stock firmware drops the USB network function whatever the flag says (the computer re-enumerates once).
  Keys a client installed stay in the computer's `~/.ssh/authorized_keys` until the client removes them; they only
  accept connections from the link's address.
- **D18:** earlier fork builds ignore `paceKbps` (unknown parameters are ignored), and a frame rate change costs a
  keyframe there again; stock firmware has no `setVideoEncoderParams` at all (D06). BlitzKVM sends `paceKbps` only
  where `getFirmwareFeatures` lists `framePacing`.
- **D20:** stock firmware has no broker: nobody is asked any more, and the computer's prompts wait for a password as
  before. The broker's keys and the roster stay in `/userdata/jetkvm/approvals`, so approvals are on again once a fork
  build returns. Never delete the directory to clean up.
- **D21:** stock firmware and fork builds before `release/0.5.10-fork.1` update themselves again while the Auto Update
  setting is on (on by default; **Automatic updates** in the web UI's settings, or `setAutoUpdateState`): the next upstream release
  then replaces a fork build.
- **D19:** stock firmware ignores `iceServers` on local sessions, so away from home BlitzKVM mostly stays on the
  tunnel (a window waits 1.5 s for a direct path first, then not again on that network for 30 minutes).
- **D04, D06:** clients that call `requestKeyframe`, `getVideoEncoderParams` or `setVideoEncoderParams` get
  "method not found" from stock firmware; the BlitzKVM app then falls back to the stream quality factor.
- **D23:** stock firmware's MCP tools ignore `layout`, `system` and `seconds` instead of refusing them, so text is typed
  with the saved layout and a key is pressed once.
- **D24:** without `tokenProof`, BlitzKVM's agent bridge doesn't send a token over plain HTTP; agents then need the
  tailnet address or HTTPS.
