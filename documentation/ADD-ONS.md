# Add-ons

An add-on is a program of yours, or of somebody you trust, that SE OpenOS treats like one of its own: the launcher shows it with a line that says what it is, and you can type its name in the shell. You can switch it off or remove it at any time.

## Using them

In the console or a terminal, start `sh` and type:

| Command | What it does |
| --- | --- |
| `addons` | Lists what is on the disk |
| `addons off lamps` | Hides one, without deleting it |
| `addons on lamps` | Brings it back |
| `addons remove lamps` | Deletes it |

A new disk has two: `lamps` and `lantern`, both small games.

## Adding your own

1. Write and build a program with the kit in `sdk/`.
2. Make a key once: `python tools/sign.py keygen`. Keep the file to yourself. Whoever has it can sign programs that your kernel trusts.
3. Build the kernel with your public key: `make -C kernel PERM_TRUSTED_KEY=...`. `python tools/sign.py public` prints it.
4. Sign the program and say what it may do: `python tools/sign.py sign build/timer build/timer.signed --name timer --allow console`.
5. Shut SE OpenOS down and put it on the disk: `python tools/addon.py add disk.img build/timer.signed --name timer --about "counts down to zero"`. Add `--window` if it opens a window.

## What keeps this safe

- The kernel checks the signature at **every** start. A changed or unsigned add-on does not run. A script cannot be an add-on, because nobody could check it.
- An add-on gets the permissions in its signature and nothing more. `lamps` can only use the console.
- Being on the list is not a permission. The list decides what you see, the kernel decides what runs.
- Add-ons run as ordinary programs. None of their code gets into the kernel.

## On the disk

`/addons/NAME/NAME` is the program. `/addons/NAME/about` says in its first line what it is, and `window` in the second line means that it opens a window. `/addons/on` lists the ones that are switched on.

A newer SE OpenOS updates its own two add-ons at the start. It does not bring back one that you removed, and it does not touch yours.
