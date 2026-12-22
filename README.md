# xfce4-brightness-plugin

A panel icon that opens a popup with one brightness slider per monitor and a night light.

## Requirements

- XFCE 4.20 on X11, external monitors with DDC/CI enabled in their menu
- `gcc`, `make`, `pkg-config`, and the headers of xfce4-panel, xfconf, GTK 3 and libXrandr
- `ddcutil`; `install.sh` installs it with pacman, so the script is for Arch Linux

## Usage

- Install: `./install.sh` (asks for sudo). Remove: `./install.sh --remove`.
- Click: popup. Scroll on the icon: all monitors +/- 5%.
- Brightness uses DDC/CI through `ddcutil`. Night light sets the XRandR gamma itself (X11 only), so do not run redshift next to it.
- Settings are in xfconf, channel `xfce4-panel`, under `/plugins/plugin-<id>/`.
- The plugin hides itself in XRDP sessions.
- After an xfce4-panel update with a new plugin API, run `./install.sh` again.
- Test without installing: `tests/run.sh OUTDIR` (fake monitors; screen colour changes for some seconds).

## License

MIT, see [LICENSE](LICENSE).
