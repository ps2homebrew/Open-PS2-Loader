#ifndef __OPLUI_H
#define __OPLUI_H

#include "include/menusys.h"
#include "include/config.h"
#include "include/themes.h"

#define OPLUI_MAGIC   0x4E52504Fu /* "OPRN" (OPL React Native) */
#define OPLUI_VERSION 5u

#define OPLUI_SCREEN_MAIN      0
#define OPLUI_SCREEN_INFO      1
#define OPLUI_SCREEN_APPS_MAIN 2
#define OPLUI_SCREEN_APPS_INFO 3

#define OPLUI_NAV_VERTICAL   0
#define OPLUI_NAV_HORIZONTAL 1
#define OPLUI_NAV_GRID       2

// Focus direction constants
#define OPLUI_DIR_UP    0
#define OPLUI_DIR_DOWN  1
#define OPLUI_DIR_LEFT  2
#define OPLUI_DIR_RIGHT 3

// Special nextFocus* values
#define RN_FOCUS_AUTO (-1) // Automatic spatial navigation
#define RN_FOCUS_LOCK (-2) // Lock focus in this direction (do not move)

// Node focus flags (bitmask in RNNode.focusFlags)
#define RN_FLAG_FOCUSABLE         (1u << 0) // Node can receive directional focus
#define RN_FLAG_INITIAL_FOCUS     (1u << 1) // Preferred initial focus (hasTVPreferredFocus)
#define RN_FLAG_HORIZONTAL_MENU   (1u << 2) // Horizontal strip: Left/Right cycle internally, Up/Down escape
#define RN_FLAG_AUTO_SELECT       (1u << 3) // Device tabs: switch active device immediately on focus
#define RN_FLAG_HIDE_DISABLED     (1u << 4) // RN_DATA_DEVICES / SELECT_DEVICE: omit devices disabled in OPL settings
#define RN_FLAG_HIDE_UNRECOGNIZED (1u << 5) // RN_DATA_DEVICES / SELECT_DEVICE: omit devices not recognized in scan
#define RN_FLAG_FOCUS_RESTORE     (1u << 6) // Container (View/FlatList): restore ACTIVE or last-focused child on entry
#define RN_FLAG_SCROLL_ALT        (1u << 7) // FlatList scroll mode toggle: Horizontal -> edge window; Vertical -> anchored smooth scroll

// Device filter bitmask (RNNode.deviceFilter, 0 = ALL / use HIDE_* flags; non-zero = explicit include mask)
#define RN_DEVFILTER_ALL          0x00u
#define RN_DEVFILTER_ENABLED      (1u << 0) // Devices enabled in OPL settings
#define RN_DEVFILTER_DISABLED     (1u << 1) // Devices disabled in OPL settings
#define RN_DEVFILTER_RECOGNIZED   (1u << 2) // Devices recognized / mounted
#define RN_DEVFILTER_UNRECOGNIZED (1u << 3) // Devices NOT recognized in scan

// Global controller shortcut button slots (RNThemeHeader.shortcuts[])
#define RN_SHORTCUT_CROSS    0
#define RN_SHORTCUT_CIRCLE   1
#define RN_SHORTCUT_SQUARE   2
#define RN_SHORTCUT_TRIANGLE 3
#define RN_SHORTCUT_START    4
#define RN_SHORTCUT_SELECT   5
#define RN_SHORTCUT_L1       6
#define RN_SHORTCUT_R1       7
#define RN_SHORTCUT_L2       8
#define RN_SHORTCUT_R2       9
#define RN_SHORTCUT_COUNT    10
#define RN_SHORTCUT_INHERIT  0xFFu // In screenShortcuts[][]: inherit from global header.shortcuts[]

// Node confirm actions (RNNode.action)
typedef enum {
    RN_ACTION_NONE = 0,
    RN_ACTION_RUN_GAME,
    RN_ACTION_OPEN_INFO,
    RN_ACTION_OPEN_OPTIONS,
    RN_ACTION_OPEN_MENU,
    RN_ACTION_REFRESH,
    RN_ACTION_DEVICE_PREV,
    RN_ACTION_DEVICE_NEXT,
    RN_ACTION_DEVICE_TABS,
    RN_ACTION_SELECT_DEVICE, // Select device matching node's dataSource (or bound tab menu)
    RN_ACTION_FOCUS_NODE,    // Move focus to node's focusTargetNode
    RN_ACTION_BACK,          // Return from Info screen to Main screen
} RNNodeAction;

// FlatList / device data sources (RNNode.dataSource)
typedef enum {
    RN_DATA_CURRENT_MENU = 0,
    RN_DATA_BDM,
    RN_DATA_ETH,
    RN_DATA_HDD,
    RN_DATA_APPS,
    RN_DATA_DEVICES, // Dynamic list of OPL devices/tabs (filtered by HIDE_DISABLED / HIDE_UNRECOGNIZED)
} RNDataSource;

// Core React Native components
typedef enum {
    RN_VIEW = 0,  // Pure layout container (never focusable)
    RN_TEXT,      // Text (supports bg, border, padding, overflow, textAlign)
    RN_IMAGE,     // Image (wrap in Pressable to make interactive)
    RN_FLATLIST,  // Virtualized list/grid/carousel of games or device tabs
    RN_PRESSABLE, // Interactive focusable/pressable component (5 visual states)
} RNComponentType;

// StyleSheet sizing units
typedef enum {
    RN_UNIT_AUTO = 0,
    RN_UNIT_PX = 1,
    RN_UNIT_PERCENT = 2,
} RNUnit;

typedef enum {
    RN_FLEX_COLUMN = 0,
    RN_FLEX_ROW = 1,
} RNFlexDirection;

typedef enum {
    RN_ALIGN_START = 0,
    RN_ALIGN_CENTER = 1,
    RN_ALIGN_END = 2,
    RN_ALIGN_STRETCH = 3,
} RNAlign;

typedef enum {
    RN_POS_RELATIVE = 0,
    RN_POS_ABSOLUTE = 1,    // Anchored to parent top-left (uses top, left)
    RN_POS_ABSOLUTE_TR = 2, // Anchored to parent top-right (uses top, right)
    RN_POS_ABSOLUTE_BL = 3, // Anchored to parent bottom-left (uses bottom, left)
    RN_POS_ABSOLUTE_BR = 4, // Anchored to parent bottom-right (uses bottom, right)
} RNPosition;

typedef enum {
    RN_RESIZE_CONTAIN = 0,
    RN_RESIZE_COVER = 1,
    RN_RESIZE_STRETCH = 2,
    RN_RESIZE_CENTER = 3,
} RNResizeMode;

typedef enum {
    RN_OVERFLOW_VISIBLE = 0,
    RN_OVERFLOW_HIDDEN = 1,
} RNOverflow;

typedef enum {
    RN_DISPLAY_FLEX = 0,
    RN_DISPLAY_NONE = 1,
} RNDisplay;

typedef enum {
    RN_TEXT_STATIC = 0,
    RN_TEXT_GAME_TITLE,
    RN_TEXT_GAME_ID,
    RN_TEXT_GAME_ATTR,
    RN_TEXT_SELECTED_TITLE,
    RN_TEXT_SELECTED_ID,
    RN_TEXT_DEVICE_NAME,
    RN_TEXT_DEVICE_COUNT,
    RN_TEXT_CLOCK,
} RNTextSource;

typedef enum {
    RN_IMG_THEME = 0,
    RN_IMG_ART_COVER,
    RN_IMG_ART_BG,
    RN_IMG_ART_DISC,
    RN_IMG_ART_LOGO,
    RN_IMG_ART_SCR,
    RN_IMG_ART_SCR2,
    RN_IMG_DEVICE_ICON,
    RN_IMG_LOADING_ICON,
    RN_IMG_COUNT,
} RNImageSource;

typedef struct __attribute__((packed))
{
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
} RNColor;

// React Native StyleSheet style object (4-byte aligned for PS2 MIPS R5900)
typedef struct __attribute__((packed))
{
    // Layout & Flexbox
    float flex;
    float width;
    float height;
    float top;
    float left;
    float right;
    float bottom;
    float scale; // transform: [{ scale }] (0 or 1.0 = normal)

    uint16_t paddingTop;
    uint16_t paddingRight;
    uint16_t paddingBottom;
    uint16_t paddingLeft;
    uint16_t marginTop;
    uint16_t marginRight;
    uint16_t marginBottom;
    uint16_t marginLeft;
    uint16_t gap;
    uint16_t lineHeight;

    uint8_t widthUnit;      // RNUnit
    uint8_t heightUnit;     // RNUnit
    uint8_t flexDirection;  // RNFlexDirection
    uint8_t justifyContent; // RNAlign
    uint8_t alignItems;     // RNAlign
    uint8_t position;       // RNPosition
    uint8_t overflow;       // RNOverflow
    uint8_t resizeMode;     // RNResizeMode

    uint8_t borderTopWidth;
    uint8_t borderRightWidth;
    uint8_t borderBottomWidth;
    uint8_t borderLeftWidth;

    uint8_t borderRadius;
    uint8_t borderRadiusPct; // 0 = px, 1 = % (50 or 100 = circle)
    uint8_t opacity;         // 0 = transparent (0.0), 255 = opaque (1.0, default when omitted)
    uint8_t fontFamily;      // font slot 0..15

    uint8_t textAlign;     // 0 = left, 1 = center, 2 = right
    uint8_t numberOfLines; // 0 = unlimited/wrap, 1 = single line
    int16_t zIndex;

    RNColor backgroundColor;
    RNColor borderColor;
    RNColor color;     // Text color
    RNColor tintColor; // Image tint color

    int16_t transitionMs; // -1 = inherit header.animDurationMs, 0 = instant, >0 = custom duration in ms
    uint8_t display;      // RNDisplay (0 = flex, 1 = none)
    uint8_t nonFocusable; // 0 = focusable (default), 1 = non-focusable (skip in D-pad navigation)
} RNStyle;

typedef struct __attribute__((packed))
{
    uint32_t magic;
    uint16_t version;
    uint16_t flags;

    uint16_t nodeCount;
    uint16_t styleCount;
    uint16_t imageCount;
    uint16_t headerPad;
    uint32_t stringTableSize;

    int16_t mainRoot;
    int16_t infoRoot;
    int16_t appsMainRoot;
    int16_t appsInfoRoot;

    uint8_t navMode;     // OPLUI_NAV_VERTICAL / HORIZONTAL / GRID
    uint8_t gridColumns; // Used when navMode == OPLUI_NAV_GRID
    uint16_t animDurationMs;

    // Safe dialog/settings styling (colors, font, background only; positions & texts stay fixed)
    RNColor dialogTextColor;
    RNColor dialogUiTextColor;
    RNColor dialogSelTextColor;
    RNColor dialogBorderColor;
    RNColor dialogBgOverlay;
    int16_t dialogBgImageIdx; // -1 = plasma/default
    uint8_t dialogFontSlot;
    uint8_t dialogFlags;

    // Optional global & per-screen controller shortcuts (RNNodeAction per button; 0 = RN_ACTION_NONE)
    uint8_t shortcuts[RN_SHORTCUT_COUNT];
    // Per-screen overrides indexed by OPLUI_SCREEN_* (0xFF = inherit global, 0 = explicitly NONE, >0 = override action)
    uint8_t screenShortcuts[4][RN_SHORTCUT_COUNT];
    uint16_t shortcutsPad; // reserved (0), keeps 4-byte alignment (108 bytes total)
} RNThemeHeader;

typedef struct __attribute__((packed))
{
    uint32_t pathOffset;
} RNImageEntry;

typedef struct __attribute__((packed))
{
    uint8_t type;        // RNComponentType (View / Text / Image / FlatList / Pressable)
    uint8_t textSource;  // RNTextSource
    uint8_t imageSource; // RNImageSource
    uint8_t horizontal;  // FlatList horizontal prop (0 = vertical, 1 = horizontal)

    int16_t styleIdx;      // Normal StyleSheet index (-1 = default)
    int16_t focusStyleIdx; // Focused StyleSheet index (-1 = fallback)
    int16_t imageIdx;      // Theme image index or fallback (-1 = none)
    int16_t numColumns;    // FlatList numColumns (default 1)

    int16_t windowSize;       // FlatList visible items count
    int16_t firstChild;       // Tree child index (-1 = none)
    int16_t nextSibling;      // Tree sibling index (-1 = none)
    int16_t selectedStyleIdx; // Selected-without-focus StyleSheet index (-1 = none)

    uint32_t textOffset; // Static text or attribute key offset in string table

    // Declarative focus, actions & multi-state styling
    uint8_t focusFlags;   // RNFocusFlags bitmask
    uint8_t action;       // RNNodeAction triggered on confirm button
    uint8_t dataSource;   // RNDataSource for RN_FLATLIST / RN_ACTION_SELECT_DEVICE
    uint8_t deviceFilter; // RNDeviceFilter bitmask (0 = ALL / use HIDE_* flags)

    int16_t nextFocusUp;          // Explicit target node index (-1 = auto spatial nav)
    int16_t nextFocusDown;        // Explicit target node index (-1 = auto spatial nav)
    int16_t nextFocusLeft;        // Explicit target node index (-1 = auto spatial nav)
    int16_t nextFocusRight;       // Explicit target node index (-1 = auto spatial nav)
    int16_t disabledStyleIdx;     // Disabled-in-settings StyleSheet index (-1 = fallback)
    int16_t focusTargetNode;      // Target node for RN_ACTION_FOCUS_NODE (-1 = none)
    int16_t unrecognizedStyleIdx; // Unrecognized-in-scan StyleSheet index (-1 = fallback to disabledStyleIdx / styleIdx)
    uint16_t nodePad;             // reserved (0), keeps 4-byte alignment (44 bytes total)
} RNNode;

/** Initializes the React Native StyleSheet UI runtime */
void opluiInit(void);

/** Releases the UI runtime arena */
void opluiEnd(void);

/** Returns 1 if the UI runtime is ready */
int opluiIsReady(void);

/** Loads <themePath>theme.oplui into theme->opluiTheme (returns 1 on success) */
int opluiLoadTheme(const char *themePath, theme_t *theme);

/** Frees a loaded OPL-UI theme */
void opluiFreeTheme(void *opluiTheme);

/** Returns 1 if the active theme defines a custom OPL-UI screen */
int opluiHasScreen(int screenType);

/** Renders a custom OPL-UI theme screen */
void opluiRenderScreen(int screenType, menu_list_t *selectedMenu, config_set_t *itemConfig);

/** Renders the default OPL main screen (faithful to classic OPL) using View, Text, Image, FlatList + StyleSheet */
void opluiRenderDefaultMain(menu_list_t *selectedMenu, config_set_t *itemConfig);

/** Renders the default OPL info screen (faithful to classic OPL) using View, Text, Image + StyleSheet */
void opluiRenderDefaultInfo(menu_list_t *selectedMenu, config_set_t *itemConfig);

/** Navigation & generic focus manager API */
int opluiGetNavMode(void);
int opluiGetGridColumns(void);
int opluiIsTabsFocused(void);
void opluiSetTabsFocused(int focused);
int opluiHasFocusables(void);
int opluiGetFocusedNode(void);
void opluiSetFocusedNode(int16_t nodeIdx);
void opluiResetFocus(void);
int opluiGetFocusedInfo(uint8_t *outType, uint8_t *outFlags, uint8_t *outAction, uint8_t *outHorizontal, int16_t *outCols, uint8_t *outDataSource);
menu_list_t *opluiGetFocusedDeviceMenu(void);
int16_t opluiGetFocusedTargetNode(void);
int opluiMoveFocus(int dir);
uint8_t opluiGetShortcutAction(int screenType, int shortcutIdx);
menu_list_t *opluiResolveFlatListMenu(menu_list_t *selectedMenu, uint8_t dataSource);

#endif
