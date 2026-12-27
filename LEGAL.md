# Legal and AI use

This page explains what PersonaRM ships, what it leaves to you, and how it is made. It is a plain description of the
project, not legal advice.

## Unofficial project

PersonaRM is an independent, unofficial, free project. It is not affiliated with, endorsed by, or sponsored by Atlus,
Sega, Sony Interactive Entertainment or Nintendo. Game and console names are used only to say what PersonaRM works
with. All trademarks belong to their respective owners.

## What PersonaRM does not include

Neither this repository nor the releases include:

- game discs, cartridge images, ROMs or console BIOS files;
- game programs, or code translated from them;
- art, music, sound, video, text dumps or shaders taken from the games;
- encryption keys or tools to decrypt a game. An encrypted 3DS image is refused.

Please do not ask for any of these, link to them, or attach them to issues and pull requests.

## What happens on your PC

You choose an image of a game you own. PersonaRM reads it and, for native code, translates the game's program and
compiles it on your PC. The result stays in a cache folder there. Do not share that folder: it is made from your copy
of the game.

The launcher contacts GitHub to look for new versions of PersonaRM and to download them.

## What we write for specific games

PersonaRM includes its own code and data that fit specific games. This covers compatibility fixes, achievements, and
options such as widescreen, text speed and encounter rate. Some of it refers to places in a game's program or memory,
or changes how the game behaves while it runs. It does nothing without your own copy of the game.

## Licences

PersonaRM is under the [GNU GPL v3.0 or later](LICENSE). Work by others that it ships or adapts is listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## AI use

PersonaRM is developed with heavy use of AI tools. They write nearly all of the code and most of the documentation.
The maintainer directs the work: deciding what gets built, playing test builds, reporting bugs and approving what is
merged.

The PersonaRM logo was generated with AI and is not based on any character from the games. The launcher film on the
project page, including its music, was also made with AI tools.

AI-written code can be wrong in ways that are easy to miss. Automated tests run on every pull request, and the source
is open for anyone to check. If something looks wrong, please
[open an issue](https://github.com/sargon494/PersonaRM/issues).

## Rights holders

If you hold rights to something and believe it should not be here, please
[open an issue](https://github.com/sargon494/PersonaRM/issues) that names the file or release. We will look into it
promptly.
