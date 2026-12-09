BBCF CPU AI for Windows

Installation
1. Close BlazBlue: Centralfiction and extract the entire ZIP into a new folder.
2. Run install.bat and confirm the Steam folder that contains BBCF.exe.
3. Start BBCF through Steam. Press F9 to open the settings menu and choose
   Boss (default) or Human. You can also set Profile = boss or Profile = human
   in bbcf_cpu_ai.ini next to BBCF.exe between matches.

Both profiles cover all 36 characters. Boss attacks more frequently than Human.
The CPU chooses a punish that can reach before the opponent recovers.
On a hit, it can play a bundled Challenge Mode recording or use a generated
follow-up. The numbers in BBCF_CPU_AI\char_combos.txt are
damage estimates from the generator.

The same installer works with or without BBCF-Improvement-Mod.
An upgrade keeps your bbcf_cpu_ai.ini. The default settings bypass the mod
in Online and Replay Theater. The original data\Char packs stay in place.

To remove the mod, close BBCF and run uninstall.bat from the extracted ZIP.
The uninstaller keeps bbcf_cpu_ai.ini next to BBCF.exe. The log and any
backup of BBCF-Improvement-Mod's settings.ini stay in your mod folder
(BBCF_CPU_AI by default).
