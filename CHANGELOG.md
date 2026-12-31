# Changelog

What changed in each release of CDMC Crucible. castledangermusic.com reads this file: when a new installer goes up on the Crucible page, the section for its version appears in the Change log box there, usually within the hour.

- One `## VERSION - YYYY-MM-DD` heading per release, newest first. VERSION must match the installer's file name (CDMC_Crucible-v0.1.0-b51-macOS.zip, so write `## 0.1.0 build 51 - 2026-12-16`).
- Under it, a few plain-language lines a musician would care about, one `- ` bullet each.
- No build, CI or code chores, and nothing that isn't public yet.

## 1.1.0 build 128 - 2026-12-31
- The SOUND lane under the tracks shows what the mix aims at, with the sound that best fits your stems picked for you. SUGGEST lists the built-in sounds first, then songs you could use as a reference.
- Mix without a reference song: before MIX, pick a sound. Tight and Bright, Deep and Heavy, or Warm and Vintage, each with its own target and its own compressors, saturation, reverbs and drum room. Your own reference is still there as the fourth choice.
- Picking another sound and pressing MIX starts over from the stems. The mix you had is kept in Mix > Mix Versions, so you can compare them.
- The user guide covers the built-in sounds, with new pictures. The help text on an empty session no longer gets cut off.

## 1.0.11 build 123 - 2026-12-28
- The reverb can follow the song: SYNC TO TEMPO makes its tail fade out on a beat or a bar line, and its pre-delay a note value. SIZE and PRE-DELAY then move in musical steps, and both follow when you change the tempo.
- MIX turns it on for the reverbs it adds. In a song you've already mixed, the next MIX turns it on for a reverb still as MIX set it; one you changed yourself is left alone.

## 1.0.10 build 121 - 2026-12-26
- Seven new reverb spaces, each made for a job in a mix: Silver Plate (vocals), Gold Foil (snare, toms, percussion), Confessional (a booth), Attic (a timber room), Great Hall (a drum room), Chapel (a soft hall for vocals) and Opera House (keys, strings, a lead). Their tails get darker as they fade, the way a real plate or room does, instead of hissing all the way down. The first eight spaces are unchanged.
- MIX uses them. The lead vocals get the Silver Plate with a 1.5 second tail in place of the Iron Plate at 2.6 seconds, a little less of it, and it stays out of the way while the singer sings. Backing vocals get the Chapel, the snare the Gold Foil, a lead guitar and strings the Opera House. A reverb you changed yourself is left alone; one still exactly as an older MIX set it is swapped by the next MIX.
- The reverb has a DUCK setting: it turns the reverb down while the sound it's on is playing, so the tail blooms in the gaps.
- "Update available" also shows on the Projects screen, the first thing Crucible opens to. Before, you only saw it once a project was open.

## 1.0.9 build 119 - 2026-12-24
- Review rounds judge a master's punch as well as its tone and width, so one that matches the reference but came out flatter counts as further from it. Claude's review sees the punch of the master and of the reference.
- When the mix is short of low end, MIX eases the bass's kick ducking as well before it boosts.
- Exported stems have the bass ducking under the kick and the instruments dipping for the lead vocal, as in the mix. Before, they came out without them and didn't quite add up to it.
- Claude reads far less to work in Crucible: a short view of the session, only what changed after an edit, and a change list of the latest stage. Long chats last longer, and reviews in API Mode cost less.
- Only Claude, connected from your own user account, can send Crucible commands. After updating, quit Claude completely and open it again.

## 1.0.8 build 116 - 2026-12-24
- Mastering again could add an effect after a stage's limiter instead of before it, so that stage came out quieter than planned. It goes in the right place now, and sessions already mastered are put in order at the next MASTER.
- The level trims on the master have their own names: Mix Level (only there when the master fader isn't enough) and Master Input.

## 1.0.7 build 114 - 2026-12-24
- MIX spreads the guitars, keys and backing vocals further to the sides when the reference is wider than your mix. The lead vocal, bass, kick and snare stay in the middle, and anything you panned stays put.
- Backing vocals delivered as separate left and right files are recognised and go to opposite sides. Before, they could stay in the middle.
- MASTER widens the guitars and voices as well as the highs when the mix is still narrower than the reference.
- When the mix is short of bite or presence, MIX first eases the effects that were taking it out, on every instrument that carries it, and boosts less.
- The peak clipper on overheads, percussion and effects works after the EQ. Before, it spent itself on low rumble the EQ then removed, and the peaks came back.

## 1.0.6 build 112 - 2026-12-23
- After Claude's review, its fixes go straight to MASTER exactly as made. REFINE no longer changes the mix around them.
- Change something yourself after a review and REFINE keeps your change and fits everything else again, Claude's earlier fixes too.
- Claude's review can now adjust the next master: how wide it is, and how hard its clippers and glue work.
- The review rounds stop when a new master comes no closer to the reference, and go back to the best one when it's clearly further away.
- MASTER uses one EQ, adjusted after the limiters, instead of an EQ in every stage, and one glue instead of up to four.
- The user guide has a new cover, new pictures and the latest text (the one in the download had fallen behind).

## 1.0.5 build 108 - 2026-12-23
- MASTER handles the sub and the bass separately when one is over and the other is short. Before, they cancelled out and too much sub could stay in the master.

## 1.0.4 build 106 - 2026-12-22
- In API Mode, Claude now reviews the mix as soon as MIX finishes and makes its fixes before your turn. In Lazy Mode it does it between MIX and MASTER.
- Claude's reviews check what was done to your tracks first, before comparing with the reference: sung parts Clean-up may have silenced, deep EQ cuts that can thin a voice, and faders that ran out of room.
- Clean-up no longer silences soft held notes or the ends of bass notes. On stems already edited with silence between the parts, it could mistake quiet singing for bleed.
- MIX's tone moves land on the tracks that shape the whole song. A part that only plays for a few lines or in the intro no longer takes cuts meant for the band playing all the way through.
- A lead vocal keeps its body: MIX cuts its low mids by 4 dB at most (it was 9).
- "May not suit this song" only shows when the reference really is far from your song. A gap of a few dB after a mix is just reported.

## 1.0.3 build 104 - 2026-12-22
- Windows: setting up the Overlord (the part Claude uses to work in Crucible) no longer fails during the install with "untrusted mount point".

## 1.0.2 build 102 - 2026-12-22
- The mastering page shows CHANGES too: Claude's review and suggestions, above the targets.
- Claude's review has a SEND TO CASTLE DANGER button, with room for your own comment. It shows you everything that goes before anything is sent: Claude's words, the measurements, and the track types with their effect settings. No audio, no song, track or file names.
- If you change nothing after the mix, Lazy Mode's START REFINE skips REFINE, leaves the mix exactly as it is and goes straight to MASTER. With Lazy Mode off, Crucible tells you there's nothing to refine and asks what you want.
- Changes you make after a mix and master without a REFINE are still kept by the next REFINE.
- Pitch correction is on by default before a MIX, and its ON button lights up red with an orange outline so you can see which is picked.
- Pop-ups use Crucible's own look (they were plain grey).
- Crucible checks for a new version every time it starts, not once a day.
- Crucible no longer opens your audio inputs, so the Mac's orange microphone dot stays off. It never recorded anything.

## 1.0.1 build 100 - 2026-12-22
- Changing the reference after a mix starts the mix over from the stems, so you get the same result as a fresh mix toward the new song. A message says so when you change it, and CANCEL puts the old reference back. Your own changes come off too (they were made against the old mix), and the mix you had is kept under Versions.
- Windows: setting up the Overlord (the part Claude uses to work in Crucible) no longer fails on PCs that refuse to follow folder links ("untrusted mount point").
- About Crucible credits the open-source projects it's built on (Tracktion Engine, JUCE and others), with their licences.
- The track list stays where you scrolled it when you add an effect, resize the window or fold a bus (it jumped to the top).

## 1.0.0 build 95 - 2026-12-22
- Version 1.0.
- MIX, REFINE and MASTER are faster: each listen to a track now costs about half what it did, and less of the work is repeated from pass to pass.
- Exporting masters is faster: the tries for each target work on the mix rendered once, not every stem again.
- Your stems' own sample rate is used for every render, whatever your audio device is set to. Stems at another rate are converted with the best method.
- MASTER's tone step can now move the mids, and treats the upper mids and the presence each on its own.
- Quieter targets (Spotify, YouTube, Apple Music and the like) keep more of their dynamics: the last limiter is eased back first, and only the rest comes off the level.
- The de-esser, dynamic EQ and ducker glide instead of stepping, and the resonance suppressor and de-esser hear a part panned to one side for what it is.
- The compressor's colour (Opto, FET, VCA, Vari-Mu) no longer adds harshness on bright tracks driven hard.
- MIX finds a narrow hump inside a band (a pile-up around 500 to 800 Hz, say) and cuts it on the tracks that carry it, eases the cuts that were fighting a boost, and no longer gives up on a band while there's still a way to reach it.
- Less memory used while measuring a song.

## 0.1.0 build 91 - 2026-12-21
- Fixed a crash when the mastering page opened (in Lazy Mode, for one) after another project or a mix version had been opened in the same sitting.
- A cleaner Before MIX screen: pitch correction OFF or ON, and where the vocals sit with each setting's dB in the list.
- FX tracks are a clear orange, so they no longer look like the backing vocals.
- Lazy Mode saves a copy of the mix (before mastering) next to the master, like REFINE does.
- MIX sets the FX well back (bring them up on your turn) and the kick a little further back.
- Drums are laid out as the audience sees the kit (hi-hat and high toms on the right); Mix › Drum Perspective switches to the drummer's seat. Stereo drum stems mixed from the other side are flipped to match, and a stereo toms stem is no longer panned as if it were one tom.

## 0.1.0 build 84 - 2026-12-21
- Claude can now use Crucible from the Claude app's Code view: the installer adds Crucible to Claude Code's own list too, on Windows and Mac.
- If setting up Crucible's Overlord (the part Claude uses) fails during the install, the installer now says so and where its log is, instead of finishing as if it worked.
- Where the vocals sit: Buried, In the band, Balanced, Forward or Up front. Asked with pitch correction when you press START MIX, in Mix › Vocal Placement any time (after a mix the vocals move right away, so you can hear it), and recommended by Claude with its reference suggestions (USE takes it).
- The lead vocal's default place is 1 dB over the band (was 1.5).
- MIX AGAIN starts each track's EQ tone over, so after you change the reference it fits the new one instead of partly keeping what it did for the old one.

## 0.1.0 build 80 - 2026-12-20
- Reference suggestions have a PLAY button: hear the 30-second preview each one was checked on before you buy it. The previews now work on Windows too (they were skipped there).
- Lazy Mode after your turn: START REFINE + MASTER refines around your changes and goes straight on to MASTER.
- Claude's mode (Desktop or API) and Audio Settings are in the File menu.
- The CLAUDE'S CHANGES tab is now CHANGES: most of what's in it is Crucible's own work. The changes Claude makes, from a review or working in Crucible, are marked BY CLAUDE.

## 0.1.0 build 78 - 2026-12-20
- The EQ has three characters: Clean, Broad (wide, gentle, the classic passive-EQ low end and air) and Console (bells that tighten as you push them, punchy shelves). MIX picks one by track type. Its curves now follow an analog EQ's all the way to the top, so high boosts aren't narrow and brittle; the De-esser, Dynamic EQ, Mid/Side EQ and the rest use the same filters. Older sessions' EQs stay Clean until a new MIX.
- The Limiter holds its ceiling as a true peak: a high note whose samples miss its peaks no longer slips past it.

## 0.1.0 build 76 - 2026-12-19
- MASTER's tone EQ before the stages is set fresh each time. It used to add onto the last MASTER's settings, so after a few passes (or a new reference) it piled up to -3 dB cuts the later stages then had to undo.
- A mix that sums too quietly for the master fader (+6 dB at most) gets a Mix level trim at the end of its chain, so it always ends at -6 dBFS and reaches MASTER at a healthy level. MASTER also brings up a mix that arrives low before its stages.
- A fade in now starts where the sound starts, and a fade out ends where it ends: a stem that's silent for its first seconds has that silence trimmed off the clip first, so you hear the whole fade. MIX, REFINE and MASTER measure faded parts as faded.
- The Castle Danger Compressor: five modes (Digital, Opto, FET, VCA, Vari-Mu), with knee, side-chain high-pass, colour and auto make-up. MIX picks the mode by track type. Older sessions sound as they did until a new MIX.
- The Multiband Compressor runs each band through the new compressor, in any of its modes, with knee and colour. Older sessions sound the same (Digital).
- Castle Danger Saturation: Tape, Tube, Transistor and Console, at four times the sample rate so hard drive stays clean, with auto gain and a picture of its curve. MIX adds a little, blended in, on bass, snare, lead vocal, keys and piano. Older sessions keep their old saturation sound.
- The BUS button only shows or hides the bus rows; the buses keep working, so the mix sounds exactly the same either way.
- One gate: Dead Air is the gate for any track. The plain Gate is gone from the effect list (sessions that use it still open and play).
- Effects with names say what they do first: Leveler (Flatliner), Gate (Dead Air), Clipper (Cutthroat), Glue (Dominatrix).
- The Clipper (Cutthroat) stays clean when pushed hard: its ceiling no longer adds grit.

## 0.1.0 build 73 - 2026-12-19
- Fades: drag a clip's top-left or top-right corner in for a fade in or fade out. Double-click the corner for no fade; right-click the clip for the shape (linear, fast, slow, S-curve). Claude can set them too.
- Clean-up no longer cuts off a soft held vocal note or its fade, and the "silenced" figure no longer counts the time after a take ends.
- "Update available" now shows at the bottom right, beside the zoom, and takes you straight to the download.
- The Phaser is gone from the effect list (sessions that use it still open).

## 0.1.0 build 71 - 2026-12-19
- SUGGEST now matches the band and energy first: if your band plays through most of the song, it won't suggest a ballad or a song whose band only comes in late. Each suggestion is measured on its free 30-second preview from Apple against your song first, and ones that don't fit aren't listed, so you don't buy a song only to find it's a poor reference.
- Reference check: when you add or pick a reference, Crucible measures it against your stems. A poor fit shows as an amber REFERENCE CHECK card at the top of CLAUDE'S CHANGES before you mix.
- MIX and REFINE stop chasing a part of the sound they can't bring closer to the reference (and say so), instead of cutting or boosting more and more tracks. A track that hardly has any of that range isn't touched for it.
- Windows: MP3 and AAC references now open with Windows' own decoders.

## 0.1.0 build 68 - 2026-12-18
- MIX and REFINE no longer pile a tone fix onto one or two tracks: a boost stops at +6 dB on any one track, and the next tracks that carry that range take the rest. A boost already past +6 dB from an earlier mix comes back to it.
- No more repeated changes that change nothing (an EQ set again to the value it already had). When no track has room left, the report says so and MASTER's tone stages take the rest.

## 0.1.0 build 66 - 2026-12-18
- In API Mode, Claude's reviews now make their own changes instead of just listing them: small, safe moves on the tracks, their effects and the buses (never the master bus), each in CLAUDE'S CHANGES with its reason. Undo takes them back, and your own changes, section directions and notes are left alone.
- After MASTER in API Mode, the rounds run by themselves: Claude reviews the master and makes its changes, Crucible runs REFINE and MASTER again, and Claude reviews the new master, until there's nothing worth changing (at most 3 reviews). STOP ends the rounds.

## 0.1.0 build 63 - 2026-12-18
- A new Castle Danger Chorus: up to eight voices spread across the stereo field, each swaying on its own, with four modes (Lush, Ensemble, Dimension, Vintage). The bass stays out of it. Your older sessions keep their chorus.
- The Flanger is no longer offered (sessions that use it still open and play).
- Click an effect's tag on part of a track to open that effect in the chain.
- Adding an effect no longer jumps the track list back to the top.

## 0.1.0 build 62 - 2026-12-18
- MIX now spreads wide stereo synths and pads too: each is narrowed to about half its width (low end kept mono) and moved to its own side, so several synths sit side by side instead of stacking into one wash. The most prominent one stays in the middle.
- Fixed a crash that could happen near the end of MASTER, while it wrote the master file.
- Flatliner plans its moves over the whole take, so a phrase that fades at the end comes up as it fades instead of getting buried.
- On Windows, Crucible now connects to the Claude app downloaded from claude.ai, and puts itself back into Claude's settings at start if they lose it (then asks you to restart Claude).
- The installer tells you if the Claude desktop app isn't installed and where to get it; Crucible works without it.

## 0.1.0 build 59 - 2026-12-17
- Pitch no longer jumps or sounds robotic on real vocals, gritty ones included. It holds onto rough, gritty notes, keeps the voice's own character while it moves the pitch, and leaves breaths and consonants alone.
- Pitch corrections now land on time: before, each one came about 40 ms late, so the start of a note could get the last note's correction.
- START MIX now asks whether you want pitch correction. Say no and MIX adds Pitch nowhere. If you say yes, listen to the vocals closely for artifacts; if you hear any, you may want to tune them in a more advanced tool before mixing in Crucible.

## 0.1.0 build 55 - 2026-12-17
- Pitch no longer clicks, pops or sounds robotic. Where nothing needs fixing the voice passes through untouched, and switching in and out of correction is seamless.
- MIX now adds Pitch (Natural) to a lead or backing vocal when held notes are clearly off, and says where ("2 flat notes in Chorus 1"). Vocals in tune are left alone, and if you take it out, REFINE leaves it out.
- Pitch's Natural style only moves notes you hold, so slides, scoops and vibrato are left alone, and a note far from the key goes to the nearest note instead of being pulled a long way.

## 0.1.0 build 53 - 2026-12-17
- New Pitch effect: pitch correction for vocals. Natural keeps vibrato and slides, Hard snaps to the note; Speed, Amount, Tolerance, and the song's key or one you pick. The card shows the sung line and the corrected one.
- Auto-save every minute while there are unsaved changes. If Crucible stops, the next start offers your work back. Quitting with unsaved changes now asks first.
- MIX spreads synths and keys across the stereo field, keeping the main synth, low synths and wide pads in the middle.
- REFINE only keeps an effect out if you (or Claude, with your OK) removed it; anything that went missing another way is put back.
- Mix > Claude switches between Desktop Mode and API Mode without clearing your API key.

## 0.1.0 build 52 - 2026-12-17
- Crucible's session is locked while MIX, REFINE, MASTER or an export runs, so nothing can change it halfway.
- A new take of a stem with the same name is kept as its own file instead of being mixed up with the old one.
- Tone is measured from the whole stereo picture, so panned guitars are judged at their real level.
- Toms and other parts with only a few hits are balanced properly.
- "Chorus 2" means that chorus; "Chorus" means every chorus.
- Faster renders and stem exports.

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
