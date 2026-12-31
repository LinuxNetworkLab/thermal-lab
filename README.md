# Thermal Lab

**By [Linux Network Lab](https://github.com/LinuxNetworkLab)**

A lightweight, native **GTK4 + Libadwaita** Linux desktop application that drives the built-in USB HID digital status display on compatible AIO liquid CPU coolers (USB `2e3c:0a12`, including the **Enermax LIQMAX IV** and **Enermax LIQTECH XTR** series).

> **Disclaimer:** Thermal Lab is an independent, unofficial open-source project and is not affiliated with, sponsored by, or endorsed by Enermax. All product names and trademarks belong to their respective owners.

## Features
- **Live Pump-Head Preview** showing the active metric and USB HID connection status
- **Smooth Metric Rotation** — alternates cleanly between GPU and CPU temperature (default: 5 seconds each) without flicker or blanking
- **Optional Fan / Pump RPM** readout via Linux `hwmon`
- **Zero-Overhead GPU Monitoring** — reads NVIDIA GPUs directly via `libnvidia-ml.so.1` (NVML) and AMD/Intel GPUs via DRM `hwmon`
- **Celsius (°C) and Fahrenheit (°F)** support
- **Background Mode & Autostart** — close the window and the pump screen keeps updating; reopen anytime from your Applications launcher
- **Headless Mode** — run `thermal-lab --daemon` with zero GUI using your saved settings

## Supported Hardware
- USB HID `2e3c:0a12` (tested on **Enermax LIQMAX IV 240mm** on CachyOS / GNOME Wayland; shares controller protocol with **Enermax LIQTECH XTR**)

## Quick Build & Install

### Dependencies
- `gcc`, `pkg-config`, `gtk4`, `libadwaita`

### Build & Run
```bash
make
./build/thermal-lab
```

### Add to Applications Menu (no root needed)
```bash
make install-user
```

### One-Time USB HID Permission Rule (udev)
To allow non-root desktop apps (and Flatpak) to write to `/dev/hidraw*` for `2e3c:0a12`, install the udev rule once:
```bash
sudo install -Dm644 data/70-thermal-lab.rules /etc/udev/rules.d/70-thermal-lab.rules
sudo udevadm control --reload-rules && sudo udevadm trigger
```
*(The rule is numbered `70` — below `73-seat-late.rules` — so systemd applies `TAG+="uaccess"` automatically.)*

## Packaging & Distribution

### Flatpak / Flathub
1. Add a screenshot of Thermal Lab running on your desktop to your repository and reference it in `<screenshots>` inside `data/io.github.linuxnetworklab.ThermalLab.metainfo.xml`.
2. Build and test locally (requires `flatpak-builder` and `org.gnome.Sdk//48`):
   ```bash
   flatpak-builder --user --install --force-clean build-dir packaging/flatpak/io.github.linuxnetworklab.ThermalLab.yml
   flatpak run io.github.linuxnetworklab.ThermalLab
   ```
3. Submit to [Flathub](https://docs.flathub.org/docs/for-app-authors/submission/) using the manifest in `packaging/flatpak/`.

### Arch Linux / CachyOS (AUR)
A ready-to-use `PKGBUILD` is in `packaging/aur/PKGBUILD`. Tag a `v1.0.0` release on GitHub, update `sha256sums`, and build with `makepkg -si`.

## Credits & License
- USB HID `2e3c:0a12` protocol reverse-engineered by **sungwookson** ([liquidctl PR #903](https://github.com/liquidctl/liquidctl/pull/903)).
- Licensed under the **GNU General Public License v3.0 or later** (`GPL-3.0-or-later`). See [LICENSE](LICENSE).
