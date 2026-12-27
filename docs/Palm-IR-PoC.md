# Palm IR Remapper PoC

## Current state

- Built and installed on the CardputerZero as an APPLaunch app.
- The app uses the device’s `/dev/fb0` and the standard Cardputer keyboard input path.
- The Palm bridge is currently listening on GPIO13 and routes output through a composite uinput device so the built-in keyboard is mirrored too.
- Saved-capture replay on the device recognized 52 key-like bursts out of 107 using the packaged templates.
- The app and bridge are running now for the user’s live check.

## Use

The app screen uses the Cardputer keyboard: Up/Down browses the labeled Palm keys, Left/Right changes the selected output, Tab switches Base/Fn, X switches the action layer, and Enter saves. M toggles Shift mode and F toggles Fn mode between one-shot and toggle. R reloads the user keymap.

Fn+Q..P defaults to 1..0. Fn+Ü is set to the Linux `KEY_RIGHTBRACE` key, which yields `+` on a German QWERTZ host layout. Fn+arrows defaults to Home, PageDown, End, and PageUp. All of these can be remapped in the app.

## Stop and restore

The bridge is running as PID `15154`. Stop it cleanly with:

```sh
sudo kill -INT 15154
systemctl --user restart APPLaunch.service
```

The bridge handles SIGINT by closing uinput, restoring `/dev/input/by-path/platform-3f804000.i2c-event`, and rebinding the kernel IR receiver. Restart APPLaunch after it exits so the launcher opens the physical keyboard path again.

## Known gaps

- The 49 labeled capture templates include every sample the user labeled. The separate physical ISO angle-bracket position was not captured; it can be added later with another labeled sample.
- Fn and Shift are derived from modifier key signals, rather than a unique signature for every Fn+key chord.
- The app was launched on-device, but its screen has not yet been visually reviewed with a screenshot.
