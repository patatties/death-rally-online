/* drgame.h - dr.exe (Steam "Death Rally (Classic)", the 2009 Windows port, SHA-256 54FE789F...E58C): the data
 * and functions our multiplayer code uses. Found by disassembly; urxp/dRally (decompiled DOS code, names
 * ___XXXXXh are DOS addresses) and DreeRally served as maps only, no code of theirs is used. See docs/netcode.md.
 */
#ifndef DRGAME_H
#define DRGAME_H
#include <stdint.h>

/* ---- menus */
#define MENU_ACTIVE(m, i) (((uint8_t *)0x4457f0)[(m) * 9 + (i)])   /* item enabled flags [9][9] */
#define MENU_TEXT(m, i)   ((char *)0x446368 + ((m) * 9 + (i)) * 50)  /* item strings [9][9][50] */
#define MENU_ROW(m)       (*(int *)(0x4456f0 + (m) * 0x1c + 0x18))   /* selected row of menu m */
#define MENU_W(m)         (*(int *)(0x4456f0 + (m) * 0x1c + 0x10))   /* box width of menu m (rows, x, y, row height, w, h) */
#define MENU_DRAWN        (*(int *)0x456b9c)                        /* dRally ___196a84h: "leave the menus" */
#define SCREEN_PTR        (*(uint8_t **)0x45f038)                  /* 640x480 8-bit frame being drawn */
#define BACKGROUND_PTR    (*(uint8_t **)0x461eac)                  /* the menu background */

/* ---- multiplayer state (dRally names in brackets) */
#define IS_MULTIPLAYER    (*(int *)0x45ea04)        /* [___19bd60h] */
#define CONNECTION_TYPE   (*(int *)0x45e0a8)        /* 0 none, 1 serial, 2 IPX (we), 3/4 modem */
#define NET_CHANNEL       (*(int *)0x45dc20)        /* [___199f9ch] IPX socket 0x5000 + channel */
#define MP_ERROR          (*(int *)0x45e5e4)
#define MP_PLAYERS        (*(int *)0x456758)        /* [___196adch] machines in the netgame */
#define MP_MONEY          (*(int *)0x4456e8)        /* starting money */
#define USE_WEAPONS       (*(int *)0x4456e4)
#define MP_RACES          (*(int *)0x456bc8)        /* [___196ab8h] number of races (tracks) */
#define MP_RACE_INDEX     (*(int *)0x456bcc)        /* current race, 0-based */
#define MP_TRACKS         ((uint8_t *)0x45fc10)     /* [___1a2010h+1] track of each race, 0-based track ids */
#define MP_SLOT_OF        ((uint8_t *)0x45fa74)     /* [___1a1168h] machine (sorted by id) -> racer slot */
#define NETGAME_LEAVE     (*(int *)0x456b9c)        /* [___196a84h] set: leave shop/menus (game aborted) */
#define AFTER_SHOP        (*(int *)0x456b5c)        /* [___185a24h] */
#define SHOP_FLAG_A       (*(int *)0x456ba8)        /* [___196a98h] shop popups, cleared at a new netgame */
#define SHOP_FLAG_B       (*(int *)0x456bac)
#define SHOP_FLAG_C       (*(int *)0x456bb0)
#define NUM_OF_CARS       (*(int *)0x508d24)

/* ---- the race: cars (dRally struct_35e_t, stride 0x360 in this port) */
#define CAR(i)            ((uint8_t *)0x4a7d00 + (i) * 0x360)
#define CAR_CHECKPOINT(i) (*(int *)(CAR(i) + 0x000))  /* checkpoints passed this lap */
#define CAR_X(i)          (*(float *)(CAR(i) + 0x0b4))
#define CAR_Y(i)          (*(float *)(CAR(i) + 0x0b8))
#define CAR_LAP(i)        (*(uint8_t *)(CAR(i) + 0x108))
#define CAR_PLACE(i)      (*(uint8_t *)(CAR(i) + 0x109))
#define CAR_FINISHED(i)   (*(int *)(CAR(i) + 0x10c))
#define MY_CAR            (*(int *)0x4a9ea8)
#define NUM_OF_LAPS       (*(int *)0x463ca0)
#define NUM_CHECKPOINTS   (*(int *)0x4a685c)
#define RACE_RUNNING      (*(int *)0x4a7cf4)        /* set after GO: the control bytes go out */
#define TRACK_NAME(t)     ((const char *)0x44d148 + (t) * 15)
#define CAR0_PRICE        (*(int *)0x44df5c)        /* cardata[0].price (Vagabond) */

/* ---- racers: 20 x 0x6c bytes (dRally racer_t) */
typedef struct {
    char name[12];
    int32_t damage, engine, tires, armor, car;
    uint8_t unk0[12];
    int32_t color, money, loanshark_type, loanshark_counter, refund, face, points, rank, wins, races, bonus,
            income, mines, spikes, rocket_fuel, sabotage;
} Racer;
_Static_assert(sizeof(Racer) == 0x6c, "racer size");
#define RACERS            ((Racer *)0x460840)
#define DRIVER_ID         (*(int *)0x463ce8)        /* [___1a1ef8h] the local player's racer slot */

/* ---- netpages: 4 KB rings between the game logic and the (cut) IPX layer */
typedef struct { uint16_t write_p, read_p; uint8_t data[0x1000]; } NetPage;
#define PAGE_IN           (*(NetPage **)0x45dc24)   /* [___24e4ach] everything received */
#define PAGE_OUT          (*(NetPage **)0x45e064)   /* [___24e4c0h] everything to send */
#define PAGE_PLAYER       ((NetPage **)0x45dc30)    /* [___24cee0h] received, per racer slot (races) */
#define PEER_ADDR_TABLE   ((uint8_t *)0x45e080)     /* [___24cef0h] [4][10] IPX address per page */
#define OWN_ADDR_PTR      (*(uint8_t **)0x45e1c4)   /* [___24e4b4h] our 10-byte IPX address */

/* ---- chat lines: 22 x 150 chars, colour per line, the last one is the newest */
#define CHAT_LINES        ((char *)0x462000)
#define CHAT_COLOURS      ((uint8_t *)0x461ec0)

/* ---- functions (cdecl) */
#define drawMenu        ((void (__cdecl *)(int menu, int active))0x41a880)
#define presentScreen   ((void (__cdecl *)(void))0x41a210)
#define presentBottom   ((void (__cdecl *)(void))0x41a1c0)
#define runMenu         ((int (__cdecl *)(int menu))0x42e0b0)
#define menuLeave       ((void (__cdecl *)(void))0x4264e0)
#define drawBox         ((void (__cdecl *)(int x, int y, int w, int h, int style))0x41a530)
#define clearRect       ((void (__cdecl *)(int x, int y, int w, int h))0x41a7a0)
#define drawText        ((void (__cdecl *)(void *font, const void *props, const char *s, int offset))0x41a2d0)
#define bigTextWidth    ((int (__cdecl *)(const char *s))0x41fbd0)
#define editChat        ((void (__cdecl *)(void))0x42ccf0)
#define drawChat        ((void (__cdecl *)(void))0x41e810)
#define sendMessage     ((void (__cdecl *)(const void *buf, int len, int type))0x41ea70)
#define recvMessage     ((int (__cdecl *)(void *buf, int type))0x41eb80)
#define menuIdle        ((void (__cdecl *)(void))0x42a570)   /* [___2ab50h] frame wait, events, lobby messages */
#define getScanCode     ((int (__cdecl *)(void))0x417eb0)
#define getAscii        ((int (__cdecl *)(void))0x43b2d0)
#define nameDialog      ((int (__cdecl *)(int newgame))0x434800)   /* [___3ab5ch] name, face, colour */
#define initDrivers     ((void (__cdecl *)(void))0x428930)
#define afterNameSetup  ((void (__cdecl *)(void))0x422740)
#define resetWeaponsAvail ((void (__cdecl *)(void))0x4236d0)   /* [___2ec68h] */
#define shopMain        ((void (__cdecl *)(void))0x4387d0)
#define leaveNetgame    ((void (__cdecl *)(int))0x428070)     /* "X has left", back to the offline page */
#define netgameEnded    ((void (__cdecl *)(void))0x42a300)    /* [___1e4f8h] reset the page, back to the lobby */

/* fonts: big (dialogs) and the small menu fonts */
#define FONT_BIG        (*(void **)0x45fc24)
#define PROPS_BIG       ((const void *)0x445848)
#define FONT_WHITE      (*(void **)0x462d60)
#define FONT_GREY       (*(void **)0x461274)
#define PROPS_SMALL     ((const void *)0x4458b0)
#define AT(x, y)        ((y) * 640 + (x))

/* scan codes */
#define SC_F1 0x3b
#define SC_ESC 0x01
#define SC_ENTER 0x1c
#define SC_UP 0x48
#define SC_DOWN 0x50
#define SC_LEFT 0x4b
#define SC_RIGHT 0x4d
#define SC_KP_ENTER 0x9c
#endif
