# Could SE OpenOS ever start on an iPhone SE 2?

Research from public sources, 23 December 2026. No phone was connected or changed. This page gives no steps, and the project contains no code for breaking into a phone.

## Short answer

**Not today, and not with this project alone.** It is no longer impossible in principle: since June 2026 other projects start Linux on iPhones with the same chip. Every start needs a cable, a computer and a small extra board. Nobody has reported it working on an iPhone SE 2.

The plan allows version 1.0 only with a start route that is independent, safe and tested. That condition is **not met**.

## How the phone starts

The first code an iPhone runs is burned into the chip and cannot be replaced. It loads only a next stage that Apple has signed, and each stage checks the one after it, up to the iOS kernel ([Apple](https://support.apple.com/en-sg/guide/security-pdf/secb3000f149/web)). A Mac has an official way to start another system. An iPhone has none.

## What changed in 2026

- **18 June:** researchers published a flaw in that first code of the A12 and A13 chips. Apple cannot repair it with an update ([9to5Mac](https://9to5mac.com/2026/06/18/new-unpatchable-exploit-targets-apple-devices-with-a12-and-a13-chips)). It needs the phone in someone's hands, and a restart undoes it.
- **iPhone 11, same chip:** Project Cascadia runs Linux on all six cores, with touch, Wi-Fi and a desktop. Graphics speed-up and sound do not work, and every start needs the board and a computer ([iPad Linux](https://ipadlinux.org/)).
- **4 December:** Orchard Linux added the iPhone SE 2. Its own note says that no such phone has been started yet, and that touch cannot work on the SE 2 until one unknown value is found ([Orchard](https://github.com/OrchardLinux/orchard/pull/541)).

What Orchard says about the parts of the SE 2 is in `DEVICE-READINESS.md`.

## What SE OpenOS would need

| Part | SE OpenOS now | iPhone SE 2 | Size of the work |
| --- | --- | --- | --- |
| Start | QEMU loads the file | A route from another project, then a small loader such as m1n1 | Not ours to build. We would have to follow their format |
| Processor | ARM64 with 16 KiB pages | The same page size. Other control registers | Small to medium |
| Interrupts, timer | The standard ARM parts | Apple's own controller | Medium. Asahi Linux has documented it for Macs |
| Text output for finding errors | Standard serial port | Another serial port, reached with a special cable | Small, but the cable is needed from day one |
| Screen | 1280 x 800, sideways | 750 x 1334, upright. The loader leaves a picture area that a system can draw in | Medium: the desktop needs an upright layout |
| Touch | Pretend tablet | Own chip, one value unknown for the SE 2 | Large, and blocked today |
| Storage | Pretend disk | Built-in flash behind an Apple helper processor | **Should stay untouched.** Run from memory only |
| Network | Pretend network card | Wi-Fi chip with Apple firmware | Large |
| Battery, charging, heat | Nothing | Apple's power chips. Orchard lists charging as not working | Large. A real risk for the phone |
| Sound, camera, calls, Touch ID | Nothing | Nobody has them working | Out of reach |

Two things are in our favour: the kernel already uses Apple's page size, and it needs only a picture area and a pointer to show its desktop.

## Risks for the owner's phone

- **Data.** A mistake with the storage can erase iOS and everything on it. Apple's restore erases it too, and it can only install the current iOS, not 16.5.
- **Battery and heat.** Without working power code the battery can run empty or the phone can get hot.
- **Security.** The same flaw helps anyone who holds the phone.
- **No help.** Neither Apple nor the other projects promise to repair a phone afterwards.

## An order that keeps the phone safe

Each step needs a clear yes from the owner, and each one can be the last.

1. **An A13-like machine in an emulator.** Apple's interrupt controller, the picture area and an upright desktop, with no Apple software in it. No phone.
2. **Wait for others.** Someone has to show Orchard or a similar project working on a real iPhone SE 2, with touch.
3. **A spare phone, never the owner's daily one.** Start from memory only, with every write to storage left out of the build.
4. **Only then** think about anything that stays on the phone.

## What works today without any of this

SE OpenOS can run on the phone as a guest in an ordinary App Store app. See [SE OpenOS on your iPhone, inside an app](ON-YOUR-IPHONE.md).

## How sure is this?

The sources are the projects' own pages and news sites. Nothing was tried here. The sizes in the table are estimates by Claude. What Apple changes next year, and what other projects manage, can change the answer.
