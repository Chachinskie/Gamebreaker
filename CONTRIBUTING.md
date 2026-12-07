# Contributing

Bug reports are welcome. Code changes are not being taken for now, so please do
not open pull requests.

## Never post game content

Not in issues:

- the disc image, extracted game files, `default.xbe`;
- the C code the lifter generates (`port\src\recomp\gen\`), the toolkit's
  analysis output, or anything else derived from the game's program;
- save files, memory dumps, frame or audio captures, video;
- links to disc images or other copies of the game.
- mods that contain the game's own files (making mods is described in
  [docs/MODDING.md](docs/MODDING.md)).

The project builds everything from each player's own disc, and stays
publishable only as long as it holds nothing of the game.

## Reporting a problem

Say which screen, what you did just before, and the exact text of any message.
Include the launcher's Settings, Advanced, Copy logs output as text, and your
Windows version, processor and graphics card. After a crash it holds the crash
report, a short text without game content, which is fine to paste. A screenshot
of a problem is fine in an issue.
