# Contributing to MicroSlate

Thanks for helping. MicroSlate is a writer's deck: you turn it on, type, and your notes are safe. Every change is
judged by that. If it makes writing simpler or more reliable, it is welcome. If it turns the device into a general
gadget or a file manager, it probably isn't.

## Before you start

- **Small fixes** (a typo, an obvious bug, a layout file): open a pull request.
- **Anything bigger** (a new feature, a new screen, a change to sync, storage or Bluetooth): open an issue first and
  describe what you want to change and why. That saves you building something that won't be merged.
- **A bug**: open an issue with your device, the MicroSlate version (Settings → Wi-Fi → Firmware update shows it),
  what you did, what you expected and what happened. A serial log helps a lot (115200 baud, from a `sticky` or
  `e1001` build).

## What MicroSlate supports

- **Devices:** Seeed reTerminal Sticky and E1001, Xteink X4 Pro and X4 Classic. The original X4 and the X3
  are being worked on in `dev/v3-lite`; the released version for the original X4 is MicroSlate 2.1. Other boards, including other FreeInk boards, are out of scope.
- **Buttons follow the screen.** A device button does what the screen shows next to it, in every orientation. No
  hidden actions.
- **Keyboard first on devices without touch.** Every action needs a key, and the screen shows which key.
- **One standard way.** Prefer one mechanism that works everywhere over a default with fallbacks and options.
- **Fix what you can show.** A crash fix needs a log or steps that reproduce it. Code for crashes nobody has seen
  makes the firmware harder to read and is not merged.

## Branches

- **`dev/<version>`** (now `dev/3.0.7`): the next release for the Sticky, E1001, X4 Pro and X4 Classic. Open pull
  requests against it. Each release gets its own branch.
- **`dev/v3-lite`**: the pre-release of v3 for the original Xteink X4 and the X3. Open pull requests against it for work
  that only concerns those two. Changes that help every device go to `dev/<version>`; they are merged into
  `dev/v3-lite` from there.
- **`main`**: finished releases only. GitHub suggests it when you open a pull request, so change the base branch.

When a version is ready, its branch is merged into `main` with its commits, so your work stays under your name, and the
next `dev/` branch starts from there. Test builds on the way are GitHub pre-releases (`vX.Y.Z-rcN`); devices do not
offer them as updates.

## Building

MicroSlate builds with [PlatformIO](https://platformio.org/) on the pioarduino ESP32 platform (pinned in
`platformio.ini`), with the [FreeInk SDK](https://github.com/Free-Ink/freeink-sdk) as a submodule. Python 3.11 is
the safe choice.

```bash
git clone --recursive https://github.com/Josh-writes/microslate-firmware
cd microslate-firmware
git checkout dev/3.0.7        # or dev/v3-lite
git submodule update --init --recursive
pip install "platformio==6.1.19" uv
pio pkg install -e sticky_release
# The platform installs its own PlatformIO core, which must stay on 6.1.19 too; a newer one stops the build with
# "No module named 'SCons.Tool.FortranCommon'" (pioarduino/platform-espressif32#529).
# On Windows the Python is %USERPROFILE%\.platformio\penv\Scripts\python.exe.
uv pip install --python ~/.platformio/penv/bin/python "pioarduino==6.1.19"
pio run -e sticky_release
```

The firmware is `.pio/build/<env>/firmware.bin`. The environments are listed in the README under
[Building from source](README.md#building-from-source). The ones without `_release` (`sticky`, `e1001`) print debug
output on the serial port.

Google Drive needs a client ID and secret in `src/sync/secrets.local.h` (git-ignored, see
`scripts/make_google_secrets.py`). Without that file the build works and simply has no Google Drive. Never commit
that file.

## Flashing your build

Write only the app, at `0x10000`, so the device keeps its settings, Wi-Fi networks and cloud sign-ins. Back it up
first:

```bash
esptool.py --chip esp32s3 --port <port> read_flash 0x10000 0x400000 backup.bin
esptool.py --chip esp32s3 --port <port> write_flash 0x10000 .pio/build/sticky_release/firmware.bin
```

On the original X4 and the X3 use `--chip esp32c3` and the `xteink_x4` build.

Flashing a full image at `0x0` wipes the settings.

## Tests

The parts that don't need a device (editor layout, undo, line endings, keyboard input, sleep rules, spellcheck,
transfer, sync against fake clouds, update rules) have host tests in `test/`. They build with `g++` and the
sanitizers on Linux or macOS (on Windows, use WSL):

```bash
sh test/run-host-tests.sh
```

CI runs them and builds every device on each pull request. If you change logic that has a test, update the test; if
you add logic that can run without the device, add one.

## Pull requests

- Keep each pull request to one change. A fix and a refactor are two pull requests.
- Say which device or devices you tested on and what you checked. "Builds" is not tested; changes are tried on the
  device before they ship.
- Match the code around you: its naming, its comment style and how much it comments. Comments say why, in plain
  sentences.
- Ask in an issue before adding a library or a new setting. Flash space and memory are tight, and every setting is
  one more thing to explain.
- CI must pass.

## Security

Please don't open a public issue for a security problem (for example in Wi-Fi transfer, the hotspot or cloud
sign-in). Use GitHub's private **Report a vulnerability** form on the Security tab instead.

## License

MicroSlate is MIT-licensed (see [LICENSE](LICENSE)). By contributing you agree that your contribution is released
under the same license.
