# Vehicle snowman reverse assembly

Train and snowplow keep their original trajectories, visuals and schedules. A collision suppresses the existing snowman ID in the normal paint and hit lists; it never removes the logical object, including the V9 preset snowman slot. During the effect the actual source snowman is still saved with its colors, shape, rolled radii, scale and anchor. The transient does not persist to disk, so reopening a profile restores its original, assembled snowmen without generating any duplicate.

1. The vehicle tips the body, then throws the same Frost head, cap, scarf, carrot, arms, coal and snow clumps as before.
2. All of the detached materials finish their physical flight and remain on the snow, rather than vanishing. There is a minimum 0.35 second still beat.
3. Both active vehicles must be clear of the parked fragments and the current resolved reconstruction anchor. The guard includes the rear carriage, the body/blade of the snowplow and an approaching vehicle's next 1.7 seconds of travel. If clearance is lost during reverse motion, the animation smoothly backs out to its resting pieces and waits again.
4. Reverse playback draws these same pieces toward their actual source positions and combines clumps into the two original V9 snowball layers. It ends with a brief intact reverse lean followed by the original source object. The source returns on the same frame, without duplicate silhouettes. The actual reverse interval is 1.55 seconds (1.05 seconds in reduced motion).

No permanent pile deposition occurs during this recoverable scene: the settled pieces remain represented by the existing snowman's physical mass. Powder is cosmetic. A user erase or cleared roster cancels the transient; a hidden anchor is not painted and waits, and a moved anchor is resolved before returning. The normal drop/shatter path (where a user throws a snowman hard onto a surface) retains its independent behavior.

The portable tests exercise actual original ActorSystem and World movement for two passes of both vehicles over the same IDs, skipped frames, clearance loss, pause, moved anchor, physical rolled radii, variant retention and the exact rotated source silhouette's floor contact.
