# Palm IR keyboard investigation

## What we found

The CardputerZero is reachable over SSH. The receiver is `/dev/lirc1`, backed by `gpio_ir_recv` at `/sys/devices/platform/ir-receiver@d/rc/rc2`. `/dev/lirc0` is transmit only. `ir-ctl` is already installed.

`/dev/lirc1` reports raw receive and decoded-scancode capability. Its enabled protocol list includes `[lirc]`, and `ir-ctl -d /dev/lirc1 --receive` did not produce decoded scancodes for the Palm keyboard. Raw mode does capture bursts:

```sh
sudo ir-ctl -d /dev/lirc1 --receive --mode2
```

The repeated-Space session produced pulse/space timings, but not a clean, isolated packet. A later one-shot attempt timed out without a received frame. A labeled Space/A/Shift capture then yielded several short bursts (for example `pulse 507; space 623; pulse 183; space 3432; pulse 314`), but not an obvious six-byte UART frame. We still do not have a verified Space scan code.

## GPIO edge test

The receiver is wired to BCM GPIO13 (`gpio-ir` overlay, active low). `gpiomon` could not claim it while the kernel receiver driver owned the pin, so the driver was temporarily and automatically unbound for a 30-second edge capture, then rebound. A held-Space capture showed a burst repeating about every 220 ms. A representative burst had only a few falling edges, with low pulse widths around 90–560 microseconds. The reported capture contained far fewer and longer pulses than the roughly 19-microsecond IrDA pulses expected at 9760 baud, so the built-in remote receiver is not preserving enough information to reconstruct the documented UART bytes.

A later GPIO capture used the instructed Space, A, Shift sequence. Separate labeled captures then showed that Space/A frames often contain five pulses, while Shift frames commonly contain three or six, with different onset spacing. For example, an early A burst had widths near `[524, 247, 367, 90, 365]` microseconds; a typical Shift burst had widths near `[562, 243, 367]` microseconds. The repeated Space and A frames also varied between initial, repeat, and release bursts. This is enough to justify an empirical matcher, but the capture format needs to preserve packet boundaries and key state to avoid confusing a press, repeat, and release.

Dedicated A and B capture windows each contained five separated tap groups with repeated frames. The first captured A burst was approximately `[524, 247, 367, 90, 363]` microseconds; the first B burst was approximately `[566, 94, 102, 401, 367]` microseconds. Those first bursts differ clearly, while some later repeat-frame timings overlap. A practical classifier should prioritize the initial make frame and treat repeat/release as separate classes.

## Key protocol clue

The linked [PalmOne keyboard guide](https://www.instructables.com/Use-Palm-infrared-keyboard-with-Android-devices/) says the keyboard sends **IrDA-format serial**, not a conventional consumer remote protocol. It describes 9760 baud, 8 data bits, no parity, 2 stop bits, with IrDA pulse shaping. The observed six-byte message is:

```text
FF C0 xx yy zz C1
```

`xx` is the scan code, with its high bit marking release; `yy = xx XOR FF`; `zz = xx XOR 67`. The redundant bytes allow checking/recovering a scan code. This is a much better basis for decoding than expecting NEC/RC-5 style remote codes.

## Practical design

1. Use the measured pulse-width signatures for the first PoC key set. Classify the key-down burst and ignore unmatched repeat/release bursts.
2. Keep adding labeled samples and verify against separate live captures. Expand from Space, Enter, Backspace, and Shift to A/B and the remaining keys.
3. Emit key events through Linux `uinput`.
4. If pulse signatures overlap too much on additional keys, use an IrDA SIR optical transceiver with TTL UART output or tap the keyboard’s serial signal line. Then decode the documented 9760-baud 8N2 frames directly.

## PoC status

The continuous labeled capture separated into four key windows. A simple exact-pulse-count, nearest-template matcher recognized 20 of the 20 intended key-down bursts and ignored 82 repeat/release bursts in replay. The first-burst samples for Space, Enter, Backspace, and Shift were clearly separated in that capture. The script is in `outputs/palm_ir_poc.py`.

In a live dry run, the script recognized Space, Enter, and Shift. After more Backspace presses, it recognized Backspace repeatedly. A separate reader on the PoC’s `/dev/input/event2` received 13 `KEY_BACKSPACE` down/up pairs. APPLaunch held `/dev/input/event3` directly, so the first standalone virtual device did not reach apps. The PoC now forwards the physical TCA8418 keyboard and IR matches into a composite uinput device, redirects the standard by-path symlink to it, and restarts APPLaunch. The user confirmed the Palm keyboard works in the Cardputer UI.

## Current conclusion

The keyboard is feasible as a software-only PoC with the built-in receiver. The initial classifier handles one capture well; live repeatability and the Backspace signature remain to be verified. An IrDA-capable transceiver remains a fallback if the pattern classifier does not generalize to more keys.

## Recommended calibration procedure

- Keep the keyboard and CardputerZero fixed in the same position and aim the keyboard’s IR LED at the receiver.
- Capture one labeled key per window. For each key, do five short taps (about 300 ms down, 700–1000 ms up between taps), then one one-second hold to expose repeat frames.
- Start with `A`, `B`, `Space`, `Enter`, `Backspace`, `Shift`, `Ctrl`, and the four arrow keys. Add the remaining letters and digits after confirming signatures are separable.
- Store raw monotonic edge timestamps together with the label and tap number. Segment press, repeat, and release bursts separately; compare pulse widths and gaps relative to each burst’s first edge.
- Keep a few taps aside as validation samples. Only accept a key mapping if the classifier distinguishes it from the other collected keys across those held-out taps.
