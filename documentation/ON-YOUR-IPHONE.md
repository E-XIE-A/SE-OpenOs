# SE OpenOS on your iPhone, inside an app

UTM SE is a free emulator app in Apple's App Store. It can run SE OpenOS on an iPhone or iPad the same way QEMU runs it on a PC.

- **iOS stays exactly as it is.** There is no jailbreak, no cable and no computer. SE OpenOS lives inside the app and cannot see your photos, messages or files. Deleting it in the app removes all of it.
- **This is not an installation.** iOS still runs the phone, and SE OpenOS is a guest in an app.
- **Nobody has tried it on a real iPhone yet.** The tests start it on a PC with the QEMU settings that UTM makes from this file. UTM SE is slow, because Apple does not allow fast emulators in the App Store.

## What you need

An iPhone or iPad with iOS 14 or later, and about 2 GB of free space for the app: [UTM SE in the App Store](https://apps.apple.com/app/utm-se-retro-pc-emulator/id1564628856).

## Steps

1. Install UTM SE.
2. Get the file that ends in `.utm.zip` onto the phone. It comes with each release of SE OpenOS. You can also make it on a PC, as shown at the end, and send it to yourself by e-mail or iCloud Drive.
3. Save it to the Files app and tap it there. A file called `SE-OpenOS` appears next to it.
4. Tap `SE-OpenOS`. It opens in UTM.
5. UTM warns about custom QEMU arguments. It says that about every machine with extra settings. These connect the disk, the keyboard, touch and a source of random numbers to SE OpenOS, and nothing else. There is no network. You can read them in `tools/make_utm.py`.
6. Tap the play button and turn the phone sideways.

## Using it

- Tap **SE OpenOS** in the top left corner for the launcher.
- The keyboard button of UTM opens the keyboard for typing.
- Drag a window by its title. The cross in its corner closes it.
- To finish, type `off` in the console. Then your files are saved for certain.

Your files stay in UTM until you delete the machine there. A new version of SE OpenOS is a new machine with its own files.

## If it does not work

Please write down what the screen showed and the version of iOS and UTM. The console text at the start helps most.

## Making the file yourself

In the folder of SE OpenOS on a PC with Python. The file appears in that folder.

```sh
python tools/make_utm.py
```
