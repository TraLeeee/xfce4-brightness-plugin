<p align="center">
  <img src="docs/popup.png" alt="The plugin popup: one brightness slider per monitor and the night light settings" width="500">
</p>

<h1 align="center">XFCE4 brightness plugin</h1> 

<p align="center">
  <strong>Brightness and night light for external monitors, right in the XFCE panel.</strong>
</p>

<p align="center">
  <a href="https://github.com/TraLeeee/xfce4-brightness-plugin/tags"><img src="https://img.shields.io/github/v/tag/TraLeeee/xfce4-brightness-plugin?sort=semver&amp;label=Version" alt="Latest version"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-blue.svg" alt="License: MIT"></a>
  <img src="https://img.shields.io/badge/XFCE-4.16%2B-2284F2" alt="Desktop: XFCE 4.16 or newer">
  <img src="https://img.shields.io/badge/Display-X11-orange" alt="Display server: X11">
  <img src="https://img.shields.io/badge/Language-C-555555" alt="Language: C">
</p>

<p align="center">
  <a href="https://archlinux.org/"><img src="https://img.shields.io/badge/Tested%20on-Arch%20Linux-1793D1?style=for-the-badge&amp;logo=archlinux&amp;logoColor=white" alt="Tested on Arch Linux"></a>
</p>

XFCE can dim a laptop panel, but it has no slider for external monitors and no built-in night light. This plugin adds both, in a popup that opens from the panel like the calendar does.

## Features

- **One slider per monitor.** It changes the real backlight over DDC/CI, not just the picture.
- **Change all monitors together** with a single checkbox.
- **Scroll on the panel icon** to change every monitor by 5%, with the new level shown next to the icon.
- **Night light** from 6000 K to 2500 K, with a preview while you drag the slider. It ends as soon as you let go.
- **Schedule** with a short fade when it starts and ends.
- **Follows your icon theme.** The icon changes while the night light is active.
- **Stays responsive.** Monitor commands run in the background, and only the newest value is sent during a drag.
- **Leaves remote sessions alone.** The plugin hides itself under XRDP.

## Requirements

| | |
|---|---|
| Desktop | XFCE on X11, with xfce4-panel 4.16 or newer (developed with 4.20) |
| Monitors | DDC/CI supported, and enabled in the monitor's own menu |
| Runtime | [`ddcutil`](https://www.ddcutil.com/), GTK 3, xfconf, libXrandr |
| Build | C compiler, `make`, `pkg-config`, and the development headers of the libraries above and of xfce4-panel |

Wayland is not supported.

## Installation

```bash
git clone https://github.com/TraLeeee/xfce4-brightness-plugin.git
cd xfce4-brightness-plugin
./install.sh
```

Run the script as your normal user. It asks for `sudo` when needed, and it:

1. installs `ddcutil` and what the build needs, then builds and installs the plugin,
2. loads the `i2c-dev` kernel module and applies the device permissions,
3. checks that each monitor answers.

Then add the icon where you want it: right-click a panel, choose *Panel → Add New Items…*, and add **Brightness**. To move it later, right-click the icon and choose *Move*.

To update, run `git pull` and `./install.sh` again. The icon and its settings stay, and the panel restarts to load the new version.

A line such as `VCP 10 C 100 100` in the final check means that the monitor can be controlled. To run that check again later: `tools/check-monitors.sh`.

### Distributions

The script knows the package managers of the distributions below. Only Arch Linux was tried on a real desktop with real monitors. On the others the plugin is built and `make check` is run in a container, so the panel itself was not started there.

| Distribution | xfce4-panel |
|---|---|
| Arch Linux | 4.20 |
| Debian 12, 13 | 4.18, 4.20 |
| Ubuntu 22.04, 24.04, 26.04 | 4.16, 4.18, 4.20 |
| Fedora | 4.20 |
| openSUSE Tumbleweed | 4.20 |
| Alpine | 4.20 |

On any other distribution, install the requirements yourself and run the script: it skips what it does not know.

### By hand, or for a package

```bash
make
sudo make install
sudo modprobe i2c-dev
```

`make install` asks xfce4-panel where its plugins are, so the files land in the right directory on every distribution. It takes `DESTDIR`, and `PREFIX`, `LIBDIR` and `LOCALEDIR` if you want other places. The package has to depend on `ddcutil`.

Your user needs read and write access to `/dev/i2c-*`, and `i2c-dev` has to be loaded at boot. The `ddcutil` package of your distribution may already take care of both.

### Uninstall

Right-click the icon and choose *Remove*, which also deletes its settings. Then:

```bash
./install.sh --remove
```

`ddcutil` stays installed.

## Usage

| Action | Result |
|---|---|
| Click the icon | Open or close the popup |
| <kbd>Esc</kbd>, or click outside | Close the popup |
| Scroll on the icon | All monitors ±5%, and show the new level |
| Hover over the icon | Show the current levels |

With **Only at these hours** checked, the night light follows the schedule. Without it, the night light stays on for as long as the switch is on.

## Settings

The popup saves everything by itself. The values are stored in xfconf, in the `xfce4-panel` channel under `/plugins/plugin-<id>/`:

| Key | Default | Meaning |
|---|---|---|
| `linked` | `false` | Change all monitors together |
| `night-light` | `false` | Night light switch |
| `temperature` | `4500` | Colour temperature in kelvin, 2500 to 6000 |
| `schedule` | `true` | Use the night light only at set hours |
| `from`, `to` | `1080`, `360` | Start and end, in minutes after midnight (18:00 and 06:00) |

Brightness is not stored: the plugin reads it from the monitor.

## Troubleshooting

<details>
<summary><b>"No answer. Is the monitor on, with DDC/CI enabled in its menu?"</b></summary>

Enable DDC/CI in the monitor's own menu, then run `ddcutil detect`. Some docks, adapters and KVM switches do not pass DDC/CI through.
</details>

<details>
<summary><b>"No permission for /dev/i2c-N"</b></summary>

Log out and in again. If that does not help, run `tools/check-monitors.sh`: it names the group that may use the device, and the command that adds you to it. If the group is `root`, your distribution did not install the udev rule that comes with `ddcutil`.
</details>

<details>
<summary><b>"The i2c-dev kernel module is not loaded"</b></summary>

Run `sudo modprobe i2c-dev`. To load it at every boot, create `/etc/modules-load.d/i2c-dev.conf` with the line `i2c-dev`.
</details>

<details>
<summary><b>The night light flickers or has the wrong colour</b></summary>

Stop other programs that change the screen colours, such as Redshift. They write to the same gamma tables. A colour calibration is no problem: the night light works on top of it, and gives it back when it ends.
</details>

<details>
<summary><b>The icon is gone after an XFCE upgrade</b></summary>

Run `./install.sh` again to rebuild the plugin for the new panel version.
</details>

## How it works

- **Brightness:** the plugin finds the I²C bus of each output in `/sys/class/drm`, then reads and writes VCP feature `0x10` with `ddcutil`. It runs at most one command per monitor at a time.
- **Finding the bus:** Xorg and the kernel do not always give an output the same name, so the plugin compares the EDID of the monitor on both sides, and uses the name only when that leaves a doubt. If the kernel shows no bus at all, `ddcutil` gets the EDID and looks for the monitor itself, which is slower.
- **Night light:** the colour temperature becomes a tint on the gamma ramp of every output, set with XRandR. The ramp that was there before is kept and put back afterwards. The tint is set again every 30 seconds and after a monitor change, because a mode change can reset it.

The plugin runs in its own process, so a crash does not take the panel down.

## Development

```bash
make                       # build libbrightness.so
make check                 # tests that need no screen and no monitor
tests/run.sh /tmp/out      # all tests, without installing
tests/distros.sh           # build and `make check` on other distributions, in containers
```

`make check` uses a fake `ddcutil`, a fake `/sys/class/drm` and a fake screen, so it runs anywhere. `tests/run.sh` also loads the plugin into a normal window. Your brightness does not change, but the screen colours do for a few seconds, and it expects two connected monitors on I²C buses 6 and 11, so adjust `tests/harness.c` and `tests/run.sh` to your own setup.

| File | Purpose |
|---|---|
| `src/plugin.c` | The icon on the panel; holds the rest together |
| `src/popup.c` | The window with the sliders |
| `src/tooltip.c` | The tooltip, and the level shown while scrolling |
| `src/monitor.c` | Brightness of each monitor, through `ddcutil` |
| `src/connector.c`, `src/edid.c` | Finding the I²C bus of a monitor |
| `src/night.c` | Colour temperature, schedule and fade |
| `src/display-x11.c` | Outputs and gamma; the only file that uses X11 |
| `brightness.desktop` | Plugin entry for the panel |
| `install.sh` | Installer and uninstaller |
| `tools/check-monitors.sh` | Asks each monitor for its brightness and explains failures |
| `po/` | Texts to translate; add a `LANG.po` file here |
| `tests/` | The tests, with their fake `ddcutil` and fake screen |

To try the popup code for panels older than 4.20 on a newer panel, build with `make CPPFLAGS=-DBRIGHTNESS_OWN_POPUP`.

Bug reports and pull requests are welcome. For a monitor problem, please include the output of `ddcutil detect`, with serial numbers removed.

## License

[MIT](LICENSE)
