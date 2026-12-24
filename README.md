# LED Bridge

Controls Bluetooth LED strips (names like `LEDBLE-01-ABCD`) from Android, Windows, macOS and iOS, directly or through a phone, and offers an API to your other devices and scripts. Nothing talks to a cloud service or any other third party. All apps speak English and Romanian.

```
strip  <-- Bluetooth LE -->  phone (LED Bridge)  <-- LAN or Bluetooth -->  PC, scripts, ...
strip  <-- Bluetooth LE -->  PC, Mac or iPhone   <-- LAN -->  scripts, other devices
```

| Folder      | What it is                                                                     |
| ----------- | ------------------------------------------------------------------------------ |
| `android/`  | The phone app and API server (Java, Android 7+)                                |
| `client/`   | The Windows client and API server (C++17, CMake, wxWidgets), and its installer |
| `apple/`    | The app for macOS 13+ and iOS 16+ (Swift, SwiftUI)                             |
| `protocol/` | The commands of every supported strip, and the test values all apps share      |
| `API.md`    | The API, for your own programs                                                 |
| `.github/`  | Builds, tests and packages everything on GitHub                                |

## Choose your strip

Close every app that is connected to the strip; it accepts one connection at a time and hides while it is connected. Do **not** pair it in the Bluetooth settings of the phone or PC.

At first start, and later under **Choose LED strip**, the app lists nearby devices whose name starts with `LED`. Supported are `LEDBLE`, `LEDCAR-00`, `LEDCAR-01`, `LEDDMX`, `LEDSMART`, `LEDSTAGE`, `LEDSUN` and `LEDLIKE`. Others are shown but cannot be chosen, because their commands are different or unknown.

The password `A1234567` is the default. Change it only if you set another one there.

## Android

`...-android-all.apk` fits every phone, tablet and emulator with Android 7 or newer, because the app has no processor-specific code.

## Windows

| Package            | Settings are kept in             |
| ------------------ | -------------------------------- |
| `...-setup.exe`    | `%LOCALAPPDATA%\LedBridgeClient` |
| `...-nosetup.zip`  | `%LOCALAPPDATA%\LedBridgeClient` |
| `...-portable.zip` | `data` next to the program       |

Each exists for `x64`, `x86` and `arm64`. The client needs Windows 10 version 1703 or newer, and Bluetooth LE to reach a strip directly. *Connect to* decides how it reaches the light:

| Choice                           | What the client does                                                                                                                                                    |
| -------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Automatic                        | Uses the phone if it is on the LAN, else the strip directly, else a phone over Bluetooth. If the phone cannot reach the strip for 10 seconds, it tries the strip itself |
| Phone, over LAN / over Bluetooth | Only goes through the phone                                                                                                                                             |
| Strip, directly                  | Never uses the phone                                                                                                                                                    |

While the client is connected directly, the phone keeps *looking for* the strip. It gets the strip back a few seconds after you close the client or choose one of the phone options.

### Through a phone, over LAN

1. Install LED Bridge on the phone, allow what it asks for and choose the strip.
2. In the client choose **Pair phone (QR)**, on the phone **Pair a computer**, scan and tap **Allow**.

The PC finds the phone by itself on the same Wi-Fi, or on the phone's hotspot.

### Through a phone, over Bluetooth

1. Allow the PC once with the QR code, as above. This works over LAN and Bluetooth alike.
2. Open the Bluetooth settings on the phone and leave them open, so that the PC can see it.
3. In Windows open **Settings > Bluetooth & devices > Add device > Bluetooth**, pick the phone and confirm the number on both. This is needed once. Windows may then show the phone as *Paired* and not *Connected*; that is fine.
4. LED Bridge on the phone must be running and say *Bluetooth: ready as "..."*.
5. In the client set *Connect to* to **Phone, over Bluetooth**.

### API of the PC

**API for other devices** lets scripts and other devices control the light through the PC while the client runs. It is off until you turn it on. Windows then asks once whether the client may accept connections; allow private networks. **Create API token** gives you a ready-made `curl` command.

## macOS and iOS

Unpack the `.zip` for your processor (`arm64` for Apple Silicon, `x86_64` for Intel) and move the app to *Applications*. It is not notarized by Apple, so macOS blocks the first start: open **System Settings > Privacy & Security** and choose **Open Anyway**.

The `.ipa` is unsigned. iPhones install it only after it was signed with an Apple ID, for example with Xcode or a sideloading tool.

Both can connect to the strip directly, or through a phone over LAN: choose *Phone, over LAN*, enter the address that LED Bridge shows on the phone, and scan the pairing code with the phone.

## If something does not connect

| Problem                                  | Try                                                                                                                      |
| ---------------------------------------- | ------------------------------------------------------------------------------------------------------------------------ |
| The strip is not listed or not found     | Close other LED apps, and LED Bridge on other devices with **Stop**; move closer; power the strip off and on             |
| Android 11 or older finds nothing        | Turn on Location; old Android versions hide Bluetooth devices without it                                                 |
| Connected, but the light does not react  | The app can set a password. Enter it where you choose the strip; the strip does not always say that a password was wrong |
| PC cannot find the phone on Wi-Fi        | Some routers and guest networks isolate devices. Use the hotspot or Bluetooth                                            |
| PC cannot reach the phone over Bluetooth | Remove the phone in Windows' Bluetooth settings and pair it again; restart LED Bridge on the phone                       |
| Android stops the app after a while      | Allow unrestricted battery use for LED Bridge in Android's settings                                                      |

## Security

- The API answers only devices on its own private network, and Bluetooth devices paired with the phone.
- Every device has its own random 256-bit token. Only a hash is stored, and **Remove** revokes it.
- LAN traffic uses TLS. During pairing the client makes the phone prove that it scanned the QR, then pins the phone's certificate, so another device cannot pose as the phone.
- The strip itself has no real protection: anyone in Bluetooth range can control it while nothing else is connected to it. That is how the hardware works.

## Build on GitHub

Make this folder the root of a GitHub repository. Every push builds and tests all apps; the packages are under **Actions**, at the bottom of the run. Pushing a tag such as `v2.0.0` also publishes them as a release. 

Android only updates an installed app when both were signed with the same key. Without your own key GitHub signs every build with a new one. To keep one key, add these repository secrets:

| Secret                                                                   | Value                         |
| ------------------------------------------------------------------------ | ----------------------------- |
| `ANDROID_KEYSTORE_BASE64`                                                | The keystore file, as Base64  |
| `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`, `ANDROID_KEY_PASSWORD` | As chosen when it was created |

## Build yourself

Android: open `android/` in Android Studio. After that `gradlew assembleDebug` also works, with `JAVA_HOME` pointing at Android Studio's `jbr` folder.

Windows client with Visual Studio 2026, which downloads and builds wxWidgets by itself; use `msvc-x86` or `msvc-arm64` for the others:

```powershell
cd client
cmake --preset msvc-x64
cmake --build --preset msvc-x64
ctest --preset msvc-x64
```

The presets `mingw64-release` and `mingw32-release` use MSYS2 with a static wxWidgets 3.2.12 instead; pass `-DWX_ROOT=...` if it is somewhere else. `client/installer/package.ps1` makes the packages, and the setup too if you pass it the `ISCC.exe` of Inno Setup, which `install-inno.ps1` next to it can install.

macOS and iOS, on a Mac with Xcode and `brew install xcodegen`:

```sh
cd apple
sh generate.sh
open LedBridge.xcodeproj
```

Third-party code: nlohmann/json, qrcodegen, wxWidgets, ZXing, AndroidX, SwiftNIO, Swift Certificates and Swift Crypto; see `licenses/`.
