# C style in LED_controller

Based on the original controller and game code at commit `8f9eb88`. The survey covers 37 C files and 41 headers under `common/`, `game/`, `m3_game/`, `rad_game/`, and `include/`. Imported base64, getopt, and INI code is outside the sample. The conventions below are defaults for new work. Follow the surrounding code when editing an existing module.

## Layout

- Use four spaces for indentation in new files. Most implementation files use four spaces. Tabs are common in existing headers, especially inside structs and enums.
- Put a function's opening brace on its own line. Most control blocks use that layout too. Some sections, such as source-name dispatch, put the brace on the control line. Follow the local pattern in those sections.
- Use a space after control keywords and around binary operators. Separate arguments and initializer values with a comma and a space. Existing code mixes pointer spellings. `BasicSource* source` matches the shared source interface.
- Group standard and external library headers first, followed by any platform-specific block and then the project headers. Local headers go in double quotes. Several existing headers assume the including file has already provided the LED and integer types. For a new header, include the declarations it depends on.

See [Chaser](../common/chaser_source.c), [source dispatch](../common/source_manager.c), and [the Chaser header](../include/chaser_source.h).

## Names and declarations

| Item | Repository convention |
| --- | --- |
| Source files and matching headers | Lowercase names with underscores that describe the effect or game, such as `chaser_source.c` and `morse_source.h`. |
| Module functions | A module prefix and a descriptive operation, such as `ChaserSource_update_leds`, `GameObject_take_hit`, or `SoundPlayer_start`. Private helpers often use plain lowercase names such as `set_source`. |
| Variables and instances | Lowercase names with underscores, such as `chaser_source`, `n_leds`, and `current_time`. |
| Types and enum values | Source types commonly use names like `BasicSource` or `ChaserSource`. Some game-specific typedefs use `_t`. Enum values often share a short subsystem prefix, such as `M3GP_PLAY`. |
| Constants and include guards | Uppercase names with underscores. Count and bound names often use `N_`, `MAX_`, or a final enum entry such as `N_SOURCE_TYPES`. |

Use `static` for helpers and state owned by one C file. Declare shared functions and any shared data in the header, and define the data once in its C file. Use `(void)` for a new function with no arguments, a spelling already used in Match 3. For new include guards, use a project prefix such as `LED_CONTROLLER_EXAMPLE_SOURCE_H`. Many original guards use double underscores.

See [BasicSource](../include/common_source.h), [game objects](../game/game_object.c), and [Match 3 declarations](../include/m3_game_source.h).

## Controller source pattern

A typical effect or game embeds a `BasicSource` member named `basic_source`. Its constructor calls `BasicSource_construct` and assigns the callbacks it implements. A designated initializer connects the instance to that constructor. Allocate per-run state in `init` and release it in `destruct` so switching modes can reuse the same instance. The update callback returns nonzero when the LED buffer needs to be rendered. Register new sources in the source manager and in both the SCons and Visual Studio build definitions.

Follow the existing `__linux__` split between the real WS281x backend and the Windows fake LED backend. Use named units for timing at module boundaries, such as `time_ns`, and document units when they are carried by a generic field or argument. The original code uses short `//` comments and Doxygen-style comments for details such as units, callback behaviour, and non-obvious return values.

See [Painter's lifecycle](../common/paint_source.c), [the render loop](../common/led_main.c), [the sound interface](../include/sound_player.h), [SCons](../SConstruct), and [the Visual Studio project](../LEDs/LEDs.vcxproj).
