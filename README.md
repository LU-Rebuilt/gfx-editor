# gfx-editor

> **Beta**: edited movies have not been tried in the game yet

An editor for LEGO Universe's user interface movies (`.gfx`, Scaleform's kind of Flash). It shows
them and changes the texts, pictures and names in them.

![The game's whole interface running in the editor, with the backpack open](docs/images/gfx-editor.png)

## What it does

- **Movie** — The frames as the game draws them before any script runs, with its fonts, texts, shadows,
  glows and stretched boxes. *Run scripts* runs the movie as the game does, with its buttons under the mouse.
  What it asks the game is listed, and a line below tells it what the game would say, for example
  `title.text = "Hello"`. `ingame/hud.gfx` runs the game's whole interface with all its windows: choose the
  state (in play, at a shop, building …), and open windows with their messages, such as `ToggleBackpack`. A
  sample player answers what they ask ([sample_game.json](src/sample_game.json)). Without scripts a screen that its script fills looks empty, and one with
  several states shows them on top of each other: the list beside it hides what is in the way. Click on
  something in the picture to find it in the list. Line breaks can differ a little from the game's
- **Texts** — Every text field with its text, font size, color and alignment. Much of the interface's
  text is not in the movies: `%[UI_HELLO]` in a text stands for a phrase of the client's `locale.xml`.
  The phrases are shown and can be changed here too, in every language
- **Pictures** — The movies hold no pictures, only the names of `.dds` files beside them. Look at them,
  save them as PNG, replace them, or use another file
- **Script strings** — The strings of the ActionScript code. They include names of variables and functions
- **Code** — All scripts as ActionScript, made from the compiled code: what each frame, class and placed thing
  does. Search through all of them, or save them as text. Only to read. It can also show the single actions
- **Names** — What other movies and scripts can refer to, and the frame labels

Open a movie, or a folder such as the client's `res/ui` to list all of them.

## How files are treated

- Movies and `locale.xml` are written when you save. The first time, the old file is kept beside the new
  one as `<name>.before-edits.gfx` (or `.xml`)
- Replacing a picture writes the `.dds` at once, uncompressed, with the same kind of backup
- `locale.xml` is found in a `locale` folder above the movie, or loaded from the File menu
- Everything that was not edited stays byte for byte

Not tried in the game yet.

## Building

Requires CMake 3.25+, C++20 and Qt6 (Widgets).

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

[lu-assets](https://github.com/LU-Rebuilt/lu-assets) is fetched automatically and does the reading and writing.

## License and credit

Copyright (C) 2026 [the LU-Rebuilt contributors](https://github.com/LU-Rebuilt). Free software under the [GNU Affero General Public License, version 3](LICENSE): use it, change it and pass it on, but keep the copyright line and the license, say what you changed, and offer the source code, also to people who only use it over a network. What you make with it is yours; the license is about the program, not about your mods.

You do not have to name us anywhere else. If you would like to:

> Made with [LU GFX Editor](https://github.com/LU-Rebuilt/gfx-editor) by the LU-Rebuilt contributors

The libraries in it have licenses of their own: [THIRD_PARTY_NOTICES](THIRD_PARTY_NOTICES).

LEGO and LEGO Universe are trademarks of the LEGO Group. This project is not affiliated with or endorsed by the LEGO Group, NetDevil or Gazillion Entertainment. The game's own files are not covered by this license.
