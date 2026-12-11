Three pre-rendered story clips bundled in the APK:

  story_0.wav, story_1.wav, story_2.wav
  24 kHz, mono, PCM16, peak-normalised to 0.9 (about 12-14 s each)

"Speak" picks one of the three at random, builds the 40 ms brightness envelope
from it and streams that envelope to the firmware's temporary `sound` effect
while playing the same PCM through AudioTrack.

There is no on-device TTS and no model file: to change the clips, replace these
WAVs (same format) and rebuild the APK.
