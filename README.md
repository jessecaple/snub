# SNUB

Snapback Neutralizing Uinput Bridge: a Linux filter for left-stick snapback on
the Xbox Elite Series 2 controller.

On a worn Elite 2, letting go of the left stick after a hard push can make it
bounce past center and register a short flick the other way. SNUB reads the
controller through evdev, holds those rebounds at center, and passes
everything else to a virtual controller, "Filtered Xbox Elite Series 2".

It works over USB (`045e:0b00`) and Bluetooth (`045e:0b22`). It's
experimental.

## Try it

Stop the service if it's installed, close any game, connect the controller,
and run:

```bash
make test all
./snub
```

If opening the controller is denied, use `sudo ./snub` or install the udev
rule below.

## Install

```bash
./install.sh
```

`./install.sh` builds and tests SNUB, copies it to `~/.local/libexec/snub`, installs a udev rule, and starts the systemd user service `snub.service`. It asks for `sudo` only when the rule is new or has changed.

The service waits until the controller connects and starts again after a disconnect. `./uninstall.sh` removes everything except your settings.

For Bluetooth, connect the controller over Bluetooth during the first install, then turn it off and on once afterward. Fedora blocks desktop users from reading Bluetooth input devices, so the udev rule allows access for that controller's address. Later installs keep that address even when the controller is off. After pairing a different controller, connect it and run `./install.sh` again.

## Settings

Settings are in `~/.config/snub/snub.conf`; restart the service after editing.
A blank value uses the default. Environment variables with the same names
override the file. Percentages are of the stick's travel from center. The
defaults were tuned on one worn controller.

| Setting              | Default | Effect                                                         |
| -------------------- | ------- | -------------------------------------------------------------- |
| `DEADZONE_PERCENT`   | 6       | Movement treated as center                                     |
| `STRONG_PERCENT`     | 70      | Push after which a quick reversal may be snapback              |
| `COMMIT_PERCENT`     | 80      | Reversal that passes at once; rebounds stay below it           |
| `CROSSING_PERCENT`   | 25      | Smallest jump across center that counts as a fast crossing     |
| `CROSSING_WINDOW_MS` | 24      | Longest time that jump can take                                |
| `GATE_MS`            | 13      | How long slower reversals are held                             |
| `SNAP_PARTIAL_MS`    | 35      | When a suspected snapback that holds steady passes             |
| `SNAP_HARD_MS`       | 120     | Longest hold                                                   |
| `NEUTRAL_RESET_MS`   | 50      | Rest at center after which the next movement starts fresh      |
| `VERBOSE`            |         | 1 logs each decision, 0 doesn't; blank logs only in a terminal |

## Caveats

- Steam loses direct access to every Bluetooth Elite Series 2 on the machine
  until you uninstall, even while SNUB isn't running. Otherwise Steam would
  read around the filter through hidraw. Linux doesn't expose the controller's
  address to hidraw rules, so the rule can't name one controller.
- The udev rule lets the logged-in desktop user write to `/dev/uinput`, which
  any of their programs can use to create virtual input devices. Steam's own
  udev rules already grant this.
- While SNUB runs, games see only the virtual controller, which has no rumble.
- Only the left stick is filtered, and only the first Elite Series 2 found.

## Hardware and Linux details

- Over Bluetooth the controller claims to have every keyboard key. Copying
  those would make udev class the virtual controller as a keyboard, so only
  codes from `BTN_MISC` up are forwarded. All its real buttons are in that
  range.
- Steam and SDL identify controllers partly by name. Renaming the virtual
  controller loses its per-controller settings.
- After `SYN_DROPPED` the kernel has discarded events, so SNUB reads the
  controller's current state. Without that a button could stay held.

## License

MIT
