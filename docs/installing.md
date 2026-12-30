# Installing CrossPad on a computer

Get the file for your system from the
[latest release](https://github.com/CrossPad/crosspad-pc/releases/latest), or a
[development build](#development-builds). To try a pull request, take the `CrossPad-<system>` artifact from its CI run (GitHub
asks you to sign in, and wraps it in a zip).

The packages are not signed with a paid certificate yet, so Windows and macOS
warn on the first start.

## Windows (x64)

Run `CrossPad-Windows-x64-Setup.exe`. It installs for your user only, without
administrator rights, adds a Start menu entry (a desktop icon if you tick it)
and an entry under Apps to uninstall it. `CrossPad-Windows-x64.zip` is the same
program without an installer: unpack it anywhere and run `CrossPad.exe`.

SmartScreen says "Windows protected your PC": press **More info**, then
**Run anyway**.

## macOS (11 or newer, Apple silicon and Intel)

Open `CrossPad-macOS-universal.dmg` and drag CrossPad to Applications.

Gatekeeper refuses the first start ("cannot be opened because the developer
cannot be verified", or "is damaged"). Either right-click CrossPad in
Applications, choose **Open** and confirm (macOS 15 and newer: **System Settings
-> Privacy & Security -> Open Anyway**), or remove the download mark in a
terminal:

    xattr -dr com.apple.quarantine /Applications/CrossPad.app

macOS asks for the microphone and for Bluetooth when CrossPad first uses them.

## Linux (x86_64, Ubuntu 24.04 or newer)

AppImage, nothing to install:

    chmod +x CrossPad-Linux-x86_64.AppImage
    ./CrossPad-Linux-x86_64.AppImage

Without FUSE (some containers), add `--appimage-extract-and-run`. The AppImage
updates itself from the Update app.

Debian package, with a menu entry; update it by installing the newer one:

    sudo apt install ./CrossPad-Linux-x86_64.deb

## Development builds

Every change of `master` that passes the tests replaces the files of the
[release "dev"](https://github.com/CrossPad/crosspad-pc/releases/tag/dev). The
links stay the same:

| System | File |
|---|---|
| Windows | [CrossPad-Windows-x64-Setup.exe](https://github.com/CrossPad/crosspad-pc/releases/download/dev/CrossPad-Windows-x64-Setup.exe), [CrossPad-Windows-x64.zip](https://github.com/CrossPad/crosspad-pc/releases/download/dev/CrossPad-Windows-x64.zip) |
| macOS | [CrossPad-macOS-universal.dmg](https://github.com/CrossPad/crosspad-pc/releases/download/dev/CrossPad-macOS-universal.dmg) |
| Linux | [CrossPad-Linux-x86_64.AppImage](https://github.com/CrossPad/crosspad-pc/releases/download/dev/CrossPad-Linux-x86_64.AppImage), [CrossPad-Linux-x86_64.deb](https://github.com/CrossPad/crosspad-pc/releases/download/dev/CrossPad-Linux-x86_64.deb) |

A development build (`0.4.0-dev.12`) is offered the next one in the Update app,
and the finished release when it is newer. A release offers them with
pre-releases turned on there.

## Adding apps

[Runtime apps](runtime-apps.md) install into any of the packages with
`CrossPad --install-app <folder or zip>` (on macOS the program is
`/Applications/CrossPad.app/Contents/MacOS/CrossPad`). Apps written in Python
need Python 3 on the computer.

## Making the packages

A release build, then CPack (the AppImage has its own script):

    cmake --preset linux-release            # or windows-release, macos-release
    cmake --build --preset linux-release
    cpack --config build-release/CPackConfig.cmake -B dist
    packaging/appimage.sh build-release dist
    python3 packaging/smoke.py dist/<package> smoke   # installs, starts headless, screenshots

Windows needs [Inno Setup 6](https://jrsoftware.org/isinfo.php) for the
installer. A tag `vX.Y.Z` builds and publishes the release
(`.github/workflows/release.yml`).

## Signing

CI signs when the repository has these secrets, and skips the step otherwise:

| Secret | For |
|---|---|
| `MACOS_CERT_P12_BASE64`, `MACOS_CERT_PASSWORD`, `MACOS_SIGN_IDENTITY` | a Developer ID Application certificate |
| `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD` | notarisation (needs the certificate) |
| `WINDOWS_CERT_PFX_BASE64`, `WINDOWS_CERT_PASSWORD` | an Authenticode certificate as a .pfx |

None of the signing steps has been run yet.
