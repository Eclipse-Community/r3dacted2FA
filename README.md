# r3dacted2FA

A small TOTP (2FA code) app for Windows XP SP3 and later, with a plain native Win32 UI and no QR codes. You paste a secret key, give it a name, and the app shows the code.

## Why the NTP check

TOTP codes depend on the clock. On machines where Windows time sync is turned off, the clock drifts and the codes stop working. On launch r3dacted2FA asks an NTP server for the correct time. It measures how far off the local clock is and applies that offset to the codes. **It never changes the system clock**, so it needs no admin rights.

- At startup, codes show `syncing...` until the time check succeeds, so you can't copy a wrong code by accident. If a check fails, the app tries again every 3 s, up to 4 times. That gives you time to click Allow in a firewall prompt.
- After each successful sync, the measured offset is saved as the **fallback offset**. If NTP can't be reached on a later run, the codes use that saved offset. The clock drifts over time, so the saved offset slowly goes stale. The app keeps retrying NTP every 30 s.
- **Resync time** asks the server again whenever you want.
- The clock line also shows the time in **UTC**, which is what the codes are based on. If NTP fails and codes are using the PC's own clock, both bottom lines turn red. A wrong Windows time zone can make the local time look right while UTC is hours off, so compare the UTC time with another device.

Set your servers in **Settings**. Separate them with commas; they are tried in order. Each one can be `host`, `host:port`, an IPv4 address or `[IPv6]:port`. The defaults are `gateway, pool.ntp.org, time.nist.gov`.

The special entry `gateway` means the PC's default gateway (your router), looked up again at each sync. Many routers run an NTP server, which is fast and keeps the request on your LAN. The gateway gets a short 400 ms timeout, so a router without NTP adds less than a second before the public servers are tried. Inside a VM with NAT, the gateway is the hypervisor's virtual router, not your real one. In that case, enter the real router's IP instead. You can also edit the fallback offset there (in seconds; decimals are allowed).

If a firewall (COMODO etc.) asks, allow outbound UDP port 123 for `r3dacted2FA.exe`. A rebuilt exe may need allowing again.

## Usage

- **Add...**: name, base32 secret (spaces and dashes are ignored), digits (6/7/8) and period (default 30 s). SHA-1 only, which covers nearly every site.
- **Copy code**: copies the selected code. Double-click, Enter or Ctrl+C do the same.
- **Edit...**: changes the selected account's name, secret, digits or period (F2 also works).
- **Remove**: removes the selected account (Delete key also works).
- Codes turn red in the last 5 seconds.

## Storage

The app is portable: it keeps `accounts.dat` and `settings.ini` in the same folder as `r3dacted2FA.exe`. Settings shows that folder.

- If that folder isn't writable (for example under Program Files), the files go to `%APPDATA%\r3dacted2FA` instead.
- Older versions stored the files in `%APPDATA%\r3dacted2FA`. They are moved next to the exe automatically on first launch.

### Account file protection

Pick one in Settings. Switching re-saves `accounts.dat` straight away.

- **Windows account (DPAPI)**, the default: only the same Windows user on the same PC can open the file. If you copy the folder to another PC, the settings come along but the accounts don't.
- **Master password**: the file is encrypted with AES-256-CTR. The key comes from your password via PBKDF2-HMAC-SHA1 (300,000 iterations, random salt), and an HMAC-SHA1 detects tampering. It works on any PC, and the app asks for the password at every start. If you forget the password, the accounts can't be recovered.
- **None**: secrets are saved as plain text. Anyone who can read the file can generate your codes. The app warns you before switching to this.

## Building

Requirements: VS2017 Build Tools with **Windows XP support for C++** (the v141_xp toolset and Windows 7.1A SDK).

```
build.bat
```

The icon is white "2FA" pixel art on a red rounded badge, drawn on a 16×16 grid stored in `tools\make_icon.ps1`. Running that script regenerates `assets\icon.svg` and `src\r3dacted2fa.ico` (sizes 16/32/48/64 as XP-compatible bitmaps, plus a 256 PNG).

The output is `build\r3dacted2FA.exe`: a single x86 exe with the static CRT, subsystem 5.01, and `/arch:IA32` so it also runs on CPUs without SSE2.
