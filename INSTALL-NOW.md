# SE OpenOS Alpha 0.10 — quick install guide

## What this installs

This package installs SE OpenOS as a Progressive Web App (PWA) shortcut on the iPhone SE (2nd generation, 2020). It runs inside Apple's existing iOS 16.5 environment. It does **not** replace iOS, SpringBoard, the Apple lock screen, Control Center, the kernel, or Apple's secure boot chain.

## Publish the static app from Windows 11

1. Download the `SE-OpenOS-Mobile-Install-Ready-0.10.zip` release bundle and extract it.
2. Open `https://app.netlify.com/drop` in your Windows browser.
3. Drag the extracted `install-site` folder onto the upload area.
4. Netlify will create an HTTPS site address. The site is public to anyone who has the URL; do not place private material in the deployment folder.
5. This folder contains only static app code, CSS, icons, manifest, service worker, and this install guide. It has no phone data or personal files.

## Add it to the iPhone SE 2

1. Open the HTTPS site address in Safari on the iPhone.
2. Tap Share.
3. Choose Add to Home Screen.
4. Use the app name `SE OpenOS`, then tap Add.
5. Launch the icon from the Home Screen.

If the Home Screen app shows an old version, close it fully and reopen it. The service worker cache version is incremented in Alpha 0.10; removing and re-adding the Home Screen icon is a fallback if Safari keeps an old registration.

## Privacy / no-backup behavior

- No backup, restore, erase, jailbreak, USB write, or firmware flashing is included.
- Notes and virtual files exist only in JavaScript memory while the PWA page remains open; they are lost when the page is reloaded or closed.
- The service worker caches only the fixed same-origin static app asset allowlist. It does not cache user content or device data.
- Phone, messages, camera, photos, contacts, weather, and radio toggles are UI demonstrations only. No calls, SMS, camera, photo library, contacts, location, microphone, or radio APIs are used.
- Hosting the app on a public static host exposes the deployed app source and normal web request metadata (such as visitor IP address) to that host. The app does not upload your phone data.

## Engineering status

- PWA: can be hosted and added to the Home Screen; browser regression test passes.
- Native SwiftUI companion: source and UI tests are included; Xcode build has not been run on this Linux workspace.
- ARM64 kernel: generic QEMU `virt` target only; structural ELF checks pass, but QEMU runtime boot is pending.
- Physical iPhone replacement OS: not ready. Do not flash the generic kernel ELF to the phone.
