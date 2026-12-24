# Security review: Alpha 4.0

This is a self-review by Claude, who also wrote the code. A separate AI agent, which had not written any of it, then reviewed the add-ons, the release check, the speed test and the guide: `documentation/INDEPENDENT-REVIEW-4.0.md`. **No human has reviewed any of this.** Everything in `SECURITY-REVIEW-ALPHA-3.5.md` still holds, with its limits.

## New parts, and what they could do wrong

| Part | What keeps it safe | Test |
| --- | --- | --- |
| Add-ons in `/addons` | The list says what you see, and the kernel decides what runs. An add-on needs a known hash or a signature at every start, and gets only the permissions it has there | An add-on replaced by another program is refused; a folder full of odd names, endless descriptions and noise |
| Scripts | A script cannot be checked, so none runs by its name from `/bin` or `/addons`. Those folders may come with somebody else's disk | A disk with such a script |
| `addons` | It may change files in `/addons` and nowhere else, and starts nothing | Permission list |
| `bench` | It starts only itself and writes one file, `/home/.bench`, which it removes | Every part of it, in every test run |
| The laboratory's three programs | They are inside the kernel, like the other test programs. Without the right words after their name they do nothing. The laboratory itself starts only when QEMU is told to (`test=lab-`) | By reading |
| `tools/check_release.py` | It unpacks nothing that would leave its folder, and starts nothing from the ZIP unless you add `--build` or `--boot` | 30 kinds of bad ZIP |
| `lab/` on your PC | It starts QEMU with throwaway disks in its own folder. Its network stays inside your PC | It never opens a port to the outside |

## Found and fixed

- **A script from somebody else's disk could run by its name**, with everything the shell may do, if it lay in `/bin` or `/addons`. Found by the independent review.
- **TCP could send more than the other side had room for** when packets overtook each other. Found by the laboratory, and already fixed in 3.5.
- **The release check started a program from the ZIP that it was checking.** Found by the independent review.
- An odd `/addons` folder could stop the app from listing or renewing a disk. Found by the independent review.
- On a disk from 3.5 a game could not be switched off, because it was still in `/bin` as well.

## Known limits

1. All limits of 3.5: home-made cryptography, nothing encrypted on the network, one trusted key, no login, an unsigned kernel file.
2. **Nobody signs the release.** `check_release.py` finds damage and mistakes, not an attacker who replaces the ZIP files and their checksums together.
3. The laboratory uses random numbers. It finds faults, and it never proves that there are none.
4. Nothing here has run on real hardware.
