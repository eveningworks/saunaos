// help.c -- what each of a program's settings is for, in a few plain sentences: the text of the ?
// after its caption in the panel (ui/uui_helptip.h). Text only; the panel is retrolauncher.c's.
#include <string.h>
#include "apps/apps/retrolauncher/retrolauncher.h"

static const struct { const char *caption, *text; } HELP[] = {
    // A DOS program's machine.
    { "Speed", "How fast the emulated PC runs. Auto runs as fast as the program needs; pick an older "
               "machine for a game that plays too fast." },
    { "Processor", "The processor the program is told it has. Pick 386 for a program that refuses to run or "
                   "misbehaves on a 486." },
    { "Translate code", "Turns the program's code into this computer's own as it runs, which is much faster. "
                        "Turn it off only if the program misbehaves." },
    { "Video card", "The graphics card the program finds. Both have VESA modes for DOS games. Tseng ET4000 "
                    "adds the Super VGA modes Windows 3.11's Setup offers, up to 1024x768 in 256 colours." },
    { "Sound card", "The sound card the program finds. Sound Blaster 16 suits most games; pick an older card "
                    "for a game that does not know it." },
    { "Second sound card", "A Gravis Ultrasound beside the first card, for demos and music programs made for it. "
                           "Choose it in the program's own sound setup too." },
    { "3D card", "A 3dfx Voodoo card, for games made for it such as Tomb Raider's 3Dfx version. Other "
                 "programs want None." },
    { "Memory", "How much memory the PC has. 16 MB suits most programs; a few large games want 32 MB." },
    { "Memory manager", "How the program gets memory past the first 640 KB. EMM386 also gives EMS, which many "
                        "older games want. HIMEM only gives plain extended memory, which Windows 3.11 needs." },
    { "Opens", "Whether the program starts in a window or full screen. Alt+Enter switches while it runs." },
    { "Full screen picture", "How the picture fills the screen in full screen. Fit the screen makes it as large "
                             "as it fits; Whole steps keeps every pixel the same size, so it stays sharp." },
    { "Mouse", "Seamless lets the pointer move freely in and out of the picture. Locked keeps it inside, for "
               "games that steer with the mouse; Ctrl+F10 frees it." },
    { "Reduce flicker", "Keeps things from blinking in games that erase and redraw them in view, such as Sopwith. "
                        "The picture comes a moment later. Auto turns it on when a game is seen doing that." },
    // Both kinds of program.
    { "Scale", "How much the picture is enlarged in its window. Auto picks a size that fits your screen." },
    { "Scaled by", "How enlarged pixels look. Sharp keeps edges crisp, Pixels shows exact squares, Smooth "
                   "softens them." },
    { "Screen effect", "An old monitor's look over the picture, such as scanlines or a curved screen. Off "
                       "shows it plain." },
    { "Drive C:", "The folder the program sees as its drive C:. By default it is the folder the program is in." },
    { "Its CD", "A disc image or folder the program sees as a CD-ROM drive, for programs that need their CD." },
    { "As drive", "The drive letter the CD gets. Most programs expect D:." },
    // A Windows program's.
    { "Version told", "The Windows version the program is told it runs on. Pick 3.00 or 3.10 for a program "
                      "that refuses 3.11." },
    { "Window frame", "Whether the program's windows have Windows 3.1's frames or the SaunaOS desktop's." },
    { "Fonts", "Windows 3.11's own fonts give the exact look when you have them; SaunaOS's stand-ins look "
               "close." },
    { "Colours", "256 colours, or 16 dithered as on a VGA screen, for a program that looks wrong in 256." },
    { "Sound", "The system sounds: Windows 3.11's own, SaunaOS's, or none." },
    { "Help", "What opens the program's help: SaunaOS's Help Viewer, or Windows' own WINHELP.EXE." },
    { "Trace its calls", "Writes every Windows call the program makes to a log, to find out why it fails. It "
                         "runs slower while on." },
    { "Missing calls", "What happens when the program uses something not built yet: stop it with a message, "
                       "or answer 0 and carry on, which often works." },
};

const char *retro_setting_help(const char *caption) {
    for (unsigned i = 0; caption && i < sizeof HELP / sizeof HELP[0]; i++)
        if (!strcmp(HELP[i].caption, caption)) return HELP[i].text;
    return 0;
}
