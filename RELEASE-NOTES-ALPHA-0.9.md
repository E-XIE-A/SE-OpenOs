# SE OpenOS Alpha 0.10 release notes

- Updated the mobile PWA for full-screen standalone use on the iPhone SE 2 profile.
- Removed fake hardware frame, fake Home button and fake home indicator from installed mode; iOS provides real device chrome.
- Added/maintained a static-host `_headers` policy with restrictive Content Security Policy and Permissions Policy.
- Added a localhost service-worker/offline integration suite and wired it into Ubuntu CI and the Windows browser runner. Local execution in this workspace is blocked by browser administrator policy; no pass is claimed.
- Added hosting privacy disclosure for public deployment and visitor IP metadata.
- Fixed release guardrails to match the Alpha 0.10 service-worker cache version and install host headers.
- Repeated Python suite five times: 99 passed + 69 parameterized subtests per run.
- Fresh Chromium UI suite: 50/50 checks passed.
- Synthetic main and Orchard model fault campaigns: 500,000 + 50,000 cases; zero modeled invariant violations.
- Swift calculator smoke: 10 named scenarios + 2,000 deterministic arithmetic cases passed; Swift source syntax parse passed.
- Rebuilt and structurally verified generic AArch64 kernel with warnings-as-errors.
- QEMU runtime boot and Xcode native build/UI tests remain pending due missing tools in this Linux workspace; hosted CI workflows are configured but not run remotely.
- Physical phone operations remain disabled. This is not a replacement firmware release.
