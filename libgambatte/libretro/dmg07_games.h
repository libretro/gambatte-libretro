#ifndef GAMBATTE_DMG07_GAMES_H
#define GAMBATTE_DMG07_GAMES_H

/* Known commercial games supporting Nintendo's DMG-07 adapter.
 * Distributed under the GNU GPL version 2 (see COPYING).
 *
 * Compatibility: Shonumi, Dan Docs, "DMG-07: Compatible Games":
 *   https://shonumi.github.io/dandocs.html
 * Raw internal titles: iimarckus, Game Boy ROM header collection:
 *   https://github.com/iimarckus/gameboy-headers
 * Top Ranking Tennis (European variant): Nintendo's game manual:
 *   https://www.gamesdatabase.org/Media/SYSTEM/Nintendo_Game_Boy/Manual/formated/Top_Rank_Tennis_-_Nintendo.pdf
 *
 * Entries are the cartridge title bytes at 0x134, NOT filenames or the
 * names on the box. Include known retail regional variants from the sources;
 * duplicates (e.g. F-1 Race revisions) share an entry. Preserve embedded
 * and leading spaces. Trailing NUL/space padding is ignored by the matcher.
 * Title-based selection is a hint, not proof of emulation compatibility.
 * Patches that retain the title continue to be recognized; use the explicit
 * core device option for new homebrew or patches that change the identifier.
 *
 * Do not add a title just because it advertises four players: some titles
 * use the Super Game Boy or share one console. Dan Docs reports unreliable
 * DMG-07 support for Micro Machines and unconfirmed support for Gauntlet II.
 * Prototypes such as Hit the Ice and Death Track are not auto-selected.
 * Den of Snakes uses the same header title for its 4-player and local-only
 * builds; select the adapter manually for its 4-player build. See Makefile:
 *   https://github.com/bbbbbr/gbdk-gb-4-player/blob/main/Makefile
 */

#include <stddef.h>
#include <string.h>

namespace gambatte {

static const char *const dmg07_games[] = {
   "DMG-UQJ",           // America Oudan Ultra Quiz (Japan)
   "CHACHAMARUPANIC",   // Chachamaru Panic (Japan)
   "GB UNDOUKAI",       // Downtown Nekketsu Koushinkyoku (Japan)
   "F1RACE",            // F-1 Race (World, all known revisions)
   "F1 POLE POSITION",  // F1 Pole Position (USA, Europe)
   "F-1HERO GB92",      // F1 Pole Position / F-1 Hero GB '92 (Japan)
   "FACEBALL 2000",     // Faceball 2000 (USA)
   "JANSHIRO",          // Janshirou (Japan)
   "JANSHIRO2",         // Janshirou II (Japan)
   "JANTAKUBOY",        // Jantaku Boy (Japan)
   "JINSEI",            // Jinsei Game Densetsu (Japan)
   "F-1 HEROGB",        // F-1 Hero GB World Championship '91 (Japan)
   "DODGE BALL",        // Nekketsu Koukou Dodgeball-bu (Japan)
   "MOMOTETU",          // Super Momotarou Dentetsu (Japan)
   "SUPER RC PRO-AM",   // Super R.C. Pro-Am (USA, Europe)
   "TOPRANKTENNIS",     // Top Rank Tennis (USA)
   "TOPRANKINGTENNIS",  // Top Ranking Tennis (Europe)
   "TRAX",              // Trax (USA, Europe)
   "TOTSUGEKI TANK",    // Trax / Totsugeki! Ponkotsu Tank (Japan)
   " - TRUMP BOY2 -",   // Trump Boy II (Japan; initial space is significant)
   "UNO-SMALL WORLD",   // Uno - Small World (Japan)
   "UNO2SMALL WORLD",   // Uno 2 - Small World (Japan)
   "WAVERACE",          // Wave Race (USA, Europe)
   "YOSHI'S COOKIE",    // Yoshi's Cookie (USA, Europe)
   "YOSSY NO COOKIE"    // Yoshi no Cookie (Japan)
};

/* Compare the complete fixed-width field, including all 16 bytes of older
 * DMG titles. Never treat a substring as a match. If a patch enables CGB
 * mode but preserves the title, exclude the CGB flag in the final byte.
 * Do not interpret printable DMG title bytes as flags or game codes. A
 * patch introducing a manufacturer code or changing the title may require
 * the manual override. Read from the original ROM, not a BIOS overlay.
 */
inline size_t dmg07TitleLength(const void *rom, size_t size) {
   if (!rom || size < 0x150) return 0;
   const unsigned char *title = static_cast<const unsigned char *>(rom) + 0x134;
   size_t len = 16;
   if (title[15] == 0x80 || title[15] == 0xC0) --len;
   while (len && (title[len - 1] == 0 || title[len - 1] == ' ')) --len;
   return len;
}

inline bool isDmg07Game(const void *rom, size_t size) {
   const size_t len = dmg07TitleLength(rom, size);
   if (!len) return false;
   const unsigned char *title = static_cast<const unsigned char *>(rom) + 0x134;
   for (size_t i = 0; i < sizeof(dmg07_games) / sizeof(dmg07_games[0]); ++i)
      if (strlen(dmg07_games[i]) == len && !memcmp(title, dmg07_games[i], len))
         return true;
   return false;
}

/* F1 Pole Position probes the adapter immediately after boot, and if
 * absent permanently selects the two-Game-Boy cable routine. Restart only
 * known boot-sensitive titles when a DMG-07 netplay clock becomes available,
 * not when opening an ordinary room for a game that detects hot plugging.
 * The US/European ROM was checked against its real startup and link traffic;
 * the Japanese title is the regional alias of the same game.
 */
inline bool dmg07NeedsColdBoot(const void *rom, size_t size) {
   const size_t len = dmg07TitleLength(rom, size);
   if (!len) return false;
   const unsigned char *title = static_cast<const unsigned char *>(rom) + 0x134;
   return (len == 16 && !memcmp(title, "F1 POLE POSITION", 16))
       || (len == 12 && !memcmp(title, "F-1HERO GB92", 12));
}

} // namespace gambatte

#endif
