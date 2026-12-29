# Rac2 Weapon Profiles

Customize your own weapon balance for Ratchet & Clank 2 (Going Commando / Locked and Loaded) in
[OpenRAC](https://github.com/OpenRAC/OpenRAC), and switch between balances from a list.

For the NTSC v1.01 and PAL discs. Inspired by *Dynamic Weapon Profiles* for Resident Evil 4 (2023).

> **Early test version.** Its code is tested on its own, but it has not been played through yet.

## Using it

- **In the launcher**, the mod's *Weapon profile* setting picks Original or Profile 1 to 10. It can
  be changed while the game runs.
- **In the game**, open the pause menu, then **Options**, then **Weapon Profiles** (under **Mods**
  when you have several). There you can switch, add, edit, rename and delete profiles. Left and
  Right change a number, and the change counts at once. A `*` marks what differs from the original.

**Original** is the game's own balance and cannot be edited. **Add** makes a copy of the profile you
are on.

## What a profile can change

Each version of each weapon has its own numbers: damage, shots a second, shot speed, max ammo,
weapon price, ammo price and the XP it needs to upgrade. The menu only lists the ones a weapon has.

- **Shot distance** works for three weapons so far. The Seeker Gun goes from 25% to 300%. The
  Minirocket Tube and the RYNO II go from 25% to 100%, because the game deletes their rockets at a
  fixed distance.
- Some weapons keep part of their behaviour in the game's code, where these numbers do not reach.
  The Zodiac's damage is one.
- Mods that change the same numbers (Difficulty, NG++) can get in each other's way.

## Your profile files

Each profile is a text file, `Profile 1.txt` to `Profile 10.txt`:

| | Folder on Windows |
|---|---|
| The ones the mod uses | `%LOCALAPPDATA%\openrac\mod-data\rac2-weapon-profiles\profiles` |
| A copy of each | `Rac2 Weapon Profiles` on your desktop |

- Removing the mod leaves both folders alone.
- If the mod finds no profiles, it brings them back from the desktop folder when the game starts. You
  can also drop the files into the first folder yourself.
- To share a profile, send its file. One with any other name takes the first free number.
- A deleted profile's copy goes to `Deleted` in the desktop folder.
- Edit a file by hand only while the game is closed, and edit the one in the first folder: the desktop
  copy is written over whenever the profile is saved.

```ini
name = My Balance

[Lancer V1]
damage = 12.5
max_ammo = 300
```

## Building

```sh
python3 tools/fetch_sdk.py
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

Then add `build/package/rac2_weapon_profiles` in the launcher's Mods tab. A push builds every
platform on GitHub, and a tag such as `v0.1.0` publishes a release the launcher can install from.

## License

MIT. Nothing from the game's discs is in this repository.
