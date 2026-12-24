# Install SE OpenOS Alpha 3.5 on iPhone SE 2

1. Publish this `install-site` folder to a static HTTPS host (for example Netlify Drop at https://app.netlify.com/drop). The resulting site is public by URL.
2. Open the HTTPS address in Safari on the iPhone.
3. Tap Share → Add to Home Screen → Add.
4. Launch SE OpenOS from the Home Screen.

This installs a PWA shortcut that runs inside iOS; it does not replace iOS or flash firmware. No backup, personal-data export, erase, restore, jailbreak, or USB write is performed. Notes and virtual files are held in memory only and disappear on reload/close. The service worker caches only static application assets.

Privacy note about hosting: the static host receives ordinary web-request metadata, which can include each visitor's IP address. The deployed folder contains only the SE OpenOS app files; it contains no phone backup or personal content. The browser app itself sends no external requests and does not persist notes or virtual files.
