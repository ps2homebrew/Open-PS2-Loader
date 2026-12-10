"""
Example OPL-UI v2 theme builder (thm_OPLUI_Demo).
Generates a modern PS5/Netflix-style dashboard theme showcasing:
- Dynamic game background + translucent glass scrim
- Top bar with focusable Device Tabs (Left/Right) + focusable Info & Settings buttons + Clock
- Horizontal Games Carousel (RN_FLATLIST) with animated focus scale & cyan border
- Bottom Quick-Action bar (Play, Info, Options, Refresh) demonstrating 4-way spatial navigation
- Custom Info screen with cover, metadata, and two rounded screenshots
- Safe dialog/settings styling (dialogStyle)
"""

import os
import struct

OPLUI_MAGIC = 0x4E52504F  # "OPRN"
OPLUI_VERSION = 4

# Component types
RN_VIEW = 0
RN_TEXT = 1
RN_IMAGE = 2
RN_FLATLIST = 3
RN_TOUCHABLE_OPACITY = 4

# Units & layout enums
UNIT_AUTO, UNIT_PX, UNIT_PCT = 0, 1, 2
FLEX_COL, FLEX_ROW = 0, 1
ALIGN_START, ALIGN_CENTER, ALIGN_END, ALIGN_STRETCH = 0, 1, 2, 3
POS_REL, POS_ABS, POS_ABS_TR, POS_ABS_BL, POS_ABS_BR = 0, 1, 2, 3, 4
OVF_VISIBLE, OVF_HIDDEN = 0, 1
DISPLAY_FLEX, DISPLAY_NONE = 0, 1
RESIZE_CONTAIN, RESIZE_COVER, RESIZE_STRETCH, RESIZE_CENTER = 0, 1, 2, 3

# Text sources
TXT_STATIC = 0
TXT_GAME_TITLE = 1
TXT_GAME_ID = 2
TXT_GAME_ATTR = 3
TXT_SEL_TITLE = 4
TXT_SEL_ID = 5
TXT_DEV_NAME = 6
TXT_DEV_COUNT = 7
TXT_CLOCK = 8

# Image sources
IMG_THEME = 0
IMG_COVER = 1
IMG_BG = 2
IMG_DISC = 3
IMG_LOGO = 4
IMG_SCR = 5
IMG_SCR2 = 6
IMG_DEV_ICON = 7
IMG_LOADING = 8

# Focus flags & actions
FLAG_FOCUSABLE = 1 << 0
FLAG_INITIAL = 1 << 1
FLAG_HORIZ_MENU = 1 << 2
FLAG_AUTO_SELECT = 1 << 3
FLAG_HIDE_DISABLED = 1 << 4
FLAG_HIDE_UNRECOGNIZED = 1 << 5
FLAG_FOCUS_RESTORE = 1 << 6

DEVFILTER_ALL = 0
DEVFILTER_ENABLED = 1 << 0
DEVFILTER_DISABLED = 1 << 1
DEVFILTER_RECOGNIZED = 1 << 2
DEVFILTER_UNRECOGNIZED = 1 << 3

ACT_NONE = 0
ACT_RUN_GAME = 1
ACT_OPEN_INFO = 2
ACT_OPEN_OPTIONS = 3
ACT_OPEN_MENU = 4
ACT_REFRESH = 5
ACT_DEV_PREV = 6
ACT_DEV_NEXT = 7
ACT_DEV_TABS = 8
ACT_SELECT_DEVICE = 9
ACT_FOCUS_NODE = 10

DATA_CURRENT = 0
DATA_BDM = 1
DATA_ETH = 2
DATA_HDD = 3
DATA_APPS = 4
DATA_DEVICES = 5


class ThemeBuilder:
    def __init__(self):
        self.styles = []
        self.nodes = []
        self.images = []
        self.strings = bytearray(b"\x00")  # offset 0 = ""
        self._str_map = {"": 0}

    def add_str(self, s: str) -> int:
        if s in self._str_map:
            return self._str_map[s]
        off = len(self.strings)
        self.strings.extend(s.encode("utf-8") + b"\x00")
        self._str_map[s] = off
        return off

    def add_image(self, path: str) -> int:
        idx = len(self.images)
        self.images.append(self.add_str(path))
        return idx

    def add_style(
        self,
        *,
        flex=0.0,
        width=0.0,
        height=0.0,
        top=0.0,
        left=0.0,
        right=0.0,
        bottom=0.0,
        scale=1.0,
        pad=(0, 0, 0, 0),  # T, R, B, L
        mar=(0, 0, 0, 0),
        gap=0,
        lineHeight=18,
        wUnit=UNIT_AUTO,
        hUnit=UNIT_AUTO,
        flexDir=FLEX_COL,
        justify=ALIGN_START,
        align=ALIGN_START,
        pos=POS_REL,
        overflow=OVF_VISIBLE,
        resize=RESIZE_CONTAIN,
        border=(0, 0, 0, 0),  # T, R, B, L
        radius=0,
        radiusPct=0,
        opacity=0,
        font=0,
        textAlign=0,
        numberOfLines=1,
        zIndex=0,
        bg=(0, 0, 0, 0),
        borderCol=(0, 0, 0, 0),
        color=(255, 255, 255, 255),
        tint=(0, 0, 0, 0),
        transitionMs=-1,
        display=DISPLAY_FLEX,
        focusable=True,
    ) -> int:
        idx = len(self.styles)
        packed = struct.pack(
            "<8f10H16BBBh16BhBB",
            float(flex), float(width), float(height),
            float(top), float(left), float(right), float(bottom), float(scale),
            pad[0], pad[1], pad[2], pad[3],
            mar[0], mar[1], mar[2], mar[3],
            gap, lineHeight,
            wUnit, hUnit, flexDir, justify, align, pos, overflow, resize,
            border[0], border[1], border[2], border[3],
            radius, radiusPct, opacity, font,
            textAlign, numberOfLines, zIndex,
            *bg, *borderCol, *color, *tint,
            transitionMs, display, 0 if focusable else 1,
        )
        assert len(packed) == 92
        self.styles.append(packed)
        return idx

    def add_node(
        self,
        ntype,
        *,
        textSource=0,
        imageSource=0,
        horizontal=0,
        styleIdx=-1,
        focusStyleIdx=-1,
        activeStyleIdx=-1,
        disabledStyleIdx=-1,
        unrecognizedStyleIdx=-1,
        imageIdx=-1,
        numColumns=1,
        windowSize=0,
        text="",
        focusFlags=0,
        action=ACT_NONE,
        dataSource=DATA_CURRENT,
        activeOpacity=255,
        nextUp=-1,
        nextDown=-1,
        nextLeft=-1,
        nextRight=-1,
        focusTarget=-1,
        deviceFilter=DEVFILTER_ALL,
        children=None,
    ) -> int:
        idx = len(self.nodes)
        text_off = self.add_str(text) if text else 0
        node_dict = dict(
            type=ntype,
            textSource=textSource,
            imageSource=imageSource,
            horizontal=horizontal,
            styleIdx=styleIdx,
            focusStyleIdx=focusStyleIdx,
            activeStyleIdx=activeStyleIdx,
            disabledStyleIdx=disabledStyleIdx,
            unrecognizedStyleIdx=unrecognizedStyleIdx,
            imageIdx=imageIdx,
            numColumns=numColumns,
            windowSize=windowSize,
            firstChild=-1,
            nextSibling=-1,
            textOffset=text_off,
            focusFlags=focusFlags,
            action=action,
            dataSource=dataSource,
            activeOpacity=activeOpacity,
            nextUp=nextUp,
            nextDown=nextDown,
            nextLeft=nextLeft,
            nextRight=nextRight,
            focusTarget=focusTarget,
            deviceFilter=deviceFilter,
        )
        self.nodes.append(node_dict)
        if children:
            node_dict["firstChild"] = children[0]
            for a, b in zip(children, children[1:]):
                self.nodes[a]["nextSibling"] = b
        return idx

    def pack(self, main_root: int, info_root: int) -> bytes:
        hdr = struct.pack(
            "<IHHHHHHIhhhhBBH20BhBB",
            OPLUI_MAGIC,
            OPLUI_VERSION,
            0,  # flags
            len(self.nodes),
            len(self.styles),
            len(self.images),
            0,  # headerPad
            len(self.strings),
            main_root,
            info_root,
            main_root,  # appsMainRoot reuses main layout
            info_root,  # appsInfoRoot reuses info layout
            1,  # navMode = OPLUI_NAV_HORIZONTAL
            4,  # gridColumns
            340,  # animDurationMs
            # Safe dialog/settings styling
            *(235, 242, 255, 255),  # dialogTextColor
            *(150, 185, 225, 255),  # dialogUiTextColor
            *(56, 214, 255, 255),   # dialogSelTextColor (cyan)
            *(70, 130, 190, 255),   # dialogBorderColor
            *(8, 14, 26, 200),      # dialogBgOverlay
            -1,  # dialogBgImageIdx (-1 = plasma)
            0,   # dialogFontSlot
            0x1F,  # dialogFlags (enable all 5 dialog colors/overlay)
        )
        assert len(hdr) == 56

        node_bytes = bytearray()
        for n in self.nodes:
            p = struct.pack(
                "<4B8hI4B7hBB",
                n["type"], n["textSource"], n["imageSource"], n["horizontal"],
                n["styleIdx"], n["focusStyleIdx"], n["imageIdx"],
                n["numColumns"], n["windowSize"],
                n["firstChild"], n["nextSibling"], n["activeStyleIdx"],
                n["textOffset"],
                n["focusFlags"], n["action"], n["dataSource"], n["activeOpacity"],
                n["nextUp"], n["nextDown"], n["nextLeft"], n["nextRight"],
                n["disabledStyleIdx"], n["focusTarget"],
                n["unrecognizedStyleIdx"], n["deviceFilter"], 0,
            )
            assert len(p) == 44
            node_bytes.extend(p)

        img_bytes = bytearray()
        for off in self.images:
            img_bytes.extend(struct.pack("<I", off))

        return hdr + b"".join(self.styles) + bytes(node_bytes) + bytes(img_bytes) + bytes(self.strings)


def build_demo_theme() -> bytes:
    tb = ThemeBuilder()

    # --- Built-in PS2 Button Icons (resolved via OPL internal textures) ---
    img_cross = tb.add_image("cross")
    img_square = tb.add_image("square")
    img_triangle = tb.add_image("triangle")
    img_select = tb.add_image("select")
    img_circle = tb.add_image("circle")

    # --- Shared Colors ---
    C_CYAN = (56, 214, 255, 255)
    C_WHITE = (245, 248, 255, 255)
    C_MUTED = (165, 185, 210, 255)
    C_PILL_BG = (20, 30, 48, 210)
    C_PILL_FOCUS = (24, 68, 108, 240)
    C_GLASS = (12, 18, 30, 195)
    C_BORDER_SUB = (70, 95, 130, 170)

    # --- Styles ---
    s_screen = tb.add_style(
        width=100, height=100, wUnit=UNIT_PCT, hUnit=UNIT_PCT,
        flexDir=FLEX_COL, pad=(20, 28, 18, 28), gap=14,
    )
    s_bg_img = tb.add_style(
        pos=POS_ABS, top=0, left=0, width=100, height=100,
        wUnit=UNIT_PCT, hUnit=UNIT_PCT, resize=RESIZE_COVER, zIndex=-2,
    )
    s_bg_scrim = tb.add_style(
        pos=POS_ABS, top=0, left=0, width=100, height=100,
        wUnit=UNIT_PCT, hUnit=UNIT_PCT, bg=(10, 14, 24, 180), zIndex=-1,
    )
    s_topbar = tb.add_style(
        width=100, height=38, wUnit=UNIT_PCT, hUnit=UNIT_PX,
        flexDir=FLEX_ROW, align=ALIGN_CENTER, gap=10,
    )
    s_spacer = tb.add_style(flex=1.0, height=1, hUnit=UNIT_PX)

    s_pill = tb.add_style(
        height=34, hUnit=UNIT_PX, flexDir=FLEX_ROW, align=ALIGN_CENTER,
        pad=(6, 12, 6, 12), gap=6, radius=5,
        bg=C_PILL_BG, border=(1, 1, 1, 1), borderCol=C_BORDER_SUB,
    )
    s_pill_active = tb.add_style(
        height=34, hUnit=UNIT_PX, flexDir=FLEX_ROW, align=ALIGN_CENTER,
        pad=(6, 12, 6, 12), gap=6, radius=5,
        bg=(22, 48, 76, 230), border=(2, 2, 2, 2), borderCol=(56, 170, 220, 210),
    )
    s_pill_focus = tb.add_style(
        height=34, hUnit=UNIT_PX, flexDir=FLEX_ROW, align=ALIGN_CENTER,
        pad=(6, 12, 6, 12), gap=6, radius=5, scale=1.05,
        bg=C_PILL_FOCUS, border=(2, 2, 2, 2), borderCol=C_CYAN,
    )
    s_pill_disabled = tb.add_style(
        height=34, hUnit=UNIT_PX, flexDir=FLEX_ROW, align=ALIGN_CENTER,
        pad=(6, 12, 6, 12), gap=6, radius=5, opacity=120,
        bg=(16, 20, 30, 160), border=(1, 1, 1, 1), borderCol=(50, 60, 80, 120),
    )
    s_btn_icon = tb.add_style(
        width=18, height=18, wUnit=UNIT_PX, hUnit=UNIT_PX,
        resize=RESIZE_CONTAIN,
    )
    s_btn_icon_wide = tb.add_style(
        width=28, height=16, wUnit=UNIT_PX, hUnit=UNIT_PX,
        resize=RESIZE_CONTAIN,
    )
    s_dev_list = tb.add_style(
        height=36, hUnit=UNIT_PX, flexDir=FLEX_ROW, align=ALIGN_CENTER, gap=8,
    )
    s_txt_normal = tb.add_style(color=C_WHITE, lineHeight=18, numberOfLines=1)
    s_txt_active = tb.add_style(color=(120, 230, 255, 255), lineHeight=18, numberOfLines=1)
    s_txt_focus = tb.add_style(color=C_CYAN, lineHeight=18, numberOfLines=1)
    s_txt_disabled = tb.add_style(color=(110, 125, 145, 200), lineHeight=18, numberOfLines=1)
    s_txt_muted = tb.add_style(color=C_MUTED, lineHeight=16, numberOfLines=1)
    s_clock = tb.add_style(color=C_MUTED, lineHeight=16, numberOfLines=1, pad=(0, 12, 0, 4))
    s_txt_wrap = tb.add_style(color=C_WHITE, lineHeight=18, numberOfLines=0)

    s_hero = tb.add_style(
        width=100, wUnit=UNIT_PCT, flexDir=FLEX_COL,
        pad=(12, 16, 12, 16), gap=4, radius=6,
        bg=C_GLASS, border=(1, 1, 1, 1), borderCol=C_BORDER_SUB,
    )

    s_carousel = tb.add_style(
        width=100, flex=1.0, wUnit=UNIT_PCT,
        flexDir=FLEX_ROW, align=ALIGN_CENTER, gap=14,
        pad=(10, 6, 10, 6),
    )
    # Native 9-slice anti-aliased rounded borders (transparent background)
    s_card = tb.add_style(
        width=110, height=156, wUnit=UNIT_PX, hUnit=UNIT_PX,
        flexDir=FLEX_COL, justify=ALIGN_CENTER, align=ALIGN_CENTER,
        pad=(1, 1, 1, 1), radius=8, transitionMs=220,
        bg=(0, 0, 0, 0), border=(1, 1, 1, 1), borderCol=(120, 150, 190, 65),
    )
    s_card_focus = tb.add_style(
        width=112.8, height=158.8, wUnit=UNIT_PX, hUnit=UNIT_PX,
        flexDir=FLEX_COL, justify=ALIGN_CENTER, align=ALIGN_CENTER,
        pad=(3, 3, 3, 3), radius=10, scale=1.25, transitionMs=380,
        bg=(0, 0, 0, 0), border=(3, 3, 3, 3), borderCol=C_CYAN,
    )
    s_cover_img = tb.add_style(
        width=108, height=154, wUnit=UNIT_PX, hUnit=UNIT_PX,
        resize=RESIZE_STRETCH, radius=7, transitionMs=220,
    )
    s_cover_img_focus = tb.add_style(
        width=108, height=154, wUnit=UNIT_PX, hUnit=UNIT_PX,
        scale=1.25, resize=RESIZE_STRETCH, radius=7, transitionMs=380,
    )

    s_bottom_bar = tb.add_style(
        width=100, height=40, wUnit=UNIT_PCT, hUnit=UNIT_PX,
        flexDir=FLEX_ROW, justify=ALIGN_CENTER, align=ALIGN_CENTER, gap=12,
    )

    # --- Info Screen Styles (matching gamelist styling) ---
    s_info_top = tb.add_style(
        width=100, wUnit=UNIT_PCT, hUnit=UNIT_AUTO,
        flexDir=FLEX_ROW, align=ALIGN_START, gap=18, pad=(12, 16, 12, 16), radius=6,
        bg=C_GLASS, border=(1, 1, 1, 1), borderCol=C_BORDER_SUB,
    )
    s_info_left = tb.add_style(
        flexDir=FLEX_COL, align=ALIGN_CENTER, gap=6,
    )
    s_info_cover_frame = tb.add_style(
        width=126, height=178, wUnit=UNIT_PX, hUnit=UNIT_PX,
        flexDir=FLEX_COL, justify=ALIGN_CENTER, align=ALIGN_CENTER,
        pad=(1, 1, 1, 1), radius=8,
        bg=(0, 0, 0, 0), border=(1, 1, 1, 1), borderCol=(120, 150, 190, 65),
    )
    s_info_cover = tb.add_style(
        width=124, height=176, wUnit=UNIT_PX, hUnit=UNIT_PX,
        resize=RESIZE_STRETCH, radius=7,
    )
    s_info_meta = tb.add_style(
        flex=1.0, hUnit=UNIT_AUTO,
        flexDir=FLEX_COL, gap=4,
    )
    s_info_row = tb.add_style(
        width=100, wUnit=UNIT_PCT, hUnit=UNIT_AUTO,
        flexDir=FLEX_ROW, align=ALIGN_CENTER, gap=6,
    )
    s_info_screens = tb.add_style(
        width=100, flex=1.0, wUnit=UNIT_PCT,
        flexDir=FLEX_ROW, justify=ALIGN_CENTER, align=ALIGN_CENTER, gap=22,
    )
    s_scr_box = tb.add_style(
        width=210, height=140, wUnit=UNIT_PX, hUnit=UNIT_PX,
        resize=RESIZE_CONTAIN, radius=5,
        border=(1, 1, 1, 1), borderCol=C_BORDER_SUB,
    )

    # ================= MAIN SCREEN TREE =================
    n_bg = tb.add_node(RN_IMAGE, imageSource=IMG_BG, styleIdx=s_bg_img)
    n_scrim = tb.add_node(RN_VIEW, styleIdx=s_bg_scrim)

    # Top bar: Dynamic Device Tabs FlatList (all enabled devices) + Spacer + Info + Settings + Clock
    n_dev_txt = tb.add_node(
        RN_TEXT,
        textSource=TXT_DEV_NAME,
        styleIdx=s_txt_normal,
        activeStyleIdx=s_txt_active,
        focusStyleIdx=s_txt_focus,
        disabledStyleIdx=s_txt_disabled,
    )
    n_tab_item = tb.add_node(
        RN_TOUCHABLE_OPACITY,
        styleIdx=s_pill,
        activeStyleIdx=s_pill_active,
        focusStyleIdx=s_pill_focus,
        disabledStyleIdx=s_pill_disabled,
        action=ACT_SELECT_DEVICE,
        children=[n_dev_txt],
    )
    n_tabs = tb.add_node(
        RN_FLATLIST,
        horizontal=1,
        windowSize=8,
        styleIdx=s_dev_list,
        focusFlags=FLAG_HIDE_DISABLED | FLAG_FOCUS_RESTORE,
        dataSource=DATA_DEVICES,
        children=[n_tab_item],
    )

    n_top_spacer = tb.add_node(RN_VIEW, styleIdx=s_spacer)

    n_btn_set_t = tb.add_node(RN_TEXT, textSource=TXT_STATIC, text="Settings", styleIdx=s_txt_normal, focusStyleIdx=s_txt_focus)
    n_btn_set = tb.add_node(
        RN_TOUCHABLE_OPACITY,
        styleIdx=s_pill,
        focusStyleIdx=s_pill_focus,
        action=ACT_OPEN_MENU,
        children=[n_btn_set_t],
    )

    n_clock = tb.add_node(RN_TEXT, textSource=TXT_CLOCK, styleIdx=s_clock)

    n_topbar = tb.add_node(
        RN_VIEW,
        styleIdx=s_topbar,
        children=[n_tabs, n_top_spacer, n_btn_set, n_clock],
    )

    # Hero selected game info (purely visual RN_VIEW — never focusable)
    n_hero_title = tb.add_node(RN_TEXT, textSource=TXT_SEL_TITLE, styleIdx=s_txt_normal)
    n_hero_id = tb.add_node(RN_TEXT, textSource=TXT_SEL_ID, styleIdx=s_txt_muted)
    n_hero = tb.add_node(RN_VIEW, styleIdx=s_hero, children=[n_hero_title, n_hero_id])

    # Bottom Quick-Action buttons (TouchableOpacity — built first so carousel can set nextDown=n_b_play)
    def make_action_btn(label: str, action: int, icon_idx: int, icon_style: int = s_btn_icon) -> int:
        ic = tb.add_node(RN_IMAGE, imageSource=IMG_THEME, imageIdx=icon_idx, styleIdx=icon_style)
        t = tb.add_node(RN_TEXT, textSource=TXT_STATIC, text=label, styleIdx=s_txt_normal, focusStyleIdx=s_txt_focus)
        return tb.add_node(
            RN_TOUCHABLE_OPACITY,
            styleIdx=s_pill,
            focusStyleIdx=s_pill_focus,
            action=action,
            children=[ic, t],
        )

    n_b_play = make_action_btn("Play", ACT_RUN_GAME, img_cross)
    n_b_info = make_action_btn("Details", ACT_OPEN_INFO, img_square)
    n_b_opts = make_action_btn("Options", ACT_OPEN_OPTIONS, img_triangle)
    n_b_refr = make_action_btn("Refresh", ACT_REFRESH, img_select, s_btn_icon_wide)
    n_bottom = tb.add_node(RN_VIEW, styleIdx=s_bottom_bar, children=[n_b_play, n_b_info, n_b_opts, n_b_refr])

    # Horizontal Games Carousel (RN_FLATLIST with RN_TOUCHABLE_OPACITY item cards) — starts with initial focus
    n_card_cov = tb.add_node(RN_IMAGE, imageSource=IMG_COVER, styleIdx=s_cover_img, focusStyleIdx=s_cover_img_focus)
    n_card = tb.add_node(RN_TOUCHABLE_OPACITY, styleIdx=s_card, focusStyleIdx=s_card_focus, children=[n_card_cov])
    n_carousel = tb.add_node(
        RN_FLATLIST,
        horizontal=1,
        windowSize=6,
        styleIdx=s_carousel,
        focusFlags=FLAG_FOCUSABLE | FLAG_INITIAL,
        dataSource=DATA_CURRENT,
        nextUp=n_tabs,
        nextDown=n_b_play,
        children=[n_card],
    )

    main_root = tb.add_node(
        RN_VIEW,
        styleIdx=s_screen,
        children=[n_bg, n_scrim, n_topbar, n_hero, n_carousel, n_bottom],
    )

    # ================= INFO SCREEN TREE =================
    i_bg = tb.add_node(RN_IMAGE, imageSource=IMG_BG, styleIdx=s_bg_img)
    i_scrim = tb.add_node(RN_VIEW, styleIdx=s_bg_scrim)

    i_cov = tb.add_node(RN_IMAGE, imageSource=IMG_COVER, styleIdx=s_info_cover)
    i_cov_frame = tb.add_node(RN_VIEW, styleIdx=s_info_cover_frame, children=[i_cov])
    i_id = tb.add_node(RN_TEXT, textSource=TXT_SEL_ID, styleIdx=s_txt_muted)
    i_left = tb.add_node(RN_VIEW, styleIdx=s_info_left, children=[i_cov_frame, i_id])

    def make_meta_row(label: str, key: str, suffix: str = "") -> int:
        lbl = tb.add_node(RN_TEXT, textSource=TXT_STATIC, text=label, styleIdx=s_txt_muted)
        val = tb.add_node(RN_TEXT, textSource=TXT_GAME_ATTR, text=key, styleIdx=s_txt_normal)
        kids = [lbl, val]
        if suffix:
            kids.append(tb.add_node(RN_TEXT, textSource=TXT_STATIC, text=suffix, styleIdx=s_txt_muted))
        return tb.add_node(RN_VIEW, styleIdx=s_info_row, children=kids)

    i_title = tb.add_node(RN_TEXT, textSource=TXT_SEL_TITLE, styleIdx=s_txt_focus)
    i_genre = make_meta_row("Genre:", "Genre")
    i_release = make_meta_row("Release:", "Release")
    i_dev = make_meta_row("Developer:", "Developer")
    i_size = make_meta_row("Size:", "#Size", "MiB")
    i_desc_lbl = tb.add_node(RN_TEXT, textSource=TXT_STATIC, text="Description:", styleIdx=s_txt_muted)
    i_desc = tb.add_node(RN_TEXT, textSource=TXT_GAME_ATTR, text="Description", styleIdx=s_txt_wrap)
    i_meta = tb.add_node(
        RN_VIEW,
        styleIdx=s_info_meta,
        children=[i_title, i_genre, i_release, i_dev, i_size, i_desc_lbl, i_desc],
    )
    i_top = tb.add_node(RN_VIEW, styleIdx=s_info_top, children=[i_left, i_meta])

    i_scr1 = tb.add_node(RN_IMAGE, imageSource=IMG_SCR, styleIdx=s_scr_box)
    i_scr2 = tb.add_node(RN_IMAGE, imageSource=IMG_SCR2, styleIdx=s_scr_box)
    i_screens = tb.add_node(RN_VIEW, styleIdx=s_info_screens, children=[i_scr1, i_scr2])

    def make_hint_pill(label: str, icon_idx: int) -> int:
        ic = tb.add_node(RN_IMAGE, imageSource=IMG_THEME, imageIdx=icon_idx, styleIdx=s_btn_icon)
        t = tb.add_node(RN_TEXT, textSource=TXT_STATIC, text=label, styleIdx=s_txt_normal)
        return tb.add_node(RN_VIEW, styleIdx=s_pill, children=[ic, t])

    i_h_run = make_hint_pill("Run", img_cross)
    i_h_back = make_hint_pill("Back", img_circle)
    i_footer = tb.add_node(RN_VIEW, styleIdx=s_bottom_bar, children=[i_h_run, i_h_back])

    info_root = tb.add_node(
        RN_VIEW,
        styleIdx=s_screen,
        children=[i_bg, i_scrim, i_top, i_screens, i_footer],
    )

    return tb.pack(main_root, info_root)


def main():
    data = build_demo_theme()
    out_dirs = [
        os.path.dirname(os.path.abspath(__file__)),
        r"D:\OPL_Server\PS2\THM\thm_OPLUI_Demo",
    ]
    conf_cfg = "# OPL-UI v2 Demo Theme\nuse_default=1\n"
    for d in out_dirs:
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "theme.oplui"), "wb") as f:
            f.write(data)
        with open(os.path.join(d, "conf_theme.cfg"), "w", encoding="ascii") as f:
            f.write(conf_cfg)
        print(f"Wrote {len(data)} bytes -> {os.path.join(d, 'theme.oplui')}")


if __name__ == "__main__":
    main()
