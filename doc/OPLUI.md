# OPL-UI Theme Specification (v5 — Clay Layout Engine)

> **Audience:** Theme authors using the **TypeScript/TSX compiler (`oplui-compiler`)**, as well as developers/tools generating `theme.oplui` v5 binary themes directly.

OPL-UI is a declarative, Flexbox-based UI runtime for Open PS2 Loader powered by **Clay** (`thirdparty/clay.h`) and hardware-accelerated GS primitives in `renderman`.

> **Build Note (Existing Clones / Forks):** OPL's `Makefile` does not automatically rebuild `.o` files when header files (`include/*.h`) change. Anyone updating an existing clone or fork after pulling OPL-UI changes **must run a full clean rebuild (`make clean && make`)** using the same toolchain/Docker image (`ghcr.io/ps2homebrew/ps2homebrew:main`) to avoid struct/ABI mismatches.

---

## 1. Architecture & Screen Dispatch

When OPL renders the Main screen (`menuRenderMain`) or Info screen (`menuRenderInfo`), it resolves in this order:

1. **External `theme.oplui` screen**: Loaded from `<themePath>theme.oplui` (`OPLUI_SCREEN_MAIN`, `OPLUI_SCREEN_INFO`, `OPLUI_SCREEN_APPS_MAIN`, `OPLUI_SCREEN_APPS_INFO`).
2. **Built-in Clay UI default screen**: `opluiRenderDefaultMain()` / `opluiRenderDefaultInfo()` when `opluiIsReady() && gTheme->useDefault`.
3. **Legacy `conf_theme.cfg` fallback**: Classic external themes without `theme.oplui`.

### Logical Square-Pixel Canvas (4:3 vs 16:9)

`renderman` abstracts all PS2 video modes (NTSC 448i, PAL 512i, 480p, 576p, 720p, 1080i) into a `640×480` virtual framebuffer. OPL-UI runs Clay on a **square-pixel logical canvas**:

- **4:3 (Widescreen OFF):** `640 × 480` logical pixels.
- **16:9 (Widescreen ON / 720p / 1080i):** `854 × 480` logical pixels (`640 * 4 / 3`).
- At render time, all logical X coordinates and widths are automatically projected to `renderman` (`lx * 0.75`), and text measurements are converted back to logical width (`rmW * 4 / 3`).
- **Rule for theme authors:** Design in square pixels (`1:1`). Use `flex: 1` (`CLAY_SIZING_GROW`) or `%` widths on flexible containers so layouts automatically expand from `640` to `854` in widescreen without distortion or alignment drift.

---

## 2. Binary File Format (`theme.oplui`, Version 5)

All multi-byte integers and floats are **little-endian** (PS2 MIPS R5900), packed with `#pragma pack` / `__attribute__((packed))`.

### File Layout (in order)

1. `RNThemeHeader` (fixed header)
2. `RNStyle[header.styleCount]`
3. `RNNode[header.nodeCount]`
4. `RNImageEntry[header.imageCount]` (each is `uint32_t pathOffset` into string table, relative to theme folder)
5. `char stringTable[header.stringTableSize]` (null-terminated UTF-8/ASCII strings)

### `RNThemeHeader` (`struct` fields in exact binary order)

| Offset/Field | C Type | Description |
| --- | --- | --- |
| `magic` | `uint32_t` | Must be `0x4E52504F` (`"OPRN"` in little-endian). |
| `version` | `uint16_t` | Must be `5`. |
| `flags` | `uint16_t` | Reserved (`0`). |
| `nodeCount` | `uint16_t` | Number of `RNNode` entries (`1..1024`). |
| `styleCount` | `uint16_t` | Number of `RNStyle` entries (`0..1024`). |
| `imageCount` | `uint16_t` | Number of `RNImageEntry` entries (`0..128`). |
| `headerPad` | `uint16_t` | Padding (`0`). |
| `stringTableSize` | `uint32_t` | Byte size of string table (`<= 262144`). |
| `mainRoot` | `int16_t` | Root node index for Games Main screen (`-1` = unused). |
| `infoRoot` | `int16_t` | Root node index for Games Info screen (`-1` = unused). |
| `appsMainRoot` | `int16_t` | Root node index for Apps Main screen (`-1` = unused). |
| `appsInfoRoot` | `int16_t` | Root node index for Apps Info screen (`-1` = unused). |
| `navMode` | `uint8_t` | Fallback nav mode: `0`=Vertical, `1`=Horizontal, `2`=Grid. |
| `gridColumns` | `uint8_t` | Default grid columns (`>= 1`). |
| `animDurationMs` | `uint16_t` | Focus scale transition duration in ms (e.g. `180`). |
| `dialogTextColor` | `RNColor` | RGBA (`0..255`). Applied if `dialogFlags & 0x01`. |
| `dialogUiTextColor` | `RNColor` | RGBA (`0..255`). Applied if `dialogFlags & 0x02`. |
| `dialogSelTextColor` | `RNColor` | RGBA (`0..255`). Applied if `dialogFlags & 0x04`. |
| `dialogBorderColor` | `RNColor` | RGBA (`0..255`). Applied if `dialogFlags & 0x08`. |
| `dialogBgOverlay` | `RNColor` | RGBA (`0..255`). Applied if `dialogFlags & 0x10`. |
| `dialogBgImageIdx` | `int16_t` | Index into `RNImageEntry` for Settings/Dialog BG (`-1` = plasma). |
| `dialogFontSlot` | `uint8_t` | Font slot `0..15` for Settings/Dialogs. |
| `dialogFlags` | `uint8_t` | Bitmask enabling the dialog colors/overlay above. |
| `shortcuts` | `uint8_t[10]` | Optional global controller shortcuts (`RNNodeAction` per button: `0`=Cross, `1`=Circle, `2`=Square, `3`=Triangle, `4`=Start, `5`=Select, `6`=L1, `7`=R1, `8`=L2, `9`=R2; `0`=`RN_ACTION_NONE` default). |
| `screenShortcuts` | `uint8_t[4][10]` | Optional per-screen shortcut overrides indexed by `OPLUI_SCREEN_*` (`0xFF`=inherit global `shortcuts`, `0`=explicitly disable `NONE` on this screen, `>0`=override `RNNodeAction`). |
| `shortcutsPad` | `uint16_t` | Padding (`0`, keeps 108-byte header alignment). |

> **Safe Dialog Styling:** Dialog/Settings positions, sizes, and texts are intentionally fixed in `src/dia.c` and `src/menusys.c` so custom themes cannot break configuration screens.

---

## 3. Components (`RNNode`)

### `RNNode` Fields (exact binary order)

| Field | C Type | Description |
| --- | --- | --- |
| `type` | `uint8_t` | `0`=`RN_VIEW` (layout only), `1`=`RN_TEXT`, `2`=`RN_IMAGE`, `3`=`RN_FLATLIST`, `4`=`RN_PRESSABLE` (interactive/focusable) |
| `textSource` | `uint8_t` | For `RN_TEXT`: `0`=Static (`textOffset`), `1`=GameTitle, `2`=GameID, `3`=GameAttr (`textOffset` is key like `"Genre"`), `4`=SelectedTitle, `5`=SelectedID, `6`=DeviceName, `7`=DeviceCount, `8`=Clock |
| `imageSource` | `uint8_t` | For `RN_IMAGE`: `0`=Theme (`imageIdx`), `1`=Cover (`COV`), `2`=BG, `3`=Disc (`ICO`), `4`=Logo (`LGO`), `5`=Scr (`SCR`), `6`=Scr2 (`SCR2`), `7`=DeviceIcon, `8`=LoadingIcon |
| `horizontal` | `uint8_t` | For `RN_FLATLIST`: `0`=Vertical, `1`=Horizontal |
| `styleIdx` | `int16_t` | Normal `RNStyle[]` index (`-1` = default) |
| `focusStyleIdx` | `int16_t` | Focused `RNStyle[]` index when cursor is on element (`-1` = fallback) |
| `imageIdx` | `int16_t` | Theme image index or fallback (`-1` = none) |
| `numColumns` | `int16_t` | For `RN_FLATLIST`: `> 1` enables Grid layout (when `horizontal == 0`) |
| `windowSize` | `int16_t` | For `RN_FLATLIST`: visible item count (`0` = default 15 vertical / 7 horizontal) |
| `firstChild` | `int16_t` | First child node index (`-1` = none) |
| `nextSibling` | `int16_t` | Next sibling node index (`-1` = none) |
| `selectedStyleIdx` | `int16_t` | Selected-without-focus `RNStyle[]` index (e.g., selected device tab while browsing games; `-1` = none) |
| `textOffset` | `uint32_t` | Offset in `stringTable` for static text or attribute key |
| `focusFlags` | `uint8_t` | Bitmask: `0x01`=`FOCUSABLE`, `0x02`=`INITIAL_FOCUS`, `0x04`=`HORIZONTAL_MENU`, `0x08`=`AUTO_SELECT`, `0x10`=`HIDE_DISABLED`, `0x20`=`HIDE_UNRECOGNIZED`, `0x40`=`FOCUS_RESTORE`, `0x80`=`SCROLL_ALT` (Horizontal→edge window, Vertical→anchored scroll) |
| `action` | `uint8_t` | Action on confirm button (see table below) |
| `dataSource` | `uint8_t` | For `RN_FLATLIST` / `SELECT_DEVICE`: `0`=CurrentMenu, `1`=BDM(USB), `2`=ETH(SMB), `3`=HDD, `4`=APPS, `5`=Devices (dynamic tabs) |
| `deviceFilter` | `uint8_t` | Device filter bitmask (`0`=ALL / honor `HIDE_*` flags; `0x01`=`ENABLED`, `0x02`=`DISABLED`, `0x04`=`RECOGNIZED`, `0x08`=`UNRECOGNIZED` — combine freely) |
| `nextFocusUp` | `int16_t` | Explicit target node index on Up (`-1` = auto spatial navigation, `-2` or self = lock) |
| `nextFocusDown` | `int16_t` | Explicit target node index on Down (`-1` = auto spatial navigation, `-2` or self = lock) |
| `nextFocusLeft` | `int16_t` | Explicit target node index on Left (`-1` = auto spatial navigation, `-2` or self = lock) |
| `nextFocusRight` | `int16_t` | Explicit target node index on Right (`-1` = auto spatial navigation, `-2` or self = lock) |
| `disabledStyleIdx` | `int16_t` | Disabled-in-settings `RNStyle[]` index (`-1` = fallback) |
| `focusTargetNode` | `int16_t` | Optional target node index to focus after executing `action` (or for `RN_ACTION_FOCUS_NODE`; `-1` = keep focus on current node) |
| `unrecognizedStyleIdx` | `int16_t` | Unrecognized-in-scan `RNStyle[]` index (`-1` = fallback to `disabledStyleIdx` / `styleIdx`) |
| `nodePad` | `uint16_t` | Padding (`0`, keeps 44-byte node alignment) |

### Confirm Actions (`RNNodeAction`)

| Value | Constant | Behavior on Confirm (`gSelectButton`) |
| --- | --- | --- |
| `0` | `RN_ACTION_NONE` | No action |
| `1` | `RN_ACTION_RUN_GAME` | Launches the selected game |
| `2` | `RN_ACTION_OPEN_INFO` | Opens the Info screen (`Square`) |
| `3` | `RN_ACTION_OPEN_OPTIONS` | Opens Game Options (`Triangle`) |
| `4` | `RN_ACTION_OPEN_MENU` | Opens OPL Settings / Main Menu (`Start`) |
| `5` | `RN_ACTION_REFRESH` | Refreshes current game list (`Select`) |
| `6` | `RN_ACTION_DEVICE_PREV` | Switches to previous device tab |
| `7` | `RN_ACTION_DEVICE_NEXT` | Switches to next device tab |
| `8` | `RN_ACTION_DEVICE_TABS` | Single-pill device switcher (Left/Right switch devices; Up/Down jump out) |
| `9` | `RN_ACTION_SELECT_DEVICE` | Selects the device bound to this tab/button without moving focus away |
| `10` | `RN_ACTION_FOCUS_NODE` | Moves focus directly to `focusTargetNode` |
| `11` | `RN_ACTION_BACK` | Returns from Info screen to Main screen |

---

## 4. StyleSheet (`RNStyle`)

Exact binary layout (packed, little-endian):

- **Floats (8 × `float`):** `flex`, `width`, `height`, `top`, `left`, `right`, `bottom`, `scale` (`0` or `1.0` = normal, e.g. `1.08` on `focusStyleIdx`)
- **Spacing (`10 × uint16_t`):** `paddingTop`, `paddingRight`, `paddingBottom`, `paddingLeft`, `marginTop`, `marginRight`, `marginBottom`, `marginLeft`, `gap`, `lineHeight`
- **Layout enums (`8 × uint8_t`):**
  - `widthUnit`, `heightUnit`: `0`=Auto, `1`=Px, `2`=Percent (`0..100`)
  - `flexDirection`: `0`=Column, `1`=Row
  - `justifyContent`, `alignItems`: `0`=Start, `1`=Center, `2`=End, `3`=Stretch
  - `position`: `0`=Relative, `1`=Absolute Top-Left (`top`/`left`), `2`=Absolute Top-Right (`top`/`right`), `3`=Absolute Bottom-Left (`bottom`/`left`), `4`=Absolute Bottom-Right (`bottom`/`right`)
  - `overflow`: `0`=Visible, `1`=Hidden (hardware GS scissor clipping)
  - `resizeMode`: `0`=Contain, `1`=Cover, `2`=Stretch, `3`=Center
- **Borders & Visuals (`8 × uint8_t`):** `borderTopWidth`, `borderRightWidth`, `borderBottomWidth`, `borderLeftWidth`, `borderRadius`, `borderRadiusPct` (`0`=px, `1`=% where `50` = circle), `opacity` (`0`=transparent `0.0`, `1..254`=partial, `255`=opaque `1.0` default when omitted; inherited by descendants while preserving layout and focus when `0`), `fontFamily` (`0..15`)
- **Text & Z (`uint8_t`, `uint8_t`, `int16_t`):** `textAlign` (`0`=left, `1`=center, `2`=right), `numberOfLines` (`0`=wrap, `1`=single line), `zIndex`
- **Colors (`4 × RNColor` RGBA `uint8_t[4]`):** `backgroundColor`, `borderColor`, `color` (text), `tintColor` (image)
- **Transitions & Visibility (`int16_t`, `uint8_t`, `uint8_t`):** `transitionMs` (`-1`=inherit `header.animDurationMs`, `0`=instant/no animation, `>0`=custom duration in ms — can differ between `styleIdx` exit and `focusStyleIdx` enter), `display` (`0`=Flex/visible, `1`=None/hidden & removed from layout), `nonFocusable` (`0`=focusable default, `1`=skip in D-pad navigation for any focusable component in that state)

> **State Style Resolution (Zero Per-Frame Merging):** State styles (`focusStyleIdx`, `selectedStyleIdx`, `disabledStyleIdx`, `unrecognizedStyleIdx`) are stored as complete, pre-merged `RNStyle` entries (`base + stateStyle`, where declared state properties override base properties) generated by the compiler at build time. At runtime on PS2, `rnGetNodeStyle()` selects a single resolved `RNStyle` directly with zero per-frame merging or heap allocation.
>
> **Font Sizing Note:** OPL pre-rasterizes fonts into fixed-size **bitmap fonts** (atlas textures) rather than real-time vector fonts. Smoothly animating `fontSize` is not currently supported; changing text size is done by switching between configured `fontFamily` slots (`0..15`), which results in an instant (stepped) size change.

---

## 5. Declarative Focus Manager & Multi-FlatList Rules

OPL-UI includes a lightweight TV-style Focus Manager (max `32` focusable nodes per screen, ~1 KB static RAM, zero `malloc`, zero per-frame navigation cost):

1. **Component Separation (React Native-like):**
   - `RN_VIEW`, `RN_IMAGE`, and `RN_TEXT` are **never** focusable and are ignored by directional navigation.
   - `RN_PRESSABLE` is the interactive component for buttons, tabs, and `RN_FLATLIST` item templates. It supports 5 visual states (`focus` → `selected` → `unrecognized` → `disabled` → `normal`) and propagates its state to child `RN_TEXT`/`RN_IMAGE`/`RN_VIEW` nodes. Any style with `nonFocusable = 1` (`focusable=False`) skips that component in D-pad navigation when in that state.
   - `RN_FLATLIST` with game data (`CURRENT_MENU`, `BDM`, `ETH`, `HDD`, `APPS`) is focusable as a list; `RN_FLATLIST` with `RN_DATA_DEVICES` (or manual `RN_PRESSABLE` with `RN_ACTION_SELECT_DEVICE`) supports `deviceFilter` (`ALL`, `ENABLED`, `DISABLED`, `RECOGNIZED`, `UNRECOGNIZED`) and `RN_FLAG_HIDE_DISABLED` / `RN_FLAG_HIDE_UNRECOGNIZED`.
2. **Initial Focus:**
   - First node with `RN_FLAG_INITIAL_FOCUS` → else first `RN_FLATLIST` → else first focusable node.
3. **Axis Ownership & Escape:**
   - **Horizontal `RN_FLATLIST` (`horizontal = 1`):** Left/Right browse games; **Up/Down immediately jump** to the neighbor focusable node regardless of how many games remain.
   - **Vertical `RN_FLATLIST` (`horizontal = 0`, `numColumns <= 1`):** Up/Down browse games (escaping on top/bottom edges); **Left/Right jump** to neighbor focusables (or switch devices if none exist).
   - **Grid `RN_FLATLIST` (`numColumns > 1`):** All 4 directions browse cells and escape at grid edges.
   - **Single-pill Device Switcher (`RN_ACTION_DEVICE_TABS` or `RN_FLAG_HORIZONTAL_MENU`):** Left/Right switch devices; Up/Down jump out immediately.
   - **Explicit Actions Only (No Implicit Legacy Shortcuts):** In `theme.oplui` screens, physical buttons have no hardcoded legacy actions; only the configured Confirm button (`gSelectButton`) executes the focused element's declared `action` (and optionally moves focus to `focusTargetNode` if set). Classic `conf_theme.cfg` themes keep all original shortcuts untouched.
   - **Standard `RN_PRESSABLE` (dynamic device tabs, buttons, 2×2 cards):** All 4 directions move freely via the Focus Manager; Confirm triggers `action` (keeping focus on the button unless `focusTargetNode` is explicitly set). Adding `RN_FLAG_AUTO_SELECT` on a `RN_DATA_DEVICES` list or `SELECT_DEVICE` tab switches devices immediately as focus moves across tabs without jumping focus away.
4. **Target Resolution (2 layers):**
   - **Explicit:** If `nextFocusUp/Down/Left/Right >= 0`, jump directly to that `nodeIdx` (use `-2` / `RN_FOCUS_LOCK` or the node's own index to lock movement in that direction).
   - **Automatic Spatial Navigation (`-1`):** Uses Clay's computed bounding boxes `(x, y, w, h)` with span-aware perpendicular distance (`perp = 0` when aligned within a wide candidate's `[x, x+w]` or `[y, y+h]` span) and edge-to-edge primary distance (`score = primaryDist + 4.0 * perpDist`). Left/Right navigation requires vertical band overlap so row ends stop naturally instead of jumping to distant rows.
5. **Focus Groups & Restoration (`RN_FLAG_FOCUS_RESTORE`):**
   - `RN_FLATLIST` with `RN_DATA_DEVICES` automatically acts as a focus-restore group, and any `RN_VIEW` can opt in via `RN_FLAG_FOCUS_RESTORE` (`0x40`).
   - When focus enters a group from outside (via spatial navigation or explicit `nextFocus*` pointing to either a child or the container itself), the Focus Manager first targets any `ACTIVE` child in that group (e.g., the currently selected device tab), otherwise restores the last focused child remembered for that `(screenType, group)`. Navigation within the same group moves normally.
6. **Smooth Transitions & Horizontal FlatList Alignment:**
   - All styled elements smoothly interpolate `scale`, `width`/`height` (when `UNIT_PX`), `opacity`, and `display` (`DISPLAY_NONE ↔ DISPLAY_FLEX` reveal width) on both focus enter **and** exit using each style's `transitionMs` (`-1` = inherit `header.animDurationMs`, `0` = instant, `> 0` = custom ms).
   - Horizontal `RN_FLATLIST`s smoothly slide items (`scrollOffset`) when navigating and support 3 focus-anchor modes via the list's `justifyContent`: `ALIGN_START` (focused item on the left), `ALIGN_CENTER` (Freestyle Dash / Aurora style — focused item anchored in the center with previous/next items on both sides), and `ALIGN_END` (focused item on the right).
7. **Multiple `RN_FLATLIST`s on the Same Screen:**
   - Assign distinct `dataSource` values (e.g., `RN_DATA_BDM` on row 1 and `RN_DATA_APPS` or `RN_DATA_ETH` on row 2). Each list preserves its own independent selected item and scroll position when focus moves between rows.

---

## 6. Conceptual Example (Menu + Two Horizontal FlatLists)

```text
Screen (RN_VIEW, flexDirection: column, width: 100%, height: 100%, padding: 24, gap: 16)
├── TopTabs (RN_VIEW, focusFlags: FOCUSABLE | HORIZONTAL_MENU, action: DEVICE_TABS)
│   └── TabLabel (RN_TEXT, textSource: RN_TEXT_DEVICE_NAME)
├── GamesRow (RN_FLATLIST, horizontal: 1, dataSource: RN_DATA_CURRENT_MENU, focusFlags: INITIAL_FOCUS)
│   └── GameCard (RN_VIEW, styleIdx: cardStyle, focusStyleIdx: cardFocusStyle)
│       └── Cover (RN_IMAGE, imageSource: RN_IMG_ART_COVER, resizeMode: CONTAIN)
└── AppsRow (RN_FLATLIST, horizontal: 1, dataSource: RN_DATA_APPS)
    └── AppCard (RN_VIEW, styleIdx: cardStyle, focusStyleIdx: cardFocusStyle)
        └── AppTitle (RN_TEXT, textSource: RN_TEXT_GAME_TITLE)
```

With `nextFocus* = -1` on all nodes:

- Starts focused on `GamesRow`.
- **Left/Right** scrolls `GamesRow`.
- **Up** jumps to `TopTabs` (where **Left/Right** switches USB/SMB/HDD/APPS).
- **Down** from `TopTabs` returns to `GamesRow`.
- **Down** from `GamesRow` (from *any* game) immediately jumps to `AppsRow`.
- **Up** from `AppsRow` returns to `GamesRow` on the exact game where you left off.

---

## 7. TypeScript/TSX Compiler & Live Preview (`oplui-compiler`)

Themes can be authored in React Native-style TypeScript/TSX using `oplui-compiler` (`<View>`, `<Text>`, `<Image>`, `<FlatList>`, `<Pressable>`, `StyleSheet.create()`, `defineTheme()`):

- **CLI Commands:**
  - `oplui init <themeDir> [--name <ThemeName>]` — scaffolds `theme.tsx`, `package.json` (`npm run dev` / `npm run build`), `tsconfig.json`, `assets/`, and dev-only `preview/games.json`.
  - `oplui dev [themeDir] [--port 4173]` — browser live preview (`4:3` / `16:9`, `Main` / `Info` / `Settings` dialog mockup, PS2 D-pad + numpad controls, live reload).
  - `oplui build [themeDir] [--watch] [--no-typecheck]` — runs TypeScript type-checking, validates PNG limits, strips `.png` for `texDiscoverLoad`, generates `dist/theme.oplui` and `dist/conf_theme.cfg`, and copies **only** referenced local assets (ignoring `preview/`).
  - `oplui inspect <theme.oplui>` — inspects header, counts, and byte-size integrity.
- **Built-in vs Local Images & Device Icons:**
  - `<Image builtin="cross" />` references textures embedded inside `OPNPS2LD.ELF` (never copied to `dist/`, full VS Code autocomplete).
  - `<Image image="assets/hero.png" />` (`RN_IMG_THEME`, `imageSource = 0`) loads `<themePath><name>` via `texDiscoverLoad` with **any filename** (and falls back to OPL's internal texture table via `texLookupInternalTexId()` if no local file matches). Ideal for fixed/manual tabs or custom UI graphics.
  - **Dynamic Device Icons (`RN_IMG_DEVICE_ICON`, `imageSource = 7`):** resolves `menu->item->icon_id` via `thmGetTexture()`, so overrides in the theme folder **must** use OPL's fixed filenames from `src/textures.c`: `app.png` (`APP_ICON`, singular), `usb_bd.png` (`USB_ICON`), `usb.png` (`BDM_ICON` fallback), `m4s_bd.png` (`MX4SIO_ICON`), `ilk_bd.png` (`ILINK_ICON`), `hdd_bd.png` (`HDD_BD_ICON`), `hdd.png` (`HDD_ICON`), and `eth.png` (`ETH_ICON`). *(For Info-screen `#Media`, `APP_MEDIA` uses `APP.png`.)*
- **PS2 PNG Constraints (`src/textures.c`):**
  - **Format:** `.png` only (`4-bit` indexed `GS_PSM_T4`, `8-bit` indexed `GS_PSM_T8`, `24-bit` RGB `GS_PSM_CT24`, `32-bit` RGBA `GS_PSM_CT32`).
  - **Dimensions:** `1×1` to `1024×1024` px (PS2 GS hardware limit).
  - **Per-texture VRAM cap:** `<= 720 × 512 × 4` (`1,474,560` bytes / ~1.4 MB) at load time before `cacheOptimizeTexture()` downscaling/16-bit conversion. Large solid backgrounds (e.g. `854×480`) should use **8-bit indexed PNG** (`~410 KB`).
