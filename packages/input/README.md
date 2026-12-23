# Input

Every standard key of a Windows or Mac keyboard, and the mouse buttons, as one class.

```text
include Input;

on_update(deltaTime) {
    if (Input.pressed(Input.Space)) { log("jump"); }
    if (Input.held(Input.Shift)) { log("running"); }
    if (Input.released(Input.MouseLeft)) { log("let go"); }
}
```

| | |
| --- | --- |
| `Input.pressed(key)` | it went down this frame |
| `Input.held(key)` | it is down |
| `Input.released(key)` | it went up this frame |
| `Input.bind("run", key)` | gives one of the game's own actions another key |
| `Input.name(key)` | the key's name as text, for hints on screen |

`key` is a key of the class (`Input.Space`), its name as text (`"Space"`, handy for an exposed string field), or an
action of the game (`"run"`).

## Keys

- Letters `A` to `Z`, the number row `Digit0` to `Digit9`, `F1` to `F24`.
- `Shift`, `Ctrl`, `Alt` and `Windows` mean either one of the two; `LeftShift`, `RightShift` and so on only that one.
- On a Mac: `Command` is `Windows`, `Option` is `Alt`, `Control` is `Ctrl`, `Return` is `Enter`. The key named
  delete is `Backspace`, the forward delete is `Delete`. Fn / Globe is missing: macOS keeps it to itself.
- The number pad is `Num0` to `Num9`, `NumPlus`, `NumEnter` and so on.
- `MouseLeft`, `MouseRight`, `MouseMiddle`, `Mouse4`, `Mouse5`.
- `init.ascript` lists them all. Names are positions on a US keyboard.

## Installing

```powershell
aster package build packages/input
aster package install packages/input-0.1.0.asterpkg --root "$env:APPDATA\Aster\packages"
```

It needs Aster 0.5. The host answers through a module named `Keyboard` with the functions `held`, `pressed`,
`released`, `name` (one value) and `bind` (two). Keys are USB keyboard codes, mouse buttons 513 to 517, and 520 to 524
stand for either Shift, Ctrl, Alt, Enter and Windows / Command.
