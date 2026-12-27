# Running on other KVM hardware

This firmware runs on the JetKVM only. This file is for whoever ports it to another board: what a port must provide,
where the code expects it, and what is known about the first candidate, Sipeed's NanoKVM Pro. Nothing here is
implemented or tested on a board other than the JetKVM. [FORK.md](FORK.md) (D22) records what the fork changed to
prepare for it.

## Approach

- **One source tree, one build per CPU and video stack.** A single binary for every board isn't possible: the JetKVM
  is 32-bit ARM with uClibc and Rockchip's encoder, the NanoKVM Pro 64-bit ARM with glibc and Axera's, and its kernel
  doesn't run 32-bit programs. The builds share a release tag, and BlitzKVM ships them together and picks one by the
  device's model (`macos/Support/Firmware.json`, `models`).
- **Boards with the same CPU and video stack** can share a binary and differ at run time by their SKU.
- **Keep upstream's code as it is.** A port adds files next to upstream's (build tags, another process behind the same
  interface) instead of rewriting them. Every changed upstream line costs a conflict at each sync.
- **Add an abstraction with its second user.** The table below names the seams; most need no code until a port exists.

The Go app without its hardware backend builds and passes its tests on linux/arm64 and linux/amd64: CI runs both. It
doesn't run as a device there: the stub backend (`cgo_other.go`) refuses to start, and the native process ends with it.

## What a port must provide

| Need | Where the code expects it | Without it |
| ---- | ------------------------- | ---------- |
| **Model:** an SKU of its own in `/etc/jetkvm-sku` | `GetDeviceSKU` (`hw.go`); `/device/status` shows it before login, `getLocalVersion` after | The device says `jetkvm-v2`, and clients offer it the JetKVM's firmware |
| **A unique device ID** | `GetDeviceID` (`hw.go`, the serial in `/proc/cpuinfo`) | Every unit is `unknown_device_id`: they share BlitzKVM's identity pin, stored password and SSH host key |
| **System version** in `/version` | `ota.go` | `getLocalVersion` fails, and BlitzKVM can't tell the firmware |
| **`/userdata`**, persistent and writable | `config.go`, storage, certificates, Tailscale, the approval broker | Nothing is saved. A directory or a mount is enough |
| **No upstream updates** | `internal/ota` asks upstream for the SKU's builds; `forkAutoUpdate` (D21) stops only the automatic ones | An update by hand could install a binary for the wrong CPU |
| **Video:** `NativeInterface` (`internal/native/interface.go`), as another implementation of `cgo_linux_arm.go`'s functions | The app starts itself again as the native process and talks to it over gRPC and a frame ring | The native process ends at start (`setUpNativeHandlers` in `cgo_other.go`). For a first run without a picture, give the app `EmptyNativeInterface` instead, as failsafe mode does (`native.go`) |
| **Encoder control:** `HasEncoderControl` (`internal/native/encoder_control_*.go`) | `VideoSetEncoderParams`, `VideoRefreshRegions`, `CaptureMaxBytes` (`encoder_params.go`, the JetKVM's 8 MiB) | `getFirmwareFeatures` leaves out `refreshRegions` and `framePacing`, and clients don't use them |
| **Opus:** `HasOpus` (`internal/audio/opus_*.go`) | `webrtc.go` | Sound uses G.722 or PCMU, whichever the client offers; an offer with Opus alone gets no sound |
| **USB controller** | `internal/usbgadget/udc.go` (the RV1106's path), `consts.go` (dwc3), `layout.go` (9 IN endpoints, two of them lossy) | No keyboard, mouse or media. Check the endpoint count first: it decides which functions fit together |
| **Front display, backlight, serial console, watchdog** | `display.go`, `cgo/screen.c`, `serial.go`, `hw.go` | Optional, but the native process runs display and video together, so a backend without a display needs empty functions |
| **Network** | `pkg/nmlite` configures `eth0` itself | On a distribution with its own network manager, one of the two has to go |
| **Boot and rollback** | `/userdata/init.d`, the supervisor (`internal/supervisor`), `scripts/fork/install_guard.sh` | An install over the network can strand the device. A systemd board needs a unit and a rollback of its own |

The host link (D17), the approval broker (D20), HID-RPC, sessions, security (D15) and the web UI don't depend on the
board, apart from the USB functions and a screen grab (`VideoGrabFrame`, YUYV).

## NanoKVM Pro

From public sources on 2026-12-27, not from a device: Sipeed's
[NanoKVM-Pro](https://github.com/sipeed/NanoKVM-Pro) at `3b45b35` and its 1.2.16 release,
[SDK](https://github.com/sipeed/maix_ax620e_sdk), [wiki](https://wiki.sipeed.com/hardware/en/kvm/NanoKVM_Pro/introduction.html)
and the 1.0.15 system image, and the community projects
[NanoKVM-OS](https://github.com/dormancygrace/NanoKVM-OS), [open-nanokvm-pro](https://github.com/GoogleBot42/open-nanokvm-pro)
and [KVM-Console](https://github.com/badamsz/KVM-Console). It comes as Desk and ATX. The older NanoKVM (Lite, Full, PCIe;
RISC-V) is a different device.

| | JetKVM v2 | NanoKVM Pro |
| - | --------- | ----------- |
| CPU, memory | RV1106, ARMv7, 199 MB for Linux | Axera AX630C, 2× Cortex-A53, 1 GB |
| System | Buildroot, uClibc, BusyBox init, `/userdata` | Ubuntu 22.04, glibc, systemd, kernel 4.19, one writable ext4 root (32-bit programs don't run: `CONFIG_COMPAT` is off) |
| HDMI | TC358743 or TC358749, V4L2; EDID over V4L2 | LT86102 splitter with a loop-out, then an LT6911 bridge. Stock capture is Sipeed's closed `kvm_vin`; the mode and the EDID are files in `/proc/lt6911_info` |
| EDID writes | Cheap | Stored in the bridge's flash, so write only changes; with a display on the loop-out the splitter mixes in its EDID |
| Largest modes | 165 MHz pixel clock, about 1080p60 | Up to 4K; sources disagree on the rates |
| Encoder | Rockit, `RK_MPI_VENC` | Axera, `AX_VENC`: similar in shape, up to 8 regions of interest. Its headers forbid copying without Axera's consent, though the SDK repository says MIT |
| USB | dwc3 at `/sys/devices/platform/usbdrd`, 9 IN endpoints, 7 of them reliable | dwc3 at `8000000.dwc3`, high speed, 7 IN endpoints reported |
| URL media | `/dev/nbd0` | The stock kernel has no NBD |
| Front | 240×300 LVGL touch display | Desk: 172×320 touch display and a knob. ATX: 128×64 OLED |
| ATX power | Serial extension board | GPIOs: reset 35, power 7, power LED 75, disk LED 74 |
| Install, recovery | `jetkvm_app.update` over SSH, boot guard | `dpkg` over SSH; the eMMC as a USB disk with the user button held, a Desk also from SD |

**The stock firmware** (for detecting a device that doesn't run ours yet, which is BlitzKVM's part):

- It has no mDNS type of its own, only `_ssh._tcp`; the host name is `kvm-` and four hex digits, and can be changed.
- Port 80 redirects to 443, with a self-signed certificate for `localhost`. `GET /api/vm/info` answers 401 without a
  login. `GET /api/vm/hdmi/passthrough` exists only on the Pro, so 401 against 404 should tell it from the older
  models. The version needs a login.
- SSH is off until the web interface turns it on. The default logins are public (`admin`/`admin` on the web,
  `root`/`sipeed` over SSH), so an installer must make the owner set a password.
- **Trap:** at start, `kvmcomm.sh` writes the boot partitions again when `/boot/ver` is older than the app wants,
  unless that file says `custom`. Its updates write both boot slots, so the second slot is no fallback.

**Only a device can answer:**

1. Which bridge and splitter revisions ship, and the largest mode each really captures.
2. Whether our server can take frames from `kvm_vin`, or has to replace it with an open driver.
3. How fast `AX_VENC` is from capture to bitstream, and whether QP and regions change without a keyframe.
4. Which USB functions fit next to keyboard, mouse and the host link, and whether any endpoint loses data, as two of
   the JetKVM's do.
5. Whether the ATX power button works while capturing (one project found the capture code takes over GPIO 7).
6. Whether each unit has its own serial number and SSH host keys.
7. What the stock firmware answers before login, across its versions.

**A sensible order:** the contract above with an empty native backend (web UI, sessions, USB input), then
capture and encoding, then sound, then display, power control and the installer.
