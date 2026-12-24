# How to use SE OpenOS

SE OpenOS runs in a window on your PC. It cannot harm Windows, and it never touches a phone.

## Start it

You need Windows 11 and about ten minutes the first time.

1. Extract the ZIP: right-click it, then **Extract All**.
2. Open the folder `windows` and double-click `SE-OpenOS.bat`.
3. If Python or QEMU is missing, the app shows where to get it. Install it, then press **Check again**.
4. Press **Start**. A second window opens. That is SE OpenOS.

If the window keeps your mouse, press `Ctrl+Alt+G`.

To end it, type `off` in window 1 of SE OpenOS, or press **Shut down** in the app. Your files are kept.

## Find your way

`Alt+Space` or `F1` opens the launcher. Type the first letters of a program and press Enter, or click it. Clicking **SE OpenOS** at the top left opens the launcher too.

| Program | For |
| --- | --- |
| `files` | Look through your files. Open, rename and delete them |
| `editor` | Write text. It asks before it throws away unsaved work |
| `terminal` | Type commands |
| `monitor` | See what is running, and stop it |
| `settings` | Colour, clock and pointer speed |
| `notices` | Old messages |
| `clock` | A clock |

| Keys | Do |
| --- | --- |
| `Alt+Tab` or `F2` | Next window |
| `Alt+1` to `Alt+9` | The window with that number. 1 is the console |
| `Alt+W` or `F4` | Close |
| `Alt+M` or `F3` | Hide. It stays in the bar at the top |
| `Alt+arrows` | Move. With `Shift`, change the size |
| `Alt+Shift+W` | Stop a program that does not react |

If Windows takes `Alt+Tab` or `Alt+Space` for itself, use the function keys.

## Type commands

Open `terminal`. A command is a word, a space, and what it should work on. Try these one after the other:

```
sh> ls /home
sh> cd /home
sh> mkdir notes
sh> echo buy milk > notes/list
sh> echo buy bread >> notes/list
sh> cat notes/list
sh> sort notes/list | head -1
sh> cp notes/list notes/copy
sh> find /home copy
sh> grep milk notes/list
sh> calc 12*30
sh> date
sh> rm -r notes
sh> help
```

`>` writes into a file and replaces what was there. `>>` adds to the end. `|` hands the output of one command to the next. There is no way back from `rm`.

`Ctrl+C` stops a command that takes too long.

Window 1 is the console. It is older and simpler: type `help` there to see its few commands, or `run sh` to get the same commands as in the terminal.

## Your files

Everything you save is on a virtual disk. That is one file on your PC, in the folder `SE OpenOS` in your user folder. A new version of SE OpenOS uses the same disk.

In the app, on the page **Disks**:

- **Copy in…** puts a file from your PC on the disk, and **Copy out…** gets one back. SE OpenOS has to be shut down first.
- **Back up** makes a copy of the whole disk, **Restore…** brings one back.
- **Check** looks for damage.

Good to know:

- Save before you close the window by force. What was saved survives a power cut.
- `/bin` and `/apps` hold the system's own programs. They are renewed at each start, and you cannot change them.
- Files over 256 KiB open in the terminal with `cat`, but not in the editor.

## Internet

```
sh> netstat
```

`fetch http://example.org/` shows the source text of a page. `ping 10.0.2.2` shows whether the network is on. Other computers may not answer a ping, because QEMU cannot always pass it on. Only old `http` addresses work. `https`, and with it almost every website of today, does not.

**Nothing is encrypted.** Never type a password that you use elsewhere.

With the network on, programs in SE OpenOS can also reach your PC and your home network. If you do not need it, switch **Network** off in the app before you press Start.

## Add-ons

Add-ons are extra programs that you can switch off again. Two small games are included.

```
sh> addons
sh> addons off lamps
sh> addons on lamps
```

`lamps` and `lantern` start them. In a game, `q` gives up.

SE OpenOS refuses a program that does not come from the same version, because it could be anything. To write your own, see the [developer kit](../sdk/README.md) and [add-ons](ADD-ONS.md).

## If something goes wrong

| What you see | What to do |
| --- | --- |
| The app says that Python or QEMU is missing | Page **Check this PC** says where to get it. Then press **Check again** |
| "The rest of SE OpenOS is not next to this file" | You opened the file inside the ZIP. Extract the ZIP first |
| The mouse is caught in the window | `Ctrl+Alt+G` |
| A window does not react | `Alt+Shift+W` |
| Everything stands still | Press **Shut down** in the app. If that does not help, close the window of SE OpenOS. Saved files are safe |
| `KERNEL PANIC` in red | The system found a mistake in itself and stopped. Press **Copy log** and keep the text; it says where the mistake is |
| "is in use" when you start or copy | Another SE OpenOS uses that disk. Shut it down |
| A program "is not from this build" | It was made for another version, or by somebody else. That is a protection |
| Very slow | Close other programs. QEMU does all the work of a second computer |

## What it cannot do

No sound, no web browser, no `https`, no copy and paste, no users or passwords. It is not made for anything important, and nobody has checked its encryption. It cannot be installed on an iPhone: [why](A13-FEASIBILITY.md).
