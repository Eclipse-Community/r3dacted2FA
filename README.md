# r3dacted2FA

This is my first foray into creating an application built completely with AI, in this case, Claude Opus 5.5. I have tested this fairly well and I don't think there is any way to mess it up without immediately catching an error, so I'd call it good enough™.

If this triggers you, go ahead, rebuild the application, because I can't. Nobody else wanted to build it for me the times I've asked for someone, anyone, to make it before. So if you want no AI, you're going to have to do it yourself.

A small TOTP (2FA code) app for Windows XP SP2 and later, with a plain native Win32 UI. You paste a secret key, give it a name, and the app shows the code.

<img width="518" height="375" alt="image" src="https://github.com/user-attachments/assets/2a88d6cc-dc03-439b-abff-a567778f73ff" />

## Why the NTP check

TOTP codes depend on the clock. On machines where Windows time sync is turned off, the clock drifts and the codes stop working. On launch r3dacted2FA asks an NTP server for the correct time. It measures how far off the local clock is and applies that offset to the codes. **It never changes the system clock**, so it needs no admin rights.

- At startup, codes show `syncing...` until the time check succeeds, so you can't copy a wrong code by accident. If a check fails, the app tries again every 3 s, up to 4 times. That gives you time to click Allow in a firewall prompt.
- After each successful sync, the measured offset is saved as the **fallback offset**. If NTP can't be reached on a later run, the codes use that saved offset. The clock drifts over time, so the saved offset slowly goes stale. The app keeps retrying NTP every 30 s.
- **Resync time** asks the server again whenever you want.
- The clock line also shows the time in **UTC**, which is what the codes are based on. If NTP fails and codes are using the PC's own clock, both bottom lines turn red. A wrong Windows time zone can make the local time look right while UTC is hours off, so compare the UTC time with another device.

Set your servers in **Settings**. Separate them with commas; they are tried in order. Each one can be `host`, `host:port`, an IPv4 address or `[IPv6]:port`. The defaults are `gateway, pool.ntp.org, time.nist.gov`.

The special entry `gateway` means the PC's default gateway (your router), looked up again at each sync. Some routers may run an NTP server, which is fast and keeps the request on your LAN. The gateway gets a short 400 ms timeout, so a router without NTP adds less than a second before the public servers are tried. Inside a VM with NAT, the gateway is the hypervisor's virtual router, not your real one. In that case, it will not work there and fall back to a public ntp server. You can also edit the fallback offset there (in seconds; decimals are allowed).

If a firewall (COMODO, etc.) asks, allow outbound UDP port 123 for `r3dacted2FA.exe`.

## Usage

- **Add...**: name, base32 secret (spaces and dashes are ignored), digits (6/7/8) and period (default 30 s). SHA-1 only, which covers nearly every site.
- **Copy code**: copies the selected code. Double-click, Enter or Ctrl+C do the same.
- **Edit...**: changes the selected account's name, secret, digits or period (F2 also works).
- **Remove**: removes the selected account (Delete key also works).
- Codes turn red in the last 5 seconds.

## Storage

On first launch the app asks how to protect your accounts. The choice also decides where `accounts.dat` and `settings.ini` are kept:

| Protection | Saved in | Why |
|---|---|---|
| **Windows account (DPAPI)** | `%APPDATA%\r3dacted2FA` | Only this Windows user on this PC can open it, so it belongs in that user's profile. |
| **Master password** | next to `r3dacted2FA.exe` (portable) | Works on any PC, so it travels with the exe. |
| **None** | next to `r3dacted2FA.exe` (portable) | Plain text, readable anywhere. |

- You can change the protection later in Settings, which shows where the file will be saved. Switching re-saves `accounts.dat` straight away and moves both files to the matching folder.
- If the exe's folder isn't writable (for example under Program Files), every option saves in `%APPDATA%\r3dacted2FA`.
- At startup the app uses `accounts.dat` from next to the exe if there is one, otherwise the one in `%APPDATA%\r3dacted2FA`. A file in the wrong folder for its protection is moved, and the app tells you.
- A move never overwrites an `accounts.dat` that is already in the destination (for example one from another copy of the app). You get an error instead.

### Account file protection

- **Windows account (DPAPI)**: only the same Windows user on the same PC can open the file.
- **Master password**: the file is encrypted with AES-256-CTR. The key comes from your password via PBKDF2-HMAC-SHA1 (300,000 iterations, random salt), and an HMAC-SHA1 detects tampering. The app asks for the password at every start. If you forget the password, the accounts can't be recovered.
- **None**: secrets are saved as plain text. Anyone who can read the file can generate your codes. The app warns you before you choose this.

## r3dacted Time Sync (companion app)

`r3dactedTimeSync.exe` is a small replacement for Windows time sync, for PCs where the Windows Time service is off or doesn't work. Unlike r3dacted2FA, it **does set the system clock**, so it needs admin rights.

<img width="456" height="399" alt="image" src="https://github.com/user-attachments/assets/bbbbc739-0467-428a-b044-8b8ad211565a" />

Run it to open the settings window:

- **NTP servers**: same format as r3dacted2FA, default `gateway, pool.ntp.org, time.nist.gov`.
- **Sync every N minutes** (1 to 1439, default 480 = 8 hours; a PC clock usually drifts only a few seconds a day) and **Also sync when Windows starts**.
- **Install / Update** copies the program to `Program Files\r3dactedTimeSync`, saves `settings.ini` there, creates a scheduled task that runs `r3dactedTimeSync.exe /sync` as SYSTEM, adds a Start menu shortcut, and starts a first sync right away. Click it again after changing settings.
- **Sync now** syncs once from the window. **Uninstall** removes the task, shortcut and files.
- The status box shows the install state, the time zone, whether the Windows Time service is running, and the last lines of `sync.log`.

Each sync tries the servers up to 6 times, 10 s apart, because at startup the network may need a moment. If the clock is off by 50 ms or more, it is set; every result goes into `sync.log` next to the exe.

- The clock is set in UTC, so **the Windows time zone must be right**. A wrong time zone gives the right UTC but a wrong local time.
- On Vista and later it is one task (`r3dactedTimeSync`) with both triggers. It also runs on battery and catches up on runs missed while the PC was off. On XP, Task Scheduler 1.0 allows one trigger per task, so startup sync is a second task, `r3dactedTimeSync-Startup`.
- If the Windows Time service is also running and syncing, the two may both adjust the clock. That's harmless as long as both are right.
- A firewall must allow outbound UDP port 123 for `r3dactedTimeSync.exe`. Install starts a sync immediately so any firewall prompt shows up while you're there.

## Building

Requirements: VS2017 Build Tools with **Windows XP support for C++** (the v141_xp toolset and Windows 7.1A SDK).

```
build.bat
```

The icons are white pixel-art letters on a red rounded badge ("2FA" and "NTP"), drawn on 16×16 grids stored in `tools\make_icon.ps1`. Running that script regenerates `assets\icon.svg`, `src\r3dacted2fa.ico`, `assets\timesync.svg` and `timesync\timesync.ico` (sizes 16/32/48/64 as XP-compatible bitmaps, plus a 256 PNG).

The output is `build\r3dacted2FA.exe` and `build\r3dactedTimeSync.exe`: single x86 exes with the static CRT, subsystem 5.01, and `/arch:IA32` so they also run on CPUs without SSE2.
