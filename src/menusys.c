/*
  Copyright 2009, Ifcaro & volca
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.
*/

#include "include/opl.h"
#include "include/menusys.h"
#include "include/iosupport.h"
#include "include/renderman.h"
#include "include/fntsys.h"
#include "include/lang.h"
#include "include/themes.h"
#include "include/oplui.h"
#include "include/pad.h"
#include "include/gui.h"
#include "include/guigame.h"
#include "include/system.h"
#include "include/ioman.h"
#include "include/sound.h"
#include <assert.h>

enum MENU_IDs {
    MENU_SETTINGS = 0,
    MENU_GFX_SETTINGS,
    MENU_AUDIO_SETTINGS,
    MENU_CONTROLLER_SETTINGS,
    MENU_OSD_LANGUAGE_SETTINGS,
    MENU_PARENTAL_LOCK,
    MENU_NET_CONFIG,
    MENU_NET_UPDATE,
    MENU_START_NBD,
    MENU_ABOUT,
    MENU_SAVE_CHANGES,
    MENU_EXIT,
    MENU_POWER_OFF
};

enum GAME_MENU_IDs {
    GAME_COMPAT_SETTINGS = 0,
    GAME_CHEAT_SETTINGS,
    GAME_GSM_SETTINGS,
    GAME_VMC_SETTINGS,
#ifdef PADEMU
    GAME_PADEMU_SETTINGS,
    GAME_PADMACRO_SETTINGS,
#endif
    GAME_OSD_LANGUAGE_SETTINGS,
    GAME_SAVE_CHANGES,
    GAME_TEST_CHANGES,
    GAME_REMOVE_CHANGES,
    GAME_RENAME_GAME,
    GAME_DELETE_GAME,
};

// global menu variables
static menu_list_t *menu;
static menu_list_t *selected_item;

static int actionStatus;
static int itemConfigId;
static config_set_t *itemConfig;

static u8 parentalLockCheckEnabled = 1;

// "main menu submenu"
static submenu_list_t *mainMenu;
// active item in the main menu
static submenu_list_t *mainMenuCurrent;

// "game settings submenu"
static submenu_list_t *gameMenu;
// active item in game settings
static submenu_list_t *gameMenuCurrent;

static submenu_list_t *appMenu;
static submenu_list_t *appMenuCurrent;

static s32 menuSemaId;
static s32 menuListSemaId = -1;
static ee_sema_t menuSema;

static void menuRenameGame(submenu_list_t **submenu)
{
    if (!selected_item->item->current) {
        return;
    }

    if (!gEnableWrite)
        return;

    item_list_t *support = selected_item->item->userdata;

    if (support) {
        if (support->itemRename) {
            if (menuCheckParentalLock() == 0) {
                sfxPlay(SFX_MESSAGE);
                int nameLength = support->itemGetNameLength(support, selected_item->item->current->item.id);
                char newName[nameLength];
                strncpy(newName, selected_item->item->current->item.text, nameLength);
                if (guiShowKeyboard(newName, nameLength)) {
                    guiSwitchScreen(GUI_SCREEN_MAIN);
                    submenuDestroy(submenu);

                    // Only rename the file if the name changed; trying to rename a file with a file name that hasn't changed can cause the file
                    // to be deleted on certain file systems.
                    if (strcmp(newName, selected_item->item->current->item.text) != 0) {
                        support->itemRename(support, selected_item->item->current->item.id, newName);
                        ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
                    }
                }
            }
        }
    } else
        guiMsgBox("NULL Support object. Please report", 0, NULL);
}

static void menuDeleteGame(submenu_list_t **submenu)
{
    if (!selected_item->item->current)
        return;

    if (!gEnableWrite)
        return;

    item_list_t *support = selected_item->item->userdata;

    if (support) {
        if (support->itemDelete) {
            if (menuCheckParentalLock() == 0) {
                if (guiMsgBox(_l(_STR_DELETE_WARNING), 1, NULL)) {
                    guiSwitchScreen(GUI_SCREEN_MAIN);
                    submenuDestroy(submenu);
                    support->itemDelete(support, selected_item->item->current->item.id);
                    ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
                }
            }
        }
    } else
        guiMsgBox("NULL Support object. Please report", 0, NULL);
}

static void _menuLoadConfig()
{
    WaitSema(menuSemaId);
    if (!itemConfig) {
        item_list_t *list = selected_item->item->userdata;
        itemConfig = list->itemGetConfig(list, itemConfigId);
    }
    actionStatus = 0;
    SignalSema(menuSemaId);
}

static void _menuSaveConfig()
{
    int result;

    WaitSema(menuSemaId);
    result = configWrite(itemConfig);
    itemConfigId = -1; // to invalidate cache and force reload
    actionStatus = 0;
    SignalSema(menuSemaId);

    if (!result)
        setErrorMessage(_STR_ERROR_SAVING_SETTINGS);
}

static void _menuRequestConfig()
{
    WaitSema(menuSemaId);
    if (selected_item->item->current != NULL && itemConfigId != selected_item->item->current->item.id) {
        if (itemConfig) {
            configFree(itemConfig);
            itemConfig = NULL;
        }
        item_list_t *list = selected_item->item->userdata;
        if (itemConfigId == -1 || guiInactiveFrames >= list->delay) {
            itemConfigId = selected_item->item->current->item.id;
            ioPutRequest(IO_CUSTOM_SIMPLEACTION, &_menuLoadConfig);
        }
    } else if (itemConfig)
        actionStatus = 0;

    SignalSema(menuSemaId);
}

config_set_t *menuLoadConfig()
{
    actionStatus = 1;
    itemConfigId = -1;
    guiHandleDeferedIO(&actionStatus, _l(_STR_LOADING_SETTINGS), IO_CUSTOM_SIMPLEACTION, &_menuRequestConfig);
    return itemConfig;
}

// we don't want a pop up when transitioning to or refreshing Game Menu gui.
config_set_t *gameMenuLoadConfig(struct UIItem *ui)
{
    actionStatus = 1;
    itemConfigId = -1;
    guiGameHandleDeferedIO(&actionStatus, ui, IO_CUSTOM_SIMPLEACTION, &_menuRequestConfig);
    return itemConfig;
}

void menuSaveConfig()
{
    actionStatus = 1;
    guiHandleDeferedIO(&actionStatus, _l(_STR_SAVING_SETTINGS), IO_CUSTOM_SIMPLEACTION, &_menuSaveConfig);
}

static void menuInitMainMenu(void)
{
    if (mainMenu)
        submenuDestroy(&mainMenu);

    // initialize the menu
    submenuAppendItem(&mainMenu, -1, NULL, MENU_SETTINGS, _STR_SETTINGS);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_GFX_SETTINGS, _STR_GFX_SETTINGS);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_AUDIO_SETTINGS, _STR_AUDIO_SETTINGS);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_CONTROLLER_SETTINGS, _STR_CONTROLLER_SETTINGS);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_OSD_LANGUAGE_SETTINGS, _STR_OSD_SETTINGS);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_PARENTAL_LOCK, _STR_PARENLOCKCONFIG);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_NET_CONFIG, _STR_NETCONFIG);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_NET_UPDATE, _STR_NET_UPDATE);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_START_NBD, _STR_STARTNBD);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_ABOUT, _STR_ABOUT);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_SAVE_CHANGES, _STR_SAVE_CHANGES);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_EXIT, _STR_EXIT);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_POWER_OFF, _STR_POWEROFF);

    mainMenuCurrent = mainMenu;
}

void menuReinitMainMenu(void)
{
    menuInitMainMenu();
}

void menuInitGameMenu(void)
{
    if (gameMenu)
        submenuDestroy(&gameMenu);

    // initialize the menu
    submenuAppendItem(&gameMenu, -1, NULL, GAME_COMPAT_SETTINGS, _STR_COMPAT_SETTINGS);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_CHEAT_SETTINGS, _STR_CHEAT_SETTINGS);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_GSM_SETTINGS, _STR_GSCONFIG);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_VMC_SETTINGS, _STR_VMC_SCREEN);
#ifdef PADEMU
    submenuAppendItem(&gameMenu, -1, NULL, GAME_PADEMU_SETTINGS, _STR_PADEMUCONFIG);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_PADMACRO_SETTINGS, _STR_PADMACROCONFIG);
#endif
    submenuAppendItem(&gameMenu, -1, NULL, GAME_OSD_LANGUAGE_SETTINGS, _STR_OSD_SETTINGS);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_SAVE_CHANGES, _STR_SAVE_CHANGES);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_TEST_CHANGES, _STR_TEST);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_REMOVE_CHANGES, _STR_REMOVE_ALL_SETTINGS);
    if (gEnableWrite) {
        submenuAppendItem(&gameMenu, -1, NULL, GAME_RENAME_GAME, _STR_RENAME);
        submenuAppendItem(&gameMenu, -1, NULL, GAME_DELETE_GAME, _STR_DELETE);
    }

    gameMenuCurrent = gameMenu;
}

void menuInitAppMenu(void)
{
    if (appMenu)
        submenuDestroy(&appMenu);

    // initialize the menu
    submenuAppendItem(&appMenu, -1, NULL, 0, _STR_RENAME);
    submenuAppendItem(&appMenu, -1, NULL, 1, _STR_DELETE);

    appMenuCurrent = appMenu;
}

// -------------------------------------------------------------------------------------------
// ---------------------------------------- Menu manipulation --------------------------------
// -------------------------------------------------------------------------------------------
void menuInit()
{
    menu = NULL;
    selected_item = NULL;
    itemConfigId = -1;
    itemConfig = NULL;
    mainMenu = NULL;
    mainMenuCurrent = NULL;
    gameMenu = NULL;
    gameMenuCurrent = NULL;
    appMenu = NULL;
    appMenuCurrent = NULL;
    menuInitMainMenu();

    menuSema.init_count = 1;
    menuSema.max_count = 1;
    menuSema.option = 0;
    menuSemaId = CreateSema(&menuSema);
    if (menuListSemaId < 0) {
        menuListSemaId = sbCreateSemaphore();
    }
}

void menuEnd()
{
    // destroy menu
    menu_list_t *cur = menu;

    while (cur) {
        menu_list_t *td = cur;
        cur = cur->next;

        if (td->item)
            submenuDestroy(&(td->item->submenu));

        menuRemoveHints(td->item);

        free(td);
    }

    submenuDestroy(&mainMenu);
    submenuDestroy(&gameMenu);
    submenuDestroy(&appMenu);

    if (itemConfig) {
        configFree(itemConfig);
        itemConfig = NULL;
    }

    DeleteSema(menuSemaId);
    DeleteSema(menuListSemaId);
    menuListSemaId = -1;
}

static menu_list_t *AllocMenuItem(menu_item_t *item)
{
    menu_list_t *it;

    it = malloc(sizeof(menu_list_t));

    it->prev = NULL;
    it->next = NULL;
    it->item = item;

    return it;
}

void menuAppendItem(menu_item_t *item)
{
    assert(item);

    WaitSema(menuListSemaId);

    if (menu == NULL) {
        menu = AllocMenuItem(item);
        selected_item = menu;
    } else {
        menu_list_t *cur = menu;

        // traverse till the end
        while (cur->next)
            cur = cur->next;

        // create new item
        menu_list_t *newitem = AllocMenuItem(item);

        // link
        cur->next = newitem;
        newitem->prev = cur;
    }

    SignalSema(menuListSemaId);
}

static void refreshMenuPosition(void)
{
    // Find the first menu in the list that is visible and set it as the active menu.
    if (menu == NULL)
        return;

    menu_list_t *cur = menu;
    while (cur->item->visible == 0 && cur->next)
        cur = cur->next;

    if (cur->item->visible == 0) {
        // No visible menu was found, just set the current menu to the first one in the list.
        selected_item = menu;
    } else
        selected_item = cur;
}

void submenuRebuildCache(submenu_list_t *submenu)
{
    while (submenu) {
        if (submenu->item.cache_id)
            free(submenu->item.cache_id);
        if (submenu->item.cache_uid)
            free(submenu->item.cache_uid);

        int size = gTheme->gameCacheCount * sizeof(int);
        submenu->item.cache_id = malloc(size);
        memset(submenu->item.cache_id, -1, size);
        submenu->item.cache_uid = malloc(size);
        memset(submenu->item.cache_uid, -1, size);

        submenu = submenu->next;
    }
}

static submenu_list_t *submenuAllocItem(int icon_id, char *text, int id, int text_id)
{
    submenu_list_t *it = (submenu_list_t *)malloc(sizeof(submenu_list_t));

    it->prev = NULL;
    it->next = NULL;
    it->item.icon_id = icon_id;
    it->item.text = text;
    it->item.text_id = text_id;
    it->item.id = id;
    it->item.cache_id = NULL;
    it->item.cache_uid = NULL;
    submenuRebuildCache(it);

    return it;
}

submenu_list_t *submenuAppendItem(submenu_list_t **submenu, int icon_id, char *text, int id, int text_id)
{
    if (*submenu == NULL) {
        *submenu = submenuAllocItem(icon_id, text, id, text_id);
        return *submenu;
    }

    submenu_list_t *cur = *submenu;

    // traverse till the end
    while (cur->next)
        cur = cur->next;

    // create new item
    submenu_list_t *newitem = submenuAllocItem(icon_id, text, id, text_id);

    // link
    cur->next = newitem;
    newitem->prev = cur;

    return newitem;
}

static void submenuDestroyItem(submenu_list_t *submenu)
{
    free(submenu->item.cache_id);
    free(submenu->item.cache_uid);

    free(submenu);
}

void submenuRemoveItem(submenu_list_t **submenu, int id)
{
    submenu_list_t *cur = *submenu;
    submenu_list_t *prev = NULL;

    while (cur) {
        if (cur->item.id == id) {
            submenu_list_t *next = cur->next;

            if (prev)
                prev->next = cur->next;

            if (*submenu == cur)
                *submenu = next;

            submenuDestroyItem(cur);

            cur = next;
        } else {
            prev = cur;
            cur = cur->next;
        }
    }
}

void submenuDestroy(submenu_list_t **submenu)
{
    // destroy sub menu
    submenu_list_t *cur = *submenu;

    while (cur) {
        submenu_list_t *td = cur;
        cur = cur->next;

        submenuDestroyItem(td);
    }

    *submenu = NULL;
}

void menuAddHint(menu_item_t *menu, int text_id, int icon_id)
{
    // allocate a new hint item
    menu_hint_item_t *hint = malloc(sizeof(menu_hint_item_t));

    hint->text_id = text_id;
    hint->icon_id = icon_id;
    hint->next = NULL;

    if (menu->hints) {
        menu_hint_item_t *top = menu->hints;

        // rewind to end
        for (; top->next; top = top->next)
            ;

        top->next = hint;
    } else {
        menu->hints = hint;
    }
}

void menuRemoveHints(menu_item_t *menu)
{
    while (menu->hints) {
        menu_hint_item_t *hint = menu->hints;
        menu->hints = hint->next;
        free(hint);
    }
}

char *menuItemGetText(menu_item_t *it)
{
    if (it->text_id >= 0)
        return _l(it->text_id);
    else
        return it->text;
}

char *submenuItemGetText(submenu_item_t *it)
{
    if (it->text_id >= 0)
        return _l(it->text_id);
    else
        return it->text;
}

static void swap(submenu_list_t *a, submenu_list_t *b)
{
    submenu_list_t *pa, *nb;
    pa = a->prev;
    nb = b->next;

    a->next = nb;
    b->prev = pa;
    b->next = a;
    a->prev = b;

    if (pa)
        pa->next = b;

    if (nb)
        nb->prev = a;
}

// Sorts the given submenu by comparing the on-screen titles
void submenuSort(submenu_list_t **submenu)
{
    // a simple bubblesort
    // *submenu = mergeSort(*submenu);
    submenu_list_t *head;
    int sorted = 0;

    if ((submenu == NULL) || (*submenu == NULL) || ((*submenu)->next == NULL))
        return;

    head = *submenu;

    while (!sorted) {
        sorted = 1;

        submenu_list_t *tip = head;

        while (tip->next) {
            submenu_list_t *nxt = tip->next;

            char *txt1 = submenuItemGetText(&tip->item);
            char *txt2 = submenuItemGetText(&nxt->item);

            int cmp = strcasecmp(txt1, txt2);

            if (cmp > 0) {
                swap(tip, nxt);

                if (tip == head)
                    head = nxt;

                sorted = 0;
            } else {
                tip = tip->next;
            }
        }
    }

    *submenu = head;
}

static void menuNextH()
{
    struct menu_list *next = selected_item->next;
    while (next != NULL && next->item->visible == 0)
        next = next->next;

    // If we found a valid menu transition to it.
    if (next != NULL) {
        selected_item = next;
        itemConfigId = -1;
        sfxPlay(SFX_CURSOR);
    }
}

static void menuPrevH()
{
    struct menu_list *prev = selected_item->prev;
    while (prev != NULL && prev->item->visible == 0)
        prev = prev->prev;

    if (prev != NULL) {
        selected_item = prev;
        itemConfigId = -1;
        sfxPlay(SFX_CURSOR);
    }
}

static void menuFirstPage()
{
    submenu_list_t *cur = selected_item->item->current;
    if (cur) {
        if (cur->prev) {
            sfxPlay(SFX_CURSOR);
        }

        selected_item->item->current = selected_item->item->submenu;
        selected_item->item->pagestart = selected_item->item->current;
    }
}

static void menuLastPage()
{
    submenu_list_t *cur = selected_item->item->current;
    if (cur) {
        if (cur->next) {
            sfxPlay(SFX_CURSOR);
        }
        while (cur->next)
            cur = cur->next; // go to end

        selected_item->item->current = cur;

        int itms = ((items_list_t *)gTheme->itemsList->extended)->displayedItems;
        while (--itms && cur->prev) // and move back to have a full page
            cur = cur->prev;

        selected_item->item->pagestart = cur;
    }
}

static void menuNextV()
{
    submenu_list_t *cur = selected_item->item->current;

    if (cur && cur->next) {
        selected_item->item->current = cur->next;
        sfxPlay(SFX_CURSOR);

        // if the current item is beyond the page start, move the page start one page down
        cur = selected_item->item->pagestart;
        int itms = ((items_list_t *)gTheme->itemsList->extended)->displayedItems + 1;
        while (--itms && cur)
            if (selected_item->item->current == cur)
                return;
            else
                cur = cur->next;

        selected_item->item->pagestart = selected_item->item->current;
    } else { // wrap to start
        menuFirstPage();
    }
}

static void menuPrevV()
{
    submenu_list_t *cur = selected_item->item->current;

    if (cur && cur->prev) {
        selected_item->item->current = cur->prev;
        sfxPlay(SFX_CURSOR);

        // if the current item is on the page start, move the page start one page up
        if (selected_item->item->pagestart == cur) {
            int itms = ((items_list_t *)gTheme->itemsList->extended)->displayedItems + 1; // +1 because the selection will move as well
            while (--itms && selected_item->item->pagestart->prev)
                selected_item->item->pagestart = selected_item->item->pagestart->prev;
        }
    } else { // wrap to end
        menuLastPage();
    }
}

static void menuNextPage()
{
    submenu_list_t *cur = selected_item->item->pagestart;

    if (cur && cur->next) {
        int itms = ((items_list_t *)gTheme->itemsList->extended)->displayedItems + 1;
        sfxPlay(SFX_CURSOR);

        while (--itms && cur->next)
            cur = cur->next;

        selected_item->item->current = cur;
        selected_item->item->pagestart = selected_item->item->current;
    } else { // wrap to start
        menuFirstPage();
    }
}

static void menuPrevPage()
{
    submenu_list_t *cur = selected_item->item->pagestart;

    if (cur && cur->prev) {
        int itms = ((items_list_t *)gTheme->itemsList->extended)->displayedItems + 1;
        sfxPlay(SFX_CURSOR);

        while (--itms && cur->prev)
            cur = cur->prev;

        selected_item->item->current = cur;
        selected_item->item->pagestart = selected_item->item->current;
    } else { // wrap to end
        menuLastPage();
    }
}

void menuSetSelectedItem(menu_item_t *item)
{
    menu_list_t *itm = menu;

    while (itm) {
        if (itm->item == item) {
            selected_item = itm;
            return;
        }

        itm = itm->next;
    }
}

void menuRenderMenu()
{
    thmDrawDialogBackground();

    if (!mainMenu)
        return;

    // draw the animated menu
    if (!mainMenuCurrent)
        mainMenuCurrent = mainMenu;

    submenu_list_t *it = mainMenu;

    // calculate the number of items
    int count = 0;
    int sitem = 0;
    for (; it; count++, it = it->next) {
        if (it == mainMenuCurrent)
            sitem = count;
    }

    int dlgFont = thmGetDialogFont();
    int spacing = 25;
    int y = (gTheme->usedHeight >> 1) - (spacing * (count >> 1));
    int cp = 0; // current position
    for (it = mainMenu; it; it = it->next, cp++) {
        // render, advance
        fntRenderString(dlgFont, 320, y, ALIGN_CENTER, 0, 0, submenuItemGetText(&it->item), (cp == sitem) ? gTheme->selTextColor : gTheme->textColor);
        y += spacing;
        if (cp == (MENU_ABOUT - 1))
            y += spacing / 2;
    }

    // hints
    guiDrawSubMenuHints();
}

int menuSetParentalLockCheckState(int enabled)
{
    int wasEnabled;

    wasEnabled = parentalLockCheckEnabled;
    parentalLockCheckEnabled = enabled ? 1 : 0;

    return wasEnabled;
}

// Returns the configured parental lock password, or NULL if the parental lock is not set up.
static const char *menuGetParentalLockPassword(void)
{
    const char *parentalLockPassword;
    config_set_t *configOPL = configGetByType(CONFIG_OPL);

    if (configGetStr(configOPL, CONFIG_OPL_PARENTAL_LOCK_PWD, &parentalLockPassword) && (parentalLockPassword[0] != '\0'))
        return parentalLockPassword;

    return NULL;
}

int menuIsParentalLockPasswordSet(void)
{
    return menuGetParentalLockPassword() != NULL;
}

// Prompts for the parental lock password. Returns 0 if access was granted, EACCES otherwise.
static int menuPromptParentalLockPassword(const char *parentalLockPassword)
{
    char password[CONFIG_KEY_VALUE_LEN];
    int result;

    password[0] = '\0';
    if (diaShowKeyb(password, CONFIG_KEY_VALUE_LEN, 1, _l(_STR_PARENLOCK_ENTER_PASSWORD_TITLE))) {
        if (strncmp(parentalLockPassword, password, CONFIG_KEY_VALUE_LEN) == 0) {
            result = 0;
        } else if (strncmp(OPL_PARENTAL_LOCK_MASTER_PASS, password, CONFIG_KEY_VALUE_LEN) == 0) {
            guiMsgBox(_l(_STR_PARENLOCK_DISABLE_WARNING), 0, NULL);

            configRemoveKey(configGetByType(CONFIG_OPL), CONFIG_OPL_PARENTAL_LOCK_PWD);
            saveConfig(CONFIG_OPL, 1);

            result = 0;
        } else {
            guiMsgBox(_l(_STR_PARENLOCK_PASSWORD_INCORRECT), 0, NULL);
            result = EACCES;
        }
    } else // User aborted.
        result = EACCES;

    return result;
}

int menuCheckParentalLock(void)
{
    const char *parentalLockPassword;
    int result;

    result = 0; // Default to unlocked.
    if (parentalLockCheckEnabled) {
        // Prompt for password, only if one was set.
        parentalLockPassword = menuGetParentalLockPassword();
        if (parentalLockPassword != NULL) {
            result = menuPromptParentalLockPassword(parentalLockPassword);
            if (result == 0)
                parentalLockCheckEnabled = 0; // Stop asking for the password.
        }
    }

    return result;
}

int menuCheckGameParentalLock(config_set_t *configSet)
{
    const char *parentalLockPassword;
    int locked = 0;

    if (configSet != NULL)
        configGetInt(configSet, CONFIG_ITEM_PARENTAL_LOCK, &locked);
    if (!locked)
        return 0;

    parentalLockPassword = menuGetParentalLockPassword();
    if (parentalLockPassword == NULL)
        return 0; // No password configured, so there is nothing to enforce.

    // A locked game always asks for the password, even if the settings menus were unlocked earlier in this session.
    return menuPromptParentalLockPassword(parentalLockPassword);
}

void menuHandleInputMenu()
{
    if (!mainMenu)
        return;

    if (!mainMenuCurrent)
        mainMenuCurrent = mainMenu;

    if (getKey(KEY_UP)) {
        sfxPlay(SFX_CURSOR);
        if (mainMenuCurrent->prev)
            mainMenuCurrent = mainMenuCurrent->prev;
        else // rewind to the last item
            while (mainMenuCurrent->next)
                mainMenuCurrent = mainMenuCurrent->next;
    }

    if (getKey(KEY_DOWN)) {
        sfxPlay(SFX_CURSOR);
        if (mainMenuCurrent->next)
            mainMenuCurrent = mainMenuCurrent->next;
        else
            mainMenuCurrent = mainMenu;
    }

    if (getKeyOn(gSelectButton)) {
        // execute the item via looking at the id of it
        int id = mainMenuCurrent->item.id;

        sfxPlay(SFX_CONFIRM);

        if (id == MENU_SETTINGS) {
            if (menuCheckParentalLock() == 0)
                guiShowConfig();
        } else if (id == MENU_GFX_SETTINGS) {
            if (menuCheckParentalLock() == 0)
                guiShowUIConfig();
        } else if (id == MENU_AUDIO_SETTINGS) {
            if (menuCheckParentalLock() == 0)
                guiShowAudioConfig();
        } else if (id == MENU_CONTROLLER_SETTINGS) {
            if (menuCheckParentalLock() == 0)
                guiShowControllerConfig();
        } else if (id == MENU_OSD_LANGUAGE_SETTINGS) {
            if (menuCheckParentalLock() == 0)
                guiGameShowOSDLanguageConfig(1);
        } else if (id == MENU_PARENTAL_LOCK) {
            if (menuCheckParentalLock() == 0)
                guiShowParentalLockConfig();
        } else if (id == MENU_NET_CONFIG) {
            if (menuCheckParentalLock() == 0)
                guiShowNetConfig();
        } else if (id == MENU_NET_UPDATE) {
            if (menuCheckParentalLock() == 0)
                guiShowNetCompatUpdate();
        } else if (id == MENU_START_NBD) {
            if (menuCheckParentalLock() == 0)
                handleLwnbdSrv();
        } else if (id == MENU_ABOUT) {
            guiShowAbout();
        } else if (id == MENU_SAVE_CHANGES) {
            if (menuCheckParentalLock() == 0) {
                guiGameSaveOSDLanguageGlobalConfig(configGetByType(CONFIG_GAME));
#ifdef PADEMU
                guiGameSavePadEmuGlobalConfig(configGetByType(CONFIG_GAME));
                guiGameSavePadMacroGlobalConfig(configGetByType(CONFIG_GAME));
#endif
                saveConfig(CONFIG_OPL | CONFIG_NETWORK | CONFIG_GAME, 1);
                menuSetParentalLockCheckState(1); // Re-enable parental lock check.
            }
        } else if (id == MENU_EXIT) {
            if (guiMsgBox(_l(_STR_CONFIRMATION_EXIT), 1, NULL))
                sysExecExit();
        } else if (id == MENU_POWER_OFF) {
            if (guiMsgBox(_l(_STR_CONFIRMATION_POFF), 1, NULL))
                sysPowerOff();
        }

        // so the exit press wont propagate twice
        readPads();
    }

    if (getKeyOn(KEY_START) || getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE)) {
        // Check if there is anything to show the user, at all.
        if (gAPPStartMode || gETHStartMode || gBDMStartMode || gHDDStartMode) {
            guiSwitchScreen(GUI_SCREEN_MAIN);
            refreshMenuPosition();
        }
    }
}

static void menuRenderElements(theme_element_t *elem)
{
    // selected_item can't be NULL here as we only allow to switch to "Main" rendering when there is at least one device activated
    _menuRequestConfig();

    WaitSema(menuSemaId);

    while (elem) {
        if (elem->drawElem)
            elem->drawElem(selected_item, selected_item->item->current, itemConfig, elem);

        elem = elem->next;
    }
    SignalSema(menuSemaId);
}

void menuRenderMain(void)
{
    item_list_t *list = selected_item->item->userdata;

    if (list->mode == APP_MODE) {
        gTheme->itemsList = gTheme->appsItemsList;
        if (opluiHasScreen(OPLUI_SCREEN_APPS_MAIN)) {
            _menuRequestConfig();
            WaitSema(menuSemaId);
            opluiRenderScreen(OPLUI_SCREEN_APPS_MAIN, selected_item, itemConfig);
            SignalSema(menuSemaId);
        } else if (opluiIsReady() && gTheme->useDefault) {
            _menuRequestConfig();
            WaitSema(menuSemaId);
            opluiRenderDefaultMain(selected_item, itemConfig);
            SignalSema(menuSemaId);
        } else {
            menuRenderElements(gTheme->appsMainElems.first);
        }
    } else {
        gTheme->itemsList = gTheme->gamesItemsList;
        if (opluiHasScreen(OPLUI_SCREEN_MAIN)) {
            _menuRequestConfig();
            WaitSema(menuSemaId);
            opluiRenderScreen(OPLUI_SCREEN_MAIN, selected_item, itemConfig);
            SignalSema(menuSemaId);
        } else if (opluiIsReady() && gTheme->useDefault) {
            _menuRequestConfig();
            WaitSema(menuSemaId);
            opluiRenderDefaultMain(selected_item, itemConfig);
            SignalSema(menuSemaId);
        } else {
            menuRenderElements(gTheme->mainElems.first);
        }
    }
}

static void menuStepV(int delta)
{
    if (delta > 0) {
        for (int i = 0; i < delta; i++)
            menuNextV();
    } else if (delta < 0) {
        for (int i = 0; i < -delta; i++)
            menuPrevV();
    }
}

void menuHandleInputMain()
{
    // Generic declarative Focus Manager (active whenever a theme.oplui screen defines focusable nodes)
    if (opluiHasFocusables()) {
        uint8_t fType = RN_VIEW, fFlags = 0, fAction = RN_ACTION_NONE, fHoriz = 0, fDataSrc = RN_DATA_CURRENT_MENU;
        int16_t fCols = 1;
        if (opluiGetFocusedInfo(&fType, &fFlags, &fAction, &fHoriz, &fCols, &fDataSrc)) {
            if (fType == RN_FLATLIST) {
                menu_list_t *targetMenu = opluiResolveFlatListMenu(selected_item, fDataSrc);
                if (targetMenu && targetMenu != selected_item)
                    selected_item = targetMenu;

                submenu_list_t *cur = (selected_item && selected_item->item) ? selected_item->item->current : NULL;

                if (fHoriz) {
                    // Horizontal FlatList: Left/Right browse games; Up/Down immediately jump to neighbor focusables
                    if (getKey(KEY_LEFT)) {
                        if (cur && cur->prev)
                            menuPrevV();
                        else if (opluiMoveFocus(OPLUI_DIR_LEFT))
                            sfxPlay(SFX_CURSOR);
                    } else if (getKey(KEY_RIGHT)) {
                        if (cur && cur->next)
                            menuNextV();
                        else if (opluiMoveFocus(OPLUI_DIR_RIGHT))
                            sfxPlay(SFX_CURSOR);
                    } else if (getKey(KEY_UP)) {
                        if (opluiMoveFocus(OPLUI_DIR_UP))
                            sfxPlay(SFX_CURSOR);
                    } else if (getKey(KEY_DOWN)) {
                        if (opluiMoveFocus(OPLUI_DIR_DOWN))
                            sfxPlay(SFX_CURSOR);
                    }
                } else if (fCols > 1) {
                    // Grid FlatList: D-pad moves inside grid and escapes on top/bottom/side edges
                    if (getKey(KEY_LEFT)) {
                        if (cur && cur->prev)
                            menuPrevV();
                        else if (opluiMoveFocus(OPLUI_DIR_LEFT))
                            sfxPlay(SFX_CURSOR);
                    } else if (getKey(KEY_RIGHT)) {
                        if (cur && cur->next)
                            menuNextV();
                        else if (opluiMoveFocus(OPLUI_DIR_RIGHT))
                            sfxPlay(SFX_CURSOR);
                    } else if (getKey(KEY_UP)) {
                        if (cur && cur->prev)
                            menuStepV(-fCols);
                        else if (opluiMoveFocus(OPLUI_DIR_UP))
                            sfxPlay(SFX_CURSOR);
                    } else if (getKey(KEY_DOWN)) {
                        if (cur && cur->next)
                            menuStepV(fCols);
                        else if (opluiMoveFocus(OPLUI_DIR_DOWN))
                            sfxPlay(SFX_CURSOR);
                    }
                } else {
                    // Vertical FlatList: Up/Down browse games (escape on top/bottom edge); Left/Right jump to neighbor or switch device
                    if (getKey(KEY_UP)) {
                        if (cur && cur->prev)
                            menuPrevV();
                        else if (opluiMoveFocus(OPLUI_DIR_UP))
                            sfxPlay(SFX_CURSOR);
                    } else if (getKey(KEY_DOWN)) {
                        if (cur && cur->next)
                            menuNextV();
                        else if (opluiMoveFocus(OPLUI_DIR_DOWN))
                            sfxPlay(SFX_CURSOR);
                    } else if (getKey(KEY_LEFT)) {
                        if (opluiMoveFocus(OPLUI_DIR_LEFT))
                            sfxPlay(SFX_CURSOR);
                        else
                            menuPrevH();
                    } else if (getKey(KEY_RIGHT)) {
                        if (opluiMoveFocus(OPLUI_DIR_RIGHT))
                            sfxPlay(SFX_CURSOR);
                        else
                            menuNextH();
                    }
                }

                // Action buttons on focused FlatList
                if (getKeyOn(KEY_CROSS)) {
                    selected_item->item->execCross(selected_item->item);
                } else if (getKeyOn(KEY_TRIANGLE)) {
                    selected_item->item->execTriangle(selected_item->item);
                } else if (getKeyOn(KEY_CIRCLE)) {
                    selected_item->item->execCircle(selected_item->item);
                } else if (getKeyOn(KEY_SQUARE)) {
                    selected_item->item->execSquare(selected_item->item);
                } else if (getKeyOn(KEY_START)) {
                    menuInitMainMenu();
                    guiSwitchScreen(GUI_SCREEN_MENU);
                } else if (getKeyOn(KEY_SELECT)) {
                    selected_item->item->refresh(selected_item->item);
                } else if (getKey(KEY_L1)) {
                    menuPrevH();
                } else if (getKey(KEY_R1)) {
                    menuNextH();
                } else if (getKeyOn(KEY_L2)) {
                    menuFirstPage();
                } else if (getKeyOn(KEY_R2)) {
                    menuLastPage();
                }
                return;
            }

            // Focused RN_TOUCHABLE_OPACITY (single-pill device switcher or horizontal menu strip)
            if (fAction == RN_ACTION_DEVICE_TABS || (fFlags & RN_FLAG_HORIZONTAL_MENU)) {
                if (getKey(KEY_LEFT)) {
                    menuPrevH();
                } else if (getKey(KEY_RIGHT)) {
                    menuNextH();
                } else if (getKey(KEY_UP)) {
                    if (opluiMoveFocus(OPLUI_DIR_UP))
                        sfxPlay(SFX_CURSOR);
                } else if (getKey(KEY_DOWN)) {
                    if (opluiMoveFocus(OPLUI_DIR_DOWN))
                        sfxPlay(SFX_CURSOR);
                } else if (getKeyOn(KEY_START)) {
                    menuInitMainMenu();
                    guiSwitchScreen(GUI_SCREEN_MENU);
                }
                return;
            }

            // General focusable TouchableOpacity (tabs, buttons, cards): 4-way spatial navigation
            int moved = 0;
            if (getKey(KEY_UP))
                moved = opluiMoveFocus(OPLUI_DIR_UP);
            else if (getKey(KEY_DOWN))
                moved = opluiMoveFocus(OPLUI_DIR_DOWN);
            else if (getKey(KEY_LEFT))
                moved = opluiMoveFocus(OPLUI_DIR_LEFT);
            else if (getKey(KEY_RIGHT))
                moved = opluiMoveFocus(OPLUI_DIR_RIGHT);

            if (moved) {
                sfxPlay(SFX_CURSOR);
                uint8_t newFlags = 0, newAction = 0;
                if (opluiGetFocusedInfo(NULL, &newFlags, &newAction, NULL, NULL, NULL) &&
                    (newFlags & RN_FLAG_AUTO_SELECT) && newAction == RN_ACTION_SELECT_DEVICE) {
                    menu_list_t *devMenu = opluiGetFocusedDeviceMenu();
                    if (devMenu && devMenu != selected_item) {
                        selected_item = devMenu;
                        itemConfigId = -1;
                    }
                }
                return;
            }

            if (getKeyOn(gSelectButton)) {
                switch (fAction) {
                    case RN_ACTION_RUN_GAME:
                        if (gSelectButton == KEY_CIRCLE)
                            selected_item->item->execCircle(selected_item->item);
                        else
                            selected_item->item->execCross(selected_item->item);
                        break;
                    case RN_ACTION_OPEN_INFO:
                        selected_item->item->execSquare(selected_item->item);
                        break;
                    case RN_ACTION_OPEN_OPTIONS:
                        selected_item->item->execTriangle(selected_item->item);
                        break;
                    case RN_ACTION_OPEN_MENU:
                        menuInitMainMenu();
                        guiSwitchScreen(GUI_SCREEN_MENU);
                        break;
                    case RN_ACTION_REFRESH:
                        selected_item->item->refresh(selected_item->item);
                        break;
                    case RN_ACTION_DEVICE_PREV:
                        menuPrevH();
                        break;
                    case RN_ACTION_DEVICE_NEXT:
                        menuNextH();
                        break;
                    case RN_ACTION_SELECT_DEVICE: {
                        menu_list_t *devMenu = opluiGetFocusedDeviceMenu();
                        if (!devMenu && fDataSrc != RN_DATA_CURRENT_MENU)
                            devMenu = opluiResolveFlatListMenu(selected_item, fDataSrc);
                        if (devMenu && devMenu != selected_item) {
                            selected_item = devMenu;
                            itemConfigId = -1;
                            sfxPlay(SFX_CURSOR);
                        }
                        break;
                    }
                    case RN_ACTION_FOCUS_NODE: {
                        int16_t tgt = opluiGetFocusedTargetNode();
                        if (tgt >= 0) {
                            opluiSetFocusedNode(tgt);
                            sfxPlay(SFX_CURSOR);
                        }
                        break;
                    }
                    default:
                        break;
                }
            } else if (getKeyOn(KEY_START)) {
                menuInitMainMenu();
                guiSwitchScreen(GUI_SCREEN_MENU);
            } else if (getKey(KEY_L1)) {
                menuPrevH();
            } else if (getKey(KEY_R1)) {
                menuNextH();
            }
            return;
        }
    }

    int navMode = opluiGetNavMode();

    if (navMode == OPLUI_NAV_HORIZONTAL) {
        if (opluiIsTabsFocused()) {
            if (getKey(KEY_LEFT)) {
                menuPrevH();
            } else if (getKey(KEY_RIGHT)) {
                menuNextH();
            } else if (getKey(KEY_DOWN) || getKeyOn(gSelectButton)) {
                opluiSetTabsFocused(0);
                sfxPlay(SFX_CURSOR);
            } else if (getKeyOn(KEY_START)) {
                opluiSetTabsFocused(0);
                menuInitMainMenu();
                guiSwitchScreen(GUI_SCREEN_MENU);
            }
            return;
        }

        if (getKey(KEY_LEFT)) {
            menuPrevV();
        } else if (getKey(KEY_RIGHT)) {
            menuNextV();
        } else if (getKey(KEY_UP)) {
            opluiSetTabsFocused(1);
            sfxPlay(SFX_CURSOR);
        } else if (getKeyOn(KEY_CROSS)) {
            selected_item->item->execCross(selected_item->item);
        } else if (getKeyOn(KEY_TRIANGLE)) {
            selected_item->item->execTriangle(selected_item->item);
        } else if (getKeyOn(KEY_CIRCLE)) {
            selected_item->item->execCircle(selected_item->item);
        } else if (getKeyOn(KEY_SQUARE)) {
            selected_item->item->execSquare(selected_item->item);
        } else if (getKeyOn(KEY_START)) {
            menuInitMainMenu();
            guiSwitchScreen(GUI_SCREEN_MENU);
        } else if (getKeyOn(KEY_SELECT)) {
            selected_item->item->refresh(selected_item->item);
        } else if (getKey(KEY_L1)) {
            menuPrevH();
        } else if (getKey(KEY_R1)) {
            menuNextH();
        } else if (getKeyOn(KEY_L2)) {
            menuFirstPage();
        } else if (getKeyOn(KEY_R2)) {
            menuLastPage();
        }
    } else if (navMode == OPLUI_NAV_GRID) {
        int cols = opluiGetGridColumns();
        if (cols < 1)
            cols = 4;
        if (getKey(KEY_LEFT)) {
            menuPrevV();
        } else if (getKey(KEY_RIGHT)) {
            menuNextV();
        } else if (getKey(KEY_UP)) {
            menuStepV(-cols);
        } else if (getKey(KEY_DOWN)) {
            menuStepV(cols);
        } else if (getKeyOn(KEY_CROSS)) {
            selected_item->item->execCross(selected_item->item);
        } else if (getKeyOn(KEY_TRIANGLE)) {
            selected_item->item->execTriangle(selected_item->item);
        } else if (getKeyOn(KEY_CIRCLE)) {
            selected_item->item->execCircle(selected_item->item);
        } else if (getKeyOn(KEY_SQUARE)) {
            selected_item->item->execSquare(selected_item->item);
        } else if (getKeyOn(KEY_START)) {
            menuInitMainMenu();
            guiSwitchScreen(GUI_SCREEN_MENU);
        } else if (getKeyOn(KEY_SELECT)) {
            selected_item->item->refresh(selected_item->item);
        } else if (getKey(KEY_L1)) {
            menuPrevH();
        } else if (getKey(KEY_R1)) {
            menuNextH();
        } else if (getKeyOn(KEY_L2)) {
            menuFirstPage();
        } else if (getKeyOn(KEY_R2)) {
            menuLastPage();
        }
    } else {
        if (getKey(KEY_LEFT)) {
            menuPrevH();
        } else if (getKey(KEY_RIGHT)) {
            menuNextH();
        } else if (getKey(KEY_UP)) {
            menuPrevV();
        } else if (getKey(KEY_DOWN)) {
            menuNextV();
        } else if (getKeyOn(KEY_CROSS)) {
            selected_item->item->execCross(selected_item->item);
        } else if (getKeyOn(KEY_TRIANGLE)) {
            selected_item->item->execTriangle(selected_item->item);
        } else if (getKeyOn(KEY_CIRCLE)) {
            selected_item->item->execCircle(selected_item->item);
        } else if (getKeyOn(KEY_SQUARE)) {
            selected_item->item->execSquare(selected_item->item);
        } else if (getKeyOn(KEY_START)) {
            // reinit main menu - show/hide items valid in the active context
            menuInitMainMenu();
            guiSwitchScreen(GUI_SCREEN_MENU);
        } else if (getKeyOn(KEY_SELECT)) {
            selected_item->item->refresh(selected_item->item);
        } else if (getKey(KEY_L1)) {
            menuPrevPage();
        } else if (getKey(KEY_R1)) {
            menuNextPage();
        } else if (getKeyOn(KEY_L2)) { // home
            menuFirstPage();
        } else if (getKeyOn(KEY_R2)) { // end
            menuLastPage();
        }
    }

    // Last Played Auto Start
    if (RemainSecs < 0) {
        DisableCron = 1; // Disable Counter
        RemainSecs = 0;  // Reset, so a launch that returns (e.g. a cancelled parental lock prompt) does not retrigger every frame
        if (gSelectButton == KEY_CIRCLE)
            selected_item->item->execCircle(selected_item->item);
        else
            selected_item->item->execCross(selected_item->item);
    }
}

void menuRenderInfo(void)
{
    item_list_t *list = selected_item->item->userdata;

    if (list->mode == APP_MODE) {
        gTheme->itemsList = gTheme->appsItemsList;
        if (opluiHasScreen(OPLUI_SCREEN_APPS_INFO)) {
            _menuRequestConfig();
            WaitSema(menuSemaId);
            opluiRenderScreen(OPLUI_SCREEN_APPS_INFO, selected_item, itemConfig);
            SignalSema(menuSemaId);
        } else if (opluiIsReady() && gTheme->useDefault) {
            _menuRequestConfig();
            WaitSema(menuSemaId);
            opluiRenderDefaultInfo(selected_item, itemConfig);
            SignalSema(menuSemaId);
        } else {
            menuRenderElements(gTheme->appsInfoElems.first);
        }
    } else {
        gTheme->itemsList = gTheme->gamesItemsList;
        if (opluiHasScreen(OPLUI_SCREEN_INFO)) {
            _menuRequestConfig();
            WaitSema(menuSemaId);
            opluiRenderScreen(OPLUI_SCREEN_INFO, selected_item, itemConfig);
            SignalSema(menuSemaId);
        } else if (opluiIsReady() && gTheme->useDefault) {
            _menuRequestConfig();
            WaitSema(menuSemaId);
            opluiRenderDefaultInfo(selected_item, itemConfig);
            SignalSema(menuSemaId);
        } else {
            menuRenderElements(gTheme->infoElems.first);
        }
    }
}

void menuHandleInputInfo()
{
    if (getKeyOn(KEY_CROSS)) {
        if (gSelectButton == KEY_CIRCLE)
            guiSwitchScreen(GUI_SCREEN_MAIN);
        else
            selected_item->item->execCross(selected_item->item);
    } else if (getKey(KEY_UP)) {
        menuPrevV();
    } else if (getKey(KEY_DOWN)) {
        menuNextV();
    } else if (getKeyOn(KEY_CIRCLE)) {
        if (gSelectButton == KEY_CROSS)
            guiSwitchScreen(GUI_SCREEN_MAIN);
        else
            selected_item->item->execCircle(selected_item->item);
    } else if (getKey(KEY_L1)) {
        menuPrevPage();
    } else if (getKey(KEY_R1)) {
        menuNextPage();
    } else if (getKeyOn(KEY_L2)) {
        menuFirstPage();
    } else if (getKeyOn(KEY_R2)) {
        menuLastPage();
    }
}

void menuRenderGameMenu()
{
    thmDrawDialogBackground();

    if (!gameMenu)
        return;

    // If the device menu that has the selected game suddenly goes invisible (device was removed), switch
    // back to the game list menu.
    if (selected_item->item->visible == 0) {
        guiSwitchScreen(GUI_SCREEN_MAIN);
        return;
    }

    // If we enter the game settings menu and there's no selected item bail out. I'm not entirely sure how we get into
    // this state but it seems to happen on some consoles when transitioning from the game settings menu back to the game
    // list menu.
    if (selected_item->item->current == NULL)
        return;

    // draw the animated menu
    if (!gameMenuCurrent)
        gameMenuCurrent = gameMenu;

    submenu_list_t *it = gameMenu;

    // calculate the number of items
    int count = 0;
    int sitem = 0;
    for (; it; count++, it = it->next) {
        if (it == gameMenuCurrent)
            sitem = count;
    }

    int spacing = 25;
    int y = (gTheme->usedHeight >> 1) - (spacing * (count >> 1));
    int cp = 0; // current position

    // game title
    fntRenderString(gTheme->fonts[0], 320, 20, ALIGN_CENTER, 0, 0, selected_item->item->current->item.text, gTheme->selTextColor);

    // config source
    char *cfgSource = gameConfigSource();
    fntRenderString(gTheme->fonts[0], 320, 40, ALIGN_CENTER, 0, 0, cfgSource, gTheme->textColor);

    // settings list
    for (it = gameMenu; it; it = it->next, cp++) {
        // render, advance
        fntRenderString(gTheme->fonts[0], 320, y, ALIGN_CENTER, 0, 0, submenuItemGetText(&it->item), (cp == sitem) ? gTheme->selTextColor : gTheme->textColor);
        y += spacing;
        if (cp == (GAME_SAVE_CHANGES - 1) || cp == (GAME_REMOVE_CHANGES - 1))
            y += spacing / 2;
    }

    // hints
    guiDrawSubMenuHints();
}

void menuHandleInputGameMenu()
{
    if (!gameMenu)
        return;

    if (!gameMenuCurrent)
        gameMenuCurrent = gameMenu;

    if (getKey(KEY_UP)) {
        sfxPlay(SFX_CURSOR);
        if (gameMenuCurrent->prev)
            gameMenuCurrent = gameMenuCurrent->prev;
        else // rewind to the last item
            while (gameMenuCurrent->next)
                gameMenuCurrent = gameMenuCurrent->next;
    }

    if (getKey(KEY_DOWN)) {
        sfxPlay(SFX_CURSOR);
        if (gameMenuCurrent->next)
            gameMenuCurrent = gameMenuCurrent->next;
        else
            gameMenuCurrent = gameMenu;
    }

    if (getKeyOn(gSelectButton)) {
        // execute the item via looking at the id of it
        int menuID = gameMenuCurrent->item.id;

        sfxPlay(SFX_CONFIRM);

        if (menuID == GAME_COMPAT_SETTINGS) {
            guiGameShowCompatConfig(selected_item->item->current->item.id, selected_item->item->userdata, itemConfig);
        } else if (menuID == GAME_CHEAT_SETTINGS) {
            guiGameShowCheatConfig();
        } else if (menuID == GAME_GSM_SETTINGS) {
            guiGameShowGSConfig();
        } else if (menuID == GAME_VMC_SETTINGS) {
            guiGameShowVMCMenu(selected_item->item->current->item.id, selected_item->item->userdata);
#ifdef PADEMU
        } else if (menuID == GAME_PADEMU_SETTINGS) {
            guiGameShowPadEmuConfig(0);
        } else if (menuID == GAME_PADMACRO_SETTINGS) {
            guiGameShowPadMacroConfig(0);
#endif
        } else if (menuID == GAME_OSD_LANGUAGE_SETTINGS) {
            guiGameShowOSDLanguageConfig(0);
        } else if (menuID == GAME_SAVE_CHANGES) {
            if (guiGameSaveConfig(itemConfig, selected_item->item->userdata))
                configSetInt(itemConfig, CONFIG_ITEM_CONFIGSOURCE, CONFIG_SOURCE_USER);
            menuSaveConfig();
            saveConfig(CONFIG_GAME, 0);
            menuSetParentalLockCheckState(1); // Re-enable parental lock check.
            guiMsgBox(_l(_STR_GAME_SETTINGS_SAVED), 0, NULL);
            guiGameLoadConfig(selected_item->item->userdata, gameMenuLoadConfig(NULL));
        } else if (menuID == GAME_TEST_CHANGES) {
            guiGameTestSettings(selected_item->item->current->item.id, selected_item->item->userdata, itemConfig);
        } else if (menuID == GAME_REMOVE_CHANGES) {
            if (guiGameShowRemoveSettings(itemConfig, configGetByType(CONFIG_GAME))) {
                menuSetParentalLockCheckState(1); // Re-enable parental lock check.
                guiGameLoadConfig(selected_item->item->userdata, gameMenuLoadConfig(NULL));
            }
        } else if (menuID == GAME_RENAME_GAME) {
            menuRenameGame(&gameMenu);
        } else if (menuID == GAME_DELETE_GAME) {
            menuDeleteGame(&gameMenu);
        }
        // so the exit press wont propagate twice
        readPads();
    }

    if (getKeyOn(KEY_START) || getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE)) {
        guiSwitchScreen(GUI_SCREEN_MAIN);
    }
}

void menuRenderAppMenu()
{
    thmDrawDialogBackground();

    if (!appMenu)
        return;

    // draw the animated menu
    if (!appMenuCurrent)
        appMenuCurrent = appMenu;

    submenu_list_t *it = appMenu;

    // calculate the number of items
    int count = 0;
    int sitem = 0;
    for (; it; count++, it = it->next) {
        if (it == appMenuCurrent)
            sitem = count;
    }

    int spacing = 25;
    int y = (gTheme->usedHeight >> 1) - (spacing * (count >> 1));
    int cp = 0; // current position

    // app title
    fntRenderString(gTheme->fonts[0], 320, 20, ALIGN_CENTER, 0, 0, selected_item->item->current->item.text, gTheme->selTextColor);

    for (it = appMenu; it; it = it->next, cp++) {
        // render, advance
        fntRenderString(gTheme->fonts[0], 320, y, ALIGN_CENTER, 0, 0, submenuItemGetText(&it->item), (cp == sitem) ? gTheme->selTextColor : gTheme->textColor);
        y += spacing;
    }

    // hints
    guiDrawSubMenuHints();
}

void menuHandleInputAppMenu()
{
    if (!appMenu)
        return;

    if (!appMenuCurrent)
        appMenuCurrent = appMenu;

    if (getKey(KEY_UP)) {
        sfxPlay(SFX_CURSOR);
        if (appMenuCurrent->prev)
            appMenuCurrent = appMenuCurrent->prev;
        else // rewind to the last item
            while (appMenuCurrent->next)
                appMenuCurrent = appMenuCurrent->next;
    }

    if (getKey(KEY_DOWN)) {
        sfxPlay(SFX_CURSOR);
        if (appMenuCurrent->next)
            appMenuCurrent = appMenuCurrent->next;
        else
            appMenuCurrent = appMenu;
    }

    if (getKeyOn(gSelectButton)) {
        // execute the item via looking at the id of it
        int menuID = appMenuCurrent->item.id;

        sfxPlay(SFX_CONFIRM);

        if (menuID == 0) {
            menuRenameGame(&appMenu);
        } else if (menuID == 1) {
            menuDeleteGame(&appMenu);
        }
        // so the exit press wont propagate twice
        readPads();
    }

    if (getKeyOn(KEY_START) || getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE)) {
        guiSwitchScreen(GUI_SCREEN_MAIN);
    }
}
