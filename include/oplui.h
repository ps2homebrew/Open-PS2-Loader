#ifndef __OPLUI_H
#define __OPLUI_H

#include "include/menusys.h"
#include "include/config.h"
#include "include/themes.h"

#define OPLUI_MAGIC   0x4E52504Fu /* "OPRN" (OPL React Native) */
#define OPLUI_VERSION 1u

#define OPLUI_SCREEN_MAIN      0
#define OPLUI_SCREEN_INFO      1
#define OPLUI_SCREEN_APPS_MAIN 2
#define OPLUI_SCREEN_APPS_INFO 3

#define OPLUI_NAV_VERTICAL   0
#define OPLUI_NAV_HORIZONTAL 1
#define OPLUI_NAV_GRID       2

// Core React Native components
typedef enum {
    RN_VIEW = 0,
    RN_TEXT,
    RN_IMAGE,
    RN_FLATLIST,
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
    RN_POS_ABSOLUTE = 1,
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

    uint8_t widthUnit;       // RNUnit
    uint8_t heightUnit;      // RNUnit
    uint8_t flexDirection;   // RNFlexDirection
    uint8_t justifyContent;  // RNAlign
    uint8_t alignItems;      // RNAlign
    uint8_t position;        // RNPosition
    uint8_t overflow;        // RNOverflow
    uint8_t resizeMode;      // RNResizeMode

    uint8_t borderTopWidth;
    uint8_t borderRightWidth;
    uint8_t borderBottomWidth;
    uint8_t borderLeftWidth;

    uint8_t borderRadius;
    uint8_t borderRadiusPct; // 0 = px, 1 = % (50 or 100 = circle)
    uint8_t opacity;         // 0 = default (255), 1..255 = alpha
    uint8_t fontFamily;      // font slot 0..15

    uint8_t textAlign;     // 0 = left, 1 = center, 2 = right
    uint8_t numberOfLines; // 0 = unlimited/wrap, 1 = single line
    int16_t zIndex;

    RNColor backgroundColor;
    RNColor borderColor;
    RNColor color;     // Text color
    RNColor tintColor; // Image tint color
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
} RNThemeHeader;

typedef struct __attribute__((packed))
{
    uint32_t pathOffset;
} RNImageEntry;

typedef struct __attribute__((packed))
{
    uint8_t type;        // RNComponentType (View / Text / Image / FlatList)
    uint8_t textSource;  // RNTextSource
    uint8_t imageSource; // RNImageSource
    uint8_t horizontal;  // FlatList horizontal prop (0 = vertical, 1 = horizontal)

    int16_t styleIdx;      // Index into StyleSheet table (-1 = default)
    int16_t focusStyleIdx; // Optional StyleSheet index when item is focused (-1 = none)
    int16_t imageIdx;      // Theme image index or fallback (-1 = none)
    int16_t numColumns;    // FlatList numColumns (default 1)

    int16_t windowSize;  // FlatList visible items count
    int16_t firstChild;  // Tree child index (-1 = none)
    int16_t nextSibling; // Tree sibling index (-1 = none)
    uint16_t nodePad;

    uint32_t textOffset; // Static text or attribute key offset in string table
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

/** Navigation mode configured by active OPL-UI theme */
int opluiGetNavMode(void);
int opluiGetGridColumns(void);
int opluiIsTabsFocused(void);
void opluiSetTabsFocused(int focused);

#endif
