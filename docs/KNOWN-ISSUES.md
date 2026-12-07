# Known issues

What is known to be wrong or untested. Reports of anything not listed here are
welcome as issues.

## Sound

- **Music and speech crackle if the crackle fix is turned off.** The game
  streams its mix only about 20 ms ahead of playback, and the emulated sound chip
  moves in bursts, so short pieces replay. "Crackle fix" in Settings, Audio is on
  by default and removes it; it delays music and speech by 20 ms.
- The game plays on Windows' default output device.

## Picture

- **Frame rate 120 is experimental.** The game's speed, the players' moves, the
  crowd, the nets, the score display and the main menus have been measured
  against 60 and keep its speed. A few things still run up to twice as fast:
  some menu screens' picture fades, the displays of some game modes, some
  special effects, and the ball's toss as the players walk on before tip-off.
  Use 60 if something looks wrong. On a busy PC some pictures are left out to
  keep the game's speed.
- **3D on the graphics card has been tested on few cards**: NVIDIA graphics, one
  Intel graphics chip (Arc 140T) and Windows' own software graphics. AMD graphics
  are untested. The game checks the card's results against the processor's at
  every start and the first time each kind of 3D work appears. If they differ,
  the processor does the 3D work for the rest of that run and the launcher says
  why. If a picture looks wrong, turn it off (Settings, Display) and report the
  screen.
- **"Menus wide" and "All wide" stretch flat screens** to the display's
  width, by design: menus, films, and the rendered player pictures on the
  player selection screens look wider than on a console. "4:3" keeps them in
  shape with black bars at the sides.
- **The Shape 4:3 setting with a wide display** shows menus and films with
  black bars at the sides, by design.

## Controllers

- **Four-player controllers** is experimental and off by default, and has not
  been tried with real controllers.
- **Keyboards not laid out like a US one have not been tried by hand.** Keys
  go by their place on the keyboard, so W A S D and the other default keys
  keep their places on AZERTY, QWERTZ and other layouts, and the launcher's
  Keyboard page shows your own keyboard's labels. The extra key left of Z on
  some keyboards cannot be given to a button.
- PlayStation and Switch controllers work only through a layer that presents
  them as Xbox controllers (for example Steam Input).

## The game

- Only the USA Xbox release is supported. The disc is English only.
- **Rarely, the game can stop responding while the picture carries on.**
  Buttons do nothing and the sound can stop for many seconds. It is more likely
  on a busy PC. The game now guards against it, but what sets it off is not
  known, so it may still happen. Close the game, start it again and report it
  with the file `logs\game.log`.
- The publisher's logo and the legal screen always play at start. "Skip intro
  film" skips the film after them.
- A whole Be A Legend or Street School run and every NBA team are unchecked.
- A match pauses (the game's own pause menu) when another window comes to
  the front; menus keep running. During the camera fly-by before tip-off and
  the end-of-game countdown the pause waits until the game accepts one.
- Of the cheats, Street Kids, GB2 Trails Always On, Unlimited Turbo, Big Heads,
  the two balls and No Hud are confirmed working in a match. All Quicks, Easy 2
  Pointers and Hard 2 Pointers showed no effect in a Pick Up Game: the game
  applies them only when it builds a player's ratings, which it did not do there
  after the cheats were set. No Counters and Explosive Rims are unconfirmed.

## Saves

- **An imported Xbox save is only partly checked.** A console signs its saves
  with a key this project does not have, so Import checks the file's layout and
  a few of its values; damage elsewhere in it is not found. If something is
  wrong afterwards, Restore backup brings back the save from before the import.
- A save cannot be taken back to an Xbox.

## Mods

- Mods are new in 0.1.1. Replaced court textures, pictures, menu text, songs,
  menu films and rosters have been tried; replaced models, fonts, sound banks,
  commentary and animation have not. [Making a mod](MODDING.md) marks what is untested.
- A save made with a roster mod and loaded without it, or with another one,
  may point at different players in custom teams and created players.

## Setup and the launcher

- Windows 10, AMD graphics and Intel graphics on their own are untested.
- **The launcher needs an internet connection the first time it starts.** It
  downloads Microsoft's WebView2 package (about 9 MB), which draws its window.
  Without a connection it says so and closes; start it again once connected.
- On Windows 10 the launcher also needs Microsoft's Edge WebView2 Runtime. Windows
  11 includes it.
- **A synced or antivirus-watched install folder can slow or interrupt setup.**
  Programs such as OneDrive can hold a new file for a moment. Setup waits and
  retries; if it still stops, Try again carries on from there. The default
  install folder is not a synced one.
- With Windows' Smart App Control on, setup builds and runs a small test
  program first and stops if Windows blocks it. This is untested with the
  feature on.
- **Some updates rebuild the whole game once:** from 0.1.0 to 0.1.1, to 0.1.3,
  and to 0.2.0 from a version before 0.1.3. That takes a few minutes, about as
  long as the first setup's build. Other updates recompile only the files that
  changed.
