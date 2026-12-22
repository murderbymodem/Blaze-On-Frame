# To do

For the owner of the headset:

1. **Install the newest AppImage and play a while**, with some shooting. Then send
   `logs/game.txt`: near its end it says how many graphics faults there were. It should
   say 0.
2. **Play the training mission once more**, if you like. The enemy that is easiest to
   miss stands alone on a mountain, almost due west of the start, 1.3 km away.
3. **Say whether anything else bothers you** in the headset: picture, sound, controls.

After that, for the programmer:

- If faults are left: `installer/find-fault.sh` again, and `GGB_FETCH=0`.
- The repair is in PCSX2's `GSDeviceVK.cpp`. PCSX2 itself has rewritten that part, the
  recompiler's copy could be told about it, if the owner agrees.
