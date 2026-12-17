# Changelog

What changed in each release of CDMC Crucible. castledangermusic.com reads this file: when a new installer goes up on the Crucible page, the section for its version appears in the Change log box there, usually within the hour.

- One `## VERSION - YYYY-MM-DD` heading per release, newest first. VERSION must match the installer's file name (CDMC_Crucible-v0.1.0-b51-macOS.zip, so write `## 0.1.0 build 51 - 2026-12-16`).
- Under it, a few plain-language lines a musician would care about, one `- ` bullet each.
- No build, CI or code chores, and nothing that isn't public yet.

## 0.1.0 build 51 - 2026-12-16
- Flatliner and Dead Air are now built in, joining Cutthroat, Dominatrix and Afterlife.
- New Mid/Side EQ effect. MASTER's first stage uses it to match your reference's stereo width.
- Folders are now buses (the button reads BUS), and a bus keeps its chain when you take it away and bring it back.
- Clean-up and sync: noise between phrases is silenced, stems slightly out of time are lined up, and lead-ins and tails are handled.
- Drop a song on the REFERENCE lane to make it the reference, or press SUGGEST for ideas.
- A redesigned chain panel: effect cards with live readings and ring knobs, with the spectrum pinned underneath.
- Section markers, a faster MASTER and a refined mix export. Claude now also reviews after REFINE and MASTER.
- MIX tucks FX tracks under the lead vocal and sets guitar doubles a little lower.
- Moved a project? Locate its folder or .crucible file from the Projects screen.
- A finished MASTER or export opens its folder with the file selected.
- A new app icon and header logo, and the user guide now comes as a PDF with the download.

## 0.1.0 build 32 - 2026-12-15
- New mastering page: live meters, loudness across the whole song, your tone against the reference, the master chain, and loudness targets (presets or your own).
- Export your mixed stems, the mix, and a master for each target you pick.
- MASTER now gets loud in two to four gentle stages, measuring between each one and taming anything that jumps out before the next.
- SAVE now clears the unsaved changes note, and the meters keep their readings when the audio engine restarts.
- Windows: exports now land in the right folder when its path has a ~ in a short folder name.
