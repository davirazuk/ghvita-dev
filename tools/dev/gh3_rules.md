# What Guitar Hero 3 does with each press

Measured on 1 January 2027 on the game itself (the PS3's, in an emulator, its clock slowed to a third), with its own pad's buttons pressed at a known moment of the song and its own scripts writing
down what it made of them. Ours takes the same presses with `GHV_LAB=file` ("ms frets" a line) and logs `lab HIT|MISS|STRAY|DROP note ms`; each case is held against the other.
Offsets are from the note, in ms. A game's frame is 16.7 of them.

## On a pad (no strum), and in our game on any buttons with the Guitar Hero 3 timing window (`press_strums`, `gh3_strum`)

- Every press of a fret is a strum of what's held at that moment.
- A note can be played from 116 before it to 100 after it. A hammer-on too: pressed, it's a note like any other.
- **No note in reach: a stray note**, at once. It breaks the streak, costs what a miss does, mutes the guitar and ends a long note that's ringing. There's no letting off: not for a double tap, not for a second
  press on a hammer-on, not in a run of the same note. Spamming hits the notes and never keeps a streak.
- **A note in reach that the frets don't fit: nothing.** A wrong fret 60 before the right one costs nothing at all.
- A single note goes by the highest fret held; lower ones may be down (since long before, or pressed with it). A higher one down and it isn't played.
- A chord wants its own frets and no other, under it or over it. They may come down one after the other, as far apart as the window is long: 90 apart still counts, 100 after the first one's too late.
- A press that fits nothing waits for the fingers: a third one too many let go of 33 later, and the chord is played.
- A pull-off by letting go plays a hammer-on, as on a guitar.
- A note skipped for the next one is missed the moment the next is played.

## Long notes

- Gone in the frame the finger is: 34 off it and it's over, and pressed again it's a stray note. A chord's is over when one of its fingers leaves.
- Any other fret pressed while it rings is a stray note, higher or lower, and ends it.
- 25 points a beat, as ours.

## Two notes in a row on a pad

- **A chord is pressed anew, all of it.** One finger left down from the note before, or the same chord's fingers not all let go of, and it's a miss: that finger has no strum to go by.
- Note to note, the old finger may come up after the new one's down: 33 later the note's played, 50 later it isn't.
- A press goes to the first note in reach that it fits. Late on a fast run it's the next one's as soon as the next is nearer, and the one it was meant for is missed.
- After a miss the guitar's quiet till the next note's hit.

## What ours does (1350 on): stricter than it was, and not as strict as that

A stray note breaks the streak and costs what a miss does. Not counted as one, for a thumb on a pad (`press_let_off`):

- a second press within 70 ms of a hit; one while a long note rings and is still held; a note's own frets again when it was hit early; its own frets up to 45 ms before its window opens;
- the rest of the fingers of a press that's already been a stray, for 80 ms: one slip, one cost.

And: a chord's finger left down, or up less than 80 ms ago, counts as pressed; a note less than 200 ms after another can be lifted on to, whatever it's written as; a long note survives 45 ms off its button; in a
run of the same note letting go plays one as pressing does. `GHV_EXACT=1` turns all of it off but the chords' (held against the game: 63 cases of 66 the same, and 25 of 34, 7 of the 9 being the chords' kindness).
The player's own recorded runs, judged by each: 648 notes hit by the old rules, 639 by these, 610 by the game's; 537, 531, 514; 313, 312, 309.
