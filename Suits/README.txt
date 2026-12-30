Iron Man Recomp - suits of your own
===================================

Every folder in here with a suit package in it is one more suit in the suit
selection menu, next to the ones of the game:

    Suits\
      GoldMarkI\
        IronMan_TinCanGold.pkg   the changed suit package, with any name
        suit.txt                 its name and description
        suit.ini                 its film, stats and special ability
        GoldMarkI.sfd            optional, a film for the menu

Only the package is needed. The names of the other files do not matter, only
.txt, .ini and .sfd. The folder Suits can be next to IronMan.exe or with the game
files, next to Default.xex.

The package is a changed copy of one of the suit packages of the Xbox 360 game,
such as IronMan.pkg or IronMan_TinCan.pkg. Your game files are never changed. Arc
Mod Manager makes such a folder for you: open a suit package with "Open single
package", change it and choose "Save as suit". It can also make the film, from a
picture, a GIF or a video.

suit.txt
--------
The first line is the name of the suit, the rest is the description.

    Gold Mark I
    The first armor, plated in gold.

suit.ini
--------
Every line can be left out.

    [Menu]
    ; A film in this folder, or one of the game.
    Film = Evolution_Suit_TinCans.sfd
    ; The suit whose picture is there while no film plays.
    Picture = Classic Mark I

    [Stats]
    ; The suits that these are from.
    Armor = Hulkbuster
    Repulsors = Silver Centurion
    PowerSystem = Mark II
    AuxiliaryWeapon = Classic Mark I
    Thrusters = Mark III

    [Ability]
    ; Stealth, Chaff, Shield or None. Without it, the one of the armor.
    Special = Shield

A part without a line is that of the suit that the package was made from, and
"All = Classic" is for all of these. The numbers of the suits in the menu, and
their abilities:

                      Armor  Repulsors  Power  Auxiliary  Thrusters  Ability
    Mark III            3        3        3        3          3     by its upgrades
    Mark II             2        2        4        2          5     Chaff
    Classic             4        5        2        2          2     Stealth
    Classic Mark I      4        4        2        4          1     Shield
    Extremis            3        3        2        3          4     Stealth
    Hulkbuster          5        4        2        3          1     Shield
    Silver Centurion    2        4        3        4          2     Stealth
    Ultimate            3        3        2        3          4     Chaff

Instead of a suit there can be a number from 1 to 5, such as "Armor = 5". Then the
suit keeps its own part, and each step up or down from its own number makes that a
fifth stronger or weaker. Thrusters become those of a suit of the game with the
number. All suits get stronger with the tech levels of the player. A suit made from
the Mark III is upgraded like the Mark III.

New suits are there after the next start of the game, and are always unlocked. As
with the other suits, the menu has them from the third mission on. To take one
out, delete its folder. A save game that wore it goes on with the suit that it was
made from. A folder whose name starts with _ or . is left out.

If a suit does not show up or a line in suit.ini does nothing, look for "Suits" in
IronMan_001.log. It is in the newest folder in captures, or in logs\latest in the
portable version.

SPDX-FileCopyrightText: Copyright (C) 2026 NitroGear504
SPDX-License-Identifier: GPL-3.0-only
