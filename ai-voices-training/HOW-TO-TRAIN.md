# Training Clarus's AI voices

The notebook `Clarus-AI-voices-training.ipynb` trains RVC voices on Google Colab's free graphics card.
Nothing runs on your PC. It can make the 4 ready voices from the VCTK recordings, voices from your own
recordings, or both.

## 1. Run the notebook

1. Go to https://colab.research.google.com and sign in with your Google account.
2. File > Upload notebook, and pick `Clarus-AI-voices-training.ipynb`.
3. Runtime > Change runtime type > **T4 GPU** > Save.
4. In step 1 of the notebook, change the settings if you want to (see below).
5. Runtime > Run all. Allow Google Drive when it asks: progress is saved there, in `ClarusVoices`.
6. Setup and the 11 GB VCTK download take about 20 minutes, then each voice trains for 1 to 2 hours.

If Colab stops (the free graphics card has a daily limit), open the notebook again the next day and
Run all again. It skips what is finished and carries on from the last save.

Step 7 plays a sentence through each finished voice, so you can hear them before you publish.

## 2. Your own recordings

1. In Google Drive, make the folder `ClarusVoices/my-recordings/Sara` (one folder per voice, any name).
2. Put that person's recordings in it: WAV, FLAC or MP3, any number of files.
3. In step 1 of the notebook, add the voice to `MY_VOICES`, for example:

   ```python
   MY_VOICES = [
       {"id": "sara", "name": "Sara", "gender": "F", "for": ["woman"], "folder": "my-recordings/Sara",
        "credit": "Sara, recorded with her permission"},
   ]
   ```

   - `id`: small letters, digits and `-` only. The files become `clarus-sara.pth` and `clarus-sara.index`.
   - `for`: which Clarus voices it stands in for: `"woman"`, `"goth"`, `"grandma"`, `"man"`, `"grandpa"`.
     Your voices come before the VCTK ones, so Clarus uses yours for those.
   - Set `USE_VCTK = False` to train only your own voices and skip the VCTK download.
4. For the best quality, set `EPOCHS = 300` (about twice as long as 150).

### Recording tips

- **Length:** 10 to 30 minutes of talking in all. More than 30 minutes helps little.
- **One person only:** no music, no other voices, no TV in the background.
- **Quiet, dead room:** a room with carpet, curtains or a wardrobe of clothes. Echo ends up in the voice.
- **Mic:** a good USB or headset mic, about a hand's width from the mouth, the same distance all the time.
  Record at 48 kHz if you can. Not too loud: no clipping.
- **No processing:** turn off noise removal, Clarus effects and voice changers while recording.
  Every effect gets learned into the voice.
- **Talk naturally and with variety:** read different texts, ask questions, laugh, talk calmly and with
  energy. The voice only learns the range it hears.
- **Consent:** only use the voice of someone who has agreed, preferably in writing, to it being used in
  Clarus. Never copy a celebrity or anyone who hasn't agreed. That's the law in many places, and Google
  and GitHub can remove the files.

## 3. Put the voices in Clarus

Everything ends up in Google Drive > `ClarusVoices` > `out`: a `.pth` and `.index` per voice, plus `voices.json`.

**Just for you, right away:** in Clarus, Voice effects > Voice changer > AI voices > Add voice, and pick
the `.pth` and its `.index` together. Then set the Key yourself (+12 when a man uses a woman's voice).

**For everyone, as Clarus's real voices** (Woman, Goth Mommy, Grandma, Man and Grandpa):

1. On GitHub, open `med-rami-dev/clarus-releases` > Releases > Draft a new release.
2. Tag: **`ai-voices`** (exactly this). Title: `Clarus AI voices`.
3. Drag in every file from `out`: all the `.pth` and `.index` files and `voices.json`.
4. **Untick "Set as the latest release"**, then publish it (not as a draft or pre-release).
   Clarus looks for its own updates in the release marked Latest, so that mark has to stay on
   your newest Clarus release (v1.0.0 and later), not on the voices.

Clarus 1.0.0 and later read `voices.json` from that release. Under Real voices in the AI voices panel each voice
shows a Get button, and once got, its people voices use it with the key set from your own voice.
To update a voice later, upload the new files and the new `voices.json` to the same release, replacing the old ones.

## Credits

Voices trained on VCTK need this credit, which Clarus shows under Real voices and in About:
"CSTR VCTK Corpus (Yamagishi, Veaux, MacDonald, University of Edinburgh), CC BY 4.0". The RVC training
code and base models are MIT licensed.
