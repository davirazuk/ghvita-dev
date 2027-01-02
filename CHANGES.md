# CHANGES

Every change to the standalone game and to the port workspace is listed here, newest first.

## 2027-01-02 (1) — A band that wins and loses
- **How a song ends** (`src/after.inc`, `disc_ends`). A fail stopped the picture dead and put a table over it; a win had three seconds and then the same table on a photograph of the stage. The stage goes on behind the results now, for as long as they're up: they stand down the left (`results_beside`), and its
  camera keeps whoever it's of in the half that's free (`after_aside`, `wtcam_over`). World Tour filmed its musicians winning and losing, in 300 ways nobody had taken: a player's own disc gives 160 of them (`ends_write`: 3 seconds, 6 MB, a folder of their own, `moves/`). They celebrate, each their own way or
  all four together; or they turn on whoever it was lost by, which is you. Before a song they get ready for it. Without them the band stops and stands there. Nothing goes off for a song that's been lost.
- **A held note is Guitar Hero 3's** (`held_note` in `src/road.inc`), measured off the game itself holding one for sixteen seconds: a straight bar, round at its end, white along its middle. The whammy makes it thicker where it begins, and that climbs it at a third of the road's speed. It swung like a snake, with the
  string under it standing still. A tail on its way is the same bar, unlit, and a missed one or a long one isn't pale all over any more.
- **The stage's camera cuts as Guitar Hero 3 does** (`src/g3cam_table.inc`: counted over the 3482 cuts of its songs): four and a half seconds a shot and on the band, not two and out over the crowd. World Tour's is a choice (Options, Stage, Camera). A close-up of one of them isn't cut for what somebody else does.
- **Songs' own light shows, all of them** (`src/lightshow.c`): the colours, the follow spots and the jets World Tour's scripts ask for were read and thrown away. A song can carry a script in its folder (`show.lsn`). Songs without one have follow spots too: on a solo, on whoever's playing alone, on you in Star Power.
- **The moshpit is a pit**: people run round it, shove and bounce off one another, in turns a circle and a push pit, and the rest step back and look on.
- **On a PS5 the notes came 23 ms after the sound** since 1294: the screen's rate was never measured there, so the game believed in 120 pictures a second of a screen that shows 60. The picture's setting says what the console really gives.
- **The Rock meter's needle points at its lamp.** It swung past the green one and was too short to reach any, and over the red it was black. What holds a string behind its button is a soft collar that leans with the string, not a black arrowhead.
- **Star Power fills while it's on again**, as in World Tour and everything after it; it hadn't since 1318, which is Guitar Hero 3's rule (its `increase_star_power` returns while `star_power_used`) and only the oldest games'. Options, Gameplay, Star Power while it's on has both, and a replay keeps the one it was played with.
- **A press has to be one of the note's own buttons** (`press_plays`). With a chord kept down, any other button tapped in time played it over and over, and a tap between two of them was free: every press is a strum, and a strum may use the shape held 25 ms before. Runs from before are watched as they were played. And down the neck, where the last note's finger is still over the new one's as it lands, the press waits 80 ms for it to come up (34 before, and only till the note before ran out). Nine runs of Davi's judged again: 6750 hits, 6742 before, and none of them by accident.
- **A mic stand stands by itself** (`stand_rest`). With the singer two metres off with the mic, the stand went on doing what somebody's hand had done to it when it was filmed: 31 degrees over, sliding, off the floor, for 51 of 136 seconds of one song.
- **The mic is somebody's** (`mic_hold`): a hand's or the stand's. Where one pose was mixed into another it flew from the hand to its clip, over a metre of air in a second and a half; seventeen times in eight songs, now none.
- **On a PS5 songs load up to four seconds sooner, without holes in their sound** (`raw_at` in `src/decoder.c`). Its own log gave it away: half a second for every stem of a song, whatever its size, in eighteen songs out of eighteen. A stem is read through a file without a buffer, which everywhere else is one long read and in that console's C library a call of the system for each byte. Two to nine of them trickled in behind the song, a core was busy with nothing else for its first minute, and where the song got ahead of one there was a hole of up to a tenth of a second. Read directly now, here and for the game's own sounds (2.8 s of every start). Besides: twice the reserve (2.7 s a stem), the first minute of each before the stage's own pictures, and the decoders' threads go before the ones that can wait (`thread_rank`). The log says how long they took, and of a hole whose it was.
- The bow at a song's end had the whole band a metre off its marks. A failed song takes as long on a 120 Hz screen as on any. The Tour's rank and the free space for songs are inside their headers.
- GitHub's own hiccups don't stop a release: uploads are tried again (`tools/gh_again.sh`).
- Tests: `GHV_ENDSFROM=iso`, `GHV_AFTERSCENE`, `GHV_AFTERCLIP`, `GHV_ENDAT`, `GHV_BARESTAGE`, `GHV_NOAFTER`, `GHV_NOBEFORE`, `GHV_PIT`, `GHV_WHAMMY=0`, `GHV_BIGLOG`, `GHV_WANTLOG`, `GHV_SPOTSLOG`, `GHV_FLOATLOG`, `GHV_STANDGHOST`, `GHV_MICFLIES`.

## 2027-01-01 (23) — Cymbals of bronze
- **The cymbals are metal** (`cymbal_pic`, `cymbal_corners`). They took the lamps' colour like a shirt and mirrored the hall like a guitar: bright green discs on one stage, pink ones on the next. What makes a cymbal one is that it's turned on a lathe, and its rings throw a lamp back along one line through the middle: a wedge of light either
  side of the bell, that swings round as it's struck or the camera goes by. Each has its own shape taken out of the kit's mesh (`cymbals_find`), one light for all of it, and the lamps' colour only as a tint on bronze. On everything but a Vita and the plain phones' game, which have no mirrors.
- **The band carries on through a short rest** (`band_playing`): with a note on every other beat the bassist was told to stop and to begin again every second, his sway pumped up and down with it, and the camera took him for somebody with nothing to play. And paused, the singer no longer goes from singing to not and back.
- Tests: `GHV_OLDCYMBALS=1`.

## 2027-01-01 (22) — Guitar Hero 3's camera, rails of metal, and a steady 60
- **The highway's camera is Guitar Hero 3's** (`setup_camera`), worked out from the game itself running beside ours: one camera puts its road, its lanes and its notes where it has them at every moment, to a tenth of a dot. What was called that before was World Tour's, and so was 1348's: that one only had the road's paint changed.
  World Tour's is a choice now (Options, Highway camera), with its own lines and strings; the classic look has its silver bars again, which 1348 had taken from it.
- **Its lines and strings again, closer** (`src/road.inc`): the lines stop short of the road's edges and the road shows through them a little, the strings are dark wires with a light bead on every turn, as thick as they are up the whole road and so thinner and thinner to look at. The black clips are low bells. A long note that was missed
  goes on down the road as a dull bar. The board is as bright as its picture.
- **The rails are metal** (`src/steel.inc`), for both HUDs: brushed steel with a bright edge, a groove and screws, and the stage's own lamps running along it. They're back above the meters, one width from the plates down off the screen, and the meters' housing comes in to it without the chopped step it had.
- **And they say how it's going**: a light in the groove beside the road, amber, green and purple with the multiplier, blue in Star Power with a pulse on every beat, red when it's nearly over; a multiplier gained runs up them. The dial's ring and number have the same colours (its 2 was lime and its 3 pink) and their own glow, and the
  plates, their digits, the dial and the lamps are a size up.
- **Guitar Hero 3's rules on buttons, a little kinder** (`tools/dev/gh3_rules.md`): every press is a strum, and one with no note there ends the streak. Free is what a thumb can't help: a bounce after a hit, a finger down during a long note, a chord landing finger by finger, a note lifted on to. Options > Timing window has the kinder ones.
- **A steady 60 from the first song on.** A device's first song finds what it can hold before the count-in, not in the middle of it; what didn't help is given back; and the stage is drawn every other picture before it's ever left out (`extras_judge`, `first_look`; `test/pace_judge.c` tries it on six made-up devices).
- **Phones have the PC's whole picture** where they can: a second game in the app, on OpenGL ES 3 (`android/app/jni/CMakeLists.txt`, `Strength.java`, `src/gl_core.c`), the same as a PC's to the dot. The first start times the phone's graphics and picks; one that doesn't get going falls back by itself, and Options > Graphics > Phone
  graphics has the choice. Android is told how long a frame may take, so the processor doesn't doze off between them.
- **A held note had a hair of a line across it** wherever its picture began again. And five buttons on the results' bar went over the end of a list of four: a crash, on some computers, after a song with a replay, a history and something to practise.
- Tests: `GHV_EXACT`, `GHV_OLDBUTTONS`, `GHV_SLOWLOG` (what each slow frame did, on a phone too).

## 2027-01-01 (21) — Phones and the web, caught up
- **Neither had an update since 1343.** One function that only a PC's drawing had (`gfx_smoothed`: how finely the screen's edges are smoothed) was asked for by the HUD everywhere, and their builds fell over it on five releases in a row. They get all five at once now.
- **The test that comes before a release links them too** (`tools/check_ports.sh`): the phone's as Android's own tools do it (`~/opt/android/setup.sh` fetches them), the web's through Emscripten, each device side by side. Put back, the same fault stops it by name.
- Begun: a phone's OpenGL ES 3 under the PC's whole drawing (`-DGHV_CORE=ON -DGHV_ES3=ON`, on a PC to try it): the same pictures to the dot. In no phone yet.
- Tests: `GHV_LAB=file`: the same presses, to the millisecond, that are given to Guitar Hero 3 itself. `GHV_SHADERDUMP=folder`: each shader as the driver gets it.

## 2027-01-01 (20) — Guitar Hero 3's road, and a PS5 that hears you
Asked for again and again as "the highway camera", and measured each time as the same: where the road lies and how fast it goes were Guitar Hero 3's already. With the game itself running beside ours, the same song at the same moment, it was plain what wasn't: everything painted on it.
- **Its lines** (`src/road.inc`): a solid bar on every beat and a thinner one on every half (none at over 180 beats a minute), three to five lines of the screen thick however far off. Ours had World Tour's: a hair, on the beats alone, one or two in sight where theirs has five. They're what says how fast it goes.
- **Its strings**, wound steel as thick as they are there, all the way up, each into a black clip behind its button; ours were a pixel wide.
- **Its edges**: the road ends at the outer buttons, in a thin line that changes colour on every beat: pale blue, bluer with Star Power to use, red when it's nearly over. The steel rails are gone from above the meters (under them the HUD's rail is as it was).
- **The PS5's microphone works** (`tools/ps5/mic.h`): a console numbers its users in the hundreds of millions, and anything over 15 was thrown away as nonsense: it was never once opened. And singing with the controller's own switched off says so.
- **No gap after a pause**: gone on with, a song began before there was anything of it to play, a tenth of a second lost each time. The log says where there's ever one.
- **Random picks stages with an audience**, and none of the last five again. World Tour's studio and Tool's room are there by their names.
- Tests: `GHV_OLDROAD=1`: the road as it was.

## 2027-01-01 (19) — Lasers over their heads, and a bonfire that burns
- **The lasers don't go through the band** (`ambient_lasers`). They were aimed down from behind the drums into the crowd, eighteen hard blue lines over whoever was playing, and the same figure on every stage at the same time: with each stage's own Star Power behind it (comets, glow sticks, records, a dragon) they all
  looked alike. Out over the band and the crowd now, as they're hung: one side's in Star Power's blue, the other's in the stage's own colour that moment, violet where that's a blue too, and a stage begins with a figure of its own.

- **Castle's bonfire.** Eighteen metres of fire in the middle of the audience, and whoever was behind it was in front of it: a venue's flames were drawn with its walls, before the band and the crowd, so they showed where a log stood behind them and were cut along its edge. They come last now, over everybody they're in
  front of (`venue3d_hold_fires`, `venue3d_fires`, `draw_fires`). Two of its five sheets don't close, and the fire ended in a straight line down a tongue of it: out at those sides (`flame_ends`).
- **And it lights the place.** The people round it, each on the side that's to it (`crowd3d`'s `fire`), and the walls, the fence and the ground, which were painted as night: up to a glow there (`venue_fireside`), and a lamp like the show's own flares and sinks on it, a dozen times a second (`room_fire`). The same
  draws, and no time that could be measured.
- Tests: `GHV_FIRSTFIRES=1`, `GHV_OLDFLAMES=1`, `GHV_COLDFIRE=1`: each as it was.

## 2027-01-01 (18) — A band that doesn't flick
Every joint of all four, pose by pose, over nineteen minutes of six songs: what moves further in a sixtieth of a second than a body does. The worst was nine centimetres; it's under five now, and a tenth fewer of them.
- **The drummer starts again without a snap.** His rest and his groove are two loops, with another seat under him in each, and the one cut to the other: the foot on his hi-hat nine centimetres off in one picture, his head three. What eases everybody from one loop to the next was there for him too, and looked at hips,
  chest and head alone; it looks at his thighs now (`inertia`).
- **He sees a far drum coming.** He leaned when the stick was already out of reach: seven centimetres of the whole of him in three pictures, out to a crash and back. He knows what each hand goes to for half a second ahead now, leans in time and comes back as easily (`kit_sticks`' `ahead`, `drum_sticks`). Every
  stroke still lands.
- **Beginning and stopping glide.** How much each of them sways, nods and leans depends on whether they're playing, and that went from one to the other in a picture: a third of a second, for all four.
- **A foot that can't be reached takes a step** (`feet_plant`): leaning further than a leg goes dragged the foot along, up to six centimetres, till it had been left sixteen behind.
- Tests: `GHV_OLDLEGS=1`, `GHV_NOSTEP=1`: as they were; `GHV_HOLDLOG` says where each sole really is.

## 2027-01-01 (17) — A crowd that minds, a drummer with a head, and floors as they were painted
- **The crowd answers what you do** (`crowd_minds`, `MV_GROAN`): a streak of forty and more let go and hands go to heads all over the floor, every fifty notes in a row a shout, and when the band goes down for a break a floor that's won over claps it through. And nobody's beside their own double
  (`crowd3d_deal`): sixty-eight ways of moving were dealt to everybody by chance, and on a floor of a thousand near three hundred pairs side by side did the very same thing at the very same moment; none do now.
- **The drummer's shots have the drummer in them.** Three of the nine were a metre of picture, and a quarter of the time he was a body without a head: they've room for it, the hands and the sticks at once, and are framed as everyone else's are.
- **Nothing hangs before the lens**: a chain, a pole or a cable right by it isn't in that shot either, however tall it is (`THING_THIN`). Confetti is smaller, and gone before it gets there: a piece of it was a green card over a tenth of the picture.
- **The lens opens in the dark** (`eye_vertex`). It looks at the stage's whole picture first and lets in up to 1.8 times the light for a dark one; what's bright stays. Of every ten seconds at Fairgrounds, Goth or Metalfest one was too dark to see the band in: none now, for one more texture's worth of looking and no
  more draws. The dimmest looks of a show are lifted further too.
- **Stages as World Tour paints them**: Frat House has its floorboards (they came at 17 of 255, a black hole with reflections in it: `venue_floor`); Scifi's floor has its lightning bolt (a layer World Tour itself never shows lay over it, black and white noise); and its glass globes are glass, not grey discs in the air.
- **The highway's coming up is heard** (`road_sound`): air as loud as it's fast, a tick as each button pops, a tone over the last, and a knock as it's home. Worked out by the game itself, and only in the silence before a song.
- Same cost a frame as before. Tests: `GHV_GROAN=t`, `GHV_BREAK=t`, `GHV_LOOKLIFT`, `GHV_V3DROP=n`, `GHV_EYEMARK=1`, `GHV_NOEYE=1`; `GHV_LOUD=0.6` holds the song's loudness, which two runs never had alike: `tools/ps5/same.sh` sets it.

## 2027-01-01 (16) — A highway with a feel, songs that end, and a lens that doesn't cut people
- **The highway moves as Guitar Hero 3's does** (`road_off`), which is in its own scripts and was never in here. It comes up from under the screen's foot as a song starts, soft at the end, and its buttons pop up after it one by one. And a multiplier lost is felt: all of it's knocked down the
  screen, further the more there was to lose (15, 10 and 4 of 720 lines off 4x, 3x and 2x), a little to one side and the other, and swings till it's still in two thirds of a second. The score, the meter and whatever else hangs on its rails go along; the song's card doesn't. Each of several
  players has their own. Not for who has the flashes off. What its camera sees was measured again: the same road, the same speed.
- **Even steps** (`keep_beat`). Replays from a PS5 had every long step of the notes followed by as short a one: a frame asks for the song's time a third of a thousandth of a second early or late, by when the last one's buffer came back. The highway's drawn by the screen's own beat now: 0.45 ms uneven
  was, 0.06 is. What's judged has the exact time. A line in the log says what it was and is, once a minute of playing. And a television that takes 60 pictures a second where it's told 120 is found out (`refresh_watch`): the picture was only half made up for.
- **A song is over four seconds after the last note** (`song_last`), the music going down with the picture. It waited for the recording to end: of 592 songs four in ten ran five seconds and more past their last note, a quarter eight and more, some for minutes ("songs take to looong to end"). Several
  players finish together; who only watches sees all of it; a press ends it sooner.
- **Judging doesn't learn by itself any more** ("turn that calibration thing off"): Learns your timing is off until it's switched on in Options, Calibration, and what it had learned is forgotten.
- **The lens doesn't cut what's near it** (`lens_by`). It saw from 0.6 m on, everywhere, for the sake of one place, inside the drum kit: a singer's hand held out to it was a stump, a guitar had no neck, a floor monitor lay open. From 0.2 m now, but in there. And what's small and right by it as a shot
  begins - a floor monitor was a quarter of the picture with its maker's name on it - isn't in that shot (`venue3d_aside`): a stage's parts are taken to pieces as it loads (`venue_bits`), five monitors were one part.
- **Every stroke of the drummer's lands** where it can be seen. His stick was on the drum for eight thousandths of a second, half as long as a picture's shown, so a third of them never touched it on the screen; the same with his foot. It's there for one picture now.
- **The crowd up close**: their hair has strands, a shine across them and a ragged outline (it was smooth, a bunch of bananas); their shoes are in the shade of the floor; the signs they hold up are lit by the stage, plain cardboard from behind, and tip with the beat. Star Power's blue light is at the
  very edge of the picture: it lay over a seventh of it on either side, and whoever stood there was behind blue glass.
- **Soft edges on a screen that smooths nothing** (a PS5's with Smooth edges off): every plate, ring, line and lit digit of the HUD is drawn with its own, and a stage drawn at half its size has its edges gone over before it's stretched (timed: where that's dear, it isn't done).
- Tests: `GHV_KICK=t`, `GHV_ROADLOG`, `GHV_PACELOG`, `GHV_NEARLOG`, `GHV_ASIDELOG`, `GHV_NEAR`; `GHV_NOBEAT=1`, `GHV_HARDHUD=1`, `GHV_NOSOFTEDGE=1`: as they were.

## 2027-01-01 (15) — Rounder people
- **Everybody's arms, shoulders, chins and boots are round, and so are the drums** (`round.inc`). World Tour's bodies have a dozen corners round an arm, and close by on a big screen that's a shoulder made of straight lines. As they load, each line that should be an arc gets a corner in the middle of
  it, out on the arc (a PN triangle's edge), worked out from where its ends are and nothing else, so what met still meets; a hoop's or a rim's goes round as its neighbours along it do. A third more corners, 10 to 20 ms a head as a song loads, and a tenth of a millisecond a frame for the band.
  Left as it was: hollows, a sheet's edge, spikes, whatever has something over it within two centimetres (skin under leggings came through them), and guitars. What's measured of a body - its joints, its grips, where a hand comes down - goes by its own corners alone (`ROUND_IN`).
  All 98 of them, front and back, held against how they were. Not on the Vita, a phone or the web. `GHV_NOROUND=1`: as they were.
- A replay from before the judging learned anything is judged from the notes, whatever its player has learned since.

## 2027-01-01 (14) — Judged where you press, and a band that doesn't twitch
- **The judging goes to where the player presses** (`game_learn_timing`, `cfg.own_ms`). Nobody presses on the beat itself: two songs of a good player's had their middle 16 and 24 ms early on every fret, chord and speed alike, and a third of what they'd felt as right was a GOOD. After every run that counts
  the middle of its presses is taken, and the next song's judged from there (three quarters of the way after 400 notes, 60 ms at most). What's seen and heard stays where it was: the clock goes one way and the picture as much the other. Options, Calibration, "Learns your timing" says how much and turns
  it off; calibrating the sound begins it anew. A replay has its own in it. `GHV_HUMAN` presses by what it hears now, so this can be watched: `-22,40` settles in four short songs.
- **No more twitches** (`GHV_JOINTLOG=1` says where every joint is in every pose). Three faults, found by looking for joints that go further in one frame than in the one before and the one after:
  - a head that looks straight at the floor in a headbang was nodded about a line that turned round from one frame to the next: 8 cm at once (`look_to`, the head's own ear-to-ear line now);
  - a foot on the floor slid by a frame of its step as the weight went from heel to toe: 3 to 5 cm before nearly every step (`feet_plant`);
  - an instrument held off somebody's belly was given up whole when an arm couldn't quite follow, and had back whole: 9 cm, both arms with it (`hold_close`, eased).
  Steps over 1.5 cm in sight: about 4 a minute for the whole band, none over 3 cm.
- **What's new** says what is: the last twenty builds, in every language.
- The results screen shows notices, and "UNLOCKED ... and 3 more" is in every language.

## 2027-01-01 (13) — The PS5 draws the same picture in a quarter of the draws
- A PS5's driver wants 33 millionths of a second for every draw, whatever's in it. An evening's log had 200 to 270 of them a frame: 7 to 8.8 ms of the 16.7, and in one song frames were late, effects were switched down for it and the sound dropped out five times.
- **A venue's still parts go in a few lists** (`venue_join`), each with up to 32 pictures in one draw as the band's clothes have them (`gfx_mesh_many`): every wall, rail and amp was a draw of its own, and each that the lamps had moved on was written over in a buffer the card might still be reading, which
  waits for the card.
- **What moves, burns, sways or is seen through goes in one list a frame**, in the order it's drawn in (`soup_in`, `gc_soup`): the cathedral's candles were eighty draws of four corners each.
- **The notes, the flames, the gauge and the words share draws** whatever order they come in (`gc_quads`): a batch has up to 32 pictures, and pieces laid over what's there and pieces added to it together. The multiplier's ten lamps alone were twenty draws.
- The venue from a fixed place: the cathedral 216 draws to 15, the ballpark 206 to 30, Tesla's Coil 178 to 35, the harbor 109 to 18. Whole frames: about 320 to 74 in the cathedral. The pictures are the same: 18 stages, 39 pictures of the menus and nine songs held against the PC's own way (`tools/ps5/same.sh`).
- The console tries all of it as the game starts (`many_seen`), and whatever doesn't come out as it should there is done the old way. To compare: `GHV_NOVJOIN=1`, `GHV_NOVSOUP=1`, `GHV_ONEQUADS=1`, `GHV_NOMANY=1`; `GHV_FLUSHLOG=N` says how many draws the venue, the crowd and the band take.
- Everywhere else nothing's different.

## 2027-01-01 (12) — The picture on the sound, and the show looked at again
- **The highway is drawn for when it's seen** (`plat_picture_lag_ms`, `game_picture_lead_ms`): a frame is on the screen's strike line about two frames after it was begun - 31 ms at 60 Hz - and the notes were drawn for when it was begun, so the picture came after the sound it goes with ("something about
  note speed or highway camera feels off"). Video offset is "Auto" where it was 0, and says how much; one that was calibrated stays. The road's own shape, its length, its speed and where a note stands at its moment were measured against Guitar Hero 3's: they're the same. Not on the Vita, a phone or the web, which
  keep what they had. `GHV_PICLAG=ms` sets it in a test.
- **Guitar Hero 3's note speed is the default** (it goes by the difficulty): for a new player, and once for whoever had the old default or what the first start gave them (`speed_gh3`). Any other was somebody's choice and stays.
- **Gloss that's a lamp, not a fog**: lacquer mirrors six thin lights instead of two broad bands (a whole guitar top went grey as one crossed it), its picture's drawn at the size it's seen, less of it head on, and leather has a third of what it had. Chrome's base is lighter, for a hall that isn't black.
- **Contact shadows on everybody** (`ao.inc`): under a chin, in an armpit, behind a guitar, between the thighs. Worked out once as they load, 10 to 18 ms each, and nothing in a frame. `GHV_NOAO=1`: none. Not on the Vita.
- **The crowd in the light**: the show's own shafts light whoever they come down on (`shafts_find`); a quiet look no longer leaves a full hall black; and from the back of a hall they're people with shoulders and hair, where they were a floor of thin orange outlines. Not where the crowd's pictures (the Vita, phones, the web).
- **Cameras**: a shot is scored by how much of it is bare boards, and by a guitar's neck across its player's face, so the ones that are nothing else are left for a better one. The fret hand's two shots are from under the neck, and back along it from the headstock with the face over it (one looked straight
  down: a hand, and a picture of the floor). A head that leaves the picture is gone after sooner. And the big screen's picture no longer leaves its own lens behind for whoever asks about the main one: in every venue with a screen, shots were judged by what that one saw.
  Over six songs: somebody's face to be seen 75% of the time for 64%, more than half the picture floor 2.9% for 4.5%. `GHV_SEELOG=1` measures it.

## 2027-01-01 (11) — A song's speed is that song's
- **L and R on a song's screen change the speed of that song, and no other** (`song_speed_mine`). They changed every song from then on, they're the buttons that jump through the list one screen before, and on a controller they're frets: a whole evening at 105%, a small line at the foot of a panel all there was
  to say so. The Options' Song speed is for all of them, as ever. One left on from before is taken off, once, and said (`speed_set`).
- A speed that isn't the song's own is written large enough to be seen.

## 2027-01-01 (10) — Floors that mirror
- **The stage's floor mirrors the band and the lamps** (`mirror_picture`, `band3d_mirror`): World Tour's floors are as matt as chalk, and a stage is lacquered, wet or steel. Each of them's drawn a second time, soft, as the lens sees them under the boards, into a picture of the
  floor like the shadows'; the lamps are streaks of their colour drawn out toward the lens. How much of it is the place's own (`floor_shine`: most in New York and for Tool, next to none on the hotel's carpet, none in the studios), and more the lower it's looked along.
  Only the largest pieces of a body, and only whoever's patch of floor is in the picture: 6 draws a frame more on average (48 as first made). First to go when frames run long. Not on the Vita, a phone or the web. `GHV_MIRROR=0`: as before.

## 2027-01-01 (9) — Instruments: straps, real metal, strings that ring
- **Every guitar and bass has a strap** (`strap.inc`). The games never gave them one. It's fitted to whoever wears it as they load: their body's cut along the line from the shoulder to where the strap's buttoned on, and the tightest way round that cut is where it lies (`strap_make`);
  from then on it's bound to the cloth under it, and its ends go to the guitar and sag as that's drawn in (`strap_hang`). Ten designs, by who it is. All 51 guitarists and bassists looked at, front and back. `GHV_NOSTRAP=1`: none.
- **The hardware's metal** (`metal_find`): tuners, bridges, saddles, switches and plates are told from the paint by World Tour's own pictures for them, and show the hall in their own metal: chrome, gold, copper, black nickel, a purple that matches. Pickups and numbered knobs stay plastic.
  `GHV_OLDKIT=1`: as before.
- **Two colours on everybody** (`Band3DDraw.lamp`): each side's edges, and what leather, lacquer and metal mirror from there, are in that side's own lamp's colour, and wider. The two lamps behind them were added up into one pale outline. `GHV_ONERIM=1`: as before.
  `GHV_LAMPS="r g b r g b"` gives the two sides any colours, to look at it.
- **A struck string rings** (`strings_ring`): which ones, by the frets; as long as the note's held.
- **No knee through a bass** (`hug_init`): the instrument was kept off their belly and hips, not their thighs, and it moves out of the way at once.
- **A small timing window says what it cost** (`window_ask`): when a song on Strict, Pro or GH3 Precision had a good many missed notes whose own fret came just outside it and inside Guitar Hero 3's own, the results say how many and offer that one. Asked once: "Keep mine" is kept.
- **A replay always ends** (`replay_out`): one whose last frame was a hair before its song's end stood still on it for good. `test/replay_end.sh`, in every release's test from now on, watches two to their end.

## 2027-01-01 (8) — The band in the room's light, a chrome kit, a clean board
- **The band takes the stage's light**: the front light is part its colour (`key_white` 0.45 for 0.92), they get darker and brighter with the lamps (0.52 to 1.5 of their usual for 0.75 to 1.25), and the second light from the side is stronger (`side_k`). Under 0.92 of white
  they stood in daylight whatever the stage did. `GHV_KEYWHITE=0.92 GHV_REL="0.75 1.25 0.5"`: as before, but for the side.
- **The drum kit's hardware is chrome** (`kit_metal`): stands, hoops and lugs show the hall and none of their own paint, which was white with a shine added on. The cymbals and the shells shine more. `GHV_OLDKIT=1`: as before.
- **The board's own light is turned down** (1332's): the flash that ran up the lane from a hit is gone, and the glow under the fire and the notes is less. Over a fast run it turned the flames white and hid the next notes. The beat's line no longer lights at the strikeline.
- **The timing window "GH3 Precision" says it's half**: 50 ms where Guitar Hero 3's own is 100.

## 2027-01-01 (7) — Their moment at the end
- **The last chord rung out, the board and the meters go down out of the picture** (`bow_on`) and the stage is the band's: their last pose, the fire, the paper, and then from behind them, out over the floor (`bow_eye`). Five seconds, less of it after a song that went badly, and any
  button ends it. All of that went on behind the highway, and the results were there a second and a half after the last note. Alone on a device and not against anybody; not in practice, Arcade or a replay. `GHV_NOBOW=1`: as before.

## 2027-01-01 (6) — A pit, and clothes that swing
- **A circle pit** (`pit_now`; on computers and the PS5, where the crowd's people and not pictures): in a loud chorus of a fast song, with the floor won over, a ring opens in the thick of it and they run round it, and close it again after. `GHV_PIT=1` all the time, `0` none.
- **What they wear that hangs has a weight to it** (`cloth_swing`): Izzy's wrap, straps and tails lag behind the body and swing past it, as the hair does, and hardly in towards the legs. Zakk's kilt is his legs' skin and can't. `GHV_STIFFCLOTH=1`: as before.

## 2027-01-01 (5) — Lasers
- **Lasers over the crowd in the venues in three dimensions** (`ambient_lasers`), in a chorus that's going well and in Star Power: two heads on the truss, nine beams each, in the show's purest colour, another figure every bar (a fan that sweeps, one that opens and shuts, a
  sheet that rises and falls, all of it crossed), brighter on the beat. Only the flat stages of old had any. Softer with flashes turned down, none with them off or with the light effects off. `GHV_LASERS=2` all the time, `0` none.

## 2027-01-01 (4) — Light on the board
- **The notes' colours are on the lacquer under them**, more as they come near, and **a hit lights the board** as brightly as the fire over it, with a soft flash that runs up its lane (`fx_board_light`): it was half of that and gone in a tenth of a second, and the board under a
  burst of flame as dark as ever. Beat lines light as they come to the strikeline. Off with the light effects, as the lamps on it are. `GHV_OLDBOARD=1`: as before.

## 2027-01-01 (3) — Guitar Hero 3's speed, as its own scripts have it; chords on buttons
- **Note speed "Guitar Hero 3" is Guitar Hero 3's**: a note's 1.5 s on its way on Expert, 1.75 on Hard, 2 on Medium and 2.5 on Easy. It was 1.11, 1.29, 1.5 and 2.33, a third too fast: `scroll_time` over `game_speed`, where its highway runs at `scroll_time` less `destroy_time`
  (setup_highway, read from the game's own disc). Against the perspective its scripts make (generate_pos_table) ours has a note within a few lines of theirs all through its last second. And notes at that speed are whole nearly to the far end, as there.
- **Chords played without a strum** (`frets_down`): a fret let go of 80 ms ago at the most is still down for the chord being finished. Red and yellow and then yellow and blue a tenth of a second after is R+Y and B, the finger on its way off the yellow: ten of twenty-four such
  were missed in a run of Breed with every key pressed in time. **A note's own keys inside its window are never a stray press** (`own_late`): a chord could count as its first fingers came down and the rest of them break the streak. That run, its presses as they were, judged
  again by the Guitar Hero 3 window: 760 of 941 notes as it was played (on GH3 Precision), 885 now. Replays from before this are judged as they were.

## 2027-01-01 (2) — Sticks twirled
- **Drummers twirl a stick** (`Band3DStick.spin`): where a hand has most of a second and nothing to hit in it, now and then it's lifted clear of the kit and the stick goes round in it, once or as many times as there's room for, and it's still again a fifth of a second before
  the stroke. One in five seconds at the most. `GHV_TWIRL=100` all it can, `0` none.

## 2027-01-01 — Hair that swings, and somebody over their heads
- **The band's hair has a weight to it** (`hair_swing`): left behind as the head goes, past it as it stops, hanging straight down from a head that's bowed. It rode on the head, stiff as a helmet, since World Tour's own hair moves (another performer's) broke the strands; each of
  its corners is on both the head and a hair bone, so a turn of those bends it with no seam. `GHV_STIFFHAIR=1`: as before.
- **Crowd surfers** (on computers, where the crowd's people and not pictures): with the night going well somebody's lifted up every 56 beats, carried to the front on their back over some thirty beats and set down, and whoever they pass over reaches up for them. Where there's a
  way through the thick of the floor for it (`ways_find`). `GHV_SURF=1` one every time, `0` nobody; `GHV_SURFCAM="yaw pitch dist"` watches them.

## 2026-12-31 (night, 10) — Happy New Year
- **Fireworks on New Year's Eve and New Year's Day** (by the device's own clock), all song long, over every stage that's under the sky. `GHV_NEWYEAR=1` or `0`: it is, it isn't.
- **The castle's bonfire throws sparks** over the walls, and **pale lights wander over the crowd** in the goth club and, green, in the Bone Church (`wisps`).
- **The air's effects were drawn through Star Power where they'd been let go of** to keep a slow device's frames (since 1323: a pair of braces left out).

## 2026-12-31 (night, 9) — Six quiet stages come alive, and drones
- **Six of World Tour's stages had nothing going on but dust** (src/ambient.c). The House of Blues: a mirror ball turning in the smoke, its beams through the room. The record store: flyers coming down over the crowd, and a record sent over their heads like a frisbee every
  seven seconds. The frat house: balls over the crowd, a party's haze. The hotel's tiki bar: sparks and smoke off its torches. The studios: smoke under the lamps and moths round them.
- **The sci-fi stage has drones on patrol** over the crowd: rotors, a searchlight over the heads, a red light that blinks.

## 2026-12-31 (night, 8) — Nobody in the lens; white teeth
- **Somebody who walks up to the lens in the middle of a shot of somebody else fades out** (from 1.15 m, gone at 0.80): who's in the way was settled when a shot began, and a singer who danced into it was a hem and a few links of chain in mid air, looked out through. Four
  times in half a minute of Misery Business. `GHV_NOLENSFADE=1`: as before; `GHV_CAMLOG=1` says who and when.
- **Teeth and eyes are lit as the skin round them** (`PartMat.face`): with the clothes' share of the show's colour, a singer's teeth were green under a green one.
- The PS5's own release: GitHub's machine has llvm-objdump now, the download has the bakes in it, and it isn't put out with anything missing that the last one had (`tools/ps5/whole.py`): the console updates itself from it.

## 2026-12-31 (night, 7) — A white spot, coloured shadows; wider strums; bare fingerboards
- **The front light is a follow spot**, near white (`key_white`): the show's colour was in it, twice, and a grey striped jumper under a green show was one flat green, skin mud. It's in their shadows and on their edges, where it was already. `GHV_KEYWHITE=0`: as before.
- **The fingerboard's bare wood** (`gloss_neck`): all of the guitar mirrored the hall, and the neck was a gold bar with no frets on it. The neck's back is satin. And **a white guitar keeps its paint**: the shine goes on as much as there's room for (`BLEND_SCREEN`), where it was
  added on, and burnt out.
- **Chords are swung wider** (`swing_to`): 12 cm of it and 14 for three notes, where all were 9; a single note 4.6 for 3.6. Every note's still struck when it was.
- **The shine takes half the time**: its sums four at a time (`gloss_corners`), and clothes' only on somebody a quarter of the picture tall or more. It was 0.15 to 0.30 ms a member, 0.09 to 0.18 now (this PC, 1080p).
- **The jumpscare's five times rarer**: about one song in two hundred, where it was one in forty.

## 2026-12-31 (night, 6) — Leather
- **Leather, vinyl and polished boots mirror the hall too** (`cloth_gloss`; not on the Vita), softer than the guitars: World Tour's own materials say which they are (a shine's power of 20 on boots and buckles, about 10 on a leather jacket, 5 on denim, which stays as it
  was). Clothes bend, so which way they face is made from the pose itself. `GHV_WET=0`: as before.
- The PS5's own release: the packer's box sees Ubuntu's `/etc/alternatives`, where its clang++ is.

## 2026-12-31 (night, 5) — Nobody plays ball with a band that's dying
- **A crowd that's turned on the band has put its beach balls away** (`ambient_mood`): they went on from hand to hand over people who were booing. And a third of them shout at the stage then, where one in seven did.

## 2026-12-31 (night, 4) — The drummer's in it
- **The drummer grooves with the band**: off the stool from side to side with the beat, the shoulders round over two of them, a harder nod, all of it more in a chorus and in Star Power. The guitars had had a lean of their own for a while and the drummer only arms
  and a small nod: filmed side by side, the one member who sat still. The sticks are aimed after the lean and land where they did (`GHV_STICKLOG`).

## 2026-12-31 (night, 3) — The kit and the mic shine too
- **The drums, the cymbals and the singer's mic and stand mirror the hall as the guitars do** (`band_gloss`): bronze on the cymbals, which swing with it, a lacquer's share on the shells, next to none on the skins. How a piece is turned is read off three of its own
  corners in the pose, so it goes for anything on a bone of its own.

## 2026-12-31 (night, 2) — Guitars that shine; a replay that's the run
- **The guitars and basses mirror the hall** (`guitar_gloss`; not on the Vita): lacquer and chrome with the lights sliding over them as they move, which is what made Guitar Hero 3's look so good. The light here is worked out a corner at a time and multiplied
  by the picture, one way for a shirt and a guitar. Now everything that's on the guitar's bone is drawn a second time, added on, out of a picture of a dark hall with its lamps (a sphere map), more of it the flatter it's looked along. Their tops are flat in
  the models and a flat mirror is a veil and not a shine, so the corners face a little further out the further they are from the body's middle. One more draw a guitar. `GHV_GLOSS=0`: as before.
- **A replay of a run with a strum came out some thousands off it**, more or less: it kept the lanes and judged them over again, and now and then that was another note's strum or a stray press. It says what was struck now (`RF_STRUCK`, `struck_again`), and
  whether there was a strum at all (`RF_GUITAR`). Nine runs, tidy and wild, replayed to the point. What another device sees of you goes the same way.

## 2026-12-31 (night) — A crowd that's in the room
- **The crowd was 15 to 19 dB under the music**, measured at the Crowd volume the game comes with: nobody heard it. It's about 7 under when you play well and 6 when you don't (`house_k`, a loudness for each mood), and one mood slides into the next (`house_tick`).
- **It turns on you, and comes back**: boos as the meter goes into the red and more of them, louder, the nearer it is to empty; a cheer as it goes into the green, applause when you've won them back from the red. A long streak has them louder, and losing one
  takes the air out of the place for a moment. The mood has a way back that's further than the way there, so a meter on the line doesn't flap.
- **Note speed: Guitar Hero 3**, after 10: a note's seen as long before its time as there (Easy 2.33 s, Medium 1.5, Hard 1.29, Expert 1.11), whatever the highway's length. For comparison, 10 is 0.92 s and 7 is 1.15 on a normal highway.

## 2026-12-31 (later) — The wrong note is heard
- **Wrong notes clank** by Guitar Hero 3's rules (`clank`): the files peak at a quarter of full scale and were played at a quarter to half their volume. And **a note missed on buttons** has the sound too: the clank was a wrong strum's only, so without a strum a
  miss was silent. One at a time, 0.2 s apart. Wrong note sounds off turns it off as before.

- **The purple bar had no button** for a controller with Cross on a fret and Down on the strum, played without strumming (a PS5's, set up in Controllers): the strum's buttons are the open note's there now.

## 2026-12-31 — The guitar and the bass by Guitar Hero 3's own rules
- **An overstrum never counted**, with any timing window: when the strum was made was cleared just before it was compared (`strum_presses`). Seventeen and twenty-one stray strums in two songs cost nothing and left a full combo; each costs now.
- **With the Guitar Hero 3 timing window (the default)** the rest is its own as well, for guitar and bass (`gh3_rules`; drums, the mic, Arcade, the Press engine and the other windows are as they were):
  - **Strums** (`gh3_strum`): one that fits nothing waits 34 ms for the fingers and lapses free; the frets held 25 ms ago still count; a chord wants its own frets; strumming again while one waits, or with no note in reach, is an overstrum. It costs what
    a miss does, ends a long note and mutes the part till the next hit. A strum on a hammer-on just played is let off.
  - **The rock meter** by difficulty, a note hit and a note missed: on Expert it fills a third as fast as it did, and a miss takes half as much.
  - **Star Power** doesn't fill while it's being spent, pays five notes' worth a note on Expert, and lifts nothing just by starting.
  - **Streaks** are called at 50 and then every 100.
  - **Spamming**: a tremolo (the same frets again and again, closer than 0.12 s) no longer plays along: every note is its own stroke and costs what any note does, and strumming along past it is an overstrum. On buttons a press and its letting go are
    two strokes, as a strum goes down and up (`lift_stroke`), so one thumb can still keep up. A touch screen keeps the tremolo lanes, and so do the other timing windows. **Options > Fast repeated notes** turns it off (Keep hitting).
- **Star Power's echo** on the player's own part, half a beat behind it (`audio_stem_echo`; not on the Vita). `test/star_echo.c`.
- **Timing window: GH3 Precision**, half of Guitar Hero 3's.
- Overstrums are in replays and in what another device is sent (`RF_STRAY`). A replay from before this keeps the meter it was played on.
- Scores and stars are worked out as before, so the old ones still compare.
- Tests: `GHV_STRAY=n` (with `GHV_HUMAN`: a strum at nothing after every nth note with room for it), `GHV_REPLAY=file`, `GHV_TWOSTROKE=2` (4: half the strokes needed).

## 2026-12-26 (morning) — The camera's cuts without a stutter; a look of the game's own; a smoke test that fits the machine it runs on
- **Small stutters when the camera cut to somebody close, on a computer** (7 ms a frame and more, up to five frames in a row, once for each of the band): their soft edges (hair, lashes) were drawn with the places out of the graphics card's
  buffers and the texture's out of main memory, so the driver took all five pose buffers of theirs back out of the card to read them itself, in the middle of the song. Everything's in buffers now (`gfx_mesh_vbo_at`'s `uv_first`). In 18 seconds of
  Bodysnatchers at 240 a second: twelve frames over 3.5 ms before, none now. A PS5's, a phone's and a Vita's driver copied those same things again at every draw.
- **Two poses in one body at a cut**: only a pose that was asked for was waited for, and one that a worker had under way was called nobody's; worker and main thread wrote the same buffer at once, and whichever was done last was shown (src/band3d.c, `pose_mine`).
- **"Asleep for thirty millionths of a second" was a thousandth or two** on every device but the Vita (`plat_sleep_us` went by SDL's whole milliseconds), and the workers looked a thousand times a second whether there was a pose to make. They're woken for it now.
- **A picture that's opaque from edge to edge has no soft edges** (`soft_settle`): shirts, belts and boots were drawn two or three times over for nothing to be seen. A rocker in a close shot: 56 draws before, about 40 now.
- **The venue's big screen** is filmed sixty times a second at most on a computer (it was drawn anew in every frame, 240 times a second), and thirty on a PS5, as on phones: 15% of the processor's time in a venue that has one.
- **What was said in a song's lobby was shown to nobody**: no network for a phone to join by, no instrument for Arcade to be made of, and a song whose files are damaged simply didn't start. The messages are on that screen now, and a song that
  won't start says so. On a phone held upright a long one was past the screen's edge: it takes two lines.
- **English left in the other five languages**: every drawback of the Tour's pedals ("it runs out 20% sooner": written with two % in the sources, looked up with one), and Band Member and Modifiers in Classic's menus, which had a line in capitals only.
  `tools/lang.py --missing` finds the second kind now.
- "Aperte Z on every click you hear": the calibration's two lines were put together from a piece nobody translated. With `GHV_LANGLOG=1` the log has a line's untranslated pieces too ("nolang in a line").
- Classic's title has the player's guitarist and the crowd's hands as well, and on a screen wider than 16:9 its menu's lights and shade go to the edge instead of stopping on a straight line.
- `freezes.txt` no longer calls somebody on a big screen nobody's looking at frozen (Bodysnatchers, 26 Dec, three times 0.27 s).
- **A look of its own**: STAGE DIVE in neon (tools/mklogo.py, tools/mkart.py), and a title that's the game itself: a stage, the player's own guitarist, the crowd's hands, the sign.
- **The release's smoke test was too slow for GitHub's machine**, which has no graphics chip: the last two builds came out nowhere. One song has the whole show now, the others only the highway, two at a time. On a PC it has a release's art under the
  tree's own (`tools/dev/full_assets.sh`): the big screen's check failed here for want of it.
- **PS5: a rocker in one or two draws instead of twenty** (gl_core.c's `gc_many`). The console's driver takes 33 millionths of a second a draw, whatever's in it: up to 32 pictures are bound at once now, and each corner says which is its own. The band
  was 30 to 44 draws of a frame and is 3 to 5; the frame's 197 are 135, about 2 ms. The same picture, to the pixel (tools/ps5/many.sh, against `GHV_NOMANY=1`). What the driver says it can do is tried first, on 32 little squares read back: where it doesn't, a
  picture a draw as before (the log says which).
- `tools/dev/slow.sh`: what the slow frames of a song were busy with, who called whom.
- **The PS5's sender compares what's in the files, not how big they are** (`.sums`, on the console): a picture drawn anew as large as the old one was taken for it, and 1303 arrived with 1301's logo. The home screen's own copies of the title's pictures
  are renewed as well. `tools/ps5/send_test.sh`.

## 2026-12-26 (night, 3) — The PS5 version keeps to its own folder as it starts
- 1299 took the console down as it was opened, twice (14.40); why isn't known yet. New since the version that ran: it wrote on the external drive at every start, once the folder was there. Only with `data/use_drive.txt` now, and never again after a
  start that didn't get anywhere. `starting.txt` is on the disk before anything's tried, and the driver's kept programs are each build's own (none after such a start).

## 2026-12-26 (night, 2) — A phone as a controller; the kick on a controller
- **Use a phone**, GET READY's last row (a PC and the PS5; not the Vita, a phone or a browser): the game serves a page on the home network (src/phone.c, `tools/phone_page.html`), the card shows its address as a QR code, and up to three phones
  that open it are players. In plat_sdl.c they're read beside the controllers, a seat each (`phone_seat`), not as SDL's virtual joysticks: nothing to rebuild for the PS5, no triggers to have a rest. A phone that opens the song itself is player 1.
- Its page has a face for each: a menu's buttons, five frets, Arcade 4-Lane's four, a kit's pads in their own colours with a bar for the kick (`game_player_lanes`, `phone_lanes`).
- A finger lifted and put down again in one packet of the network is let go for a frame, then pressed (`phone_bits`): said as held all along, the second of two quick notes was never played.
- **No button of a controller's played the drums' kick** (Cross was Star Power there, the hint said "R or X", and a Vita's D-pad stood under the pads): Cross kicks, Select or both cymbals are Star Power, and the shoulders' names are under the pads.
- On a PS5 the keyboard it hasn't got no longer takes player 2's seat.

## 2026-12-26 (night) — The PS5 version downloads songs onto an external drive
- **New songs go on the drive** when there's one with the game's folder on it (`tools/ps5/send.py HOST drive` makes it), and both places are played from: `songs_dir`, `songs_dir_other` (src/songs.c), `find_drive` (tools/ps5/title.c),
  Options > Library > New songs go on. The free space shown is that drive's. No other device has a second place, and nothing's changed there.
- A chart that's there already is brought up to date where it is, on whichever drive (`other_root`, src/songconv.c), and another chart of the same song gets a name neither place has: scores go by the folder's name.

## 2026-12-25 (night, 8) — Notes gone on a big screen; a pad in the search; what kept the PS5 version slow
- **No notes, no cups, on any computer with a window of 900 lines or more, and the PS5** (v1286 to v1291, and since the morning): the sharp sheet of them (src/res.c, `res_crisp`) was made from a picture nobody had named, so an empty one was
  put in their place as soon as it was ready: after some seconds in the menus. Every test went straight into a song, before that. Named now, and the small ones stay where it can't be read. The log says which: "notes and cups: ...".
- **The search, and anything else with a keyboard on the screen, took nothing from a controller**, not even Cancel: with words being typed the pads weren't read (src/plat_sdl.c). The tests' `press` lines go past that code; `vpad` ones
  (`GHV_VPADS=1`) are a controller's.
- **Phones had neither 1289 nor 1291**: the picture the game starts with was there for one way of holding a phone and the other, and none for the rest, which Android's own check of a package stops. `tools/check_ports.sh` looks for that.
- **The PS5 version's speed** (17 to 22 ms a frame, the effects going off and on; the card itself never the one waited for). `gc_meter` (src/gl_core.c) has the log say where the driver's time goes, and `data/test.txt` takes the driver's own
  switches (`PS5_DRAW_PROFILE_LOG=1`). Two things were the processor's that needn't be:
  - its driver wipes a depth buffer by hand, once the card's done with everything that uses it: 1.45 ms at 1080p, three times a frame. `gcClear`: one triangle, as far away as there is, instead.
  - the graphics programs it compiles as they're first needed, seventy of them, are kept from one start to the next (`PS5_SHADER_CACHE_DIR`, in `data/tmp/shaders`): a stutter each, in every evening's first song.
  - told to wait for the refresh, it has the processor stand still at each frame's end till the card's done; it shows a picture at the refresh whatever it's told, so it isn't told (`plat_vsync`).
- **The PS5's pad**: tilted or shaken it's Star Power (`ps5_pad_motion`, tools/ps5/title.c: SDL's driver for it has no motion). Its buttons go by their names (L1, R1, OPTIONS, TOUCH PAD: there's no Select a game hears of). Options > Graphics
  > Picture says it waits for the game to be opened again.

## 2026-12-25 (night, 7) — The PS5 version on a PS5
- **It ran the first time it was started on one** (a 14.40 console): 1440p, their own language, settings, scores and controller, its data folder its own to write in. It said "songs: 0", with 606 in the folder: the C library's `opendir` is
  refused inside a title. Folders are listed with the kernel's own call now, and from a list sent along (`.tree`) where that's refused too (`__wrap_opendir`, tools/ps5/title.c). Which one it was is in its log.
- **The console went off by itself** a minute after a new program was sent to it, the game perhaps still open. By elimination it was two helpers in the console's own auto-start that had nothing to do with the game (it's been steady since they were taken out of it), but a title's files aren't to be changed while it's open: `send.py app` doesn't
  send anything unless the title's sandbox is gone, and the PS5 version doesn't put updates in by itself any more (src/update.c) until something outside it does, once it's closed. No update was ever published for it.
  `send.py HOST check build/ps5/PPSA99477` reads every file back.
- `tools/ps5/send.py HOST see OUT.ppm`: a picture of the game's screen, over the network, while it runs. `list`: what's in its data folders, told again.
- The pictures behind the icon drawn over (`tools/mkart.py`): the crowd is people, each with an outline of their own; the light falls off in rings with rays in it, not in petals; the guitarist's head sits on their shoulders.

## 2026-12-25 (night, 6) — An icon worth tapping, and what's behind it
- **One picture for every device** (`tools/mkart.py`): a guitarist in mid-leap over a crowd with its hands up, the stage's lights behind. Drawn by the script from capsules and light; the only thing taken from anywhere is the game's own
  lettering (assets/logo.png), so it can be in this repository and in every release. The icon was three dim lamps on dark red with a STAGE DIVE that hadn't been the game's since its fire letters.
- **The Vita**: the bubble, drawn in from the round cut. The screen behind it: the start card used to lie over half of the name; it's on the right now (`psmobile`), the leap and the name on the left. And one for the time it takes to load
  (`pic0.png`; it was black). Pictures of 256 colours, dithered: they were contour lines.
- **Phones**: a layered icon (Android had put the old one on a plate of its own), one for themed icons, the same dark behind it as the app opens, and the picture over the black till the game has drawn something (`gameShown`).
- **The PS5**: its icon, and both of its backgrounds from here too (`mkart.py home`, `picture`): the first ones were photographs of the game, World Tour's stage in them, and could be in no release.

## 2026-12-25 (night, 5) — The PS5 version: songs and scores wherever its folder is
- Where a console lets a title read its own folder and not write it, the game's data is in the title's own storage (`/download0`). It plays the songs sent to `data/songs` from there all the same (`GHV_MORE_SONGS`, src/songs.c), and
  brings the player's scores, settings, career and ghosts over on its first start (`bring_mine`, tools/ps5/title.c). Neither was looked for before.
- The title's package, made for the first time: its version is written as the console's own are (`01.001.289`; it was `1.001.289`), and `setup.sh packer` goes on when the start-up code has the patch it needs in it already. Its program's
  header and runtime are the same as those of titles that run there.
- `tools/ps5/send.py`: `mine`, a player's own from another computer; a song that was cut off is finished the next time. A connection that dropped used to end its worker without a word, and "sent" was said of what wasn't.

## 2026-12-25 (night, 4) — The women's fret hands hold the neck
- **The palm has a step of its own** (`fret_palm` in src/band3d.c), after everything that moves the arm or the instrument and before the fingers are put on the strings. Its knuckles go along the neck's edge, as far out and as high as suits
  fingers as long as theirs; where the arm doesn't reach the chart's place, the hand is further down the neck and not short of it. Everyone's wrist went to one place, and an arm too short for that left the hand hanging on the way to the
  shoulder, 3 cm to the side: the women on a bass had their knuckles over the strings 30 to 35% of the time and their fingers in the air (`fret_fit` lets go of a hand that isn't by the neck), on a guitar 4 to 7%; the men 0 to 4%.
  All 26, on both: 0. Shirley's palm is a centimetre longer than the other women's, and her hand stood off the board by as much, always.
- The hand keeps to its line on the neck within 3 mm (it was up to 4 cm), and slides along it half as fast as they sway.
- **The thumb** ends at the neck's far edge, the rest of it along the neck to the headstock: it stood straight up past it. **A finger that isn't playing** is lifted by its own length (2.1 cm was a third of a woman's), and half that when
  nothing's played: the hand rests on the neck.
- `tools/dev/hands.sh`: any rockers' fret hands, close, on a guitar and a bass, six moments of a song each, and how often they're off the neck. No other test here sees a hand.
- **The Vita's Updater finds the game** under either of its names (src/updater_main.c): GHVX00001, or GHVT00001 on a Vita that has had it since before 25 November. It knew the first only: put on again on one of those, it would have made a
  second folder that nothing starts, and the game would have stayed as it was. The game says which it is as well. Tried on the emulated Vita, from GitHub, 1283 to 1285, the program the release's to the byte each time: the old name with the
  Updater of that time and with this one, the new name with the published Updater and with this one.

## 2026-12-25 (night, 3) — A Vita's first songs load faster; the PS5 version
- **A picture made ready for the Vita** (its colours, its smaller sizes, packed for the GPU) is shared out between its cores, a few rows at a time (`crew_rows` in src/gfx.c), and written to the card by another core in one piece while the
  loading goes on (`keep_put`): it was one core's, and waited for the card a kilobyte at a time. The emulated Vita with a card as slow as an SD2Vita, a first song from nothing: 18.0 -> 15.2 s, twice each. The same pictures to the byte.
- **All of them made beforehand** (`tools/ready_tex.py`, `bakefs_ready` in src/bakefs.c): 1,340 pictures and what each rocker's and venue's loading reads, 71 MB, looked for in the data folder and in the package. The same first song: 7.5 s,
  and 5.0 instead of 6.7 the next time. It is in no release: 71 MB more would send every Vita the whole game again (an update over 60 MB isn't made), and it's World Tour's art once more. A card that has `ready_tex.bin` in ux0:data/ghvita uses it.
- A thread of the game's own on the Vita could crash waiting for another (pthread keeps something for each thread it makes, and ours weren't: `thread_waits` in src/plat_vita.c). Found by the new helpers; the song's sound had the same wait.
- **The PS5 version** (tools/ps5, its README says how it's put together): the PC's game, whole, for a console that runs homebrew.
  - `src/gl_core.c`: the PC's drawing on OpenGL's core profile. Held against the PC's own way, picture by picture (tools/ps5/same.sh, many.sh): the menus are the same to 2 of 255; songs in five venues, Star Power, Cardboard, the picture at
    half and three quarters differ less than two runs of the PC's own do.
  - Options > Graphics > Picture there: 1080p, 1440p or 4K, 60 or 120 a second. A start that doesn't get anywhere has the next one in 1080p.
  - It updates itself, as the others do: every file checked, moved in, all of them put back if one won't go (tools/ps5/update_test.sh: a good update, a damaged one, one that can't be put in).
- Checked on the way: 1283 to 1285 on the emulated Vita, from GitHub, by the Updater as it's published: the program on the card is 1285's to the byte.

## 2026-12-25 (night, 2) — The release that build 1284 never was
- **v1284 didn't come out**: `src/vita_math.h` was put before every file of the Vita's build, the little updater's too, whose own `logf` (a line in the log) isn't the C library's (a logarithm). It's put before the game's only, and the
  updater's is called `note` now. What's below is in this build.
- `tools/check_ports.sh` builds everything a release does for the Vita, the game and the updater, wherever there's a VitaSDK, and `tools/local_smoke.sh` begins with it: it had never been tried here but by the game's own name.

## 2026-12-25 (night) — The Vita's GPU poses the band; a Resolution for every device; Cardboard in one piece
- **The band is posed and lit by the Vita's GPU** (`gfx_skin_*` in src/gfx.c, `GPU_SKIN` in src/band3d.c). Its processor did it corner by corner, 12,600 a member: 27 ms of two cores for every frame of 16.7 on a real Vita, both
  full, the sound waiting for them, and 10 ms a member on the main thread at every camera cut. A pose is its bones now, 6 KB. The emulated Vita: 4.6 -> 0.6 ms a pose, the picture 0.8 of 255 apart from the processor's.
  Each Vita looks at that itself, once a start (`gpu_look`: one figure both ways, held against each other): if they differ, the processor goes on as before. The programs are made once a build and kept (tmp/skin.gxp).
- **Its small maths** where they're used instead of calls (src/vita_math.h): 6,600 times a frame the lesser or greater of two numbers, 1,600 `hypotf`, 2,000 sines. As exact as the library's (tools/dev/vita_math_test.c).
- **Resolution** (Options > Graphics) on the Vita, phones, upright ones too, and in browsers: the stage drawn at three quarters or half and laid over the screen, the highway and the HUD at the screen's own. Where frames run long
  the Vita knows now whether its processor or its GPU is short, and draws a smaller stage before letting go of anything else.
- **Cardboard**: nobody's limbs shoot out into spikes on a slow device. Poses a tenth of a second apart or more looked like a seam in the animation every time, and each was the last one thrown on by its own speed, a third of a metre
  further each time (`inertia`). That could happen to the band on a real stage as well, on anything slow enough. On the Vita a card is one layer instead of ten; everywhere only the part of it with somebody on it is laid down.
- The stage only goes dark, the very last step, under about 30 frames a second, or after sixteen frames of over an eighth of a second in a row (it was four).
- A phone or a browser with time to spare has the whole of Star Power's show, not the third of it made for slow ones.
- The log says how much of a frame the main thread worked, and where a song's loading went, part by part.

## 2026-12-25 (evening, 2) — A Vita that didn't start in Portuguese
- **The first start after an update never got past "What's new" in any language but English.** Each of that page's two hundred older lines that has no translation was held against every pattern there is (`made_of`, src/lang.c), cut up at
  every space of it for each thing put in: 42 seconds a page on a fast PC, a quarter of an hour or more on a Vita ("the Vita seems stuck at loading, like forever"). What a pattern asks of a line (how it begins, how it ends, its words in
  their order) is looked at first now: 3 ms for all of them. The same answers for 20,385 lines in five languages. The page stops at the first line there's no translation for.
- **The Vita's crowd** is drawn every frame, at every step: it was every other one when frames ran long, and blinked.
- **Star Power's own show** is there on every device, however far behind: a Vita had let go of it by the second step, and sat at the second to the fourth.
- **Cardboard** no longer goes dark where frames run long: the last step took away the picture and the figures with it.

## 2026-12-25 (evening) — A lighter frame on phones
- **The venue's big screen** (the stage, the band and the crowd drawn once more) is drawn when it's in the picture (`venue3d_feed_seen`): it was every frame of every close-up, with the screen nowhere in it. Out of the picture
  it's kept going a few times a second, and drawn at once as it comes back. On phones and in browsers thirty times a second at most, as a venue's cameras film. A phone's version at AT&T Park: 8.1 -> 6.7 ms of drawing a
  frame, a sixth of it.
- The setup's first song is one that has the difficulty they've just chosen (half of what players make is Expert alone).
- The drummer's legs stay where his feet are as he sways (everybody else's did: `upper_life` asked for 128 bones too).

## 2026-12-25 — Hands that play, faces for the drummers, a full floor; the page updates itself
- **The strokes** (game.c, the strum hand): every note its own, planned by when the next one is. A stroke was "down" unless the last was under 0.28 s before, and the hand went back up 0.24 s after one: with notes
  0.3 s apart (Breaking the Habit, 200 beats a minute) it was still down as the next came, and stood still: 91 of its first 215 notes. Quick ones go down and up, slower ones all down with the hand back over the strings
  between and clear of them (`Band3DDraw.lift`), one after a rest is lifted for. 0 without a stroke now, on guitar and bass.
- The pick hand holds a pick: closed, its fingers together (`pick_hold`). It was a rake over the strings. Zakk's, the skeleton's and the robot's hands hold too: they're of rigid pieces, and no joint was found (`rigid_joint`).
- **Instruments held** (`hold_close`): World Tour's captures hang one where it was on whoever they're of. As they're posed: how far its back is from what's behind it (their front in a hundred places, its outline and back
  in 24 slices), and it and both hands are brought in by that. It was 8 to 12 cm out in front of the women's (18 at times) and of half the bassists', 1 to 6 on the other men.
- The menus' rockers strum, the pick on the strings (their hand went from pose to pose three times a beat, 10 cm out in front).
- **The drummers' faces**: a drummer has 129 bones (the last's his kit) and everything about faces asked for 128: none had a face of his own, eyes that look or lips that go with the jaw, and their teeth hung out of
  their mouths (`faced`). The back teeth aren't drawn (a bar across an open mouth seen from the side) and the front ones are under the lips' shade (`teeth_back`; found by their shape in every head).
- **The crowd.** Nobody was to stand between the lens and "who the shot is on", but the line went to where the lens is aimed (the floor, often), as wide as a door and whatever their height: a straight alley from the lens
  to the stage, 60 to 90 people. It goes to that one's chest now, and only heads and hands that reach it step aside. Their feet are on the ground: every crowd was 13 cm over it (`venue3d_ground`: `venue3d_floor`
  answers a ninth of the way too low). And the floor World Tour left bare, round its own lenses, at the back and past the rows' ends, has people: 1,310 places in 14 venues, found by the game itself
  (`tools/crowd_fill.sh` -> `src/crowd_fill.inc`), the first to be left out where a device draws fewer. PC 517 -> 523 frames a second at AT&T Park, the Vita 16.7 ms a frame as before.
- **The hits' fire** is eaten away from its tips and goes out on its cup (tools/hwfx.py); it came off the cup half way and floated. A held note keeps its own colour and ends in a point (it was a white line as thick as half
  of it, cut off square).
- **The first start**: a page to try the frets on (each lights and burns; with a strum, on the strum), a small highway that's played, a picture on phones held upright too, and a first song to finish with.
- A venue without a picture (Tool) was looked for on the card twice a frame in every menu.
- **The web page updates itself, without a key**: web.yml puts the finished page's files in davirazuk/ghvita's "web" pre-release (`tools/web/page_bundle.py`), and the page's own repository takes them (`tools/web/page_update.yml`,
  there as .github/workflows/update.yml: four times an hour, every file's hash checked, and it waits till the site is up with it).
- The updater's key, public and long dead, is out of the tree and of the packages: updates are asked for as anyone.
- The loading screen's tip is in the game's own letters from the first; the web page's words are in the visitor's language, and its download button is gone 25 seconds in.

## 2026-12-25 — The fire of a hit, for everybody
- The hits' fire (assets/hwfx*, v1270) had never been in a release: assets/ isn't in git but for what's added by hand, a release takes the last one's art, and nobody had it but the PC it was made on. A hit was a white
  square from v1270 to v1274, and nothing in v1275. In git now, with every picture git has put over the last release's when one is built; `tools/check_assets.py` asks before each release whether anything here is in
  neither, and the smoke test begins with it.

## 2026-12-25 — Everything looked at once more: the camera at a cut, Travis, eyes, the words, several players
- **The camera at a cut.** A cut's band is posed once before its shot is aimed, and that pass had already asked for the framing: it was worked out about the last shot's aim, and kept. 46 of 274 cuts (three songs) began
  with whoever they were of up to 300 pixels off their place and slid back for a second or two; every one that put a shot of ours in a World Tour shot's place did. It's framed after it's aimed now (`cine_unframed`):
  0 of 274; framing that moves over 60 pixels in the second after a cut, 15 -> 4 (people walking). A shot tried from their other side had the first side's framing: its own too.
- A leap's room over the head is left till its top, not while they land (`disc_leap_up`).
- **Travis**: his arms and his neck wore stretches of his belly's tattoos. Each corner of him is put in his own picture by where on him it is, as his chest was: a sleeve on each arm, the strip round his neck, collar and
  shoulders with the chest (`travis_place`); and his skin is grown over the flat colour past its pieces' ends (`gfx_load_fill`), which showed as brown strips and a dotted line. Nothing in his files changes.
- **Eyes** go no further than the iris stays between the lids, across and up at once too, and not to what's more than 40 degrees off where the head could get to: they were at their furthest most of the time, all white.
- **The words of World Tour's songs**: 329 of the disc's 25,080 had no note of their very millisecond and were left out ("Hello, I've -ed here for you"; 169 of Do It Again's 265). They go to the nearest note without one
  within 130 ms (`vocal_track`). Songs that are here already are put right once, from the disc's image if it's here (`song_words`: 1.7 s for 45 of them, in the background; no audio read, nothing made again).
- **Several players on one screen**: a streak was written over the player's name and a solo's count into its foot; names have a dark ground; the solo's count is in Stage Tour's own letters there; four players' last rail
  was off the screen's edge (all four a little smaller, as much room at one side as at the other).

## 2026-12-25 — In six languages; a first start that asks; the settings gone over
- **Portuguese (Brazil), Spanish, French, German and Italian** (src/lang.c, src/lang_*.inc, tools/lang.py). Every line stays written in English where it's drawn; `font.c` asks for each as it draws it and gets the
  player's language, so there's no list of texts to keep in step by hand and nothing changes for English (one comparison a line). Lines with something put in them ("%d of %d") are recognized by their shape, what's in
  them is put into the language too, several things on a line each by itself; what's been looked up is kept. Names stay: songs', players', what people write, lyrics (`lang_names`, `lang_hold`, `AS_IS`).
  1,800 lines a language in tools/lang/lines.txt; `python3 tools/lang.py` makes the files and checks every line (what's put in, buttons, letters the fonts haven't), `--missing` says what has none yet. GHV_LANG=pt and
  GHV_LANGLOG=1 for tests. Longer texts are made narrower or smaller before anything is cut. World Tour's fonts have no ã and no õ: they're made of its own a, o and the tilde of its ñ (`font_marks`).
- It's the device's language till another's picked (Options > General > Language); a game from before this one, on a device that isn't in English, asks once. The phone app's notices and the web page's first line too.
- **The first start** (src/setup.inc): language, what's played on, how it looks, how hard, how much of the show, sound and picture in time; one press each, the likely answer chosen already, a small picture of it beside.
  Again from Options > General. A guitar's buttons and the calibration are done on the way. (Tests drive the menus without it; GHV_SETUP=1 there.)
- **The settings**: a General page (language, setup, updates, reset: that one stood at the end of Gameplay); song speed and tap notes with the other modifiers; the count-in with the gameplay. New: Full screen (it was only
  F11), Smooth edges (4x unless told, 2x on big screens, as before; smooth.txt), Microphone where there's more than one, Look for updates, Look for songs again. Gone: Note motion (24 steps a second), one more
  "fps" among them that only made the notes jerk.
- Fixed on the way: an empty box under the calibration on a phone held upright.
- **Eight venues had lost their baked shading** (AT&T Park, the Swamp Shack, the castle, the Bone Church, Strutter's Farm, the House of Blues, Ozzfest, Rock Brigade), and New York's was a quarter wrong: the files
  in assets/venue_shade go by a venue's corners in order, and what makes things in the venues move (24 December) changed those. Worked out again for all seventeen; the smoke test loads every venue now
  (GHV_SHADECHECK=1) and fails if one no longer fits.
- **The web page**: it hadn't been updated since build 1176. The key the web job pushes with was no longer any good, and the job said "nothing changed" and went green; it fails and says why now. The page also
  only got a fixed list of files: the new fire of a hit wasn't on it, and every note hit would have been a white square. `site_sync.py` puts on it whatever the game reads and it hasn't, tells of what's still
  missing, and brings the venues' shading, which the browser never had.
- A picture that isn't there is drawn as nothing, not as a white square, and is in the log once, not every frame.
- AT&T Park's beach ball fades before it's across the whole lens.

## 2026-12-25 — Everybody looked over, move by move; a start, menus and songs that don't wait for the card
Eight whole songs, eight bands, every pose of every rocker written down and measured (before -> now): knees apart 28 times -> 0, hips off by 9 cm at worst -> 4, heads off their neck 12 times -> 0, heads turned
further than a neck goes 8 -> 0, hands inside a body 13 -> 4, jumps from one picture to the next 69 -> 32.
- **Half a turn.** `qfrom_dirs` turned an arm that had to come right round about the upright, whatever way it pointed: for one picture the hand was put upside down of where it goes, a metre off. About something
  square to it now. It's what sets every arm and leg of the captures down.
- **Whoever's left out of a shot goes on with what they do.** Somebody standing in a close shot's way isn't drawn in it; they weren't moved either, so they stood still on the venue's big screen for the length of
  it, and at the next cut stood as they'd been left for two pictures and jumped ("animations freeze sometimes still", "just teleports to the next animation"). They're only not drawn now, and back in the picture
  they're posed as they'd be by then before it's shown (`away`, `band3d_anew`).
- **Nobody in front of a close-up**: who's in the way was told by where they have their marks and only as the shot began: a singer who'd walked off his mark was all there was to be seen of a guitarist's hand. By
  where they and the lens are (`line_past`), and all through it (`line_blocked`: another way of filming it, or them left out).
- Bones between two poses are made straight by as much as they need (`bone_turned`), legs put together again after it, their knees bent the way the pose has them; a neck has an end (`neck_most`); no leap off a
  drum riser that isn't there; the mic's before the mouth of a face that's bowed; the inside of a mouth is dark; an upper lip goes up a little as they sing.
- **Nobody stands on air**: seven of World Tour's moves step up on a floor monitor or jump down off a drum riser, 30 cm of it, for up to eight seconds. No stage here has one where they land: those are left out, of the
  moves chosen for a song and of World Tour's own songs' (`disc_perf_held_high`: both feet up for 0.7 s, and standing).
- **The crowd by the lens** (crowd3d.c, a PC's): the ten nearest are the rockers' whole bodies. They were the far ones, in a quarter of the triangles: mouths that didn't shut, throats with holes, skin through
  their shirts. No frames lost by it (240 capped, about 350 not, as before).
- **A slow card** (test/vita_card.inc: the emulated Vita with a card that costs what an SD2Vita's does; tools/vita_io.py reads what it was doing). With 601 songs: the title after 3.2 s instead of 11.1; a song
  loaded in 3.1 instead of 6.6, 1.9 from GET READY; GET READY open in 0.40 instead of 0.65; the song list never waits for a cover (131 pictures of a scroll did); no hitch at a song's first picture (0.55 s). On a PC a
  song in 0.5 s instead of 0.7. How:
  - what a venue, a rocker or a song's moves read off the card is written down the first time and read ahead by a thread the next (`bakefs_ahead`), from GET READY on; plain files are opened without the C library's
    second look for the folder, 32 KB at a time; small files are kept; folders' lists give sizes and dates without a look at each (folder.h);
  - what's always the same is worked out once (src/made.c, tmp/made.bin: the skin clothes cover, how high a drummer holds his hands, leaps); smaller sizes of pictures are made on another core;
  - songs are looked for while the title's up; covers and the housekeeping (old pictures, missing covers, sizes) wait their turn on other cores; folders that aren't songs are remembered;
  - a song's stems are opened by their two ends and read as they're needed; the menus' rocker and the stage's are one.
  Nothing looks any different: the skin of 98 rockers, the lamps of 21 venues and their shots compared, bit for bit.
- Tests: GHV_POSEDUMP_AT="from to", GHV_NOAHEAD, GHV_NOREADAHEAD, GHV_AHEADLOG, GHV_NOMADE, GHV_STEPS, GHV_LEAPLOG; in the Vita's test build GHV_SLOWCARD, GHV_IOLOG. Two runs of a test are the same now (the clock, and
  moves chosen by a song's folder's name, not where it is).

## 2026-12-25 — The highway's effects
- **What a note does** is made over (src/hitfx.inc), on a sheet of its own drawn by `tools/hwfx.py` (nobody else's art; half the size for a hand-held, a phone, a browser). A hit: a lick of fire out of the cup, two
  films of sixteen pictures by turns and mirrored, each two pictures mixed so it's as smooth as the screen; a glint; a thin edge of light going out over the board; light thrown on the board; sparks in streaks that
  fall back and bounce off it; a flash between the notes of a chord. In Star Power the same fire burns blue. A held note: fire that goes on, a current running down the beam into the cup, sparks all the while, more
  of it with the whammy. The strings shake on their line when they're struck and die away. Two of the stage's lamps shine on the board, wandering. The fire's under the notes: over them it washed out the next one.
- **The cups move** as Guitar Hero's do: the head jumps as a note's hit and sinks back, stands ready with the fret down, and trembles through a held note. Same cups.
- **Sharp notes and cups** on a big screen (src/crisp.c): they're 128 x 64 pictures drawn half as large again; each is made twice as big on a thread of its own while the menus are up, its edges drawn together, and
  put in between songs. The same pictures. A PC's window of 900 lines and more; tests: GHV_NOCRISP, GHV_CRISPWAIT.
- No slower: 240 fps on the PC as before (the ring alone was 40 pieces a hit, it's one now), the Vita 5.8 ms a frame against 5.9.

## 2026-12-25 — Their own bodies and faces; hands; changes at the cut; a crowd that moves as people did; each venue's own Star Power; cameras; the disc's songs once
- **Everybody's own body, and their own face.** World Tour makes its people out of one skeleton: `CAS_Physique` widens, thins and shifts its bones and the face's sliders move the face's. That was in the frames made
  with each model and nowhere else, so from a song's first note to its last - every pose made as it plays - they were all the plain skeleton, and a drummer grew by a fourteenth as he came in. The build is read
  back from the model's own frames as it's loaded (`disc_build_note`: each bone's size, each joint's place, as the disc has them) and put on every live skeleton (`live_build`), a drummer's kit and stool staying
  the size they are; the face comes from the same frames (`own_face_find`); arms keep their thickness (`limb_set`, two ways across). Nothing to import again.
- **Hands.** Two things. There were hardly any close-ups of them (two in five songs): `hands_plan` reads everybody's notes as the song's loaded and gives them to runs, tapping, hard strumming, long notes held, the
  opening riff, solos, somebody alone and drum fills; one every twelve seconds or so. And in them the lens rode on the instrument, so the whole room swung round a guitar nailed to the screen, sixty to a hundred
  pixels twice a second: whoever's hands it is now stays where they were at the cut, swaying a third as much (`still_step`, `still_put`), and the picture stands still.
- What a lens is aimed by is the pose that's on the screen (`kept_bone`, `band3d_take`), not whichever a worker thread had got to. A pose no worker has begun in 60 ms is made on the spot: with a busy computer one of
  the band stood still for as long as that lasted.
- A shot looked over in the middle and kept isn't framed all over again (a hop of the picture). Legs stay on their hips as a leap begins (one speed limit for a whole body); a foot let go of rises over a tenth of a
  second instead of jerking the knee; no head turns further from the chest than a neck goes; World Tour songs' own moments begin and end at their cuts.
- **Nobody melts into their next move.** Everything a singer, a guitarist or a bassist changed to - the harder performance of a chorus and back, another place in it for the words, waiting and coming in
  again, a moment of theirs - was one body mixed into another over a second in the middle of the picture, eleven times in two and a half minutes of a singer ("the singer just teleports to the next
  animation"). Now it's done as the picture cuts, or while they're out of it: `cuts_for_them` asks World Tour's director (`wtcam_want`) for a cut wherever the song has a change in it (known as it loads:
  `hard_make`, the plans, the silences), `show_tick`, `rest_tick` and `perf_cuts` wait for it, and `band_first` poses whoever's changed before the camera's aimed. Over five songs: none in plain view.
  Where nothing ever cuts (one camera on the whole stage) they're mixed as before, where the two are most alike.
- **The crowd's moves are captures** (crowd_takes.inc): stretches of what World Tour's singers and guitarists did that go round by themselves on the beat (off the player's own copy, read as a song loads:
  `disc_move_at`), as stances anybody can do: a fist up every other beat, three claps, four headbangs, two hops, seven grooves, four ways of standing about; one's legs under another's arms, a little more or
  less of it each. They were sines: everybody's hands on top of their heads.
- **Each venue has a Star Power of its own** (starshow.inc): the ballpark rings of colour, the bayou every firefly there is, the castle arrows on fire and its pyre roaring, the Bone Church what comes out of its
  ring, the fair its wheel's spokes in lights and popcorn, the frat house sticks that glow, the goth club petals, Hong Kong a dragon of lanterns and firecrackers, the lab its coil, Amoeba records, the airbase
  searchlights, tracers and three planes, Times Square ticker tape, Ozzfest its front on fire, the House of Blues in blue, the tiki bar a volcano's, the studios the music in bars of light, Tool's a figure
  turning within itself. Star Power begins on a wide shot.
- **Cameras.** Each close shot is looked at as it's cut to, with everybody where they are (`shot_worth`: the head and the hands in the clear of the edges, the highway and the score; whether they look our way), and
  where it's poor every other way of filming them is tried (`shot_doctor`); one that goes bad while it's on is changed too. Over five songs one close shot in six was poor (0.26 of 1 on average) and isn't now
  (0.96). No close-up for a thirtieth of a second. Room for a head at the top of a jump. Three more of the drummer, with him in the middle.
- **Cardboard's cameras** (`card_camera`): it crept in on eight photographs. Every cut's a move now - in on a face, up from the hands to who's playing, along the stage, back from the drummer to all of them - and
  the cards go past what's painted behind them. Close shots in venues that had none (the House of Blues), from nearer or through a longer lens. Its band changes what it does at its cuts too.
- **The disc's songs are imported once.** The bake had a list of one imported song and half of another in it since b0d762e: every update wrote it over the device's own, and all 87 were made again from the first,
  behind the menus, for hours. Those two are never unpacked now and are out of the bake; the songs in the library count as made, a whole image is remembered (disc/songs_whole.txt); a song that comes in no longer
  sends the list to its top; one of them in two folders shows once.
- Tests: GHV_NOCUTS, GHV_NODOCTOR, GHV_SINGLOG (changes, cuts, what each shot's worth), GHV_MOVEDUMP, GHV_STANCEDUMP.

## 2026-12-24 — What lives in a venue's air; a crowd with faces and clothes to its last row
- **src/ambient.c (new)**: each venue has something of its own going on all song long, worked out from the clock (nothing kept, a pause stops it), in the stage's own depth. Hong Kong: paper lanterns along the
  boats, rocking with them, their light on the people and long in the water, more let go over the city, beams off its roofs. The fairground, whose rides stood in the dark: bulbs over the crowd from the barn to the
  gate, round the wheel, the teacups and the ring, running on the half beat; the cups lit by them. The ballpark: beach balls kept up over the crowd, balloons, gulls. The carrier: gulls, steam. New York: steam from
  the grates, beams, balloons. The castle, Ozzfest, the goth club and the cathedral: bats. The bayou's bar: smoke in layers, moths round the lamps. Tool's hall: embers. The lab: sparks. Everywhere inside: dust.
  Its pictures (a wing, a lantern, a ball, a balloon) are drawn by it.
- **The crowd** (crowd3d.c): only the nearest 170 had a face, and all but the nearest 30 one colour a corner for clothes: from the third row back, blank eggs in shirts of grey triangles. The next 400 keep their
  faces (1500 triangles each for 620), and everyone's clothes are their own pictures: each corner of a simplified body takes its place in the picture from the nearest one of the whole body's, on its side of the seam.
- **The castle's floor**: its picture is a white tile, so it was one flat block of whatever colour the lamps were. It has some wear on it now (tex_worn: grime, stains, scuffs, each slab its own tone).
- **Travis's tattoos** were back to front (his chest's on his back, each side the other's mirror): his trunk's places in his picture are put right as he's read (`travis_mend`), his files left alone.
- The browser forgot Cardboard and the band's camera at every visit (a reset left from when it began on pictures): once only now (`pics4`).
- Freezes are noted with the build they happened in, and players online tell each other theirs (both said 0 on a PC).
- Tests: GHV_EYE="x y z x y z degrees" puts the lens anywhere; GHV_NOAMBIENT=1.

## 2026-12-24 — A phone held in the hand
- **Playing**: the frets are buttons of coloured glass in steel that go in and light up (they were flat strips); Star Power's shows what's banked; the meters are in the highway's rails, the score, the multiplier,
  the streak and the stars on one steel bar across the top; the words have a place of their own.
- **Held upright, every menu that was the wide page made small has a layout of its own** (`gfx_2d_tall`): results, the song's card, Get Ready, who's playing, Download, the pause (its left half was off the
  screen). The others show their list across the screen and only the panel that goes with it under it (`menu_first`, `menu_sec`): Rockers, Online, the lobby, Edit player, practice (its rows can be tapped now),
  every page of the Tour.
- **Singing upright**: the stage as big as everyone else's, and under it the notes in a pane of glass, thick, with the words large (`vox_lane`, `vox_big_lyrics`). It was the wide picture in miniature over an
  empty screen. On its side, pause and Star Power are at the foot (pause was under the clock). Each line of the song keeps to the lane: the next one's high notes ran out of its top.
- **The camera** keeps whoever the shot's of in the part of the picture an upright phone shows (`cine_frame`).

## 2026-12-24 — Light that comes from somewhere; a band that looks at things; a crowd with faces; hands; nobody frozen on the big screen
- **No more blinking.** In Star Power every spark over the strings lit the whole room at random thirty times a second, and each strike three times over. World Tour songs with a show of their own (Assassin) flipped
  the rig between two looks on every sixteenth with no fade. Chart strobes and choruses laid white pictures over the stage. Now the lamps come up in a twentieth of a second and go down in a fifth, housings turn
  instead of jumping, a look stays a beat (`ls_pace`, `lamps()` in lightshow.c), and strobes are swells on the quarters. Measured over whole songs (GHV_LIGHTLOG=1): 239 blinking frames of the lamps to 0.
- **Lightning** (src/tesla.inc, new): what's struck is worked out first and everything comes off that: down on the player, on through the band one after another, a storm behind them as Star Power starts; arcs wound
  round the neck and the strings, a burst at the hand with each note, electricity over whoever's hit. Its light falls on people from its own side (`flash_on`, `Band3DDraw.zap`), and so do the show's beams as they
  cross them.
- **The band pays attention** (src/alive.c, new): each looks at their hands, the crowd, another of them, whoever's soloing, now and then the lens, and has reasons to: a section about to begin (they look at the
  drummer), a solo and its end, a streak lost, Star Power, the last chord. Heads and eyes turn to it, brows, cheeks, lids and mouths move, and in choruses they sing along. World Tour's rig had the bones; nothing
  moved them.
- **Freezing**: on a venue's big screen whoever the main camera left out stood still till the next cut. Two views a frame counted turns, and only one could ask for a pose. The user's own game wrote it down.
- **The crowd** has faces and hands to the hundred and seventieth person (it was thirty), skin and clothes in colours of their own under the show's light, and a mind: they turn to whoever's singing or soloing, cheer
  what happens, clap, jump and wave together in a chorus, and heave with the beat. On Hong Kong's boats they go up and down with them.
- **Hands**: the picking hand lies aslant over the strings by the bridge and strums from the wrist; bassists play with two fingers by turns; on the neck chords take the hand with them, fingers go to the string
  their note's on, and long notes are shaken.
- **Stage Tour's HUD**: the meters' housing, the rail and the dial drawn again from the recording, every edge smooth on a big screen, the dial on an arm.
- **Venues**: the tour's gigs are where they say they are (half were named after other games' stages, and another place stood in for each), and Options lists only those there are. More of them moves: teacups, fish,
  lanterns, cloth and pennants.
- **Cardboard** made over: every rocker on a card, playing, with close shots of each. Faces of all of them in the Rockers' row.

## 2026-12-24 — Sixty frames everywhere; a stage you look at through a lens; shots of our own; who stood still is written down
- **The browser** played at 28 to 31 frames a second on a fast laptop. Now 60, with everything on, its thread idle three quarters of the time:
  - its own layer from the game's OpenGL 1.1 calls to WebGL (tools/web/gl_web.c), for Emscripten's stand-in (LEGACY_GL_EMULATION): venues, models and instruments stay on the graphics card (they were sent again
    for every frame), 590 calls a frame for 3100, 3 ms of drawing for 25. WebGL 2, or 1 where that's all there is;
  - one wait a frame, on the screen's refresh (`web_pace`). There were three on timers, and a browser makes each 4 ms at least;
  - the band posed four numbers at a time (WebAssembly's vectors), in turns, not when out of the picture. Two builds of it: `ghvita.js` is a few lines (tools/web/pick.js) that take the one this browser can run;
  - the page fetches 9 MB before the game starts, not 43 (tools/web/site_sync.py): the venues' pictures, the drawn band and the highways come when they're opened. The headings' font, Stage Tour's HUD and new
    venue pictures had never reached it. A menu goes on while a picture comes, and never shows half of itself (`gfx_apart`).
- **Phones** had a PC's budget: `GHV_ES` was only defined in gfx.c and plat_sdl.c, so the game itself never knew (a crowd of 1024, every effect, the PC's shadows). It's in plat.h now. Pictures drawn into have
  framebuffers of their own (OES_framebuffer_object). Solid textures at 16 bits, dithered, on a 32 bit phone or one with 2 GB. The World Tour art is read out of its pack in place, as on the Vita: 650 MB
  less on the phone, and nothing to unpack after an update.
- **Every device behind its time** has the Vita's six steps to shed (it was two), and where it's the graphics that are short the stage is drawn at fewer lines, the highway and the HUD sharp over it (`gfx_small`;
  a PC's `plat_render_auto`). The step a song settled on is where the next begins (`tmp/pace.txt`).
- **Slow cards**: small packed files stay in memory once inflated (bakefs.c, 640 KB at most): a song's loading opened its lists up to twelve times.
- **A lens** on the stage (a PC's): one pass in the enlarging that was there already. Lamps glow into the dark round them, the middle keeps its light, the grain hides the steps in a gradient, and Half and 3/4
  are enlarged by a curve that keeps edges. 0.02 ms. Elsewhere the lamps themselves are made stronger.
- **Shots of our own** (src/ownshots.c): eighteen flown past the band for each venue and song, each tried against the walls and the people first, cut in on the beat with World Tour's.
- **Lightning** goes along the guitars' strings and over the floor in front of the band. **Lamps** glare, paper falls, gas shoots up and rockets burst where there's sky (src/stagefx.c).
- **Every neck** measured for its frets: 17 of the 51 instruments had none, and the hands guessed.
- **The Rockers screen**: a round stage under spotlights, the camera on what's being changed.
- **Whoever stands still** for a quarter of a second where nobody should is written down with the song, the time and the shot (`tmp/freezes.txt`, a PC's; `freeze_watch`).
- tools/check_ports.sh reads every source as a phone does too, 64 bit and 32 bit, by Android's own headers.

## 2026-12-24 — A crowd of people; every piece of the HUD on its rail; no blur in the menus; parts for whoever has none
- **The crowd is people, on a PC** (src/crowd3d.c, OpenGL 3.3). They were pictures 48 by 96 pixels. Now: fourteen of the shipped rockers' far bodies (nothing new ships), made at the first start on the
  player's machine and kept in `tmp/crowd3d_2.bin`; top, trousers, hair and skin each in their own colours; sixteen moves of ours on the beat (nodding, fists, horns, clapping overhead, waving, jumping,
  headbanging, a light held up; arms crossed and shouting when it goes badly), 68 dancers' poses on a thread, posed and lit by the graphics card in the show's own light: faces from the stage, dark shapes
  with a lit edge from among them. Four sizes of each (`people_coarse`, the least-missed edge goes first). Up to 1024 of them: 0.065 ms of the processor, 0.2 of the card. The Vita, phones and browsers
  keep the pictures. Tests: GHV_FLATCROWD=1 (as before), GHV_CROWDLOG=1, GHV_CROWDL="all key least"; `test/crowd_view.c` draws the bodies and the moves without the game.
- **Stage Tour's HUD**: a real steel rail on both sides, a quarter of a lane wide, and the plates clipped on to it by a hook (`st_hung`): the score and streak on the left, the time and the stars on the
  right (they were two boxes in the air). A singer's and several players' come out of the screen's edge.
- **The Guitar Hero HUD** isn't World Tour's any more (`gh_plates`): its dome, green and orange digits, on the same rails; the multiplier and ten streak lamps hang on the right one (they floated beside the board). Several players' have it all on their left
  rail (score, streak, multiplier with its lamps, the dome on top), at one height, up the board to where there's room between two highways; a singer's comes out of the screen's edge or stands on two posts.
  World Tour's own pieces (the leather plate, the nixie, the bulbs beside the board, the "career" layout) are out of the code.
- **Menus**: no picture out of focus behind them - the stage, sharp, its light down (`gfx_picture` keeps the one a song ended on). One gives way to the next in 0.13 s over a still of itself; each frame had been
  mixed with the mix before, and what moved left a smear for half a second.
- **Parts for whoever the chart has none for** (src/backing.c): with one guitar charted the drummer went round two beats and the bassist copied the lead. A bass of the chords' roots, a beat with fills and crashes
  that follows the lead, a guitar over a bass or over drums. For the stage alone: never played or scored. `test/backing_test.c` over a library.

## 2026-12-24 — The last big hops: arms past the shoulder, the mic from hand to hand
- A hand passing its own shoulder turned the arm's line right over and the whole arm was on the other side the next frame (37 cm): the upper arm and the forearm each turn no faster than an arm can
  (`turn_most`, 14 and 20 radians a second), the hand after them. 5 cm at most since, in two songs of Ozzy's.
- The mic hopped 13 cm where the nearer hand became the other one: it travels (`mic_pass`).
- The song's card on the instrument screen read whatever was in memory for a song with no part charted.

## 2026-12-24 — Damaged files and bad packets no longer crash it
- Found with fuzzers, now in `test/fuzz` (`run.sh`): garbage at the charts, the online messages, raw packets and JSON.
- `chart_load`: a count below nothing in a damaged `notes.vhc` went back past its own check and crashed (on the Vita a big one wrapped too). Each must now fit in what's left of the file.
- `library.bin` damaged crashed at every start till it was deleted: it's checked (`lib_sane`) and made again. A replay's part and difficulty too.
- Online: a message always ends in noughts (a name sent without its end was read past the packet), parts and difficulties are ones there are, amounts and times are numbers, and only songs
  that were asked for are taken (`was_asked`).
- Converting a `.mid` lost a little memory each song (`dyn`); times and resolutions no song has are bounded.

## 2026-12-24 — Strumming, no jumps, menus that melt into each other
- Chords are strummed from the elbow (18 cm from end to end, off the strings in an arc past the outer ones), single notes picked (7 cm): every note was the one small twitch. `Band3DDraw.swing`.
- Jumps, found by logging every joint of everybody through whole songs (jump.py): a singer's mic stand went 1 to 4 metres away while a move had all of them (`disc_show_pose`: the performance wasn't
  posed, so there was no stand to keep); a bone's way round turned over in the middle of a mix of two poses (`MixWay`); the push that keeps a hand out of the body came and went in a frame, and a singer's
  elbow wasn't on a spring nor held to how fast an arm goes (`arms_set`).
- The band's worker threads have a slot for everybody (`JOBS`): the song's four and the menus' four shared four, and whoever had none was posed once and stood like a statue. Whose turn it is no longer
  hangs on one member being drawn.
- Menus: three fades out of black lay over each other at every step. The last menu now melts into the next (`gfx_menu_keep`, `gfx_menu_over`), tabs and steps too. Not on the Vita: there they fade in.
- Star Power's lightning strikes whoever the picture's of as it goes on and on each bar's first beat close up, and is three times as wide behind them there.

## 2026-12-24 — Pedals in the Tour online
- Each player picks a pedal for a show (the lobby's Share songs is Pedal in a Tour), better as it goes on: level 1, 2 from the third show, 3 in the fifth. Told to everybody (MT_PEDAL, caps 7), and
  worked out on each device for every player: what a pedal does and where it's at are swapped with the player (`pedals_swap` in `duo_swap`). Scores with one aren't the song's own.

## 2026-12-24 — The rail behind the plates, World Tour's own HUD as it was, the crowd in the light
- Stage Tour's HUD: the left rail goes on up behind the score and streak plates (`st_hang`), which are cut along its outer side and clip over it with their tab, as its recordings at four times their
  size have it. (They hung over the board, the rail stopping at the meter.) Not up the board past them.
- The Guitar Hero HUD is World Tour's again: the multiplier and its lamps on the board's right rail (`rail_lamps`), the streak in orange, the meter's window not neon, messages small. Multipliers the art has no
  digits for (a bass, a Tour pedal) are written there.
- Picture mode: the venue's photographs are 2048 x 1024 (1024 x 512 on the Vita; they were 512 x 256, a blur behind a sharp band), taken in full light, and the show's lights don't sink them.
- Online: a song a device has twice is the same one on both (`look_for_pick`: the same folder, else the nearest in length, sent with the pick).
- The dark behind the lyrics starts at the screen's own top: on a 16:10 one it began part of the way down, in a line.
- The crowd's near rows: the stage's light on heads and shoulders, gone by the legs (they were flat black cut-outs).

## 2026-12-24 — Arcade and Tour online, and the guitarists' hands
- ONLINE has a Tour (MT_CAPS 6): five shows, each on a stage of its own, the songs dealt from the host's library from easy to hard (Song on the lobby's list: another one), everybody's scores added
  up by the host (`mt_count`, `mp_tour_set`) and the winner told after the fifth. No pedals in it: what a pedal does is one device's, and the other's highway here wouldn't match.
  `test/online_tour.sh` plays it with two copies and checks the sums; the smoke test runs its first show.
- A guitarist's pick hand holds a pick (`pick_hold`, band3d.c): the first finger bent, the thumb on its side, the rest folded, a pick between them (four corners added with the strings), the hand turned
  with the forearm through each stroke. Its point is brought onto the strings (`pick_spot`): the captures' hand strummed ten centimetres in front of them.
- The fret hand's fingers go down with the notes they play and come up off the strings otherwise (`fret_fit`): all four lay at one height.
- ONLINE has a fourth mode, Arcade: everybody plays the whole band's chart with no strum, four lanes or five as each likes, the higher score wins. Each device makes everyone's chart itself
  (`game_arcade_together`, `arcade_from`: the same starting part and the same held notes whatever it's played on), so the other's highway is drawn as they play it. The host is offered it only when
  every build in the room has it (MT_CAPS 5).

## 2026-12-24 — A HUD of steel; online that keeps up; how a song ends
- Stage Tour's HUD built as its own is (its recordings at 2560x1600, four times their size): the score and the streak on plates of matte steel in a thin edge lit from above, cut along the
  board and gripping it with a tab; upright digits with a point at the thousands, their unlit strokes pressed into the plate (they were lighter than it, a row of grey 8s); the dial a black
  cylinder clear under them, ten segments, one a note; the meters in a solid housing with a short foot, their marks in small lit cells; and under them the rail, a bar of the same metal
  down to the screen's foot, its bevel blue with Star Power, red for a miss. The hit rating is a small word without a box. Tests: GHV_FLATMETER=1.
- Options > Graphics > Resolution at 3/4 or Half is the stage's: the highway, the notes and the HUD are drawn over it at the window's own size, and so are the menus, where the graphics
  card's own clock says it has the time (0.16 ms a frame at 2560x1600 on the card this was made on). All of it was drawn small and stretched. Tests: GHV_NOSHARP=1, GHV_SHARP=1.
- Online, another device's highway scrolls on this device's song, level with this one's. It went by what had come in of theirs, a moment behind: it stood still when a frame was late, went
  back and jumped on. What they play shows as soon as it's here; a note that gets to their line first waits on its button for the word of it.
- A host with room for more went on calling the 254 addresses of its network all through a song. The unanswered ones filled its socket, and for a second and a half in every four its own
  playing didn't get out. Nobody's looked for during a song now, and the socket has more room.
- Frames are numbered, so a lost one is waited for (0.3 s at most) instead of played round, which showed hits as misses; 60 a second go and whatever changes, a quarter of what a PC at 240
  sent. The song's start follows the other clock as it's known better, 3 ms a second at most, and differences over 8 ms are closed. Tests: GHV_P2P_BAD="delay jitter loss", GHV_NETLOG=1.
- Two, three and four highways in their true proportions. They were pulled a third taller, notes and all. Two are bigger instead; three and four are seen from a little higher up.
- Face-Off, Pro Face-Off, Streakers, Perfectionist, Do or Die, Elimination and Momentum are gone, on one device and online. With somebody on the last version a room has the three that stay.
- The end of a song is played: World Tour's own endings (gsb_finish, gs_endstrum, the singer's wave) on the last chord, timed as its songs have them, in any song; the drummer does what its
  drummers did after the last hit of six songs it filmed whole. The jets, the flash and the venue's win shots come with the chord, not when it's stopped ringing (up to seven seconds later).
- A part silent for three and a half seconds or more: they stand and look about (a third performance, the stillest World Tour has for them), the drummer sits it out as The Kill's does. No
  solo, kick or jam is planned over a silence. They banged their heads and kicked to nothing, and the drummer nodded two beats over and over. Tests: GHV_NOREST=1, GHV_NOENDING=1, GHV_ENDING=n.
- Options > Band on stage > "Cardboard, as at first": the game's first look, the drawn band on a picture of the venue. With World Tour's rockers there the option ("Old pictures") had stood
  them up instead. The ink's readable now, and the drummer's up on a riser instead of behind the highway.
- Singers sing into the mic in World Tour's whole performances too: those were made to other songs' words, and theirs was up to 30 cm from the mouth through a line. Brought back only by what's too far,
  and never a mic that's in its stand (`mic_to_mouth`, band3d.c).
- In Arcade everybody on the stage plays their own part. The guitarist played the whole mix: the drummer's strokes and the singer's words too. Star Power's lightning leaves whoever has the notes.
- Haze along the strongest beams, in the lamps' colours, thickest where they cross (PC, Android). It and the glow's spread are worked out in a small picture: the glow was laid over the screen
  thirteen times, now once. The stage costs the card less than before with the haze in it (the ballpark 2.8 ms, it was 3.6).
- The people of World Tour's crowds slide from one of their eight pictures to the next, arms and all (tools/crowd_moves.py), and a change of mood goes round them over two beats.
- The drummer's foot is on the pedal and the pedal's beater swings with every kick.
- Tour: the eighteen pedals made over (src/rogue.inc). One table has their numbers for the store's words and for the song. Overdrive's Star Power pays x3, the Wah pays whammied notes four
  times, the Delay echoes a quarter of every hit half a beat later, the Looper plays the last eight notes back every 25 in a row, the Reverb takes a miss's multiplier down one step, the
  Booster triples the last quarter, the Feedback adds 2% for each Perfect in a row, and so on. They reach held notes and a singer's phrases, which they never did. A level makes the pedal's
  own effect stronger (it was ten per cent of score whatever it was). Only those of use to the instrument are offered. On the board across the screen each lights up as it works, with the points
  it's just made. A score past the gold star's is worth up to six stars more. Tests: GHV_PEDALS="id:level ..".
- A camera shot that was never given a length divided nothing by nothing and lost the lens, which could take the game down.

## 2026-12-23 — Hand close-ups that stay on the guitar
- The lens of a hand's close-up rides on the instrument (band3d_guitar: a point by the pickups, the nut, the way it faces), glides along the neck to where the hand is, and turns with
  whoever's playing. It chased the hand itself, three frames behind: the guitar slid through the picture by most of its height every second (now 0.37 of it, was 0.90; one frame in ten
  0.93, was 2.25). A guitar turned away from it, or thrown up, is another shot's.
- Every close-up asks where they were last drawn. The drawing's time wasn't on that question yet, so it was answered with where their loop had them: somewhere else all through a blend
  from one move to the next. And whoever had been out of the picture had their hands and guitar where they were last seen, seconds ago: the first frame of a cut to them looked there,
  up to a picture's height off. Tests: GHV_FOLLOWLOG=1, GHV_OLDRIDE=1 (as before), GHV_RIDE="hand body".

## 2026-12-23 — Your last show behind the results; clean lightning; the drummer's face
- The stage as a song ends on it - your band, its lights - is kept, small and out of focus (gfx_snapshot), and it's what the results stand on, and the menus after them. The Vita can't
  read its screen back: it keeps the venue's picture.
- The lightning off the highway's edges: each bolt is one ribbon turned to the lens. Drawn a stretch at a time, every bend had a dark wedge out of its glow. A strike holds its shape,
  wriggling, and strikes again another way 0.07 s later (a new shape every frame was a white fizz), with a light where it leaves the rail and lands.
- The drummer's six close-ups are each checked for what's in their way. One answer, the first's, stood for all: in the science lab a chain hung in front of that one, and the drummer was
  always shot from the other side, a mirror of angles made for this one - the back of a head behind the highway.

## 2026-12-23 — The menus come alive; whole cymbals
- The new menus' ground was the venue's picture dimmed to near black. Now it's lit, drifts, and soft beams swing over it with dust floating through them; the sheets over it are dark
  glass, their headers lit from the left. A light passes over whatever's chosen. Every screen, on every device (the Vita with fewer specks; Effects > Fewer leaves them out). Classic is
  as it was.
- The main menu's right side shows what's chosen: PLAY the last song and the day's (their covers never loaded there, and a long title was cut), ONLINE the ten ways to play together,
  each explained in turn, YOUR BAND the four of them playing (their names on the Vita), DOWNLOAD SONGS the library and the last five in, SETTINGS how it's set, CAREER how it's gone.
- A straight line ran across every hi-hat and crash: the kit's picture gets its colours box by box (src/band_mats.inc) and the top of the cymbal had been brought to a brighter gold of
  its own. It's the rest of the box before it now (contrast 0; tools/wt_mats.py writes it so).

## 2026-12-23 — One frame rate, and the stage as fast as the PC can draw it
- Options > Graphics has no "Stage frame rate" any more (it asked whether, over 120 fps, the stage should be drawn 120 times a second or as often as the notes). The game decides: on
  a PC the graphics card's own clock is read (GL_TIME_ELAPSED, never waited for) and the processor's work timed, and the stage is in every frame while both have a quarter of their
  time to spare. The moment a heavier picture would cost a frame it goes back to 120, and where the frames asked for don't come, fewer, as before. `stage_whole` in settings.txt is
  ignored. Tests: GHV_STAGELOG=1, GHV_STAGEEVERY=n.

## 2026-12-23 — A HUD that answers; the front rows in the stage's light
- Stage Tour's HUD, the same pieces in the same places, reacts: the dial lights up in its new colour and throws a ring of it when the multiplier goes up, and shakes red when it's lost;
  the crowd's lamps and its mark beat red with the song when they're turning on you; Star Power's meter has the half it takes marked, a shine runs up it and its star beats once it's
  there to be used, and its last lamps blink as it runs out; a star earned pops in the corner. The singer's HUD, laid along, does the same. With Screen flashes off the lamps are
  lit and still. Tests: GHV_METERS="crowd star-power [0]".
- The people between the lens and the stage have its light round their heads, shoulders and hands, in the show's colour, less of it the further back they stand (PC, Android). Close ones
  are cut clean: the graphics card's anti-aliasing stippled their edges.

## 2026-12-23 — Arcade: what sounds the same is on the same key
- Same speed, same chords, same turns between the instruments; where the notes go is new (src/arcade.c). A note repeated too fast for one finger shares with two more keys, the same two
  for four bars and none that another sound of the riff is on: it went over four keys by a pattern of its own. Its beats and halves are its own key's. Where a drum plays between the
  repeats, they stay where they are: the hands take turns as it is.
- What's under the lead stays on the free hand, chosen four bars at a time: the snare its inner key, the rest of the kit outside. The same snare went from one side to the other and back.
- A riff that comes back with a note or two changed is still that riff, and falls as it mostly does, not as it did the first time.
- On four lanes a Yellow goes to whichever neighbour the riff doesn't step to. A chord's second note keeps off the key that hand has just had.
- Over 602 songs: four-bar stretches with over a fifth of the lead on some other sound's key, 1279 before and 739 now, the rest being one note at a speed no two hands keep on fewer keys.
  Nothing two hands can't play. test/arcade_sense.c measures it.

## 2026-12-23 — World Tour's light, the band's real shadows, the whole crowd
- The stages are lit by World Tour's own lamps. Each lamp of a venue's show says what it lights (src/light_groups.inc, read off the disc's records): the room, the band, one of them, the
  crowd. The room's light its walls and floor, corner by corner, each in its own cone and reach and in its colour of the moment; what no lamp reaches is dark. Every room was lit alike
  from wall to wall, twice to four times as bright as in the footage. Each room's exposure is set once from its whole show, and a dim look is lifted a little.
- The band's light is the stage's: the lamps where each of them stands, the front ones their key, the ones behind on their edges. It was the camera's: every cut lit them anew.
- They cast shadows, theirs and not an oval: the posed bodies seen from the lamps behind them, laid on the venue's own floors and steps. A leap leaves its shadow behind. On the Vita,
  phones and in the browser they're made of the limbs, about a hundred triangles each.
- What World Tour's materials say lights itself has its own light, whatever the show does: New York's signs and windows, skies and skylines, stained glass, the big screens. They went
  dark with the room.
- The whole crowd. A venue has up to a thousand people (840 in the castle) and 128 were drawn, the first ones in the file the lens could see. All of them on a PC, a share of them spread
  over the floor elsewhere, each no bigger than the box they're in, lit by World Tour's crowd lights: faces and hands from the stage, dark shapes from among them.
- None of it costs frames: a venue's corners are lit eight at a time and only when they're in the picture; a PC draws its small pictures (the bloom, the big screen, the shadows) in
  buffers of their own instead of the screen's corner. The emulated Vita: 3.5 to 3.8 ms a frame before and after. The PC: the same within a hundredth.
- Options: one Frame rate (there were "Frame rate" and "Frame cap"), one Camera, one Band on stage, and names that say what they do: "Crowd hands" took the whole audience away, "Stage
  above 120 fps: Lighter" told nobody anything. Each only where it does something: the Vita had a V-Sync.
- A third or fourth player gets an instrument nobody has; a seat whose controller is out says so.

## 2026-12-23 — Seven more ways to play against each other
- Online and on one device alike, two to four players (src/party.inc). Face-Off: the song's stretches are dealt out in turns, the last is everybody's. Pro Face-Off: everybody on the
  same part and difficulty. Streakers: every 10 in a row pay, longer streaks more. Perfectionist: each stretch goes to the best share of notes hit. Do or Die: three misses and you sit
  out till the next stretch. Elimination: the lowest score of each round is out (two players: three lives each), and the song ends with the last one standing. Momentum: a good run
  brings harder notes, misses ease them.
- On GET READY the mode is a row of its own for player 1, with its rules beside it; a joined player's Triangle still changes it. In the online lobby the host picks; somebody with an
  older version keeps the first three for everyone.
- In the song: the mode, the stretch and how far through it at the top left, each player's points, lives or turn over their highway, what's just been decided under the words.
- The results tell who came where, last to first (L or R for your own run). With three or four racing on one device the winner was worked out from all the others' scores added up.

## 2026-12-23 — Arms that are arms; seats for everyone; found through a firewall
- The women's elbows bend where an elbow does. World Tour's clips turn the upper arm and leave the bend to the hand's reach; which way to bend was read from how each skeleton's
  elbow is modelled, 3 degrees bent on the men and dead straight on the women, whose elbows came from rounding instead: 67 to 80 degrees off as a rule, into their own chests
  (disc_band.inc, two_bone_at).
- Every arm is made again last of all, between its shoulder and its hand (arms_set): the shoulder on the body (the women guitarists' was up to a third of a metre off it), the elbow a
  hinge (fret arms were 46 degrees off theirs, 110 at worst), bent the way World Tour's players bend theirs and swung clear of the trunk. A guitarist's fret elbow was in their
  body 48% of the time and is 2%, a bassist's 32% and 1%. The upper arm's roll is shared with the shoulder's helper bones, as the forearm's is with its own: the shoulder's skin
  no longer wrings.
- A singer with shorter arms than the performer's has the mic in her hand; it stayed where the performer's had been, up to 25 cm beside an empty hand.
- Several players on one device: each device has a seat (plat_seats_open). With two controllers, both were player 2's and nobody had player 1. A keyboard can join when player 1 has a
  controller, a Vita or a phone with one controller has a second player at last, a controller that drops out comes back to its own seat, and who joins only picks what the song has.
- ONLINE on the same network: a PC's firewall lets in nothing it didn't ask for, so it never saw the others and nobody could join it. Hello goes straight to each address too now, which
  opens the way for the answer (p2p.c, sweep and greet).
- Guitar Hero 3's timing window (116 ms early, 100 late, 83 for hammer-ons) is the default, once for those who had the old one; a pedal's or a touch screen's share counts on all of it.

## 2026-12-23 — Close-ups on the instruments and the hands
- The camera cuts in on the fret hand, on the picking hand over the strings, and on the drummer's sticks as they land (three ways), by turns with both hands and the face together, the
  faces and the wide shots (CS_FRET, CS_PICK, CS_PLAY, cine_kit). The old close shot of a guitarist was two thirds of a metre round his hands: past the highway, a chest with no head.
- The lens keeps up with the hand it's on, and goes to both hands and the face when it's lost it (a guitar thrown up); nobody's back in a close shot: whoever of the others faces us.
- The drummer's always seen from the side he's turned to: from the other he was a profile against the wall behind him, one picture in five.
- The ballpark's lava lamps have their glass and a glow in it; their wax was a flat blue.

## 2026-12-23 — Venues that live; a singer who doesn't slide
- The disc's venues came as scenery. Now the fair's big wheel turns with its cars upright, the fans turn over the swamp's bar and the hotel, the harbour's boats float, goth's and
  the cathedral's chandeliers swing a little, the carrier's jet engines turn at the front of the stage, and the laboratory's globes and the new year's ball go round. On a PC, a
  phone and in the browser the loudspeakers' cones beat with the bass drum. What moves is drawn from where it is (venue_life, venue_live): no corner is worked out again but the wheel's cars'.
- The ballpark's four great flowers turn, each about its own middle, and the bass drum's front skin beats.
- The crowd's clips go round in the song's beats and start on them once it's won over, and they lean with it: each person ran at a second or two of their own before.
- A singer going from one place in a performance to another, to the harder one, or into a moment and out was carried across the stage by the mix of the two poses, half a metre to a
  metre of sliding feet. What the change of shares moves the hips by is taken out (disc_show_pose, Carry) and given back as they move, or while they're out of the picture. The
  steps themselves go between poses that are alike (sing_plan_make: what a step costs now grows with how far apart the two are), and the harder performance comes in on whichever of the
  next five beats has the two most alike. The guitarist and the bassist too.

## 2026-12-23 — The drummer hits his drums; the fret hand holds the neck
- The drummer's arms play the song's own part, a stroke for every note: his sticks went by the hi-hat 16 cm off, the ride 22 to 32, the toms 42, the floor tom 63, in the loops
  and in World Tour's captures of whole songs alike. Now a stick's tip lands within 7 mm of its place on all 22 of them (0.0 cm at the middle). The part is dealt to the two hands once a
  song (kit_deal: the best way of playing it, by how far and fast each hand has to go, whose piece it is and whose arm would cross the other), each stroke winds up as far as there's
  time for, bounces and crosses to the next (kit_stroke), and the arm comes to it by its reach, forearm, hand and stick as one (drum_sticks). The body stays World Tour's; it leans
  for a crash out of reach. With no drums charted: the hi-hat, the snare on two and four.
- His cymbals are bones of their own and swing when they're hit: a crash goes over and back, the ride a little, the hi-hat shivers. No corner nor draw more.
- The fret hand: fingers down on the strings, the ones not playing just over them, the thumb along the back of the neck. It was fitted to a neck read 12 cm wide and 8 deep (a horn of
  the body with it; the true one is 5 by 2), which had the fingers 4 cm over the strings and the thumb out through the fretboard. The neck's measured by cutting across it now
  (neck_measure), and each finger reaches from its own root (fret_fit).

## 2026-12-23 — The band stands in the place it's in; lightning that's lightning; even frames at 240
- The band was lit by the show alone, a white spot as strong in a dark corner as under the rig, twice as bright as the room behind them in a close shot, and the coloured smoke
  was only behind them: they looked pasted on. Now what's round each of them says how much light there is and of what colour (venue3d_around: 96 corners of the walls, the boards
  and the amps, chosen once as the venue loads), a spot on them is a quarter over it, their shadow side takes what comes back off the walls and the smoke's colour, and the last of
  the smoke's three layers is in front of them. On the emulated Vita not a millisecond more, nor a draw.
- Skin takes under half of the show's colour that clothes and hair take: no more magenta or green faces under a magenta or a green rig (the disc's own artists' too).
- Star Power's lightning: jagged with branches, striking three times down the same way as lightning does, the air and the boards lit under it, one behind whoever a close shot's on,
  and a storm of them as it goes on.
- A PC at 144, 165 or 240 frames a second: the stage is drawn at up to 120 of them and the notes at every one (Options > Graphics, "Stage above 120 fps"), and the frames come
  evenly: waits were whole milliseconds, and 240 a second came out at 251. At 2560x1600 on the same graphics card at the same clock, no limit: 276 before, 306 now.
- The smoke of a chorus's jets was a strip with straight ends: in a close shot, a grey rectangle cut across whoever it was on. Its sides thin away now, there and on the old stage.

## 2026-12-23 — Vita: the game starts with a ninth of the reading
- The start-up pictures (assets/raw: the fonts, the HUD, the backgrounds) were plain pixels, 61 MB read off the card before the title came up. Packed in place now, 7 MB
  (tools/rawpack.c, LZ4's block format, unpacked at about the speed memory's copied); the update puts them over the old ones: 54 MB of the card back as well. The game reads
  both kinds. (Not measured on a real Vita: on the emulator, whose card is a fast disk, the start takes as long as before.)

## 2026-12-23 — Vita: songs load with a quarter of the reading
- A song's loading read 42 to 52 megabytes of World Tour's bake off the card; it reads 12 now, everything after the first time in a venue. All of a venue's pictures (7 to 17 MB)
  and each of the band's were read only to work out what the cache calls them: the bake's index knows that (a file's crc), and a venue's are noted beside the cache (<zone>.ids).
- A file looked for in the package that isn't there is looked for in the folder's list, read once: 626 searches of the card in vain for a song, 78 now.
- The Rockers screen came up after inflating all 98 models, one after another, to see which there are: the index says. On the emulated Vita 0.4 s instead of 1.9; and it looked for
  seven pictures that aren't there, three files each, every frame it was up.
- Every player fits on "Who's playing?" (the third of four was cut by the screen's edge).

## 2026-12-23 — Stutters let go of sooner, and not tried over and over
- The extras (the big screen's live picture, the glow, the crowd..) are let go within a third of a second of a scene running long, not after one or two; and one the device
  couldn't keep three times isn't gone back to in that song (once more in the next at the same venue). It was tried at 6, 12, 24, 48.. seconds, with a second's stutter each
  time: in a made-up four minute song too heavy with everything on, 4.2 seconds of late frames before, 0.5 now. Back on after six good seconds, then two more a step.
- Vita: the big screen's live picture (Metalfest and the other venues with one) and the stage's glow took turns with one framebuffer, and the graphics library made its side
  of it afresh at each turn: 8 milliseconds, five times a second, half a frame each. One each now: on the emulated Vita a frame's drawing there went from 4.3 to 3.1 ms on
  average, and the frames with the screen's picture from 9.6 to 1.8.
- The frame rate shown doesn't count the song's loading ("1 fps" for its first second).
- Test builds for the emulated Vita seal the band's buffers, and tools/vita_emu.sh hunt plays a song in many venues, four at once, to find memory bugs.

## 2026-12-23 — Vita: a crash in builds 1169 to 1172, fixed
- Since build 1169 the band's poses are written straight into the graphics memory (lighter). When one was handed over the old way instead (a member just back in the picture,
  a drummer standing up), vitaGL could move that buffer elsewhere, and the next poses went on being written at its old place, by then another picture's or model's memory:
  some songs in some venues ended in a crash after ten seconds to a minute. Those are copied straight in as well now; nothing moves. Found on the emulated Vita (Holy Wars
  at the Metalfest: 7 of 11 runs crashed, none since).
- Star Power's stage isn't under a grey veil: its smoke is a thin deep blue instead of the rig's white, so blacks stay black.

## 2026-12-23 — The singer sings your song's words
- Their performance was made to another song: the mic went out to the crowd, or down, where that one's words had it, and in ours up to a third of the sung time it was
  away from their mouth. The whole song's planned as it loads (game.c sing_plan): which bar of the performance they're in at each of the song's, going on from one to the
  next as it was made and now and then stepping to another place in it, on the beat, so the mic's at their mouth where there are words and the gestures fall where
  there are none. Of six songs' sung time with the mic over 36 cm from the head, 7.9% -> 4.6%; most of what's left is World Tour's own direction for its own songs.
- A singer's moment (another song's) that has the mic away over the words is left out.

## 2026-12-23 — Tool's venue has a stage; fire that looks like fire
- **Tool's venue was a band in a black void**: World Tour's is a work of art (a tunnel of carved faces eighty metres long, an eye in a clock at its end) with its band
  38 metres under it, out of its cameras' sight. The set's brought down round the band and they stand on a round stage with the clock's works for a floor
  (band3d.c tool_stage: made from the venue's own pictures as it loads, no new art). Its marks are metalfest's to the centimetre: metalfest's cameras and light
  show, moved over (venue3d_lends). The eye looks about, the faces go by, the clock turns. Songs can be given it like any other venue now.
- **The castle's fires**: World Tour's flame sheet gets its shape from a noise in its shader; without it the lower half was a flat glow, and the 18-metre bonfire behind
  the crowd a yellow wall over a third of some shots. The sheet's made into pages with a climbing noise in it (gfx.c tex_flame), laid over each other and not added.
- **The flame jets**: a yellow middle and orange edges, no white hole; softer right by the lens; their squares' sides no longer show as straight cuts.
- A picture used by a venue both ways (over and over a wall, once and to its edge) was loaded again for every part past the first: 2 to 4 MB in half the venues.

## 2026-12-23 — The count-in waits for the picture
- **A song's first notes were on the player as the picture came**: its first frame makes the stage's and the band's buffers and everybody's first pose (0.3 s on the
  emulated Vita, more on one with a card to read) while the count-in was already running. It begins once the picture's there (audio_song_lead_again); not when
  playing with another device, which keeps to the schedule. The log says how long each part of a song's loading took.

## 2026-12-23 — Lighter, most of all on the Vita (the same picture)
- **The band's corners**: posed and lit by hand-written NEON on the Vita (src/pose_neon.inc), checked corner by corner against the old loop: 283 -> about 150 of its
  processor's cycles each by its timing model, 12,600 corners a member. Written straight into the memory the GPU reads (600 KB a frame were copied by the main
  thread); the shift that keeps the feet still goes in with the bones, and a pass over every corner whose answer was thrown away is gone.
- **What's solid is drawn as solid**: nine tenths of a member's triangles were tested against their picture's alpha and mixed like hair, so a tile renderer's GPU
  (the Vita's, most phones') painted every layer behind them too.
- **The main thread's work a frame**, 930 -> 800 thousand instructions of the game's own, and 520 -> 65 thousand in the C library's: 881 sines and cosines a frame
  (always the same angles), 127 names printed out to look a bone or a sprite up, 270 searches through the environment for tests' switches, the light beams worked
  out twice, each box out of the picture tested by its eight corners. The Vita's 2D pieces are sent once, not three times.
- On the emulated Vita: a pose 6.5 -> 4.1 ms, a frame's drawing 3.7 -> 2.9 ms.

## 2026-12-23 — A small update from any version
- A Vita more than eight releases behind was sent the whole game, 615 MB, for 3 MB of changes. Every old release whose art is still the same gets its own small
  update now, back to v1066 (tools/release.py).

## 2026-12-23 — The stage comes back
- **After a stutter, the bloom, the crowd and at worst the whole stage were gone until the song's end**: they came back only for frames quicker than the screen's
  own, which a synced screen never gives (the Vita, phones, most PCs). They come back a step at a time after a few seconds that keep up, and a step that
  doesn't hold is tried again later and later. One slow frame (a read from the card) no longer takes anything away (game.c extras_judge).

## 2026-12-23 — The singer performs too
- **The singer** has World Tour's captures of singing now, whole and on the beat: a hand on the mic and one on the stand, leaning over it, carrying it, an arm in the
  air. They had two and a half seconds of their own on and on, and every move since had been patched by hand: the mic brought to the mouth, put back in the
  hand, the stand held on its spot. It turns out the captures have all of that right, when singer, mic and stand are left together as they are.
- Their other moves start and end at the same stand (it slid a metre over the floor on the way into each), or leave it where it is with the mic in the hand.
  Measured over three songs: 75 seams smoothed over before, 6 now; the mic at the mouth and in the hand as captured.
- With a performance to play, everyone's separate moves come less often: one now and then, not half the song.
- **Vita:** What's New has a button that turns the stage and the band back on, for whoever had turned them off while songs crashed.

## 2026-12-23 — The band plays the whole song
- **The guitarist and the bassist perform.** World Tour gives each a capture of about a minute for a song. We had been playing 2.4 seconds of it, at whatever speed
  made that a bar, over and over: half as fast again in a quick song, off the beat, and it didn't join up. Now it's all of it, at its own pace, round again
  over half a bar (disc_band.inc disc_show_*).
- **On the beat.** The captures were made to a click, and their names say which (75, 100, 120, 150): measured, every head goes down at just that rate from end to end.
  So each is played to the song's own beats, tempo changes and all, and the heads go down on it (measured in ten songs: within 0.05 of a beat). A song of
  yours gets one made to its tempo and as hard as it's played, another for another song; its choruses, solos and Star Power a harder one.
- **Moves flow into each other.** What they were doing and what they do next are mixed bone by bone, each turned from where its parent has it, and the
  hands put on the guitar after. Seams to be smoothed over in a song and a quarter: 295 before, 11 now.
- **The singers** move at the speed they were captured at (a third slower in a quick song).
- A real jump goes to its full height: at 60 cm the floor lock pulled them down a hand's width in one frame.
- **Black that light falls on.** Leather, feathers and black guitars were holes in the picture: pure black in their textures, which the light multiplies.
- The band picked at random never has somebody the player already chose for another part.
- **Lighter.** Posing one from a capture took 41 microseconds here and takes 25: the whole body was worked out again 29 times to bend two arms.

## 2026-12-23 — Every HUD in every mode, and heads that keep their shape
- **Heads and limbs.** At every change of move, and at every end of a guitarist's or a bassist's loop (every bar or two), the band's bones were pressed flat
  or swollen, a head to five times its size: two poses were mixed as numbers, and carried on past the first by its speed. They're turned now, the spine,
  neck and head on their own joints (band3d.c unsquash). Measured over three songs: a misshapen head in one frame in fifteen before, none now.
- **The jump** at Star Power and at a chorus is World Tour's own capture of the three of them jumping together (then each one's own, turn about), from the crouch
  to the landing. It was a bar of the groove squeezed into 0.86 s and lifted (disc_leap_open).
- **Singing** in Stage Tour's HUD has its own cluster (dial, plates, the two meters laid along) and the clock and stars; it had the old dome.
- **Two to four players** have taller highways and, in Stage Tour's style, its whole HUD on each one's. Meters and names no longer cover the notes, the
  multiplier isn't cut by the board, the names of the keys stand under each one's own frets (their pads' for the others), and a second player who sings has the
  pitch strip (they only had the words). On a phone held upright with controllers the whole picture shows.
- **Battles.** One bar across the top with both names and scores; the words go under it. Two to four on one device had nothing of the battle on the screen: now
  each has the attack coming, the dead string, the whammy to shake off and what they hold on their own highway.
- **Online.** The band's score and meters on plates, clear of the singer's strip (they were behind it), and laid out for a phone held upright.

## 2026-12-23 — Real fire, and soft shadows in the venues
- **The jets** (a chorus, Star Power, a hundred notes) are fire now: billows thrown up from the nozzle that slow, swell and cool from white to a dull red,
  embers over the top, in the stage's own depth, and their light on the band, the floor and the walls. They were the hit flames' 64-pixel cartoon
  flame stretched to three metres. The pictures are made by the game itself (game.c fire_make, jet_quads). The pictured stage has the same.
- **Soft shadows** in the corners, under the amps, where a stage stands on its floor: how open every place is, worked out from the venue's shape by our own
  rays (tools/venue_shade.sh, assets/venue_shade/), with the floors about the band cut finer to hold them. Not World Tour's light maps, which are its
  art. Not on the Vita: a fifth more vertices. The browser's edition goes without them too.
- Star Power's sparks fade by the lens, where they were streaks of rain across a close shot.

## 2026-12-23 — The venues are made of what World Tour made them of
Every surface was solid, in its picture's bare colours and cut at the same alpha: the byte taken for its blending is how many constants its shader has.
What the disc's materials say is now a table of numbers (src/venue_mats.inc, tools/venue_mats.py): 4,244 surfaces in 19 venues.
- **Colour and light.** Each surface has its material's colour and how light its light map is, all together (one value a colour: no picture was added). The
  room's ambient light takes the surface's colour too, instead of greying everything alike. A venue is as bright as it was, all together; no pale surface
  is a blank white shape any more (castle's floor, harbor's lanterns).
- **Glass and glow.** What's seen through is, from the farthest to the nearest, and what adds its light does: the studio's control-room window was a grey
  wall in front of the band in three shots a minute. Lamps' flares face the lens. The big screen no longer blooms into a white hole (scifi).
- **Movement.** 173 of them move as World Tour has them: castle's banners in the wind, harbor's flags, the hotel's water, New York's signs, the frathouse's
  fan, candle smoke. They stood still.
- Four surfaces in five aren't cut at all, so the Vita's GPU draws only what's in front of them. (Emulated Vita: 60 fps in harbor, extras all on.)

## 2026-12-23 — The camera frames the band for this game's picture
Filmed and measured in all nineteen venues (428 shots: heads cut, behind the clock or the notes, seen from behind), before and after:
- **Aim.** The cameras aimed at, and kept the lens clear of, where a clip has the body, not where the floor's lock has shifted it (up to half a metre):
  hands out of their close-up, a singer's face on the picture's edge (band3d.c lock_shift, band3d_anchor). The aim is in the stage's axes and worked
  out before anything's drawn: whoever turned slid over the floor round it, and a cut's first frame stood by the last shot's aim (own_aim).
- **Guitar and bass close-ups** (cine_axe): the player on the left, the neck crossing over the highway's far end, both hands in the clear. The tight shot
  of the hands stays, by turns with one that has the face and the whole guitar.
- **Framing** (cine_frame): heads kept in the picture and clear of the clock and the highway, the band in wide shots drawn in and above the board's end.
  Settled at each cut and held.
- **Facing** (band3d_facing): our close-ups stand in front of whoever they're on, where the venue leaves room (cine_open); a shot from behind is told by
  the hips, the clip's own turns included, and the same person is filmed from in front instead. A shot put in place of World Tour's holds till the next cut.
- **The Vita's band was still mirrored**: every guitarist left-handed, the logos on the kits backwards. It was put right on the other platforms on
  2026-12-18 (6c5f150) and left out on the Vita alone (band_flip).

## 2026-12-22 — The band moves like people: feet on the floor, no jumps from one move to the next
Measured over four songs and twelve players, before and after with the same moves:
- **Feet.** World Tour's clips don't pose the feet: where each is to be, and how it's turned, is in two bones of its own, and the leg is bent to
  reach it. Those were never read: shoes were stuck to the shins, slid over the floor and stood up to 9 cm in it. The feet go where they're meant to
  now, and one that comes down stays where it came down, the leg bending while the body moves over it (band3d.c feet_plant). A planted sole slid 7.7 m
  a minute, now 3.1; it stood 2 to 9 cm under the floor, now on it. The drummers' feet rest on their pedals.
- **From one move to the next** (a loop, a leap, a moment of World Tour's) the body goes on as it was moving and settles into the new one (inertia()).
  It used to be drawn half way there in the first sixtieth of a second, and dragged over the floor to where the new move stands. Jolts: 2.1 a minute
  a player, now 0.4.
- "Where they stand" was read off the wrong number (it moves when the hips lean), so the band was walked back to marks they had never left.
- The singer's arm no longer flicks when the mic is just at the edge of the hand; a guitarist's elbow no longer flips from side to side when the arm
  is nearly straight (11 jolts a minute for Midori, now 1.5); a turn past the back no longer spins the player round.
- A singer in heels has the mic stand that much higher.

## 2026-12-22 — The rockers in World Tour's own colours
World Tour paints a rocker with two things: a picture, and a material that says what to do with it. The importer read the pictures alone, so half the
band was white, grey or pale. The materials' numbers are in the game now (src/band_mats.inc, made by tools/wt_mats.py from the player's own disc:
colours and strengths, no pictures), and are put on as the band is lit: nothing to import again, a small update.
- **Clothes, skin and hair** have their colours: Midori's purple and green, Pandora's purple dress, black leather, denim, brown hair where it was
  orange, skin with blood in it (every rocker's own tone). All 98 rockers, 2,619 pieces, each matched to the disc's.
- **Lit by the disc's own shader** (its microcode read: SkinShader): the light side, the turn and the shade each have a colour, so skin goes warm in
  the shade and not grey; the outline takes the cloth's edge colour; leather shines, wool doesn't.
- **Drum kits, mics, stands, necks**: the importer had taken the shine's picture for the colour's. Cymbals are brass, shells black, drumheads cream,
  necks and headstocks wood, pickguards black; mics and stands lost their black and white blotches. Mended as they load (gfx_mend); a device's own
  import takes the right picture now.
- The pair of drumsticks standing on the floor behind every drummer is gone (the kit's own spare pair), and the ones in their hands are wood.
- **Create-a-Rocker**: pieces are sorted by World Tour's own names for them, not guessed from the bones: no more jagged waists or somebody else's hair
  with a vest; the skin under the clothes no longer comes through them; one skin tone on the whole body.

## 2026-12-22 — Windows, Android and the web build again
- Build 1156's crash fixes called a function (gfx_tidy) that stood inside a Linux and Vita block: those three stayed on 1155. tools/check_ports.sh
  builds and links the code as they see it, before a push.

## 2026-12-22 — The Vita's crashes and freezes in songs: four causes, found and fixed
Found by running the Vita's own program on an emulated Vita (tools/vita_emu.sh), with the settings and the song on the user's card.
- **Pictures sent while they moved.** A compressed picture was sent a level at a time; vitaGL has the transfer unit write each in the
  background and moves the picture for the next one meanwhile, so the unit went on writing into memory already given to something else. The
  heap came out damaged and the game fell or froze later, somewhere else each time. Loading the 3D stage fell 5 times of 5 on the emulated
  Vita; the levels are put together and handed over whole now (gfx.c dxt_send): none since. It also took twice the memory while loading.
- **Two files opened at once.** The Vita's C library is built with no locks: two threads opening a file in the same instant got the same
  FILE. In a test of four threads 3 runs of 10 fell or read another file's bytes; with the lock it was missing (plat_vita.c __wrap___sfp), none.
- **The sound's port refusing.** The game used the background music's port, which the system takes for the music player; when it answered with an
  error the most urgent thread of all asked again at once, for ever, and everything stood still. It's the game's own port now, and with no
  port the song goes on in silence while it asks for one again.
- **No memory.** Some thirty places wrote into memory they hadn't been given. Refused at random, the game fell in 9 runs of 12; now in none of 32.
- Also: what the menus' 3D held is freed before a song's loads (vitaGL kept it four frames, and none go by while loading); the online lobby
  used half of the main thread's stack; a thread that can't be made no longer leaves the game waiting for it.

## 2026-12-22 — Strobes that light the stage
- The strobes and flares were a white sheet over the picture: a grey, milky screen on every beat of a strobe. They light what's lit now
  (stage_flash: the picture times up to 1.6, blacks stay black), as wide as the screen.
- A screen wider than 16:9: the stage's brightness setting, Star Power's flash and the failing song's red covered the middle only.

## 2026-12-22 — The light on the stage, New York's confetti
- A wide shot's light is on the stage: the room goes down the further it is from the band on the screen, and they're a little brighter
  (stage_focus, one blended fan; not with Effects light, nor on a Vita running late).
- New York: the New Year confetti stood still at a neon tube's brightness, white walls like television snow over the city. It falls,
  in colours, few and scattered (V3Part.fx 4, a picture made here).

## 2026-12-22 — The song list
- Long names get smaller to fit before they're cut; Classic's stitched panel is clear of the covers and names it ran over.

## 2026-12-22 — Lyrics without the charts' marks
- Marks for the charts' tools were shown in the words ("you/", "<pant>", "you_ve"): taken out, (pant), you've. Letters some charts
  write as single bytes (e with an accent) show.

## 2026-12-22 — The band lit by the room's own lights
- The room had World Tour's light show and the band the chart's cues' colours: a green room with a violet band in it. The band takes
  the room's now, as strong as it is there (room_light). The front light is near white (skin and hair keep their colours), the show's
  colour is on the shadow side (Band3DDraw.fillc) and the edges, and a close shot's room goes down a little behind the player.
  No measurable cost: 0.24 ms a pose before and after.

## 2026-12-22 — What a look at every screen found
- Buttons named as they are on what's in hand (bt()): the options said "Press X" to a keyboard, where X is Back; Square, Triangle and
  Circle too, on calibration, controllers, the song list, the filters and the player's page.
- Words for the Vita on a PC and a phone: the songs' and pictures' folders, "memory card", PASS THE VITA!.
- Cancelling a name or a room code left the keyboard aimed at it: the next song search went there, and could name a new player.
- The New menus' own lettering on the 40 or so titles still in Classic's; Practice has New's rows; the gig's end its ground.
- Every option has its line of help (twelve had none, three were cut off). The keyboard for a name says OK, not SEARCH.
- Drums on a PC say which key is the kick. "OUT" with three or four players is clear of their name. Classic's career medals, Practice
  heading and face-off no longer lie over the title's ribbon and rule. The player's colour is shown, not only its number.

## 2026-12-22 — The Tour's screens, and two pedals that lied
- Choosing a show: each track has its cover, artist and length; at the right the cover large, the venue, the intensity in a word and
  a number, the pedals and the items held. Half of it was empty and the names stood alone.
- A new Tour: what each challenge changes (the crowd, the goals, the debuffs, what you start with) and your best at it; an instrument's
  and a difficulty's lanes and a line on each.
- The song's breakdown comes in piece by piece, the stars and the score counting up; the end shows the board it was played on.
- Every choice on the Tour's screens can be tapped (only the three tracks could); a phone held upright shows the store's description
  whole. The buttons no longer say "circle" to a keyboard. Classic's badges, tiles and radar are leather and gold, not blue.
- Overdrive and Compressor do what the store says (+30% score, the crowd 18% faster; -12% score): the 20 December tuning had
  changed the words only (it was still +35%, 30% and -15%).
- Several players: the band's score and who leads come in once the song's card has gone, not through it; with three or four the
  keys' names are on the highway, not over the first one's score.

## 2026-12-22 — Playing online works again, and its lobby is new
- Playing with another device crashed on every device as the lobby opened, from v1102 (20 December) on: the chat's row had no name.
  A build with a row but no name for it doesn't compile now, and the release's test plays a whole song between two copies.
- The lobby: the choices at the left; the song's cover, a card for each player (their colour, part, READY, distance in ms) and the last
  things said at the right. One line says what's being waited for, and by whom; a copied song has a bar. It was one column with its
  texts over each other. A hosted room's code stays on the screen while there's a place left.
- Chat: every player sees every line, with who said it (only the first guest did); typed on the menus' own keyboard, so with a controller too.

## 2026-12-22 — Less work a frame, the same picture
- The band's skeletons: bending an arm onto a guitar worked out the whole body (some 127 bones) again at each step, five times a
  hand. Only the bones that moved and those under them are now (pose_world). 480,000 poses compared: every one the same to the bit.
- A song's loading: whether the venue stands in a camera's way, and where the floor is under the crowd and the lights, asked two
  thousand times of thousands of triangles each; a box for each 16 of them first, and the floor found in one go, not ten.
- The light show's beams that are dark or out of the picture aren't worked out (up to 60% of them, by venue).
- On a PC a frame with the full stage took 9 to 16% less time over two sets of runs. Not measured on a Vita.

## 2026-12-22 — Song names whole, the x1 tube, the last chord's flash
- A long song name gets smaller to fit (the song's card, the gig's poster, the loading, song and result screens) before it's cut.
- Guitar Hero's HUD: the multiplier's tube shows a faint 1 at x1; its unlit art was as dark as its glass, an empty socket.
- The last chord's white flash (and the slow light cues') clears at once: it lay over the stage and its fire as haze for two seconds.
- No "0 fps" in a song's first second.
- A phone on its side: Stage Tour's clock and the corner's lines are under the pause button, not behind it.
- A Tour song: the pedals come in as the song's card goes (they were under it), and the gig's poster doesn't cover the goals.

## 2026-12-22 — The HUD's corners, and three or four players
- Three or four on one device: each has their rock meter and score, at the left of their own highway's top, all at one height; their
  name and messages right of it. The first's and the last's meters were off the screen, the middle two lay over the notes.
- Several players with the Stage Tour HUD chosen, or in Arcade: their multiplier shows (it was nowhere). One frame rate, the true
  one (each player had their own, at 0).
- The top right corner's lines (BOT, REPLAY, PRACTICE and its section, SPEED, the ghost, accuracy, FC) stand under one another. With
  the lyrics or Stage Tour's clock up there they ran over them and each other. Held upright, accuracy, FC, the section, the speed and
  the frame rate are on the screen (they were past its edge).
- The song's progress runs edge to edge on a wide screen; held upright its start is in sight.
- The hit rating keeps clear of the timing bar. Nothing is written across the gig's poster, and practice has no poster.

## 2026-12-22 — A stage that isn't shown isn't loaded
- With Options > Backdrop on Dark or the cover art, the venue's model, its crowd of 1024, the band and their textures were loaded
  all the same, and the venue's big screen drawn in 3D every frame, behind a black picture. None is now (G.unstaged): the same
  picture, 17 to 22 MB of textures less besides the models, 0.6 ms of drawing a frame down to 0.1 on a PC. The user's Vita is
  set to Dark with no band, and crashed in songs. Turned back on from the pause, the stage comes with the next song.
- Dark and the cover art fill a screen wider than 16:9 (a phone on its side: black bars at the sides), and the cover keeps its shape
  on 16:10 and 4:3 (it was pulled taller).

## 2026-12-22 — The true multiplier on the HUD; the Vita's log survives a crash
- Guitar Hero's HUD said x4 all through Star Power while the score paid x8, and a bass's x5, x10 and x12 showed as another
  number (or a white square and a line in the log each frame): held to the art it was thought to have since 2026-12-21. The tube
  of the very number when the art has it (it has 8), the number written when not (nixie_tube, mult_digits, atlas_find). The co-op
  rail had the same limit. The streak lamps know a Tour pedal's higher or lower top multiplier (mult_max).
- The Vita's log.txt was empty after a crash or the game closed from its bubble: the file stayed open all run. A thread adds the
  new lines every 2 s and closes the file (plat_vita.c, test/vita_log_test.c); the game never waits for the card.

## 2026-12-22 — The classic title and every fade reach the screen's edges
- The classic style's title and loading screen had the same black bars: the wall goes on over them, its own bricks mirrored at
  each edge (res_title_art), so the logo is neither stretched nor moved. A setlist's end (GIG COMPLETE) fills the screen too.
- A menu fading in, and what opens over one (the list's menu, the keyboard, deleting a song, a download's names, REPLAYS, the
  lobby's countdown), darkened only the 16:9 middle: the edges stayed lit round it. dim_all in main.c, and gfx_end's veil.
  Nothing changes on a 16:9 screen or the Vita: the same picture, dot for dot.

## 2026-12-22 — The title fills the screen
- The title and the loading screen had black bars on anything not 16:9 (2560x1600, phones on their side, tablets): their ground
  goes on to the screen's edges now (gfx_over in res_title_new), the logo and the words where they were.

## 2026-12-22 — The band turns round instead of folding flat
- A World Tour move that faces another way than the player did was mixed in bone by bone: half way they were flat as paper and
  opened out again backwards (10 times in the first minute of two songs, twice to 1% of their depth). The two poses are faced
  the same way, mixed, and turned the share of the way (facing_turn, turn_pose in band3d.c); the ease after a jump too. 0 times now.

## 2026-12-22 — Star Power on the stage
- The sparklers throw streaks, white hot then gold, in place of round dots that read as beads falling.
- The lightning keeps a least width on the screen: from the back of a big venue it was a hair.
- The stage's light on the floor is capped by its colour's brightness and blue in Star Power: with the glow pass over it a pale
  floor burned out white. GHV_OLDFX=1: sparklers and bolts as before.

## 2026-12-22 — Venue lighting
- The stage lights the floor before it, in the show's colours, swelling with the band and the beat (draw_spill): outdoors the
  ground between the crowd and the stage was one dark slab, and indoors the crowd had nothing to stand out against. It's found on
  the venue's own floor as the song loads, one draw, left out near steps, with light effects off and on a Vita running late.
- In close shots a player takes less of the show's colour (as under a follow spot): faces went green in a green show.
- The swept beams of a stage without World Tour cameras (Tool's) are soft at their sides; they were hard flat wedges.
- The band's light from the rig eases by the clock (four times too fast at 240 fps). GHV_OLDFX=1: all as before; GHV_SPILL=n.

## 2026-12-22 — Held notes burn, and other highway effects
- Holding a note set its hit back to the same instant every step: the fire, flash and ring hung there as if frozen. The hit plays
  out once now, then a living flame burns till it's let go, and fades.
- Long notes fade out at their end instead of a square cut; the fire stands in its cup on the side lanes too; the wave at a streak
  milestone is a soft crest running up the neck, not a slab with a hard edge. GHV_OLDFX=1: as before.

## 2026-12-22 — Small menu tidying
- Options' foot said "Tab" twice; it's one "Tabs" beside both keys, and on a keyboard the first key of such a pair shows as well
  (the online band screen's too). What's New lists the newest changes first.

## 2026-12-22 — The whammy counts the same at any frame rate
- The bar's travel was judged a frame at a time: at 240 fps it had to be shaken four times as hard to count, and to earn Star
  Power. It's added up over a 60th of a second now. Its fade, the note bend, tilt's resting angle and a battle's whammy
  attack go by the clock too, and so do the options' and players' list scrolling. At 60 fps as before.
- Bare skin half under a shirt or jacket is tucked 18 mm in where it's covered: fewer pale shards at the shoulders when a
  player bends over (Clive, Matty, Nick, Marcus). GHV_NOTUCK=1: as before.

## 2026-12-22 — Hitting a note looks like a hit
- The fire starts on the frame the note is played (its picture sheet took a tenth of a second to light), jumps up and thins out,
  orange to the end. The grey copy of the note hovering over the cup is gone; the flash is smaller and shorter; one soft ring
  of light round the cup instead of ten loose dots; the sparks are small, all different, thrown up and falling back.
- Effects run by the clock: they stepped once a frame, so past 60 fps they ran fast (four times at 240): sparks, pulses, the
  multiplier's pop, the cheer, the highway's speed easing, and the band's eases (head, strum, feet). At 60 as before.
- A Star Power phrase no longer lays a blue haze over the whole picture for a second: a quick blink, and light at the sides.
- Phones over 60 Hz: a flicked list glides at the same speed as at 60.
- GHV_OLDFX=1: the flash, ring, note copy, fire timing and haze as they were.

## 2026-12-22 — No more bare elbows through the sleeves
- The men's bare arms and trunk (axel's second body picture, "_01") weren't left out under clothes as the rest is: skin came
  through jackets at the elbows (Clive's). Now they are, where covered to the triangle's corners.
- And what's left out isn't posed either: 4-15% fewer vertices a member each frame, up to 3200 fewer triangles drawn.

## 2026-12-22 — Soft light beams no longer glow into solid white
- The venue's glow turned a beam's faint haze up four times (World Tour takes some off first), so a few soft shafts together
  were a white hole: goth's stage from the side had 4.5% of the picture pure white, now 1.1%; castle's shots 0.33% -> 0.07%
  on average. The beams go into the glow at 0.35 (GHV_BEAMGLOW, 1: as before). The beams themselves are as they were.

## 2026-12-22 — The guitars and basses have their strings
- Up close the necks were bare: World Tour's models only have strings past the nut and a stub at the bridge. The two ends of each
  string are joined when a model loads (six on a guitar, four on a bass), on all 50 guitarists and basses of the disc. No draw
  calls more (they go with the stubs' picture), nothing to import again.

## 2026-12-22 — The Vita's log says where a song's time goes
- The "memory:" line (every 20 s in a song, no more card writes than before) now ends with "frames:": ms a frame, and of that
  the drawing: venue, band, crowd, the venue's own screen, highway and the rest; draw calls; poses a frame and ms each.
  On a PC: GHV_FRAMESLOG=1.
- A device already behind its frame rate (extras level 1+) skips blending the edges of the band's hair: ~10 of ~200 draws.

## 2026-12-22 — A lower render scale fills the screen as well
- At 3/4 and Half the whole window is drawn smaller and stretched, not the picture alone: songs and the menus' ground reach the
  screen's edges as they do at Full. On 16:9 the picture may sit under a pixel from where it was.

## 2026-12-22 — Songs fill a wide screen too
- On a screen wider than 16:9 (a 20:9 phone on its side, a 21:9 monitor; up to about 24:9) the venue, crowd and band go on where
  the black side bars were. Highway, HUD and touch lanes stay exactly where they are (0.00% of the highway foot's pixels moved).
  Flat backdrops keep the bars: stretching their picture would distort it. 16:9 and the Vita as before.

## 2026-12-22 — A quicker start on the Vita; less posing
- The bake's index is kept in the data folder (bake.idx, 92 KB) and read in one go: it was a seek and a small read for each of
  2,239 files at every start. Made again for each build, and whenever the packs or the file itself don't match.
- A band member wholly out of the picture is posed every other frame: about 11% less posing time in two venues.

## 2026-12-22 — Camera cuts right from their first frame; castle's floor
- A cut to a World Tour shot locked to a member spent its first frame aimed down the line stored with it (a wall, an empty
  corner), then turned to them. Cuts whose second frame turns over 2 degrees, four songs: 18 of 73 -> 0. GHV_OLDCUTAIM=1: before.
- castle's stage floor is lit less (0.55): its picture is near white and it came out as one blank shape. GHV_PALE=1: before.

## 2026-12-22 — Lightning from the instrument, lights in the crowd's hands
- Star Power's bolts, and the glow on the instrument, leave from the player's instrument. Their chest was kept in their own axes
  and read as a place on the stage, so they all left from an empty spot by the stage's middle. The shots' checks for someone
  standing in the lens used the same wrong spot, and now use the right one.
- The first frame of a cut to one of World Tour's shots drew whoever was drawn before its subject by the last shot's aim, up to
  9 m off. Placements over 1.6 m off in the same four runs: 118 -> 0.
- Camera flashes and lighters are held up by the crowd's own people, in the venue: walls and the band hide them, close-ups have
  none. They were dots on the screen, in rows, over whatever was there. One draw. (GHV_OLDFLASHES=1: before.)
- Light beams lying over each other in the picture are turned down together past a limit: goth's beat flash was 33% pure white
  over the stage, now 10%. GHV_BEAMSUM=99: before.

## 2026-12-22 — Songs fill a 16:10 or 4:3 screen
- The stage, crowd, band and highway go on where the black strips above and below a song were. Nothing on the highway or HUD
  moves (the strike line's pixels are the same). 16:9 screens, the Vita, upright phones: as before; so is a render scale
  under 100%, which keeps its strips.

## 2026-12-22 — Hit flames and held notes
- The flame on a hit is orange fire with a hot tongue inside (was one tan, a brown ghost as it died); a held sustain keeps its
  lane's colour with a white-hot line down it (was half white: orange came out beige). No more draw calls. GHV_OLDFX=1: before.

## 2026-12-22 — Arcade: a riff that comes back is the same riff
- Bars note for note the same share their chords' scores, and the lanes are solved twice, the second time leaning to the lanes
  the riff first had. Wholly the same: 62% of returning bars -> 76% (1115: 69.5%). Notes a second, chords, repeats as before.

## 2026-12-22 — Band members out of the shot aren't drawn
- A member wholly outside the picture is posed but neither copied nor drawn: 9-17 fewer draws a frame on average (wide shots,
  the worst frames, are as before). 12,155 skips checked vertex by vertex: none was in the picture.

## 2026-12-22 — Fewer venue draws
- Small venue pieces sharing a picture are joined over a wider box. Worst frame's venue draws: bayou 197 -> 164, record store
  108 -> 73, fairgrounds 156 -> 133, castle 103 -> 92, cathedral 169 -> 161, for 1-8% more triangles on average.

## 2026-12-22 — Venue recolouring by table
- When the lights move, the venue's vertex colours come from three 256-entry tables: same colours (GHV_LUTCHK=1 checks every
  vertex: 0 wrong in 80 recolours of 30,068), about 1.8x faster.

## 2026-12-22 — The singer's grip
- A hand a World Tour move has on the stand or the mic is brought onto it after the stand is pinned and the mic raised.
  Same moves, old against new: hands on air 270 -> 5 poses (American Eulogy), 439 -> 17 (Crazy Train).

## 2026-12-22 — Menus on phones and every screen shape
- Held upright: a main menu made for it, options down to the pad, Tour set-up, Career and calibration shown big, the pad in
  the New menus' look, the title and "What's new" over the whole screen.
- The menus' ground covers the window whatever its shape. Highway options clear of the preview; BACK clear of the
  Downloads tabs and the Career medals.

## 2026-12-22 — Vita memory and speed, slow cards, Arcade chords, controller setup
- Vita: each band member's pose is uploaded once and shared by all its draws (9 MB copied a frame before, 0.3 MB now;
  vitaGL's pool for it is 10.7 MB a frame). Posing works on four vertices at a time, about twice as fast on a PC.
- Vita: vitaGL's pool 32 to 12 MB, the heap 96 to 112 MB, 22 MB of it kept free when songs are read into memory, missing
  checks on sound memory added, memory use in the log every 20 s. The VPK asks for the extended memory (needs one install).
- Slow cards: the art pack is opened once and read in large pieces; streamed songs are read 128 KB at a time.
- Arcade: chords back where the band lands together.
- Controllers: menu buttons and song lanes no longer take each other's inputs.

## 2026-12-22 — Classic menus and the band's hands
- Classic main menu: a bigger list, each description inside its own wedge, the header's stray bars gone.
- Classic has its own Tour: every Tour screen in the leather, ribbon and lettering of the other Classic menus.
- New menus: the chosen row is the main menu's red on every list and in the Tour (it was blue there).
- The band's hands: on songs with their own World Tour moves, a hand no longer comes off its wrist or gets pulled off the
  neck. The arm reaches for the hand.
- "What's new" says what is new.

## 2026-12-22 — Arcade charts remade
- Arcade's charts are made by a new charter (`src/arcade.c`): the part most worth playing leads, moving round the band on
  sections and phrases; one other part (or the singing) fills under it as a rhythm; chugs become two-hand tapping patterns
  instead of one hammered lane; long notes are held with one hand while the other taps; no chord spam.
- `test/arcade_test.c` checks Arcade's charts are playable over a whole song library, as part of `tools/local_smoke.sh`,
  which now runs its parts side by side.

## 2026-12-22 — Title screen fallback logo fix & wrist twist analysis
- Fixed `res_title_new()` so it falls back to `res_title_art()` only when the blurred stage preview is unavailable, preventing double logo draws.
- Analyzed guitarist fretting wrist-twist and forearm helper bone alignment (`guitarist_judy`), establishing exact bind vs layer joint positions and verified helper twist rotation behavior.
- Full desktop smoke passes successfully.

- Arcade density and riff focus (B.Y.O.B./Brianstorm-style): bar scoring now favours busy, changing riff parts
  over sparse drum fillers (ownership 1.5x for real parts, 0.2x for sub-4-hit drum bars; steeper note-change and
  density scaling), and filler weave room tightens to 55 ms Expert / 100 ms Hard, so far more of the lead riff
  reaches the lane instead of thin one-part bars.
- Arcade fast taps trade hands sooner: on Expert/Hard a single-lane run faster than 80 ms (was 100 ms) now
  alternates hand-to-hand (its mirror lane, then the other hand's spare key) instead of piling onto one key;
  Solo Mix keeps its 130 ms threshold and 5-Lane Yellow runs stay put for Solo Mix.

## 2026-12-21

- Arcade Solo Mix: a song with one charted instrument gets its own two-hand remix instead of a one-key chart - runs
  trade hand to hand from ~8 a second, 5-Lane's Yellow stays a thumb-to-thumb column. Labels ("Arcade 4/5-Lane Solo
  Mix") in the song top, select, pause and results, and the Arcade explanation says which mix a song will get.
- Arcade plays one-handed: the Touch frets layout is honored instead of forcing the two-hand one - one hand
  A S D F G (4-Lane uses its green/red/blue/orange keys A S F G), two hands A S / J K L with either inside key for
  5-Lane's Yellow.
- Controllers: an ordinary pad's default lanes are L2 L1 R1 R2 (+Triangle on 5-Lane) = Green Red Yellow Blue Orange,
  direct press with no strum; Star Power is Cross (A) or Back. Arcade 4-Lane uses only the four shoulder buttons.
  Triggers count as pressed from ~25% pull, and a pad whose analog trigger rests at the wrong end (a DualSense can)
  no longer holds a lane all song.
- Controllers: a partial pad remap can no longer lock the menus - every target the remap skipped keeps the pad's
  native buttons, in menus and for Start/Back/strum extras in songs. Mapped targets stay isolated from the defaults.
- Singer: the microphone stays in the hand that holds it during raises (it flipped to the other hand and drifted off
  the face); verified frame-by-frame on the raise.
- 4-Lane Arcade chart lanes are packed 0..3, unpacked to the keyboard/pad/touch's physical bits for input and back
  for autoplay/ghosts, so the four shoulders and four pads line up with the four lanes on every device.

## 2026-11-25

- README: documented the working browser URL, the no-WebGL requirement and how to purge the jsDelivr cache.
- Browser: the default page is the canvas edition, which runs on every PC/phone; the WebAssembly build auto-redirects
  to it when WebGL is missing.

- WebAssembly edition: the real C game compiled with Emscripten, clean loading screen, IDBFS persistence for
  settings/scores/progress/songs, a graceful fallback to `classic.html` when WebGL is unavailable, and the full 3D
  band shipped as two small asset bundles (`band3d_models.data`, `band3d_tex.data`) so each file stays under GitHub's
  blob limit. `plat_sdl.c` requests a WebGL 1 context on Emscripten.
- Browser classic edition: five built-in songs with a Web Audio backing band, no file import, GH3-style note motion
  and dark-highway toggles, World Tour-style stage with band and crowd.
- Song sharing matches by charter as well as artist/name; the share list shows the charter.
- Total songs size is shown next to free space; Android free space reads the real data folder.
- Keyboard keys are remappable on PC; confirm is Z (X is Back).
- Vita release packaging fixed: `.init_array`/`.fini_array` moved out of the gap `vita-elf-create` needs.
- Port workspace scaffold added: `CLAUDE.md`, `docs/PORT-PLAN.md`, `patches/` (empty, with rules), `upstream/`
  git-ignored. The standalone game is unchanged by this.
