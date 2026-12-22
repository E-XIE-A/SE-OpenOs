# SE OpenOS native iOS app shell

This is a native SwiftUI application shell for the iPhone SE (2nd generation, 2020), target profile `iPhone12,8`, A13 Bionic, iOS 16.5. It is an ordinary sandboxed app; it does not replace iOS, SpringBoard, the lock screen, Control Center, the kernel, or Apple's secure boot chain.

## What it does

- Provides a full-screen phone-style home screen, lock-screen preview, app launcher, settings, control-center preview, notifications and demo apps.
- Keeps demo notes, toggles, and fictional content in SwiftUI in-memory state only.
- Requests no Photos, Contacts, Camera, Microphone, Location, or other personal-data permissions.
- Does not send SMS, place calls, record audio, read the camera roll, browse externally, or control radios/brightness/audio hardware. Those app screens are demonstrations only.

## What it cannot do

- Replace Apple's OS or boot chain.
- Become a native system launcher while running as an ordinary app.
- Install firmware, run exploits, modify partitions, or flash a kernel.
- Confirm A13 hardware behavior merely from a simulator test.

## Build locally

Windows does not include Apple's Xcode or iOS SDK. On macOS with Xcode and XcodeGen (the selected simulator is a generic modern iPhone, not an SE 2/A13 simulator):

```sh
xcodegen generate --spec project.yml
xcodebuild test -project SEOpenOS.xcodeproj -scheme SEOpenOS -destination 'platform=iOS Simulator,name=iPhone 16e'
xcodebuild -project SEOpenOS.xcodeproj -scheme SEOpenOS -sdk iphoneos -configuration Release -destination 'generic/platform=iOS' CODE_SIGNING_ALLOWED=NO build
```

The GitHub Actions workflow runs on a current macOS 26 image and selects an available recent iPhone simulator (preferring iPhone 16e where available). This is a generic iOS build/UI-test target only: it is **not** the iPhone SE 2, does not emulate the A13, and does not run iOS 16.5. The PWA browser suite separately checks a narrow 375 × 667 CSS-pixel viewport approximating the SE 2 layout; neither test substitutes for the physical device.

The workflow builds an unsigned IPA for inspection only. No real phone is connected or installed to. An unsigned IPA is not a validated jailbreak payload and is not installable as firmware. Run `bash run-calculator-smoke.sh` on Linux or macOS to test the Foundation-only calculator model without Xcode.
