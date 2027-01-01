# Tesseract documentation

## Using Tesseract

- [User guide](USER-GUIDE.md): signing in, chatting, encryption and recovery, calls, settings, troubleshooting.
- [Command-line options](CLI.md): `--profile`, `--hidden`, `--open-*`, `--logoutall` and the rest.
- [Provisioning](PROVISIONING.md): presetting the homeserver and username for managed installs.
- [Supported MSCs](MSCS.md): which Matrix spec proposals are implemented.
- [Privacy policy](privacy.html).

## Building and contributing

- [Contributing](../CONTRIBUTING.md): the short version, including the AI-assisted code policy.
- [Building](BUILD.md): prerequisites, presets, build internals, tests.
- [Developing](DEVELOPING.md): ground rules and recipes (string, setting, shortcut, FFI call, test).
- [Code style](../STYLE.md).
- [Smoke test coverage](SMOKE-COVERAGE.md): what the CI smoke test checks and what it could check next.

## How it works

- [Architecture](ARCHITECTURE.md): the whole picture, with diagrams.
- [Toolkit and views](TOOLKIT.md): widgets, canvas, host, themes, accessibility.
- [Application layer and shells](SHELLS.md): `ShellBase`, threads, platform shells.
- [Rust core and bridge](BRIDGE.md): `sdk/`, the cxx boundary, events.
- [UI parity spec](UI-PARITY.md): the visual decisions every renderer must match.

## Project state

- [Roadmap](../ROADMAP.md): pending work and open design decisions.
- [Calls and the MatrixRTC spec](CALLS-SPEC-NOTES.md): why calls use the older format for now, and when to switch.
- [Changelog](../CHANGES.md): what changed, newest first.
- [Features](../FEATURES.md) and [status](../STATUS.md): what is implemented.
- [Accessibility plan](ACCESSIBILITY-PLAN.md) and [known gaps](ACCESSIBILITY-GAPS.md).
- [Cross-platform verification checklist](TODO-cross-platform-verification.md).
