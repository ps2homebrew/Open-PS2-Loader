# OPL-UI (Clay Layout Engine)

OPL-UI introduces a declarative, flexbox-based UI runtime powered by [Clay](https://github.com/nicbarker/clay) (`thirdparty/clay.h`) alongside new hardware-accelerated rendering primitives in `renderman`.

It powers both:
- **Built-in default screens** (`opluiRenderDefaultMain` and `opluiRenderDefaultInfo`), preserving the classic OPL layout on top of the new engine.
- **External declarative themes** (`theme.oplui`), allowing theme authors to define custom screens using React Native–inspired components (`View`, `Text`, `Image`, `FlatList`) and `StyleSheet` definitions.

---

## Architecture & Key Files

| File | Responsibility |
| --- | --- |
| `thirdparty/clay.h` | Single-header Clay flexbox layout engine (compiled with `CLAY_DISABLE_SIMD` for PS2 MIPS R5900). |
| `include/oplui.h` / `src/oplui.c` | OPL-UI runtime, `theme.oplui` binary loader, Clay render command executor, and built-in default Main/Info screens. |
| `include/renderman.h` / `src/renderman.c` | Added `rmDrawRoundedRect`, `rmDrawRoundedPixmap`, `rmDrawGradientRect`, `rmDrawBorderRect`, `rmSetScissor`, and `rmResetScissor`. |
| `src/menusys.c` | Dispatches Main and Info rendering to `opluiRenderScreen` → `opluiRenderDefaultMain` / `opluiRenderDefaultInfo` → legacy `menuRenderElements`. |
| `include/themes.h` / `src/themes.c` / `src/dia.c` | `theme_dialog_style_t` (`dialogStyle`) helpers for safe styling of settings menus, dialogs, and the on-screen keyboard. |
| `src/gui.c` | Initializes/tears down the runtime (`opluiInit` / `opluiEnd`) and adds a 10-frame debounce to the busy loading icon. |

---

## Screen Rendering Hierarchy

When rendering the Games/Apps list (`menuRenderMain`) or Info page (`menuRenderInfo`):

1. **Custom `theme.oplui` screen**: If the active theme includes a `theme.oplui` file defining the requested screen (`OPLUI_SCREEN_MAIN`, `OPLUI_SCREEN_INFO`, `OPLUI_SCREEN_APPS_MAIN`, or `OPLUI_SCREEN_APPS_INFO`), `opluiRenderScreen()` renders it.
2. **Built-in Clay UI default screen**: If `opluiIsReady() && gTheme->useDefault`, OPL renders `opluiRenderDefaultMain()` or `opluiRenderDefaultInfo()`, matching the classic OPL layout.
3. **Legacy `conf_theme.cfg` fallback**: Classic external themes without `theme.oplui` continue to render via `menuRenderElements()`.

---

## Components & StyleSheet (`theme.oplui`)

External themes are compiled into a packed binary file named `theme.oplui` (magic `0x4E52504F` / `"OPRN"`, version `1`) placed inside the theme directory.

### Components (`RNComponentType`)
- `RN_VIEW`: Flexbox container supporting `flexDirection`, `justifyContent`, `alignItems`, `padding`, `margin`, `gap`, `backgroundColor`, `border*Width`, `borderColor`, `borderRadius` (px or `%`), `opacity`, `overflow: hidden` (hardware scissor), and `position: absolute`.
- `RN_TEXT`: Text element bound to static strings or dynamic sources (`RN_TEXT_GAME_TITLE`, `RN_TEXT_GAME_ID`, `RN_TEXT_GAME_ATTR`, `RN_TEXT_SELECTED_TITLE`, `RN_TEXT_SELECTED_ID`, `RN_TEXT_DEVICE_NAME`, `RN_TEXT_DEVICE_COUNT`, `RN_TEXT_CLOCK`).
- `RN_IMAGE`: Texture element bound to theme assets (`RN_IMG_THEME`), game artwork (`COV`, `BG`, `ICO`, `LGO`, `SCR`, `SCR2`), device icons (`RN_IMG_DEVICE_ICON`), or loading animation (`RN_IMG_LOADING_ICON`), with `resizeMode` (`CONTAIN`, `COVER`, `STRETCH`, `CENTER`) and rounded corners.
- `RN_FLATLIST`: Virtualized list/grid supporting vertical lists (`OPLUI_NAV_VERTICAL`), horizontal carousels (`OPLUI_NAV_HORIZONTAL`), and multi-column grids (`OPLUI_NAV_GRID`), with optional `focusStyleIdx` and focus transition animation (`animDurationMs`).

---

## Widescreen (16:9) vs 4:3 Behavior

On PlayStation 2, enabling **Widescreen (16:9)** keeps the virtual `640×480` coordinate space and scales aspect-locked elements horizontally by `3/4` via `rmWideScale()` (`(x * iAspectWidth) >> 2`), so the TV stretching 4:3 → 16:9 restores true proportions.

- **Images (`rnDrawImageInBox`)**: `RN_RESIZE_CONTAIN`, `RN_RESIZE_COVER`, and `RN_RESIZE_CENTER` automatically apply `rmWideScale(tex->Width)`, preventing covers, discs, and icons from appearing stretched in 16:9.
- **Built-in default screens**: Anchored overlays (such as the cover overlay and disc) compute their horizontal offset dynamically using `rmWideScale()` so alignment remains consistent in both 4:3 and 16:9.
- **External `theme.oplui` themes**: Layout coordinates (`width`, `left`, `right`, `padding`, `gap`) are currently evaluated in virtual `640×480` units without per-aspect media queries.

---

## Safe Dialog & Settings Styling (`dialogStyle`)

To prevent custom themes from breaking OPL's Settings menus, dialogs, or on-screen keyboard, `RNThemeHeader` exposes a restricted, layout-safe `dialogStyle` configuration:

- **Customizable**:
  - Background image (`dialogBgImageIdx`, fallback to plasma)
  - Background overlay color & alpha (`dialogBgOverlay`, `dialogFlags & 0x10`)
  - Text, UI text, selected text, and border/divider colors (`dialogTextColor`, `dialogUiTextColor`, `dialogSelTextColor`, `dialogBorderColor`)
  - Font slot (`dialogFontSlot`, `0..THM_MAX_FONTS-1`)
- **Fixed by design**:
  - Dialog dimensions, margins, item positions, and text strings remain fixed in `src/dia.c` and `src/menusys.c` so all settings screens stay readable and usable.
