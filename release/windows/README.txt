BBCF CPU AI for Windows

Installation
1. Close BlazBlue: Centralfiction and extract the entire ZIP into a new folder.
2. Run install.bat and confirm the Steam folder that contains BBCF.exe.
3. Start BBCF through Steam. The CPU now uses a single aggressive profile
   for all 36 characters. Press F9 to open the overlay (on/off, CPU vs CPU
   modded or vanilla, and the safety bypasses).

Every decision is driven by data extracted from the game itself: per-character
move tables, system ranges in BBCF_CPU_AI\char_tactics.tsv, and verified combo
routes in BBCF_CPU_AI\fighters\<char>.tsv. A route is only used when its inputs,
cancel windows, Heat spend and damage were all re-verified against the game's
own scripts. The CPU chases Active Flow - throws, overheads, Crush Trigger
guard breaks, Overdrive and Exceed Accel - and prefers routes that end in a
hard knockdown so the follow-up pressure is real.

The same installer works with or without BBCF-Improvement-Mod.
An upgrade keeps your bbcf_cpu_ai.ini. The default settings bypass the mod
in Online and Replay Theater. The original data\Char packs stay in place.
Older Boss/Human profile folders from previous installs are no longer used
and can be deleted from BBCF_CPU_AI.

To remove the mod, close BBCF and run uninstall.bat from the extracted ZIP.
The uninstaller keeps bbcf_cpu_ai.ini next to BBCF.exe. The log and any
backup of BBCF-Improvement-Mod's settings.ini stay in your mod folder
(BBCF_CPU_AI by default).
