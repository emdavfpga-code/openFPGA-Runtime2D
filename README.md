# EmDav 2D Runtime for Analogue Pocket

**v0.4.17 · Experimental · By EmDav**

![Runtime2D](docs/images/runtime2d.png)

Plays 2D games made with GameMaker from your own copy of the game, under **Computer → Runtime2D20**. One core for many games: each game is only data. Written from scratch, on [openfpgaOS](https://github.com/openfpgaOS/openfpgaSDK) by ThinkElastic.

[Download the latest release](https://github.com/emdavfpga-code/openFPGA-Runtime2D/releases/latest)

## Install

1. Download the ZIP from [Releases](https://github.com/emdavfpga-code/openFPGA-Runtime2D/releases) and extract it on your computer.
2. Merge the **Assets**, **Cores** and **Platforms** folders into the root of your Pocket microSD.
3. Prepare a game from your own copy (below). The release contains no games.
4. Eject the card safely, start the Pocket, open **openFPGA → Computer → Runtime2D20** and pick your game.

## Add a game

You need your own copy of the game for Windows, and a Windows PC with [WSL Ubuntu](https://learn.microsoft.com/windows/wsl/install) (Linux works too). In Ubuntu, install the tools once:

```
sudo apt install build-essential ffmpeg
```

Then download this repository (**Code → Download ZIP**), extract it, and drag the game's folder or its ZIP onto `Add-Game.cmd`. On Linux:

```
python3 tools/addgame.py GAME_FOLDER
```

It writes `games/NAME/Assets`. Merge that **Assets** folder into the root of your microSD. The result contains the game, so keep it for yourself.

The tool also says when a game cannot run. Add `--check` to only look, without writing anything. For DELTARUNE, prepare each `chapterN_windows` folder as its own game and add `--save deltarune`, so that the chapters share one save.

## Tested games

Tried on one Pocket. None of them has been played through to the end.

| Game | How it runs |
| --- | --- |
| Gato Roboto | Full speed in most rooms. Dips in busy ones, and a pause of 0.2 to 0.5 seconds at doors |
| UNDERTALE 1.08 | Full speed in most of the parts tried, the first area and its battles |
| DELTARUNE Chapter 1 | Full speed from the opening to the classroom, with some short pauses |
| DELTARUNE Chapter 2 | Starts. Only the title has been tried |
| DELTARUNE Chapter 3 | Starts, but the first scenes are far too slow |

Other GameMaker games may work if they were exported with the VM. Games exported with YYC cannot run: their scripts are PC machine code.

## Controls

| Pocket | Key in the game |
| --- | --- |
| D-pad | Arrow keys |
| A / B / X / Y | Z / X / C / Space |
| L / R | A / S |
| Select / Start | Shift / Enter |
| Select + L | Show the speed |
| Select + R | Draw every picture, also in slow scenes |

Games that support a gamepad see the Pocket's buttons as one.

**Gato Roboto** has its own layout, the same as the symbols on its screen:

| Pocket | In the game |
| --- | --- |
| A | Jump, and confirm in menus |
| X | Shoot |
| B | Rocket |
| Y | Leave the mech |
| R | Dash |

You can change it under **Options → Keymapping**. The symbols beside the play area keep showing the layout above.

## Saving

Each game has its own save file. Quit from the Pocket's menu, so that it is written to the card.

## Screenshots

Taken on an Analogue Pocket.

<p>
  <img src="docs/images/screenshots/gato-roboto-title.png" width="400" height="300" alt="Gato Roboto title screen">
  <img src="docs/images/screenshots/gato-roboto-gameplay.png" width="400" height="300" alt="Gato Roboto gameplay">
  <img src="docs/images/screenshots/gato-roboto-gameplay-2.png" width="400" height="300" alt="Gato Roboto, another room">
  <img src="docs/images/screenshots/undertale-title.png" width="400" height="300" alt="UNDERTALE title">
  <img src="docs/images/screenshots/undertale-battle.png" width="400" height="300" alt="UNDERTALE battle with Froggit">
  <img src="docs/images/screenshots/deltarune-opening.png" width="400" height="300" alt="DELTARUNE Chapter 1 opening">
  <img src="docs/images/screenshots/deltarune-chapter-1.png" width="400" height="300" alt="Kris and Toriel in DELTARUNE Chapter 1">
  <img src="docs/images/screenshots/deltarune-chapter-2.png" width="400" height="300" alt="DELTARUNE Chapter 2 title">
</p>

## Known limits

- **Experimental.** Expect slow scenes, missing effects and games that do not start.
- **Sleep and save states are not supported.**
- **No 3D, networking or videos.** Shaders that work on the whole screen are slow. See [the full list](docs/LIMITS.md).

If you report a problem, please include the Pocket OS version, the core version, the game and where in it the problem happens. The log helps a lot: play for ten seconds, quit from the Pocket's menu and attach `Saves/runtime2d20/common/NAMElog.sav`. It is plain text.

## Support

This core is free and always will be. If you'd like to support my Pocket work, you can [buy me a coffee](https://buymeacoffee.com/emdavfpgav).

<a href="https://buymeacoffee.com/emdavfpgav"><img src="https://raw.githubusercontent.com/emdavfpga-code/openFPGA-Battletoads/main/docs/images/buy-me-a-coffee-qr.png" alt="Buy Me a Coffee QR code" width="180"></a>

Please also buy the games you play, and support the people who made them.

## Source and credits

The complete source is in [`src`](src) and [`pocket`](pocket), with a [build guide](docs/BUILD.md). See [CREDITS.md](CREDITS.md) for everyone whose work this builds on. Claude helped to write this core.

Licensed under [GPL-3.0](LICENSE), except for the parts by others listed in the credits. The games shown and their artwork belong to their respective rights holders. This is an independent project, not affiliated with or endorsed by GameMaker, by the makers of any game, or by Analogue.
