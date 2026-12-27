# Palm IR Remapper

Palm IR Remapper turns the captured Palm keyboard infrared pulses into Linux key events on CardputerZero. It keeps the built-in Cardputer keyboard available by mirroring that keyboard through a composite input device.

## First use

Install the `.deb` on CardputerZero, then start the bridge in a terminal:

```sh
sudo python3 /usr/share/APPLaunch/share/palm-ir-remapper/palm_ir_poc.py --composite
```

Stop it with `Ctrl-C`. The bridge puts the original Cardputer keyboard input link back when it exits. Run it in a terminal while using the remapper so stopping it remains straightforward.

Open **Palm IR Remapper** from APPLaunch to edit the map. Use Up/Down to select a captured key, Left/Right to cycle its output, Tab to switch Base and Fn, and `X` to edit the action layer. Enter saves to `~/.config/palm-ir-remapper/keymap.ini`; `R` reloads the file. `M` toggles Shift between one-shot and toggle, and `F` does the same for Fn. Actions are keyboard keys or chords, so they can be bound to host shortcuts by the computer receiving the keyboard.

Fn+Q..P defaults to 1..0. Fn+Ü defaults to `+` on a German QWERTZ host. Fn+arrow defaults to Home, PageDown, End, and PageUp. These outputs are editable.

## Signal matching

The receiver is read from GPIO13. `config/palm_ir_templates.json` contains the pulse-width samples from the labeled key pass, and `config/keymap.ini` contains the default output map. A key is accepted when the average pulse-width difference from a saved sample is below `match_limit_us`. Fn and Shift are handled as one-shot or toggle modifiers; the bridge emits short press/release pairs for mapped keys.

The raw capture can be saved and replayed:

```sh
sudo python3 /usr/share/APPLaunch/share/palm-ir-remapper/palm_ir_poc.py --composite --capture-log /tmp/palm-ir-capture.log
python3 palm_ir_poc.py --replay /tmp/palm-ir-capture.log
```

## Build

The CardputerZero cross build uses the official template presets and downloads the matching BSP and LVGL sources when needed:

```sh
cmake --preset cp0-cross \
  -DAPP_KEY_INPUT_DEVICE=/dev/input/by-path/platform-3f804000.i2c-event \
  -DAPP_FRAMEBUFFER_DEVICE=/dev/fb0
cmake --build --preset cp0-cross-rel
cpack --config build/cp0-cross/CPackConfig.cmake -C Release
```

The Debian package is written to `dist/`.
