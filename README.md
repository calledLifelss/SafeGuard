# <img src="safeguard.svg" width="36" alt=""> SafeGuard

SafeGuard watches available RAM on Fedora KDE and pauses eligible apps when memory runs low. The recovery screen lets you resume one app at a time to save your work, close apps to free memory, or resume everything.

[Build on Fedora](#build-on-fedora) · [Settings](#scope-and-settings) · [Commands](#commands)

![SafeGuard recovery preview showing RAM history and four paused sample apps](recovery.png)

SafeGuard is written in C with GTK 3. It runs as a user service and checks Linux `MemAvailable` every half second. Open **SafeGuard** from the KDE launcher or the mint shield in the system tray. **Preview recovery** uses sample apps and leaves desktop workloads alone.

## Recover your work

SafeGuard warns below 2 GiB. Below 1 GiB it requests a pause for eligible app groups, displays a fullscreen recovery window and launches KDE System Monitor on its Processes page. If memory first drops below 500 MiB, the built-in controls appear immediately and the external monitor waits until 500 MiB is available. **System Monitor** also launches it manually.

1. Check the memory and process count for each group. Hover over its name for the full systemd unit. An editor, its builds and an emulator can share one group.
2. Click **Resume** on an app you want to save. Switch to that app, save your work and close it normally to free RAM.
3. Use **End…** only for work you can discard. After confirmation, SafeGuard requests termination of the group's direct processes with `SIGTERM` and unfreezes the group. Some apps ignore this request. System Monitor offers individual process controls.
4. Click **Resume everything** or press **Ctrl+Shift+R** in the recovery window. Closing the window during recovery also resumes the apps. They resume in stages, starting with smaller groups. To prevent an immediate repeat, automatic pauses rearm after 15 seconds once available RAM is at least 256 MiB above the trigger.

Pausing normally preserves in-memory state. It does not save files or release the RAM already allocated. Applications may lose network connections, and an out-of-memory kill or a system crash can still lose work.

## Scope and settings

**Settings** adjusts the pause and warning thresholds, automatic launch of System Monitor and a comma-separated list of case-insensitive substrings to exclude from systemd unit names. The file is `~/.config/safeguard/settings.ini`. The graph keeps 60 seconds of data in memory.

SafeGuard scans the current user's `app.slice` at the time of the trigger. It considers `app-` services and scopes, plus D-Bus app services with a visible desktop entry. It skips autostart units, its own group, already paused groups, known desktop infrastructure, and common VPN and proxy names. Apps in other slices, newly opened apps and unrecognized services keep running. Memory values reflect `memory.current` for the whole group, including cache and child groups. Counts show direct processes.

The monitor lives in `background.slice`. It records each group's name and cgroup inode under `$XDG_RUNTIME_DIR/safeguard/` before writing to `cgroup.freeze`. A systemd watchdog watches the event loop. On exit or a crash, `ExecStopPost` runs a separate cleanup process to thaw matching groups. The same check runs at startup.

## Commands

| Command | Purpose |
| --- | --- |
| `safeguard` | Start the installed service if needed and show the dashboard |
| `safeguard --demo` | Preview the controls with sample apps |
| `safeguard --status` | List available RAM and eligible groups without pausing anything |
| `safeguard --resume` | Ask the running service to resume every group it paused |
| `systemctl --user stop safeguard.service` | Stop monitoring and trigger cleanup |
| `systemctl --user disable --now safeguard.service` | Stop and disable login startup |
| `journalctl --user -u safeguard.service` | Review recovery events and service errors |

## Build on Fedora

The app needs cgroup v2, a systemd user manager and a graphical session. Install the dependencies, then build and install as your regular desktop user.

```sh
sudo dnf install git gcc make pkgconf-pkg-config gtk3-devel libayatana-appindicator-gtk3-devel systemd-devel desktop-file-utils libnotify plasma-systemmonitor
git clone https://github.com/calledLifelss/SafeGuard.git
cd SafeGuard
make
make test
make enable
```

The tests use a disposable systemd service running `sleep` and a separate runtime directory. `make install` installs the binary, icon, launcher and user unit without starting it. After upgrading, `systemctl --user restart safeguard.service` loads the new version. `make uninstall` removes the installation and keeps your settings.
