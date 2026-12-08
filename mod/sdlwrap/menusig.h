/* menusig.h - sample pixels (x, y, bright) of the main menu's 640x480 frame: letters of "Configure", "See Hall Of
 * Fame", "Credits" and "Exit To OS" (bright) and the dark inside of the menu box between them (dark). They hold
 * whichever item is selected and whatever the background (red before a game, purple during one); a sub-menu
 * covers them. Taken from frame dumps of the test helper (mod\test\dr.ps1 frame). frame_is_main_menu()
 * (overlay.c) wants 90 % of them to match, so the version is gone while the menu fades in or out. */
static const struct { short x, y; char bright; } menu_sig[] = {
    { 320, 279, 1 }, { 351, 293, 1 }, { 209, 252, 1 }, { 202, 288, 1 }, { 185, 192, 1 }, { 265, 227, 1 },
    { 216, 230, 1 }, { 319, 288, 1 }, { 215, 290, 1 }, { 358, 234, 1 }, { 346, 292, 1 }, { 185, 293, 1 },
    { 305, 209, 1 }, { 217, 227, 1 }, { 402, 227, 1 }, { 347, 237, 1 }, { 267, 279, 1 }, { 322, 275, 1 },
    { 368, 229, 1 }, { 219, 262, 1 }, { 428, 227, 1 }, { 220, 266, 1 }, { 210, 238, 1 }, { 267, 292, 1 },
    { 456, 238, 1 }, { 221, 223, 1 }, { 332, 289, 1 }, { 215, 279, 1 },
    { 311, 289, 0 }, { 223, 208, 0 }, { 428, 295, 0 }, { 274, 226, 0 }, { 292, 196, 0 }, { 230, 211, 0 },
    { 381, 289, 0 }, { 472, 253, 0 }, { 256, 250, 0 }, { 433, 286, 0 }, { 411, 256, 0 }, { 291, 245, 0 },
};
