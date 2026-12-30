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

Each version of each weapon has its own numbers. The menu only lists the ones a weapon has, in two
groups that its *Stats* row switches between:

- **Combat:** damage, blast damage, blast radius, shots a second, shot speed and shot distance, and
  the wrench's reach and hyper-strike blast.
- **Ammo and prices:** max ammo, starting ammo, weapon price, ammo price and the XP it needs to
  upgrade.

What to know about some of them:

- **Blast damage** is what a shot does around the point it hits, for the Minirocket Tube, RYNO II,
  Seeker Gun, Gravity Bomb, Bouncer, Pulse Rifle, Lava Gun and Plasma Coil. Until you change it, it
  goes up and down with the damage.
- **Blast radius** goes from 25% to 300% for the Bomb Glove, Minirocket Tube, RYNO II, Visibomb Gun,
  Hoverbomb Gun, Gravity Bomb, Seeker Gun, the upgraded Pulse Rifle and the first Lava Gun. Only the
  reach changes: the explosion looks the same size. Enemies hit only because of the bigger radius
  take the damage, but not the effect of a weapon mod such as acid or shock. A Pulse Rifle shot that
  hits something right in front of the barrel keeps the game's radius.
- **Hit size** is the Walloper's reach, from 50% to 300%.
- **The OmniWrench** has its own numbers for each of its upgrades:
  - *Damage* counts for swings and throws, *Hyper-strike damage* for the hyper-strike.
  - *Reach* goes from 50% to 300%, for swings, the hyper-strike and throws (how close a thrown wrench
    has to pass, not how far it flies). The wrench looks the same size.
  - *Strike blast size* adds a blast where the hyper-strike lands. It is off until you raise it, and
    goes up to 20 (the Bomb Glove's is 2.5, the Box Breaker's 15). *Strike blast damage* is as strong as
    the hyper-strike until you change it. You do not need the Box Breaker, which keeps working.
  - The explosion you see is the Minirocket Tube's, always the same size. If you own that weapon's
    acid or shock mod, enemies close to it get that effect too.
- **Starting ammo** is what the weapon holds when you get it, never more than its max ammo.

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

[Bomb Glove V1]
blast_radius = 200
```

## Building

```sh
python3 tools/fetch_sdk.py
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

Then add `build/package/rac2_weapon_profiles` in the launcher's Mods tab. A push builds every
platform on GitHub, and a tag such as `v0.2.0` publishes a release the launcher can install from.

## License

MIT. Nothing from the game's discs is in this repository.
