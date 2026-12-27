# Agent handoff: Palm IR Remapper

## Project location and purpose

This is the CardputerZero app and bridge project. The deliverables are the APPLaunch UI, its editable keymap, 49 pulse templates from the labeled Palm keyboard pass, and the Linux uinput bridge. Start with this file and `README.md` before changing anything. `work/cardputerzero-template` is the untouched reference template.

## Build and package

The app cross builds for CardputerZero with the official template presets. On the machine used for this project, the SDK BSP and fetched sources are already under `.cache/`.

```sh
cmake --preset cp0-cross \
  -DAPP_KEY_INPUT_DEVICE=/dev/input/by-path/platform-3f804000.i2c-event \
  -DAPP_FRAMEBUFFER_DEVICE=/dev/fb0 \
  -DAPP_INSTALL_SYSTEMD_SERVICE=OFF
cmake --build --preset cp0-cross-rel --parallel 4
cpack --config build/cp0-cross/CPackConfig.cmake -C Release
```

`dist/Palm-IR-Remapper_0.1.0_rev1_arm64.deb` is the device package. The package installs the app desktop entry, executable, icon, keymap, templates, bridge, and README. Re-copy it to `outputs/` after rebuilding.

## Device state at handoff

- The package is installed on the CardputerZero.
- The app binary was started successfully and remained running.
- The bridge is currently running in composite mode as root, PID `15154`.
- `/dev/input/by-path/platform-3f804000.i2c-event` was observed pointing to the composite uinput device `/dev/input/event2`.
- The bridge log said `GPIO13 listening; Fn and Shift use one-shot modifiers`.
- APPLaunch was restarted after the composite device was created.
- Saved-capture replay on the device recognized 52 key-like bursts out of 107.

The user supplied the device connection details in the chat. Do not copy credentials into files, commits, or logs. If access is needed later, ask the user or use their already configured device access.

To stop the currently running bridge cleanly, send it SIGINT (it restores the input symlink and rebinds the IR receiver):

```sh
sudo kill -INT 15154
systemctl --user restart APPLaunch.service
```

After stopping, confirm the by-path link points back to the physical Cardputer keyboard before starting another instance.

## Key files

- `src/view/screens/apple_screen.cpp`: keymap UI; arrows browse and edit; Tab switches Base/Fn; X switches Action; Enter saves.
- `src/model/remapper_settings.cpp`: defaults and INI read/write.
- `config/keymap.ini`: installed default outputs and modifier modes.
- `config/palm_ir_templates.json`: pulse width patterns from the labeled capture.
- `palm_ir_poc.py`: GPIO13 matcher and composite uinput bridge.
- `src/platform/linux_input.cpp`: Cardputer evdev key mapping into the UI.
- `cmake/cm0-package.cmake`: Debian and APPLaunch package layout.

## Remaining work

1. Ask the user to exercise the live app/bridge and report which keys are recognized or mismapped. Check `/tmp/palm-ir-bridge.log` on the device for `label -> KEY_*` lines.
2. Verify Fn+Q..P produces 1..0 and Fn+Ü produces `+` on their German host layout. The template pass captured Fn separately; the bridge applies it as a one-shot or toggle modifier.
3. If the omitted angle-bracket key should be supported, capture that physical key separately and add its template and map row. The current 49 templates cover all uniquely labeled samples; no signature was captured for an additional ISO key.
4. Review the app visually on device. The native app process launch was checked, but no screenshot was captured.

The action layer emits keyboard keys/chords only. Host applications can bind those chords to quick launches. It does not execute shell commands on CardputerZero.
