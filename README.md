> **Fork notice:** this repository is a fork of [jetkvm/kvm](https://github.com/jetkvm/kvm), tuned for
> desktop content and the BlitzKVM app. Every difference from upstream is documented in [FORK.md](FORK.md).

## Fork guide (maintainers and coding agents)

This is the BlitzKVM firmware: JetKVM's device app with an encoder tuned for desktop content, Opus audio, the control
API the [BlitzKVM](https://github.com/wottpal/blitzkvm) app uses, a USB host link and an approval broker. `AGENTS.md`
links to this file. [FORK.md](FORK.md) is the source of truth for every divergence from upstream `dev` (D01–D24), the
merge base, the releases and the procedures: read the sections of the divergences you touch before changing code.
Upstream's README starts after this guide; its build and development notes ([DEVELOPMENT.md](DEVELOPMENT.md)) apply
unless FORK.md says otherwise.

### Rules (mandatory)

- **Record every divergence.** A change that adds, changes or removes a difference from upstream `dev` updates its
  `### Dnn` section in FORK.md in the same commit, the **Files** list included (one backticked path per nested
  bullet). The divergence audit (`python3 scripts/fork/audit_divergence.py`, CI `fork-checks`) fails otherwise.
  Divergence IDs are never reused.
- **Stay in the firmware's lanes.** Never change the web UI (`ui/`) or the device's persisted configuration (the
  `Config` keys in `config.go`). The update mechanism changes only as D21 says: a fork build never updates itself.
  The fork's own state lives in flag files and `/userdata/jetkvm/approvals/`, which stock firmware ignores.
- **One device, ready for more.** The JetKVM is the only supported hardware. When you add code that depends on the
  board (paths, video, USB endpoints, the display), keep it in a file of its own behind an existing interface or a
  build tag, and don't rewrite upstream's code to make room for another board. A feature that needs hardware support
  says so in `firmwareFeatures` (`fork_features.go`). [PORTING.md](PORTING.md) has the contract for a port and what is
  known about the NanoKVM Pro: read it before any work on another device, and update it with what a real device shows.
- **Upstream is read-only.** Work on this fork's `dev`. Propose nothing to jetkvm/kvm without the maintainer's
  go-ahead; the `upstream` remote's push URL is `DISABLED`. Upstream syncs land as merge commits: squashing one loses
  the merge base the audit diffs against.
- **Generated and vendored code.** After editing `internal/native/proto/native.proto`, run `scripts/generate_proto.sh`
  with the generator versions in the generated files' headers (protoc 3.21.12, protoc-gen-go v1.36.11,
  protoc-gen-go-grpc v1.6.1; Debian trixie, so any `golang` image, has that protoc). Never edit `third_party/blitzkvm-approval/` by hand: `scripts/fork/sync_approval.sh
  <blitzkvm checkout>` copies BlitzKVM's `approval/` module from a pushed commit, and CI compares the copy.
- **Version.** Release builds use the latest upstream release whose changes the merge base holds (`VERSION=0.5.12`
  now; always pass it, since the Makefile's default is upstream's next version), never a `-dev` or other pre-release
  version, which sorts below the release.

Do: `fix(video): keep the EDID when the app restarts (D08)` with FORK.md's D08 updated in the same commit.
Don't: edit `ui/src/…`, add a config key, `git push --tags` (it pushes every local tag), or build
`VERSION=0.5.12-dev`.

### Set up

Clone [BlitzKVM](https://github.com/wottpal/blitzkvm) next to this repository, as `blitzkvm` and `kvm` (commands:
FORK.md, [Set up a clone](FORK.md#set-up-a-clone)). The Mac app bundles `../kvm/bin/jetkvm_app`, and
`scripts/fork/sync_approval.sh` copies the approval module from `../blitzkvm`. The firmware builds without that clone.

Every build overwrites `bin/jetkvm_app`. BlitzKVM pins the released binary by its SHA-256, and a rebuild never has the
same one, so copy a released binary aside before you build something else.

### Playbook

From the repository root on Apple silicon with Docker or OrbStack. `ghcr.io/jetkvm/buildkit` refuses anonymous pulls,
so the build image is built locally from `Dockerfile.build` (Go 1.26.12); rebuild it when that file changes. Build the
web UI first in a new clone: the app embeds `static/`, so without it nothing compiles, tests included.

| Task                          | Command                                                                                                       |
| ----------------------------- | ------------------------------------------------------------------------------------------------------------- |
| Build image                   | `DOCKER_BUILD_TAG=jetkvm-buildkit:go1.26.12 bash -c 'source scripts/build_utils.sh && build_docker_image'`    |
| Web UI, embedded by `go:embed` | `nvm use "$(cat ui/.nvmrc)" && make frontend` (Node 22)                                                       |
| Release binary                | `make build_release VERSION=0.5.12 DOCKER_BUILD_TAG=jetkvm-buildkit:go1.26.12` → `bin/jetkvm_app`            |
| Vet and test, as CI's `build` | `docker run --rm --privileged --platform linux/amd64 --entrypoint sh -v "$PWD":/src -w /src -e GOFLAGS=-buildvcs=false jetkvm-buildkit:go1.26.12 -c 'go vet ./... && go test ./...'` |
| arm64 tests, as `fork-checks` | `docker run --rm --privileged -v "$PWD":/src -w /src -e GOTOOLCHAIN=go1.26.12 -e GOFLAGS=-buildvcs=false golang:1.27 sh -c 'go vet ./... && go test ./...'` (the app without the JetKVM's hardware backend, D22) |
| 32-bit tests, as `fork-checks` | the same container with `GOARCH=386 CGO_ENABLED=0 go test ./internal/hidrpc/ ./internal/webguard/ ./internal/websecure/ ./internal/native/refresh/ ./internal/hostlink/` |
| Known vulnerabilities         | `docker run --rm -v "$PWD":/src:ro -w /src -e GOTOOLCHAIN=go1.26.12 -e GOFLAGS=-buildvcs=false golang:1.27 sh -c 'GOTOOLCHAIN=go1.27.5 go install golang.org/x/vuln/cmd/govulncheck@v1.11.0 && govulncheck ./cmd/...'` |
| Sync the approval module      | `scripts/fork/sync_approval.sh ../blitzkvm` (from a pushed BlitzKVM commit)                                   |
| Divergence audit              | `git fetch upstream dev && python3 scripts/fork/audit_divergence.py` (`--staged` checks the index before a commit) |

The container runs as root, where the WireGuard and Tailscale tests want their own network namespace: add
`--privileged`, or run them as another user, which skips them. `TestForwardingServesOnlyTheTunnel` also needs the
host's `nf_tables` module, which Docker's and OrbStack's virtual machines lack; CI runs it with `sudo`. After a change
to `rpcHandlers`, `go test -run TestAPIReferenceIsCurrent -update-api-reference .` updates `API.md`, and a method
without a `Role` is open to admin API tokens (D06).

**Release** (see FORK.md, **Releases**):

1. Scan for known vulnerabilities (playbook) and fix what the app reaches (D15). Push the change to `dev` and wait for
   CI (`build`, `lint`, `fork-checks`) to pass.
2. Build the release binary from that clean commit: the binary embeds the commit it was built from.
3. Tag the commit `release/<upstream version>-fork.<n>` and push only that tag: `git push origin <tag>`.
4. Record the release in FORK.md (**Latest release**, a **Releases** row with the binary's SHA-256, size and
   divergences) in a `docs: record release/…` commit.
5. BlitzKVM ships the build: in the BlitzKVM repository, `macos/Support/Firmware.json` pins its tag, SHA-256, size and
   `getFirmwareFeatures` list, and `make -C macos firmware` bundles `../kvm/bin/jetkvm_app` (`FORK_BINARY`). BlitzKVM's
   [docs/RELEASING.md](https://github.com/wottpal/blitzkvm/blob/main/docs/RELEASING.md) has its release steps.

**Upstream sync:** FORK.md, **Procedures › Sync with upstream**. Keep upstream's side of every conflict and re-apply
the divergence on top; then read all of `python3 scripts/fork/merge_losses.py <fork commit before the sync>`, since a
line that one side moved gets lost without a compile error. Add new workflows to FORK.md's workflow inventory; update
**Base** and each divergence's upstream status. Before the release, compare the picture with the old build's on a
device (a test run is enough).

### Device safety and escalation

- Ask the maintainer before installing a build on their device, rebooting it or changing its settings: it controls a
  computer that may be reachable only through it. Prefer a test run without installing; an install over the network
  needs the boot guard. BlitzKVM's
  [firmware/DEPLOY.md](https://github.com/wottpal/blitzkvm/blob/main/firmware/DEPLOY.md) has the commands for both, and
  FORK.md, [Install on a device](FORK.md#install-on-a-device), how they work.
- Never install a build on hardware it wasn't made for: check the SKU (`/device/status`) and `uname -m` first.
- Never factory-reset a device or remove `/userdata/jetkvm/approvals/` (the broker's keys and the owner's roster).
- Never log or print passwords, keys or tokens; the app log holds neither RPC parameters (upstream) nor keystrokes (D15), keep it that way.
- When FORK.md and the code disagree, or an upstream change rewrites code a divergence depends on in a way that isn't
  mechanical, stop and ask the maintainer instead of choosing a side silently.

**Done means:** the audit passes, `gofmt` is clean, vet and the tests above pass, CI on `dev` is green, and for a
release the SHA-256 in FORK.md matches `shasum -a 256 bin/jetkvm_app`.

---

<div align="center">
    <img alt="JetKVM logo" src="https://jetkvm.com/logo-blue.png" height="28">

### KVM

[Discord](https://jetkvm.com/discord) | [Website](https://jetkvm.com) | [Issues](https://github.com/jetkvm/cloud-api/issues) | [Docs](https://jetkvm.com/docs)

[![Twitter](https://img.shields.io/twitter/url/https/twitter.com/jetkvm.svg?style=social&label=Follow%20%40JetKVM)](https://twitter.com/jetkvm)

[![Go Report Card](https://goreportcard.com/badge/github.com/jetkvm/kvm)](https://goreportcard.com/report/github.com/jetkvm/kvm)

</div>

JetKVM is a high-performance, open-source KVM over IP (Keyboard, Video, Mouse) solution designed for efficient remote management of computers, servers, and workstations. Whether you're dealing with boot failures, installing a new operating system, adjusting BIOS settings, or simply taking control of a machine from afar, JetKVM provides the tools to get it done effectively.

## Features

- **Ultra-low Latency** - 1080p@60FPS video with 30-60ms latency using H.264 encoding. Smooth mouse and keyboard interaction for responsive remote control.
- **Free & Optional Remote Access** - Remote management via JetKVM Cloud using WebRTC.
- **Built-in Tailscale** - Join a tailnet from the settings page with no extra install, including custom [Headscale](https://headscale.net/)-compatible control servers.
- **Built-in NetBird** - Join a [NetBird](https://netbird.io/) network from the settings page with no extra install, including a NetBird server that you host.
- **Bonjour / DNS-SD Discovery** - JetKVM devices advertise themselves as `_jetkvm._tcp` on the local network, with TXT records exposing the firmware version, device ID, and setup state.
- **Optional WireGuard VPN** - Connect the device to your own WireGuard server using the kernel's WireGuard, and reach it over the VPN.
- **Open-source software** - Written in Golang on Linux. Easily customizable through SSH access to the JetKVM device.

## Contributing

We welcome contributions from the community! Whether it's improving the firmware, adding new features, or enhancing documentation, your input is valuable. We also have some rules and taboos here, so please read this page and our [Code of Conduct](/CODE_OF_CONDUCT.md) carefully.

## I need help

The best place to search for answers is our [Documentation](https://jetkvm.com/docs). If you can't find the answer there, check our [Discord Server](https://jetkvm.com/discord).

## I want to report an issue

If you've found an issue and want to report it, please check our [Issues](https://github.com/jetkvm/kvm/issues) page. Make sure the description contains information about the firmware version you're using, your platform, and a clear explanation of the steps to reproduce the issue.

# Development

JetKVM is written in Go & TypeScript. with some bits and pieces written in C. An intermediate level of Go & TypeScript knowledge is recommended for comfortable programming.

The project contains two main parts, the backend software that runs on the KVM device and the frontend software that is served by the KVM device, and also the cloud.

For comprehensive development information, including setup, testing, debugging, and contribution guidelines, see **[DEVELOPMENT.md](DEVELOPMENT.md)**.

For quick device development, use the `./dev_deploy.sh` script. It will build the frontend and backend and deploy them to the local KVM device. Run `./dev_deploy.sh --help` for more information.

## Backend

The backend is written in Go and is responsible for the KVM device management, the cloud API and the cloud web.

## Frontend

The frontend is written in React and TypeScript and is served by the KVM device. It has three build targets: `device`, `development` and `production`. Development is used for development of the cloud version on your local machine, device is used for building the frontend for the KVM device and production is used for building the frontend for the cloud.
